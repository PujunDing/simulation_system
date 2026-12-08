#pragma once

#include "sim/media.hpp"
#include "fec_policy.h"
#include "NativeRandom.h"
#include <deque>
#include <set>

namespace vo {
using QuotaTable = std::vector<std::array<int,7>>;

// Per-session original sender policy. Input tables are the seven frozen ratio bands for
// each released frame, in manifest group order. The journal is borrowed for this lifetime.
class CloudSender final : public sim::IVoBreeSender {
    struct Offered {
        int frame, group, index, size;
        sim::CloudPacketKind kind;
    };
    struct Flight {
        sim::PointCloudFrame media;
        int64_t queued=0;
        std::vector<int> remaining;
        std::set<int> rejected;
    };
    FecPolicy policy;
    std::vector<QuotaTable> tables;
    std::ostream* budgets;
    const uint64_t seed;
    const double threshold;
    const uint8_t highDscp;
    std::vector<Flight> frames;
    std::deque<Offered> queue;
    int64_t nextSend=0;
    uint32_t sequence=0,reportId=0;
    double ceiling,lastStamp=0.,loss=NAN,repeat=NAN,cadence=1000./15.,fps=15.,meanSize=0.;

    static double ms(int64_t t){return t/1e6;}
    sim::SenderStep next(sim::SimTime now) const {
        sim::SenderStep step{};
        if(!queue.empty())step.wake_at=sim::SimTime{std::max(now.ns,nextSend)};
        return step;
    }
    static sim::PortError invalid(std::string detail) {
        return {sim::ErrorCode::InvalidInput,"vobree.sender",std::move(detail)};
    }
public:
    CloudSender(FecPolicy fec,std::vector<QuotaTable> frozenTables,std::ostream& budgetJournal,
                uint64_t mediaSeed,double scoreFloor,uint8_t highCode,double initialMbps, bool recordBudgets=true)
        :policy(std::move(fec)),tables(std::move(frozenTables)),budgets(recordBudgets?&budgetJournal:nullptr),
         seed(mediaSeed),threshold(scoreFloor),highDscp(highCode),ceiling(initialMbps) {}

    double ceilingMbps() const {return ceiling;}
    uint32_t appliedReport() const {return reportId;}
    uint32_t packetsIssued() const {return sequence;}
    bool checkReportAge(sim::SimTime now) {
        if(ms(now.ns)-lastStamp<=375.)return false;
        ceiling=std::max(50.,ceiling*.96);
        return true;
    }

    sim::Result<sim::SenderStep> release(const sim::PointCloudFrame& frame) override {
        const auto tx=frame.frame.transmission.value;
        const auto now=frame.timing.released_at;
        if(tx!=frames.size() || tx>=tables.size() || frame.units.empty() || frame.units.size()!=tables[tx].size())
            return invalid("Release order or frozen group count mismatch");
        const int fi=static_cast<int>(tx), n=static_cast<int>(frame.units.size()),manifest=32+5*n;
        int k=0,bytes=0;
        Flight flight{frame};
        for (const auto& u:frame.units) {
            if(!u.source_symbols || u.source_symbols>255 || !u.source_bytes.bytes ||
               (u.source_bytes.bytes+1199)/1200!=u.source_symbols || !(u.score>=0.&&u.score<=1.))
                return invalid("Invalid group size, symbol count or score");
            bytes+=u.source_bytes.bytes;
            k+=u.source_symbols;
            flight.remaining.push_back(u.source_bytes.bytes+48*u.source_symbols);
        }
        const auto base=int64_t(bytes)+48LL*k+2*(manifest+48);
        const double age=reportId?ms(now.ns)-lastStamp:9999.;
        int ratio=decide_fec(k,base,ceiling,fps,loss,repeat,age,policy).ratio_pct;
        const auto& quotas=tables[tx];
        while(ratio && quotas.front()[ratio/5]<0)ratio-=5;
        const int repairs=int64_t(k)*ratio/100;
        int checkBudget=0;
        for (int i=0;i<n;++i) {
            const int quota=quotas[i][ratio/5];
            if(quota<0 || quota+frame.units[i].source_symbols>255)return invalid("Invalid RS quota");
            checkBudget+=quota;
        }
        if(checkBudget!=repairs)return invalid("Frozen group quotas disagree with frame budget");
        flight.queued=base+1248LL*repairs;
        const uint64_t scene=int(ms(frame.timing.generated_at.ns)/(1000./15));
        const auto indices=sourceGroupOrder(n,seed+100003+scene*901081ULL);
        using Kind=sim::CloudPacketKind;
        queue.push_back({fi,-1,0,manifest,Kind::FrameDescription});
        for(int j=0;j<n;++j){
            int g=indices[j];
            const auto& u=frame.units[g];
            int quota=quotas[g][ratio/5], groupK=u.source_symbols, groupBytes=u.source_bytes.bytes;
            if(budgets)*budgets<<fi<<','<<u.id.value<<','<<groupK<<','<<ratio<<','<<repairs<<','<<quota<<','<<reportId<<','<<age<<','<<ceiling<<'\n';
            for(int s=0;s<groupK;++s)queue.push_back({fi,g,s,std::min(1200,groupBytes-1200*s),Kind::Source});
            for(int r=0;r<quota;++r)queue.push_back({fi,g,groupK+r,1200,Kind::Repair});
            if(j==n/2)queue.push_back({fi,-1,1,manifest,Kind::FrameDescription});
        }
        if(!frames.empty()){
            const double elapsed=ms(now.ns)-ms(frames.back().media.timing.released_at.ns);
            cadence=.9*cadence+.1*elapsed;
            meanSize+=(1.-std::exp(-elapsed/500.))*(flight.queued-meanSize);
            const double goal=std::clamp(.8*ceiling*1e6/(8.*meanSize),8.,15.);
            fps+=(goal-fps)*(1.-std::exp(-elapsed/(goal<fps?400.:1200.)));
        }else meanSize=flight.queued;
        frames.push_back(std::move(flight));
        return next(now);
    }

    sim::Result<sim::SenderStep> on_feedback(sim::SimTime now,const sim::CloudFeedback& feedback) override {
        if(!feedback.aggregate)return invalid("Aggregate receiver report required by vo_measured profile");
        const auto& r=*feedback.aggregate;
        const auto stamp=ms(feedback.window_end.ns);
        if(!r.sequence || !(r.target_mbps>0.) || !std::isfinite(r.target_mbps) ||
           !(r.loss_fraction>=0.&&r.loss_fraction<=1.) ||
           !(r.consecutive_loss_fraction>=0.&&r.consecutive_loss_fraction<=1.) || feedback.window_end.ns>now.ns)
            return invalid("Invalid receiver report fields");
        if(r.sequence>reportId && ms(now.ns)-stamp<375.){
            reportId=r.sequence;lastStamp=stamp;ceiling=r.target_mbps;loss=r.loss_fraction;
            repeat=r.consecutive_loss_fraction;
        }
        return next(now);
    }

    sim::Result<sim::SenderStep> on_timer(sim::SimTime now) override {
        using Kind=sim::CloudPacketKind;
        if(now.ns<nextSend)return next(now);
        while(!queue.empty()){
            const auto s=queue.front();queue.pop_front();
            auto& f=frames[s.frame];
            const int wire=s.size+48;
            const int64_t backlog=f.queued;
            f.queued-=wire;
            const auto& timing=f.media.timing;
            const double age=ms(now.ns-timing.released_at.ns);
            if(age>112.)continue;
            const double remain=std::min(112.-age,ms(timing.hard_deadline.ns-now.ns)-45.);
            if(s.group>=0){
                const double available=std::max(0.,remain)*ceiling/.008;
                if(s.kind==Kind::Source && f.remaining[s.group]>available)f.rejected.insert(s.group);
                if(f.rejected.count(s.group)||(s.kind==Kind::Repair && wire>available))continue;
                if(s.kind==Kind::Source)f.remaining[s.group]-=wire;
            }
            double rate=ceiling;
            const double horizon=std::min({112.,ms(timing.hard_deadline.ns-timing.released_at.ns)-45.,.98*cadence})-age;
            if(s.frame+1==static_cast<int>(frames.size()) && horizon>.1)
                rate=std::clamp(.008*backlog/horizon,.60*ceiling,ceiling);
            nextSend=now.ns+std::max<int64_t>(1,std::llround(wire*.008/rate*1e6));
            auto result=next(now);
            sim::CloudFragment fragment{s.kind,std::nullopt,static_cast<uint32_t>(s.index)};
            bool high=s.group<0;
            if(s.group>=0){
                const auto& u=f.media.units[s.group];
                fragment.unit=u.id;
                high=u.score>=threshold;
            }
            sim::MediaPacket packet{{++sequence},f.media.frame,fragment,{uint64_t(s.size)+20},{},static_cast<uint8_t>(high?highDscp:0)};
            if(s.kind==Kind::Source)packet.source_slices.push_back({{uint64_t(s.index)*1200},{uint64_t(s.size)}});
            result.ready.push_back(std::move(packet));
            return result;
        }
        return next(now);
    }
};
}
