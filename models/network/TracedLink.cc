#include <omnetpp.h>
#include <fstream>
#include <set>
#include <string>
#include "PaperServicePath.h"

using namespace omnetpp;

// A selected error occupies its full native serialization time. The receiving
// INET PPP module discards the errored frame at the end of propagation.
class TracedLink : public cDatarateChannel {
    std::set<std::string> drops;
    int affected = 0;
    int reordered = 0;
    bool mediaForward = false;
    simtime_t pathOffset;
    PaperServicePath service;
  protected:
    void initialize() override {
        cDatarateChannel::initialize();
        auto path = par("impairmentFile").stdstringValue();
        if (path.empty()) return;
        std::ifstream input(path);
        std::string line;
        if (!std::getline(input, line)) throw cRuntimeError("Empty trace: %s",path.c_str());
        const auto direction = par("direction").stdstringValue();
        if (line == PaperServicePath::header) {
            const auto forward = getParentModule()->par("pathForwardDirection").stdstringValue();
            if (forward != "uplink" && forward != "downlink")
                throw cRuntimeError("Unknown media direction: %s", forward.c_str());
            mediaForward = direction == forward;
            pathOffset = getParentModule()->par("pathOffset");
            service.load(input, getParentModule()->par("pathSeed").intValue());
            return;
        }
        if (line != "direction,packet_id,action")
            throw cRuntimeError("Unknown impairment header in %s", path.c_str());
        while (std::getline(input, line)) {
            if (line.empty()) continue;
            auto a = line.find(','), b = line.rfind(',');
            if (a == std::string::npos || a == b || line.substr(b+1) != "drop" ||
                (line.substr(0,a) != "uplink" && line.substr(0,a) != "downlink") || b <= a+1)
                throw cRuntimeError("Invalid impairment row: %s", line.c_str());
            if (line.substr(0,a) == direction && !drops.insert(line.substr(a+1,b-a-1)).second)
                throw cRuntimeError("Duplicate impairment row: %s", line.c_str());
        }
    }
    Result processMessage(cMessage *message, const SendOptions& options, simtime_t t) override {
        auto packet=dynamic_cast<cPacket*>(message);
        const simtime_t traceStart = t + pathOffset;
        if (packet && service.active() && mediaForward)
            setDatarate(service.frameRate(traceStart,packet->getBitLength()));
        auto result = cDatarateChannel::processMessage(message, options, t);
        if (!packet || result.discard) return result;
        bool lost=drops.count(message->getName());
        if (service.active()) {
            auto end=traceStart+result.duration;
            if (mediaForward) {
                auto transit=service.forward(end);
                result.delay=transit.lag;
                lost=transit.lost;
                reordered+=transit.delayed;
            } else result.delay=service.reverse(traceStart,end);
        }
        if (lost) {
            packet->setBitError(true);
            ++affected;
        }
        return result;
    }
    void finish() override {
        cDatarateChannel::finish();
        recordScalar("impairedFrames", affected);
        if (service.active()) recordScalar("extraDelayFrames",reordered);
    }
};
Define_Channel(TracedLink);
