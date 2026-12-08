#pragma once

#include "../apps/LiveObservation.h"
#include <chrono>
#include <fstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace live_preview {

class Journal {
    using Clock = std::chrono::steady_clock;
    std::ofstream stream;
    Clock::time_point began;
    int64_t originNs = -1;
    std::unordered_set<int64_t> firstSources;
    std::unordered_map<std::string, std::pair<int64_t, int64_t>> offers;
    std::unordered_map<int64_t, std::vector<std::string>> pendingNames;

    void write(int64_t timeNs, std::string_view kind, int64_t txId, int64_t sourceId,
               std::string_view details) {
        // Pace only live milestones. Simulated timestamps and event priorities
        // do not depend on the wall clock.
        if (originNs < 0) {
            originNs = timeNs;
            began = Clock::now();
        }
        std::this_thread::sleep_until(began + std::chrono::nanoseconds(timeNs-originNs));
        stream << "{\"sim_time_ns\":" << timeNs << ",\"event_type\":\"" << kind
               << "\",\"tx_frame_id\":" << txId << ",\"source_frame_id\":" << sourceId
               << ",\"details\":" << details << "}\n" << std::flush;
        if (!stream) throw omnetpp::cRuntimeError("Cannot write live.ndjson");
    }

  public:
    void open() {
        stream.open("live.ndjson");
        if (!stream) throw omnetpp::cRuntimeError("Cannot create live.ndjson");
    }

    void observe(int64_t timeNs, const Observation& item) {
        if (item.kind != "source_offer") {
            write(timeNs, item.kind, item.txId, item.sourceId, item.payload);
            return;
        }
        if (firstSources.count(item.txId)) return;
        auto inserted = offers.try_emplace(std::string(item.payload), item.txId, item.sourceId);
        if (inserted.second) pendingNames[item.txId].push_back(inserted.first->first);
    }

    // The source app's offered packet is only a correlation key. The measured
    // nanosecond timestamp comes from the source's actual PPP transmission.
    void sourceWireStart(int64_t timeNs, const char* name) {
        const auto offer = offers.find(name);
        if (offer == offers.end()) return;
        const auto [txId, sourceId] = offer->second;
        firstSources.insert(txId);
        for (const auto& pending : pendingNames.at(txId)) offers.erase(pending);
        pendingNames.erase(txId);
        write(timeNs, "first_source_sent", txId, sourceId, "{}");
    }
};

} // namespace live_preview
