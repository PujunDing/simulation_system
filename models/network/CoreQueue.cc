#include <array>
#include <deque>
#include <fstream>
#include <sstream>
#include <unordered_map>

#include "LiveJournal.h"
#include "NetworkObservation.h"
#include "sim/network.hpp"
#include "inet/queueing/queue/PacketQueue.h"
#include "inet/networklayer/ipv4/Ipv4Header_m.h"
#include "inet/common/ProtocolTag_m.h"
#include "inet/common/Protocol.h"
#include "inet/common/Simsignals.h"
#include "inet/linklayer/ppp/Ppp.h"

using namespace inet;
using namespace inet::queueing;

class CoreTrace : public cSimpleModule, public cListener {
    std::ofstream file;
    std::ofstream physical;
    live_preview::Journal preview;
    NetworkObservation observation;
    bool live = false;
  protected:
    void initialize() override {
        observation.open();
        if (!observation.compact()) {
            file.open("core-queue.csv");
            if (!file) throw cRuntimeError("Cannot create core-queue.csv");
            file << "time_ns,direction,node,interface,event,queue_class,traffic,packet_id,outer_dscp,wire_bytes,wait_ns\n";
        }
        physical.open("ppp-frames.csv");
        if (!physical) throw cRuntimeError("Cannot create ppp-frames.csv");
        physical << "time_ns,event,node,interface,packet_id,wire_bytes\n";
        for (auto signal : {packetSentToLowerSignal, receptionEndedSignal, packetDroppedSignal})
            getParentModule()->subscribe(signal, this);
        live = live_preview::enabled();
        if (live) {
            preview.open();
            getParentModule()->subscribe(live_preview::signal(), this);
        }
    }
    void receiveSignal(cComponent *source, simsignal_t signal, cObject *object, cObject *) override {
        if (live && signal == live_preview::signal()) {
            const auto stamp = simTime().inUnit(SIMTIME_NS);
            observation.advance(stamp);
            preview.observe(stamp, *static_cast<const live_preview::Observation*>(object));
            return;
        }
        auto ppp = dynamic_cast<Ppp*>(source);
        if (!ppp) return;
        auto packet = check_and_cast<Packet*>(object);
        if (signal == packetDroppedSignal && !packet->hasBitError()) return;
        auto port = ppp->getParentModule();
        const auto *node = port->getParentModule()->getName();
        const auto timeNs = simTime().inUnit(SIMTIME_NS);
        const char *event = signal == packetSentToLowerSignal ? "tx" :
                            signal == receptionEndedSignal ? "rx" : "rx_error";
        const bool tx = signal == packetSentToLowerSignal;
        const bool error = signal == packetDroppedSignal;
        const bool endpoint = std::string_view(node) == "sender" || std::string_view(node) == "receiver";
        const auto name = std::string_view(packet->getName());
        const auto bytes = packet->getByteLength();
        observation.packet(timeNs, node, port->getIndex(), tx, error, bytes, name);
        // Endpoint measurements still supply the real wire timestamps for normalization.
        if (!observation.compact() || (endpoint && !error &&
            !NetworkObservation::startsWith(name, "background-"))) {
            physical << timeNs << ',' << event << ','
                     << node << ",ppp" << port->getIndex() << ',' << name << ',' << bytes << '\n';
            if (!physical) throw cRuntimeError("Cannot write ppp-frames.csv");
        }
        if (live && tx && endpoint)
            preview.sourceWireStart(timeNs, packet->getName());
    }
    void finish() override {
        for (auto signal : {packetSentToLowerSignal, receptionEndedSignal, packetDroppedSignal})
            getParentModule()->unsubscribe(signal, this);
        if (live) getParentModule()->unsubscribe(live_preview::signal(), this);
        observation.finish();
    }
  public:
    void queueRow(int64_t stamp, bool uplink, const char *action, const char *service,
                  const char *traffic, const char *packet, int dscp, int bytes, int64_t waitNs,
                  int64_t occupancy) {
        observation.queue(stamp, uplink, action, service, traffic, bytes, waitNs, occupancy);
        if (observation.compact()) return;
        file << stamp << (uplink ? ",uplink,r1,ppp1," : ",downlink,r2,ppp0,")
             << action << ',' << service << ',' << traffic << ',' << packet << ','
             << dscp << ',' << bytes << ',' << waitNs << '\n';
        if (!file) throw cRuntimeError("Cannot write core-queue.csv");
    }
};
Define_Module(CoreTrace);

class EgressClassifier : public sim::ICoreClassifier {
  public:
    bool differentiated = false;
    int highDscp = 34;
    sim::Result<sim::ServiceQueue> classify(const sim::EgressHeader& header) const override {
        if (header.dscp > 63)
            return sim::PortError{sim::ErrorCode::InvalidInput, "dscp", "DSCP must be in [0, 63]"};
        if (!differentiated) return sim::ServiceQueue::Unified;
        return header.dscp == highDscp ? sim::ServiceQueue::High : sim::ServiceQueue::Ordinary;
    }
};

// One shared byte admission limit, measured after adding the actual PPP framing (7 B).
// The service decision is taken by the PPP transmitter's native pull operation.
class CoreQueue : public PacketQueue {
    struct Observation {
        simtime_t arrival;
        int bytes;
        int dscp;
        sim::ServiceQueue service;
    };
    std::unordered_map<Packet*, Observation> observations;
    std::array<std::deque<Packet*>, 2> classes;
    std::array<int, 2> quota;
    int slot = 0, remaining = 0;
    int64_t occupancy = 0, limit = 0;
    bool wash = false, uplink = true;
    EgressClassifier classifier;
    CoreTrace *trace = nullptr;

    int currentClass() const {
        if (classes[slot].empty()) return 1-slot;
        return slot;
    }
    static const char *traffic(Packet *packet) {
        const std::string name = packet->getName();
        for (auto type : {"high_media", "ordinary_media", "feedback", "pose", "background"})
            if (name.rfind(std::string(type) + "-", 0) == 0) return type;
        return "ordinary_media"; // Built-in INET UDP calibration packets.
    }
    void row(const char *event, Packet *p, const Observation& o) {
        const char *q = o.service == sim::ServiceQueue::Unified ? "fifo" :
                        o.service == sim::ServiceQueue::High ? "high" : "ordinary";
        trace->queueRow(simTime().inUnit(SIMTIME_NS), uplink, event, q, traffic(p), p->getName(),
                        o.dscp, o.bytes, (simTime()-o.arrival).inUnit(SIMTIME_NS), occupancy);
    }
  protected:
    void initialize(int stage) override {
        PacketQueue::initialize(stage);
        if (stage != INITSTAGE_LOCAL) return;
        trace = check_and_cast<CoreTrace*>(getSimulation()->getSystemModule()->getSubmodule("trace"));
        const auto policy = par("policy").stdstringValue();
        if (policy != "A" && policy != "B" && policy != "C") throw cRuntimeError("Invalid queue policy");
        classifier.differentiated = policy == "C";
        classifier.highDscp = par("highDscp");
        wash = par("clearDscp");
        uplink = par("direction").stdstringValue() == "uplink";
        limit = par("bufferBytes");
        quota = {int(par("highWeight")), int(par("ordinaryWeight"))};
        if (limit <= 0 || quota[0] < 1 || quota[1] < 1 || classifier.highDscp < 0 || classifier.highDscp > 63)
            throw cRuntimeError("Invalid core queue capacity, DSCP or weight");
        packetCapacity = -1;
        remaining = quota[0];
    }
  public:
    bool canPushSomePacket(const cGate*) const override { return true; }
    bool canPushPacket(Packet*, const cGate*) const override { return true; }

    void pushPacket(Packet *packet, const cGate *gate) override {
        Enter_Method("pushPacket");
        take(packet);
        auto dscp = packet->peekAtFront<Ipv4Header>()->getDscp();
        if (wash && dscp != 0) {
            auto header = packet->removeAtFront<Ipv4Header>();
            header->setDscp(0);
            header->updateChecksum();
            auto ind = packet->addTagIfAbsent<NetworkProtocolInd>();
            ind->setProtocol(&Protocol::ipv4);
            ind->setNetworkProtocolHeader(header);
            packet->insertAtFront(header);
            dscp = 0;
        }
        sim::EgressHeader header{uplink ? sim::Direction::Uplink : sim::Direction::Downlink, uint8_t(dscp)};
        auto service = std::get<sim::ServiceQueue>(classifier.classify(header));
        Observation o{simTime(), int(packet->getByteLength()) + 7, dscp, service};
        if (occupancy + o.bytes > limit) {
            row("drop", packet, o);
            // Mirror PacketQueue's atomic push lifecycle, including rejected offers.
            cNamedObject started("atomicOperationStarted");
            emit(packetPushStartedSignal, packet, &started);
            dropPacket(packet, QUEUE_OVERFLOW);
            cNamedObject ended("atomicOperationEnded");
            emit(packetPushEndedSignal, nullptr, &ended);
            return;
        }
        occupancy += o.bytes;
        observations.emplace(packet, o);
        if (classifier.differentiated)
            classes[service == sim::ServiceQueue::High ? 0 : 1].push_back(packet);
        row("enqueue", packet, o);
        PacketQueue::pushPacket(packet, gate);
    }
    Packet *canPullPacket(const cGate *gate) const override {
        if (!classifier.differentiated || isEmpty()) return PacketQueue::canPullPacket(gate);
        return classes[currentClass()].front();
    }
    Packet *pullPacket(const cGate *gate) override {
        Enter_Method("pullPacket");
        Packet *packet = canPullPacket(gate);
        if (classifier.differentiated) {
            int k = currentClass();
            if (slot != k) { slot = k; remaining = quota[k]; }
            classes[k].pop_front();
            if (--remaining == 0) { slot = 1-k; remaining = quota[slot]; }
            if (packet != queue.front()) {
                queue.remove(packet);
                queue.insertBefore(queue.front(), packet);
            }
        }
        auto o = observations.at(packet);
        occupancy -= o.bytes;
        observations.erase(packet);
        row("dequeue", packet, o);
        return PacketQueue::pullPacket(gate);
    }
};
Define_Module(CoreQueue);
