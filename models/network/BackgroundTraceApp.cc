#include <fstream>
#include "inet/common/Simsignals.h"
#include <vector>
#include "inet/applications/udpapp/UdpBasicApp.h"
#include "inet/applications/base/ApplicationPacket_m.h"
#include "inet/common/TimeTag_m.h"

using namespace inet;

// Releases explicitly timed UDP datagrams on the dedicated background host.
class BackgroundTraceApp : public UdpBasicApp {
    struct Release { int64_t timeNs; int bytes; };
    std::vector<Release> releases;
    size_t next = 0;
  protected:
    void initialize(int stage) override {
        UdpBasicApp::initialize(stage);
        if (stage != INITSTAGE_LOCAL) return;
        std::ifstream input(par("traceFile").stringValue());
        std::string line;
        if (!std::getline(input, line) || line != "time_ns,packet_bytes")
            throw cRuntimeError("Invalid background trace header");
        while (std::getline(input, line)) {
            auto comma = line.find(',');
            if (comma == std::string::npos) throw cRuntimeError("Invalid background release");
            Release row{std::stoll(line.substr(0, comma)), std::stoi(line.substr(comma+1))};
            if (row.bytes < 1 || row.bytes > 1472 || row.timeNs < 0 ||
                (!releases.empty() && row.timeNs < releases.back().timeNs))
                throw cRuntimeError("Invalid background release time or size");
            releases.push_back(row);
        }
    }
    void processSend() override {
        while (next < releases.size() && releases[next].timeNs == simTime().inUnit(SIMTIME_NS)) {
            std::string id = "background-" + std::to_string(next);
            auto packet = new Packet(id.c_str());
            auto payload = makeShared<ApplicationPacket>();
            payload->setChunkLength(B(releases[next].bytes));
            payload->setSequenceNumber(numSent++);
            payload->addTag<CreationTimeTag>()->setCreationTime(simTime());
            packet->insertAtBack(payload);
            emit(packetSentSignal, packet);
            socket.sendTo(packet, chooseDestAddr(), destPort);
            ++next;
        }
        if (next < releases.size()) {
            auto t = SimTime(releases[next].timeNs, SIMTIME_NS);
            scheduleClockEventAt(SIMTIME_AS_CLOCKTIME(t), selfMsg);
        }
    }
};
Define_Module(BackgroundTraceApp);
