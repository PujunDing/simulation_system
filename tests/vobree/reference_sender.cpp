#include "CloudSender.h"
#include <fstream>
#include <iomanip>
#include <iostream>

struct FrameAndTable {
    sim::PointCloudFrame frame;
    vo::QuotaTable table;
};
struct Applied {
    int64_t at;
    sim::CloudFeedback feedback;
};

// Independent driver for the extracted endpoint. Replays the historical release and
// receiver-feedback times without running either network. Output is one row per paced attempt.
int main(int argc,char** argv) {
    if(argc!=5)return 2;
    std::ifstream input(argv[1]),reports(argv[2]);
    std::ofstream output(argv[4]);
    std::vector<sim::PointCloudFrame> frames;
    std::vector<vo::QuotaTable> quotas;
    std::vector<Applied> feedback;
    uint64_t source;
    int64_t gen,start,release,deadline,decode;
    size_t n;
    while(input>>source>>gen>>start>>release>>deadline>>decode>>n){
        sim::PointCloudFrame f{{{source},{frames.size()}},{{gen},{release},{deadline}},sim::CloudGranularity::FecGroup,{}};
        quotas.emplace_back();
        for(size_t i=0;i<n;++i){
            sim::CloudUnit u{};
            if(!(input>>u.id.value>>u.source_bytes.bytes>>u.source_symbols>>u.score))return 3;
            f.units.push_back(u);
            std::array<int,7> bands{};
            for(auto& b:bands)if(!(input>>b))return 3;
            quotas.back().push_back(bands);
        }
        frames.push_back(std::move(f));
    }
    int64_t at,stamp;
    uint32_t id;
    double target,loss,repeat;
    while(reports>>at>>stamp>>id>>target>>loss>>repeat){
        feedback.push_back({at,{{stamp},{stamp},{},sim::CloudRateReport{id,target,loss,repeat}}});
    }
    if(frames.empty()||!input.eof()||!reports.eof()||!output)return 4;
    std::ofstream journal(std::string(argv[4])+".budget.csv");
    vo::CloudSender endpoint(load_fec_policy(argv[3]),std::move(quotas),journal,62101,.25,34,400.);
    auto& sender=static_cast<sim::IVoBreeSender&>(endpoint);
    size_t f=0,r=0;
    const auto infinity=std::numeric_limits<int64_t>::max();
    int64_t pace=infinity;
    output<<"packet,frame,unit,kind,body,at_ns\n";
    while(f<frames.size()||r<feedback.size()||pace!=infinity){
        const auto releaseTime=f<frames.size()?frames[f].timing.released_at.ns:infinity;
        const auto feedbackTime=r<feedback.size()?feedback[r].at:infinity;
        const auto now=std::min({releaseTime,feedbackTime,pace});
        sim::Result<sim::SenderStep> result;
        if(now==releaseTime)result=sender.release(frames[f++]);
        else if(now==feedbackTime)result=sender.on_feedback({now},feedback[r++].feedback);
        else result=sender.on_timer({now});
        if(auto* err=std::get_if<sim::PortError>(&result)){std::cerr<<err->detail;return 5;}
        const auto& step=std::get<sim::SenderStep>(result);
        for(auto& packet:step.ready){
            const auto& group=std::get<sim::CloudFragment>(packet.fragment);
            const int kind=group.kind==sim::CloudPacketKind::Source?0:group.kind==sim::CloudPacketKind::Repair?1:2;
            output<<packet.id.value<<','<<packet.frame.transmission.value<<','<<(group.unit?int64_t(group.unit->value):-1)
                  <<','<<kind<<','<<packet.ip_payload_bytes.bytes-20<<','<<now<<'\n';
        }
        pace=step.wake_at?step.wake_at->ns:infinity;
    }
}
