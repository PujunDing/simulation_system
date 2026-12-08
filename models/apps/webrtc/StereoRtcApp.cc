// Stereo AU adapter for the Holo RTC experiment wire format and pacing/NACK model.
#include "StereoSender.h"
#include "GccAdapter.h"
#include "../LiveObservation.h"
#include <memory>
#include "inet/applications/base/ApplicationBase.h"
#include "inet/common/packet/chunk/BytesChunk.h"
#include "inet/networklayer/common/DscpTag_m.h"
#include "inet/networklayer/common/L3AddressResolver.h"
#include "inet/transportlayer/contract/udp/UdpSocket.h"
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace webrtc {
using namespace omnetpp;
using namespace inet;
using holo_baseline::RtcKind;
using holo_baseline::RtcMessage;

struct Au {
    int64_t source, generated, encodeStart, release, deadline, decodeNs, bytes, pts;
    unsigned base, count;
    bool high, refsKnown = true, delivered = false, decoded = false, closed = false;
    bool registered = false, decodeQueued = false;
    std::vector<int> refs;
    std::set<unsigned> received;
};

class StereoRtcApp : public ApplicationBase, public UdpSocket::ICallback {
    enum Action { Generate, Release, Pace, Nack, ReportBandwidth, Pose, Decode, Display, Cutoff };
    struct Timer : cMessage {
        Action action;
        int frame;
        Timer(Action a, int f) : cMessage("stereo-rtc-timer"), action(a), frame(f) {}
    };
    struct Hole { int frame; int64_t first = -1, last = -1; int requests = 0; };
    UdpSocket socket;
    L3Address peer;
    std::vector<Au> frames;
    std::set<Timer *> timers;
    std::unique_ptr<StereoSender> transport;
    std::unique_ptr<holo_baseline::GccAdapter> estimator;
    unsigned nextTransportSequence=0;
    uint64_t lastMediaSentNs=0,lastMediaArrivalNs=0;
    std::set<unsigned> originalArrivals;
    std::ofstream gccJournal;
    cOutVector gccRate;
    bool gccEnabled=false;
    std::map<unsigned, Hole> missing;
    std::deque<int> decodeQueue;
    std::ofstream log;
    cOutVector arrivalBytes;
    bool mediaSender = false, paceScheduled = false, decoding = false;
    bool live = false;
    int shown = -1;
    unsigned highest = 0;
    int64_t serial = 0, end = 0, sourceEnd = 0, decodeStart = 0;
    int64_t receivedCount = 0, retransmissions = 0, feedbackCount = 0;

    static int64_t ns(simtime_t t) { return t.inUnit(SIMTIME_NS); }
    int64_t now() const { return ns(simTime()); }
    int64_t duration(const char *key) const { return ns(SimTime(par(key).doubleValue())); }
    void timer(Action a, int64_t at, int f = -1, int priority = 0) {
        if (at > end) return;
        auto *msg = new Timer(a, f);
        msg->setSchedulingPriority(priority);
        timers.insert(msg);
        scheduleAt(std::max(simTime(), SimTime(at, SIMTIME_NS)), msg);
    }
    void record(const char *type, int f, const std::string& details,
                const std::string& packetName = "", const char *direction = "downlink") {
        log << now() << '\t' << getSimulation()->getEventNumber() << '\t' << type << '\t'
            << f << '\t' << (f < 0 ? -1 : frames.at(f).source) << '\t' << direction << '\t'
            << packetName << '\t' << details << '\n';
        if (live && live_preview::isMilestone(type))
            live_preview::publish(*this, type, f, f < 0 ? -1 : frames.at(f).source, details);
    }
    void readPlan() {
        std::ifstream input(std::filesystem::u8path(par("plan").stdstringValue()));
        std::string line;
        while (std::getline(input, line)) {
            Au f{};
            std::istringstream row(line);
            int high, refCount;
            if (!(row >> f.source >> f.generated >> f.encodeStart >> f.release >> f.deadline
                      >> f.decodeNs >> f.bytes >> f.pts >> high >> f.base >> f.count >> refCount))
                throw cRuntimeError("Invalid frozen stereo AU row");
            f.high = high != 0;
            f.refsKnown = refCount >= 0;
            for (int i = 0; i < refCount; ++i) {
                int ref;
                if (!(row >> ref) || ref < 0 || size_t(ref) >= frames.size())
                    throw cRuntimeError("Invalid reference in frozen AU plan");
                f.refs.push_back(ref);
            }
            frames.push_back(std::move(f));
        }
        if (!input.eof() || frames.empty()) throw cRuntimeError("Cannot read frozen stereo AU plan");
    }
    int bodySize(const Au& f, unsigned seq) const {
        auto cap = par("fragmentBytes").intValue();
        return static_cast<int>(std::min<int64_t>(cap, f.bytes - (seq-f.base)*cap));
    }
    void packetRecord(bool transmit, const std::string& name, int dscp, const char *role,
                      int f, int payload, int body, unsigned original = 0) {
        const auto id = std::stoll(name.substr(name.rfind('-')+1));
        std::ostringstream detail;
        detail << "{\"packet_id\":" << id << ",\"role\":\"" << role
               << "\",\"ip_bytes\":" << payload+28 << ",\"wire_bytes\":" << payload+35
               << ",\"source_bytes\":" << body << ",\"dscp\":" << dscp
               << ",\"node\":\"" << (mediaSender ? "receiver" : "sender") << "\",\"interface\":\"ppp0\"";
        if (f >= 0) detail << ",\"symbol_index\":" << original-frames.at(f).base;
        if (std::string(role) == "retransmission") detail << ",\"original_packet_id\":" << original;
        detail << '}';
        const bool down = std::string(role) == "source" || std::string(role) == "retransmission";
        record(transmit ? "packet_sent" : "packet_received", f, detail.str(), name, down ? "downlink" : "uplink");
    }
    void sendBytes(const std::vector<uint8_t>& data, const std::string& name, const char *role,
                   int f, int body, int dscp, unsigned original = 0) {
        auto *pkt = new Packet(name.c_str());
        pkt->insertAtBack(makeShared<BytesChunk>(data));
        pkt->addTag<DscpReq>()->setDifferentiatedServicesCodePoint(dscp);
        packetRecord(true, name, dscp, role, f, data.size(), body, original);
        if (live && std::string_view(role) == "source")
            live_preview::publish(*this, "source_offer", f, frames.at(f).source, name);
        socket.sendTo(pkt, peer, par("port"));
    }
    void applyStep(sim::Result<sim::SenderStep> outcome) {
        if (auto *error = std::get_if<sim::PortError>(&outcome))
            throw cRuntimeError("%s: %s",error->context.c_str(),error->detail.c_str());
        auto& step = std::get<sim::SenderStep>(outcome);
        for (auto& packet : step.ready) {
            const auto& frag = std::get<sim::RtpFragment>(packet.fragment);
            auto frame = static_cast<int>(packet.frame.transmission.value);
            const Au& f = frames.at(frame);
            RtcMessage m;
            m.kind = frag.retransmits ? RtcKind::Rtx : RtcKind::Media;
            m.seq = frag.retransmits.value_or(packet.id).value;
            m.frame = frame;
            m.baseSeq = f.base;
            m.recordCount = f.count;
            m.sentNs = now();
            m.generatedNs = f.generated;
            if (gccEnabled && !frag.retransmits) m.rateBps=nextTransportSequence++;
            m.body.resize(packet.source_slices.at(0).length.bytes);
            auto name = std::string(f.high ? "high_media-" : "ordinary_media-") + std::to_string(packet.id.value);
            sendBytes(holo_baseline::encodeRtc(m),name,frag.retransmits ? "retransmission" : "source",frame,
                      m.body.size(),packet.requested_dscp,m.seq);
            if (gccJournal.is_open()) {
                gccJournal<<now()<<','<<(frag.retransmits?"retransmission":"source")<<','<<packet.id.value
                          <<','<<static_cast<int64_t>(transport->rateBps())<<','<<transport->nextPacedSendNs()-now()<<'\n';
            }
            if (frag.retransmits) ++retransmissions;
        }
        if (step.wake_at && !paceScheduled) {
            paceScheduled = true;
            timer(Pace,step.wake_at->ns);
        }
    }
    sim::StereoAccessUnit accessUnit(int index) const {
        const Au& f = frames.at(index);
        sim::StereoAccessUnit au{};
        au.frame = {{static_cast<uint64_t>(f.source)},{static_cast<uint64_t>(index)}};
        au.timing = {{f.generated},{f.release},{f.deadline}};
        au.codec = par("videoCodec").stdstringValue() == "h265" ? sim::VideoCodec::H265 : sim::VideoCodec::H264;
        au.coded_frame = {static_cast<uint32_t>(par("encodedWidth").intValue()),2160};
        au.encoded_bytes = {static_cast<uint64_t>(f.bytes)};
        au.random_access = f.high;
        if (f.refsKnown) {
            au.references.emplace();
            for (int r : f.refs) au.references->push_back({static_cast<uint64_t>(frames.at(r).source)});
        }
        return au;
    }
    void sendNack(const std::vector<uint32_t>& ids) {
        RtcMessage m;
        m.kind = RtcKind::Nack;
        m.sentNs = now();
        m.ids = ids;
        auto name = "feedback-" + std::to_string((int64_t{2} << 40) + ++serial);
        sendBytes(holo_baseline::encodeRtc(m), name, "feedback", -1, 0, 0);
        for (auto id : ids) logNack("nack_requested", id);
        ++feedbackCount;
    }
    void bandwidthReport() {
        RtcMessage report;
        report.kind=RtcKind::Feedback;
        report.sentNs=now();
        report.generatedNs=lastMediaSentNs;
        report.rateBps=static_cast<uint32_t>(estimator->estimate());
        if (!originalArrivals.empty()) holo_baseline::rtc_wire_detail::put(report.body,lastMediaArrivalNs,8);
        const int64_t id=(int64_t{4}<<40)+ ++serial;
        sendBytes(holo_baseline::encodeRtc(report),"feedback-"+std::to_string(id),"feedback",-1,0,0);
        if (gccJournal.is_open()) gccJournal<<now()<<",reported,"<<id<<','<<report.rateBps<<','<<originalArrivals.size()<<'\n';
        gccRate.record(report.rateBps);
        timer(ReportBandwidth,now()+duration("feedbackInterval"));
    }
    void logNack(const char *event, unsigned seq) {
        record(event, -1, "{\"original_packet_id\":"+std::to_string(seq)+"}", "", "uplink");
    }
    void nackTick() {
        std::vector<uint32_t> ids;
        for (auto& [seq, gap] : missing) {
            if (gap.first < 0 || now() >= frames.at(gap.frame).deadline ||
                gap.requests >= par("maxNacks").intValue() || now()-gap.first < duration("nackGrace") ||
                (gap.last >= 0 && now()-gap.last < duration("nackRetry"))) continue;
            gap.last = now();
            ++gap.requests;
            ids.push_back(seq);
            if (ids.size() == 128) { sendNack(ids); ids.clear(); }
        }
        if (!ids.empty()) sendNack(ids);
        timer(Nack, now()+duration("nackCheck"));
    }
    void scheduleDecode() {
        for (size_t i=0; i<frames.size(); ++i) {
            Au& f = frames[i];
            if (!f.delivered || f.decodeQueued || f.closed || !f.refsKnown) continue;
            if (std::all_of(f.refs.begin(), f.refs.end(), [&](int ref){ return frames.at(ref).decoded; })) {
                f.decodeQueued = true;
                decodeQueue.push_back(i);
            }
        }
        if (decoding) return;
        while (!decodeQueue.empty()) {
            auto index = decodeQueue.front();
            decodeQueue.pop_front();
            if (frames.at(index).closed) continue;
            decoding = true;
            decodeStart = now();
            timer(Decode, now()+frames.at(index).decodeNs, index, 3);
            break;
        }
    }
    void receiveMedia(const RtcMessage& m) {
        Au& f = frames.at(m.frame);
        if (now() > f.deadline || f.closed) return;
        if (m.baseSeq != f.base || m.recordCount != f.count || m.seq < f.base ||
            m.seq >= f.base+uint64_t(f.count) || (int)m.body.size() != bodySize(f,m.seq))
            throw cRuntimeError("Received inconsistent RTC AU fragmentation metadata");
        if (!f.registered) {
            for (unsigned i=0; i<f.count; ++i) missing.emplace(f.base+i, Hole{int(m.frame)});
            f.registered = true;
        }
        missing.erase(m.seq);
        if (m.kind == RtcKind::Media) highest = std::max(highest, m.seq);
        for (auto gap=missing.begin(); gap!=missing.end() && gap->first < highest; ++gap)
            if (gap->second.first < 0) {
                gap->second.first = now();
                logNack("gap_observed",gap->first);
            }
        if (!f.received.insert(m.seq).second || f.received.size() != f.count) return;
        f.delivered = true;
        record("frame_delivered", m.frame, "{\"source_bytes\":"+std::to_string(f.bytes)+",\"mode\":\"complete\"}");
        scheduleDecode();
    }
    void close(int index, const char *reason) {
        Au& f = frames.at(index);
        if (f.closed) return;
        f.closed = true;
        record("frame_closed", index, std::string("{\"reason\":\"")+reason+"\",\"delivered\":"+
            (f.delivered ? "true" : "false")+"}");
        auto low = missing.lower_bound(f.base);
        while (low != missing.end() && low->first < uint64_t(f.base)+f.count) low = missing.erase(low);
    }
    void cutoff(int index) {
        auto& f = frames.at(index);
        if (now() < f.deadline) close(index,"end_of_follow_up");
        else if (f.decoded) close(index,"complete");
        else if (f.delivered && !f.decodeQueued) close(index,"dependency_missing");
        else close(index,"deadline");
    }
    void playout() {
        int latest = shown;
        for (size_t i=0; i<frames.size(); ++i) {
            const auto& f = frames[i];
            if (f.decoded && now() <= f.deadline && (latest < 0 || f.pts > frames[latest].pts))
                latest = i;
        }
        if (latest < 0) record("display_slot",-1,"{\"outcome\":\"initial_wait\"}");
        else {
            std::ostringstream detail;
            detail << "{\"outcome\":\"" << (latest == shown ? "repeat" : "new") << "\",\"displayed_tx_frame_id\":"
                   << latest << ",\"displayed_source_frame_id\":" << frames.at(latest).source << '}';
            record("display_slot",-1,detail.str());
            shown = latest;
        }
        timer(Display,now()+duration("displayPeriod"),-1,8);
    }
    void pose() {
        // Separate timestamped 6-DoF control load, using zeros for the unobserved six float coordinates.
        std::vector<uint8_t> body{'P','O','S','E'};
        holo_baseline::rtc_wire_detail::put(body,now(),8);
        body.resize(36);
        sendBytes(body,"pose-"+std::to_string((int64_t{3}<<40)+ ++serial),"pose",-1,0,0);
        auto next = now()+duration("posePeriod");
        if (next < sourceEnd) timer(Pose,next);
    }
    void tick(const Timer& t) {
        auto f = t.frame;
        switch (t.action) {
          case Generate: record("frame_generated",f,"{}"); break;
          case Release: {
            const auto& au = frames.at(f);
            record("frame_released",f,au.encodeStart < 0 ? "{}" :
                "{\"codec_start_ns\":"+std::to_string(au.encodeStart)+"}");
            applyStep(transport->release(accessUnit(f)));
            break;
          }
          case Pace: paceScheduled = false; applyStep(transport->on_timer({now()})); break;
          case Nack: nackTick(); break;
          case Pose: pose(); break;
          case Decode: {
            auto& au = frames.at(f);
            if (!au.closed && now() <= au.deadline) {
                au.decoded = true;
                record("decode_ready",f,"{\"codec_start_ns\":"+std::to_string(decodeStart)+"}");
            }
            decoding = false;
            scheduleDecode();
            break;
          }
          case ReportBandwidth: bandwidthReport(); break;
          case Display: playout(); break;
          case Cutoff: cutoff(f); break;
        }
    }
  protected:
    int numInitStages() const override { return NUM_INIT_STAGES; }
    void initialize(int stage) override {
        ApplicationBase::initialize(stage);
        if (stage != INITSTAGE_LOCAL) return;
        live = live_preview::enabled();
        mediaSender = par("mediaSender").boolValue();
        end = duration("sessionEnd");
        sourceEnd = duration("sourceEnd");
        readPlan();
        gccEnabled=par("gccEnabled").boolValue();
        const double minimum=gccEnabled?par("minimumRate").doubleValue():0.;
        const double maximum=gccEnabled?par("maximumRate").doubleValue():0.;
        if (gccEnabled) {
            if (!live_preview::compactRecording()) {
                gccJournal.open(mediaSender?"rtc-gcc-sender.csv":"rtc-gcc-receiver.csv");
                if (!gccJournal) throw cRuntimeError("Cannot create GCC control journal");
                gccJournal<<"time_ns,event,id,rate_bps,"<<(mediaSender?"spacing_ns":"unique_originals")<<'\n';
            }
            gccRate.setName(mediaSender?"gccAppliedBps":"gccEstimatedBps");
            if (!mediaSender) estimator=std::make_unique<holo_baseline::GccAdapter>(minimum,maximum,par("pacingRate").doubleValue());
        }
        if (mediaSender) {
            std::vector<unsigned> bases;
            for (auto& f : frames) bases.push_back(f.base);
            transport = std::make_unique<StereoSender>(std::move(bases),par("fragmentBytes").intValue(),
                par("pacingRate").doubleValue(),duration("forwardEstimate"),par("highDscp").intValue(),minimum,maximum);
        }
        auto path = std::filesystem::u8path(par("outputDir").stdstringValue()) /
                    (mediaSender ? "webrtc-tx.tsv" : "webrtc-rx.tsv");
        log.open(path);
        if (!log) throw cRuntimeError("Cannot write native WebRTC event journal");
        arrivalBytes.setName("receivedUdpPayloadBytes");
    }
    void handleStartOperation(LifecycleOperation *) override {
        socket.setOutputGate(gate("socketOut"));
        socket.setCallback(this);
        socket.bind(par("port"));
        peer = L3AddressResolver().resolve(par("peer"));
        for (size_t i=0; i<frames.size(); ++i) {
            auto& f = frames[i];
            if (mediaSender) {
                timer(Generate,f.generated,i,-2);
                timer(Release,f.release,i,-1);
            } else timer(Cutoff,std::min(end,f.deadline),i,10);
        }
        if (!mediaSender) {
            timer(Display,0,-1,8);
            if (gccEnabled) timer(ReportBandwidth,duration("feedbackInterval"));
            if (duration("posePeriod") > 0) timer(Pose,0);
            if (par("maxNacks").intValue() > 0) timer(Nack,duration("nackCheck"));
        }
    }
    void handleMessageWhenUp(cMessage *msg) override {
        if (auto *t = dynamic_cast<Timer *>(msg)) {
            timers.erase(t);
            tick(*t);
            delete t;
        } else if (socket.belongsToSocket(msg)) socket.processMessage(msg);
        else throw cRuntimeError("Unexpected message in stereo endpoint");
    }
    void socketDataArrived(UdpSocket *, Packet *p) override {
        auto bytes = p->peekDataAsBytes()->getBytes();
        std::string name = p->getName();
        int dscp = p->getTag<DscpInd>()->getDifferentiatedServicesCodePoint();
        delete p;
        arrivalBytes.record(bytes.size());
        ++receivedCount;
        if (bytes.size() == 36 && bytes[0]=='P' && bytes[1]=='O' && bytes[2]=='S' && bytes[3]=='E') {
            packetRecord(false,name,dscp,"pose",-1,bytes.size(),0);
            return;
        }
        auto m = holo_baseline::decodeRtc(bytes);
        if (gccEnabled && m.kind==RtcKind::Feedback && mediaSender) {
            packetRecord(false,name,dscp,"feedback",-1,bytes.size(),0);
            applyStep(transport->on_feedback({now()}, {bytes}));
            if (gccJournal.is_open()) gccJournal<<now()<<",applied,"<<name.substr(name.rfind('-')+1)<<','
                      <<static_cast<int64_t>(transport->rateBps())<<",0\n";
            gccRate.record(transport->rateBps());
        } else if (m.kind == RtcKind::Nack && mediaSender) {
            packetRecord(false,name,dscp,"feedback",-1,bytes.size(),0);
            applyStep(transport->on_feedback({now()}, {bytes}));
        } else if (!mediaSender && (m.kind == RtcKind::Media || m.kind == RtcKind::Rtx)) {
            packetRecord(false,name,dscp,m.kind == RtcKind::Rtx ? "retransmission" : "source",
                         m.frame,bytes.size(),m.body.size(),m.seq);
            if (estimator && m.kind==RtcKind::Media && originalArrivals.insert(m.seq).second) {
                // The preserved estimator accounts for the 12-byte RTP-shaped header internally.
                estimator->packet(m.rateBps,m.sentNs*1e-9,simTime().dbl(),bytes.size()-12);
                lastMediaSentNs=m.sentNs;
                lastMediaArrivalNs=now();
            }
            receiveMedia(m);
        } else throw cRuntimeError("Unexpected RTC packet kind at endpoint");
    }
    void socketErrorArrived(UdpSocket *, Indication *i) override { delete i; }
    void socketClosed(UdpSocket *) override {}
    void handleStopOperation(LifecycleOperation *) override { socket.close(); }
    void handleCrashOperation(LifecycleOperation *) override { socket.destroy(); }
    void finish() override {
        recordScalar("rtcPacketsReceived",receivedCount);
        recordScalar("rtcRetransmissionsSent",retransmissions);
        recordScalar("rtcNackDatagramsSent",feedbackCount);
        log.flush();
        ApplicationBase::finish();
    }
  public:
    ~StereoRtcApp() override { for (auto *t : timers) cancelAndDelete(t); }
};
Define_Module(StereoRtcApp);
} // namespace webrtc
