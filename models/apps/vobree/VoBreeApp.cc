#include "Receiver.h"
#include "Observer.h"
#include "CloudSender.h"
#include "../LiveObservation.h"
#include <memory>
#include "inet/applications/base/ApplicationBase.h"
#include "inet/common/packet/chunk/BytesChunk.h"
#include "inet/networklayer/common/L3AddressResolver.h"
#include "inet/networklayer/common/DscpTag_m.h"
#include "inet/transportlayer/contract/udp/UdpSocket.h"
#include <cstring>
#include <deque>
#include <iomanip>
#include <numeric>
#include <random>
#include <sstream>

namespace vo {
using namespace omnetpp;
using namespace inet;

enum Role {Source, Repair, Metadata, Feedback};
const char* roleNames[]={"source","repair","metadata","feedback"};
struct Symbol {int frame, group, index, size; Role role;};
struct Plan {
    int64_t fid, gen, start, release, deadline, decode;
    std::vector<Unit> units;
    std::map<uint64_t,int> groupIndices;
};
struct LocalFrame {
    RxFrame state;
    std::set<int> announced;
    std::vector<RxFrame*> history;
    bool closed=false;
    int64_t closeNs=0;
    int64_t firstSeenNs=-1;
    int64_t softNs=-1;
    int64_t receiveLimitNs=0, firstExtensionNs=-1;
    int recoveredBytes=0, checks=0, extensions=0;
    int unitsByOriginalDeadline=0, bytesByOriginalDeadline=0;
    int unitsAtFirstExtension=0, bytesAtFirstExtension=0;
};
enum Task {Generate, Release, Pace, ReportTick, Watchdog, CloseHard, CloseSoft, ResolveFec, Decode};
struct Wake: cMessage {
    Task task;
    int f;
    Wake(Task task,int f):cMessage("VoBREE-clock"),task(task),f(f){}
};
template<typename T> static void put(std::vector<uint8_t>& b,size_t offset,T v) {
    std::memcpy(b.data()+offset,&v,sizeof(v));
}
template<typename T> static T get(const std::vector<uint8_t>& b,size_t offset) {
    if(offset+sizeof(T)>b.size()) throw cRuntimeError("Truncated VoBREE packet");
    T v;std::memcpy(&v,b.data()+offset,sizeof(v));return v;
}
static int64_t ns(double ms){return std::llround(ms*1e6);}
static double ms(int64_t ns){return ns/1e6;}

class VoBreeApp: public ApplicationBase, public UdpSocket::ICallback {
    UdpSocket socket;
    L3Address peer;
    bool sender=false,paceScheduled=false;
    bool live=false;
    bool holdToDeadline=false, probeWait=false;
    std::string waitMode;
    int64_t minCollectionNs=0;
    double waitCostPerMs=.001;
    DeadlineProbe deadlineProbe;
    std::vector<Plan> frames;
    std::vector<LocalFrame> receiver;
    std::set<Wake*> scheduled;
    std::unique_ptr<CloudSender> transport;
    Observer observer;
    std::mt19937_64 feedbackRng;
    double reportClockMs=75.;
    std::map<double,double> lossSamples;
    int64_t endNs=0;
    int sentReports=0,applied=0;
    std::ofstream events,budgets,control,waits;
    cOutVector rateVector;

    int64_t nowNs() const {return simTime().inUnit(SIMTIME_NS);}
    double nowMs() const {return ms(nowNs());}
    void wake(Task task,int f,int64_t target,short priority=0) {
        if(target>endNs)return;
        auto *e=new Wake(task,f);
        e->setSchedulingPriority(priority);
        scheduled.insert(e);
        scheduleAt(SimTime(std::max(target,nowNs()),SIMTIME_NS),e);
    }
    void trace(const char* kind,int f,const std::string& details,bool feedback=false) {
        events<<nowNs()<<'\t'<<getSimulation()->getEventNumber()<<'\t'<<f<<'\t'
              <<(feedback?"downlink":"uplink")<<'\t'<<kind<<'\t'<<details<<'\n';
        if(live && live_preview::isMilestone(kind))
            live_preview::publish(*this,kind,f,f<0?-1:frames.at(f).fid,details);
    }
    void packetEvent(const char* event,int id,const Symbol& s,int dscp) {
        std::ostringstream d;
        int ip=s.role==Feedback?56:s.size+48;
        d<<"{\"packet_id\":"<<id<<",\"role\":\""<<roleNames[s.role]<<"\",\"ip_bytes\":"<<ip
         <<",\"wire_bytes\":"<<ip+7<<",\"source_bytes\":"<<(s.role==Source?s.size:0)
         <<",\"dscp\":"<<dscp<<",\"node\":\""<<(sender?"sender":"receiver")<<"\",\"interface\":\"ppp0\"";
        if(s.group>=0)d<<",\"unit_id\":"<<frames.at(s.frame).units.at(s.group).id<<",\"symbol_index\":"<<s.index;
        d<<'}';trace(event,s.frame,d.str(),s.role==Feedback);
    }
    void emitUdp(const std::vector<uint8_t>& data,int id,const Symbol& s,bool high,int dscp) {
        std::string name=(s.role==Feedback?"feedback-":high?"high_media-":"ordinary_media-")+std::to_string(id);
        auto* p=new Packet(name.c_str());
        p->insertAtBack(makeShared<BytesChunk>(data));
        socket.setDscp(dscp);
        packetEvent("packet_sent",id,s,dscp);
        if(live && s.role==Source)
            live_preview::publish(*this,"source_offer",s.frame,frames.at(s.frame).fid,name);
        socket.sendTo(p,peer,9021);
    }
    void loadPlans() {
        std::ifstream in("vo-input.tsv");
        if(!in)throw cRuntimeError("Missing vo-input.tsv");
        Plan p;int n;
        while(in>>p.fid>>p.gen>>p.start>>p.release>>p.deadline>>p.decode>>n){
            if(n<1||32+5*n+48>1500)throw cRuntimeError("Frame manifest does not fit MTU");
            for(int i=0;i<n;++i){
                Unit u;
                if(!(in>>u.id>>u.bytes>>u.k>>u.score))throw cRuntimeError("Invalid group geometry");
                for(int& b:u.quotas)if(!(in>>b))throw cRuntimeError("Truncated UEP table");
                p.groupIndices.emplace(u.id,i);
                p.units.push_back(u);
            }
            frames.push_back(std::move(p));p=Plan{};
        }
        if(frames.empty()||!in.eof())throw cRuntimeError("Malformed VoBREE input");
        receiver.resize(frames.size());
        for(size_t i=0;i<frames.size();++i){
            auto& r=receiver[i];
            r.receiveLimitNs=frames[i].deadline+par("receiveGraceNs").intValue();
            r.state.initialize(frames[i].units,ms(r.receiveLimitNs));
        }
    }
    sim::PointCloudFrame mediaFrame(int fi) const {
        const auto& f=frames.at(fi);
        sim::PointCloudFrame result{{{static_cast<uint64_t>(f.fid)},{static_cast<uint64_t>(fi)}},
            {{f.gen},{f.release},{f.deadline}},sim::CloudGranularity::FecGroup,{}};
        for(const auto& u:f.units)
            result.units.push_back({{static_cast<uint64_t>(u.id)},{static_cast<uint64_t>(u.bytes)},
                                    static_cast<uint32_t>(u.k),u.score});
        return result;
    }
    void applyStep(sim::Result<sim::SenderStep> result) {
        if(auto* failure=std::get_if<sim::PortError>(&result))
            throw cRuntimeError("%s: %s",failure->context.c_str(),failure->detail.c_str());
        const auto& step=std::get<sim::SenderStep>(result);
        for(const auto& packet:step.ready){
            const auto& frag=std::get<sim::CloudFragment>(packet.fragment);
            int fi=static_cast<int>(packet.frame.transmission.value);
            const auto& f=frames.at(fi);
            int group=frag.unit?f.groupIndices.at(frag.unit->value):-1;
            Role role=frag.kind==sim::CloudPacketKind::FrameDescription?Metadata:
                      frag.kind==sim::CloudPacketKind::Source?Source:Repair;
            Symbol s{fi,group,static_cast<int>(frag.symbol_index),static_cast<int>(packet.ip_payload_bytes.bytes)-20,role};
            std::vector<uint8_t> data(packet.ip_payload_bytes.bytes);
            put<uint32_t>(data,0,packet.id.value);put<uint32_t>(data,4,fi);
            put<int16_t>(data,8,group);data[10]=s.index;data[11]=role;put<int64_t>(data,12,nowNs());
            bool high=role==Metadata||f.units[group].score>=par("scoreFloor").doubleValue();
            emitUdp(data,packet.id.value,s,high,packet.requested_dscp);
        }
        if(step.wake_at&&!paceScheduled){wake(Pace,-1,step.wake_at->ns);paceScheduled=true;}
    }
    void release(int fi) {
        const auto& f=frames.at(fi);
        trace("frame_released",fi,f.start<0?"{}":"{\"codec_start_ns\":"+std::to_string(f.start)+"}");
        applyStep(transport->release(mediaFrame(fi)));
    }
    int64_t nextReportNs() {
        reportClockMs+=100.+reportJitterMs(feedbackRng);
        return ns(reportClockMs);
    }
    void report() {
        observer.report(nowMs());
        lossSamples[nowMs()]=observer.loss;
        int id=++sentReports;
        std::vector<uint8_t> b(28);
        put<uint32_t>(b,0,id);put<int64_t>(b,4,nowNs());
        put<double>(b,12,observer.target);put<float>(b,20,observer.loss);put<float>(b,24,observer.repeat_loss);
        emitUdp(b,(1<<30)+id,{-1,-1,0,0,Feedback},false,0);
        if(control.is_open())control<<nowNs()<<",feedback_created,"<<id<<','<<nowNs()<<','<<observer.target<<','<<observer.loss<<'\n';
        wake(ReportTick,-1,nextReportNs());
    }
    void applyReport(const std::vector<uint8_t>& b,int dscp) {
        int id=get<uint32_t>(b,0);double stamp=ms(get<int64_t>(b,4));
        packetEvent("packet_received",(1<<30)+id,{-1,-1,0,0,Feedback},dscp);
        const auto previous=transport->appliedReport();
        const sim::SimTime sample{get<int64_t>(b,4)};
        sim::CloudRateReport estimate{static_cast<uint32_t>(id),get<double>(b,12),get<float>(b,20),get<float>(b,24)};
        sim::CloudFeedback feedback{sample,sample,{},estimate};
        applyStep(transport->on_feedback({nowNs()},feedback));
        if(transport->appliedReport()==previous)return;
        ++applied;rateVector.record(transport->ceilingMbps());
        if(control.is_open())control<<nowNs()<<",feedback_applied,"<<id<<','<<ns(stamp)<<','<<transport->ceilingMbps()<<','<<estimate.loss_fraction<<'\n';
    }
    std::string unitIds(int fi) const {
        std::ostringstream out;out<<'[';
        bool first=true;
        for(int i:receiver[fi].announced){if(!first)out<<',';out<<frames[fi].units[i].id;first=false;}
        out<<']';return out.str();
    }
    void logWait(int fi,const char* event,const char* decision,int64_t next=-1,
                 int historical=0,int fallback=0,const char* probeTrigger="") {
        const auto& r=receiver[fi];
        const int units=static_cast<int>(r.announced.size());
        waits<<nowNs()<<','<<fi<<','<<frames[fi].fid<<','<<event<<','
             <<r.firstSeenNs<<','<<r.history.size()<<','
             <<r.softNs<<','<<frames[fi].deadline<<','<<decision<<','<<next<<','
             <<units<<','<<r.recoveredBytes<<','<<r.checks<<','<<r.extensions<<','
             <<(r.extensions?units-r.unitsAtFirstExtension:0)<<','
             <<(r.extensions?r.recoveredBytes-r.bytesAtFirstExtension:0)<<','
             <<historical<<','<<fallback<<','<<waitMode<<','
             <<r.receiveLimitNs<<','<<r.unitsByOriginalDeadline<<','<<r.bytesByOriginalDeadline;
        if(probeWait)waits<<','<<ns(deadlineProbe.budgetMs())<<','<<probeTrigger;
        waits<<'\n';
    }
    void close(int fi,std::string reason) {
        auto& r=receiver[fi];if(r.closed)return;
        r.closed=true;r.closeNs=nowNs();
        if(probeWait){
            const double extraMs=r.firstExtensionNs>=0 ? ms(r.closeNs-r.firstExtensionNs) : 0.;
            const int gainedBytes=r.firstExtensionNs>=0 ? r.recoveredBytes-r.bytesAtFirstExtension : 0;
            deadlineProbe.closed(std::isfinite(r.state.first),extraMs,gainedBytes,r.state.bytes,waitCostPerMs);
        }
        logWait(fi,"close",reason.c_str());
        const bool delivered=!r.announced.empty();
        std::string complete=(r.announced.size()==frames[fi].units.size())?"complete":"partial";
        if(delivered){
            trace("frame_delivered",fi,"{\"mode\":\""+complete+"\",\"source_bytes\":"+std::to_string(r.recoveredBytes)+",\"unit_ids\":"+unitIds(fi)+"}");
        }
        trace("frame_closed",fi,"{\"reason\":\""+reason+"\",\"delivered\":"+(delivered?"true":"false")+"}");
        if(delivered)wake(Decode,fi,nowNs()+frames[fi].decode,4);
    }
    void announce(int fi,int g) {
        auto& r=receiver[fi];auto& state=r.state;
        if(r.closed||r.announced.count(g))return;
        const auto& group=state.groups[g];
        double ready=group.ready(state.meta);
        if(ready>state.hard||!std::isfinite(ready))return;
        if(ns(ready)>nowNs()){wake(ResolveFec,fi,ns(ready),1);return;}
        auto& u=state.units[g];
        trace("unit_recovered",fi,"{\"unit_id\":"+std::to_string(u.id)+",\"source_bytes\":"+std::to_string(u.bytes)
              +",\"method\":\""+(group.systematic(state.meta)?"received":"fec")+"\"}");
        r.announced.insert(g);
        r.recoveredBytes+=u.bytes;
        if(nowNs()<=frames[fi].deadline){
            ++r.unitsByOriginalDeadline;
            r.bytesByOriginalDeadline+=u.bytes;
        }
        if(r.announced.size()==state.units.size())close(fi,"complete");
    }
    void acceptMedia(const std::vector<uint8_t>& b,int dscp) {
        int id=get<uint32_t>(b,0), fi=get<uint32_t>(b,4), g=get<int16_t>(b,8);
        auto role=static_cast<Role>(b.at(11));int index=b.at(10);
        Symbol s{fi,g,index,static_cast<int>(b.size())-20,role};
        packetEvent("packet_received",id,s,dscp);
        observer.arrive(nowMs(),ms(get<int64_t>(b,12)),id,b.size()+28);
        auto& r=receiver.at(fi);auto& state=r.state;
        if(r.firstSeenNs<0){
            r.firstSeenNs=nowNs();
            if(nowNs()>r.receiveLimitNs)logWait(fi,"first_arrival","after_receiver_deadline");
        }
        if(nowMs()>state.hard)return;
        bool first=!std::isfinite(state.first);
        bool firstMeta=g<0&&!std::isfinite(state.meta);
        state.arrive(g,index,nowMs());
        if(first){
            state.firstLoss=lossAt(lossSamples,nowMs());
            for(auto& other:receiver) {
                if (&other != &r && std::isfinite(other.state.first) && other.state.hard <= state.first)
                    r.history.push_back(&other.state);
            }
            std::stable_sort(r.history.begin(),r.history.end(),[](auto a,auto b){return a->hard<b->hard;});
            if(r.history.size()>45)r.history.erase(r.history.begin(),r.history.end()-45);
            if(holdToDeadline){
                logWait(fi,"first_arrival","hold_to_deadline");
            }else if(probeWait && !r.closed){
                r.softNs=ns(deadlineProbe.firstCheck(ms(frames[fi].release),state.first,state.hard));
                const bool checkBeforeHard=r.softNs<r.receiveLimitNs;
                logWait(fi,"first_arrival","adaptive_probe",checkBeforeHard?r.softNs:-1);
                if(checkBeforeHard)wake(CloseSoft,fi,r.softNs,2);
            }else if(!probeWait){
                double soft=softAge(state,r.history);
                const auto releaseFloor=frames[fi].release+minCollectionNs;
                r.softNs=std::min(r.receiveLimitNs,std::max(nowNs()+ns(soft),releaseFloor));
                const bool checkBeforeHard=soft<state.hard-state.first && releaseFloor<r.receiveLimitNs;
                logWait(fi,"first_arrival",r.history.size()<6?"cold_start":"history",checkBeforeHard?r.softNs:-1);
                if(checkBeforeHard)wake(CloseSoft,fi,r.softNs,2);
            }
        }
        if(!r.closed) {
            if(g>=0)announce(fi,g);
            if(firstMeta)for(size_t i=0;i<state.units.size();++i)announce(fi,i);
        }
    }
protected:
    int numInitStages() const override{return NUM_INIT_STAGES;}
    void initialize(int stage) override {
        ApplicationBase::initialize(stage);
        if(stage!=INITSTAGE_LOCAL)return;
        live=live_preview::enabled();
        sender=par("isSender");endNs=par("endNs").intValue();observer.target=par("openingCeiling");
        observer.rebaseDelayFloor=par("rebaseDelayFloor").boolValue();
        observer.corroborateDrain=par("corroborateDrain").boolValue();
        waitMode=par("waitMode").stringValue();
        holdToDeadline=waitMode=="hold_to_deadline";
        probeWait=waitMode=="adaptive_probe";
        waitCostPerMs=par("waitCostPerMs").doubleValue();
        if(!std::isfinite(waitCostPerMs) || waitCostPerMs<=0)
            throw omnetpp::cRuntimeError("waitCostPerMs must be a positive finite cost per millisecond");
        const auto grace=par("receiveGraceNs").intValue();
        minCollectionNs=par("minCollectionNs").intValue();
        if((!holdToDeadline && !probeWait && waitMode!="adaptive" && waitMode!="adaptive_low")||grace<0||grace>50000000||(!holdToDeadline && grace!=0))
            throw cRuntimeError("Invalid receiver wait mode or extra grace");
        if(minCollectionNs<0 || minCollectionNs>150000000 || (minCollectionNs>0 && waitMode!="adaptive_low"))
            throw cRuntimeError("Invalid receiver minimum collection time");
        feedbackRng.seed(par("mediaSeed").intValue()+90121);
        loadPlans();
        events.open(sender?"vo-sender.tsv":"vo-receiver.tsv");
        const bool fullDiagnostics = !live_preview::compactRecording();
        if(fullDiagnostics) {
            control.open(sender?"vo-sender-control.csv":"vo-receiver-control.csv");
            control<<"time_ns,event,report_id,sample_ns,target_mbps,loss\n"<<std::setprecision(17);
        }
        if(!sender){
            waits.open("vo-wait.csv");
            waits<<"time_ns,tx_frame_id,source_frame_id,event,first_arrival_ns,history_frames,soft_deadline_ns,"
                   "hard_deadline_ns,decision,next_check_ns,recovered_units,recovered_source_bytes,checks,extensions,"
                   "extra_units,extra_source_bytes,history_horizons,fallback_horizons,wait_mode,receiver_deadline_ns,"
                   "recovered_by_original_deadline_units,recovered_by_original_deadline_bytes";
            if(probeWait)waits<<",probe_budget_ns,probe_trigger";
            waits<<'\n';
        }
        if(sender){
            if(fullDiagnostics) {
                budgets.open("vo-budget.csv");
                budgets<<"frame,unit_id,k,ratio_pct,total_budget,quota,feedback_id,feedback_age_ms,ceiling_mbps\n";
            }
            std::vector<QuotaTable> tables;
            for(const auto& f:frames){
                tables.emplace_back();
                for(const auto& u:f.units)tables.back().push_back(u.quotas);
            }
            transport=std::make_unique<CloudSender>(load_fec_policy("fec_lookup.csv"),std::move(tables),budgets,
                par("mediaSeed").intValue(),par("scoreFloor").doubleValue(),par("highDscp").intValue(),observer.target,fullDiagnostics);
            rateVector.setName("pacingCeilingMbps");
        }
    }
    void handleStartOperation(LifecycleOperation*) override {
        socket.setOutputGate(gate("socketOut"));socket.setCallback(this);socket.bind(9021);
        peer=L3AddressResolver().resolve(sender?"receiver":"sender");
        for(size_t i=0;i<frames.size();++i){
            const auto& f=frames[i];
            if(sender){wake(Generate,i,f.gen,-1);wake(Release,i,f.release);}
            else wake(CloseHard,i,std::min(endNs,receiver[i].receiveLimitNs),3);
        }
        if(sender){wake(Watchdog,-1,ns(75.));rateVector.record(transport->ceilingMbps());}
        else wake(ReportTick,-1,ns(75.));
    }
    void handleMessageWhenUp(cMessage* msg) override {
        auto* e=dynamic_cast<Wake*>(msg);
        if(!e){socket.processMessage(msg);return;}
        scheduled.erase(e);
        int fi=e->f;auto task=e->task;delete e;
        switch(task){
        case Generate:trace("frame_generated",fi,"{}");break;
        case Release:release(fi);break;
        case Pace:paceScheduled=false;applyStep(transport->on_timer({nowNs()}));break;
        case ReportTick:report();break;
        case Watchdog:
            if(transport->checkReportAge({nowNs()}))rateVector.record(transport->ceilingMbps());
            wake(Watchdog,-1,nextReportNs());break;
        case ResolveFec:
            for(size_t i=0;i<frames[fi].units.size();++i)
                if(nsSafeReady(fi,i))announce(fi,i);
            break;
        case CloseHard:
            close(fi,receiver[fi].receiveLimitNs>nowNs()?"end_of_follow_up":
                    std::isfinite(receiver[fi].state.first)?"deadline":"no_input");break;
        case CloseSoft:{
            auto& r=receiver[fi];if(r.closed)break;
            const auto decision=assessWait(r.state,r.history,lossSamples,nowMs(),waitCostPerMs);
            ++r.checks;
            const auto next=std::min(frames[fi].deadline,nowNs()+ns(DeadlineProbe::stepMs));
            const char* trigger="";
            bool extend=false;
            if(probeWait){
                switch(deadlineProbe.check(r.state,nowMs(),decision.extend)){
                case ProbeTrigger::progress: trigger="receiver_progress"; extend=true; break;
                case ProbeTrigger::history: trigger="estimated_gain"; extend=true; break;
                case ProbeTrigger::explore: trigger="explore"; extend=true; break;
                case ProbeTrigger::sufficient: trigger="target_reached"; break;
                case ProbeTrigger::stalled: trigger="stalled"; break;
                case ProbeTrigger::deadline: trigger="deadline"; break;
                }
            }else{
                extend=decision.extend || (waitMode=="adaptive_low" && extendLowCompleteness(r.state,nowMs()));
            }
            if(extend){
                if(r.extensions==0){
                    r.firstExtensionNs=nowNs();
                    r.unitsAtFirstExtension=static_cast<int>(r.announced.size());
                    r.bytesAtFirstExtension=r.recoveredBytes;
                }
                ++r.extensions;
            }
            logWait(fi,"soft_check",extend?"extend":"stop",extend?next:-1,
                    decision.historyHorizons,decision.fallbackHorizons,trigger);
            if(extend)wake(CloseSoft,fi,next,2);
            else close(fi,nowNs()>=frames[fi].deadline?"deadline":"wait_gain_exhausted");
            break;}
        case Decode:
            trace("decode_ready",fi,"{\"codec_start_ns\":"+std::to_string(receiver[fi].closeNs)+",\"unit_ids\":"+unitIds(fi)+"}");break;
        }
    }
    bool nsSafeReady(int fi,int g) const {
        auto& r=receiver[fi];if(r.closed||r.announced.count(g))return false;
        double t=r.state.groups[g].ready(r.state.meta);
        return std::isfinite(t)&&ns(t)<=nowNs();
    }
    void socketDataArrived(UdpSocket*,Packet* p) override {
        auto payload=p->peekDataAsBytes()->getBytes();
        auto indication=p->findTag<DscpInd>();
        if(!indication)throw cRuntimeError("Missing received IPv4 DSCP indication");
        int dscp=indication->getDifferentiatedServicesCodePoint();
        if(sender)applyReport(payload,dscp);else acceptMedia(payload,dscp);
        delete p;
    }
    void socketErrorArrived(UdpSocket*,Indication* p) override {delete p;}
    void socketClosed(UdpSocket*) override {}
    void handleStopOperation(LifecycleOperation*) override{socket.close();}
    void handleCrashOperation(LifecycleOperation*) override{socket.destroy();}
    void finish() override {
        recordScalar(sender?"mediaPacketsIssued":"controlReportsIssued",sender?transport->packetsIssued():sentReports);
        if(sender)recordScalar("controlReportsApplied",applied);
        else recordScalar("delayFloorRebases",observer.delayFloorRebases);
        ApplicationBase::finish();
    }
public:
    ~VoBreeApp() override {for(auto *e:scheduled)cancelAndDelete(e);}
};
Define_Module(VoBreeApp);
}
