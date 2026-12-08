#pragma once

#include "../apps/LiveObservation.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>

// Passive observations in simulation nanoseconds. All counters are bounded by
// the fixed topology and traffic classes, independently of packet count.
class NetworkObservation {
    static constexpr int64_t intervalNs = 100'000'000;
    struct Hop {
        int64_t txBytes = 0, rxBytes = 0, errors = 0;
    };
    struct Core {
        int64_t occupancy = 0, peak = 0, drops = 0;
        bool background = false;
    };
    struct QueueTotals {
        int64_t offered = 0, admitted = 0, dropped = 0, dequeued = 0;
        int64_t startOccupancy = 0, occupancy = 0, waitNs = 0, count = 0;
    };
    std::ofstream journal;
    std::string id;
    int64_t statsStart = 0, statsEnd = 0, endNs = 0, windowStart = 0;
    bool compactMode = false;
    std::array<std::array<Hop, 3>, 2> hops{};
    std::array<Core, 2> cores{};
    std::map<std::tuple<bool, std::string_view, std::string_view>, QueueTotals> queues;

    void writeWindow(int64_t end) {
        journal << "{\"version\":1,\"run_id\":\"" << id
                << "\",\"start_ns\":" << windowStart << ",\"end_ns\":" << end;
        for (int direction = 0; direction < 2; ++direction) {
            const auto& core = cores[direction];
            journal << (direction == 0 ? ",\"uplink\":[" : ",\"downlink\":[");
            for (int n = 0; n < 3; ++n) {
                if (n) journal << ',';
                const auto& hop = hops[direction][n];
                journal << '[' << hop.txBytes << ',' << hop.rxBytes << ',' << hop.errors << ','
                        << (n == 1 ? core.drops : 0) << ',' << (n == 1 ? core.peak : 0) << ']';
            }
            journal << ']';
        }
        journal << ",\"background\":" << ((cores[0].background || cores[1].background) ? "true" : "false")
                << "}\n" << std::flush;
        windowStart = end;
        hops = {};
        for (auto& core : cores) core = {core.occupancy, core.occupancy, 0, false};
    }

    void writeQueueTotals() {
        std::ofstream out("queue-summary.csv");
        out << "direction,node,interface,queue_class,traffic,offered_wire_bytes,admitted_wire_bytes,"
               "admission_drop_wire_bytes,dequeued_wire_bytes,start_occupancy_wire_bytes,"
               "end_occupancy_wire_bytes,wait_sum_ns,wait_count\n";
        for (const auto& [key, row] : queues) {
            const auto& [uplink, service, traffic] = key;
            out << (uplink ? "uplink,r1,ppp1," : "downlink,r2,ppp0,") << service << ',' << traffic << ','
                << row.offered << ',' << row.admitted << ',' << row.dropped << ',' << row.dequeued << ','
                << row.startOccupancy << ',' << row.occupancy << ',' << row.waitNs << ',' << row.count << '\n';
        }
        out.close();
        if (!out) throw omnetpp::cRuntimeError("Cannot write compact queue summary");
    }

public:
    void open() {
        const auto *setting = std::getenv("SIM_NETWORK_OBSERVATION");
        if (!setting) return;
        std::istringstream input(setting);
        if (!(input >> id >> statsStart >> statsEnd >> endNs) || statsStart < 0 ||
            statsEnd <= statsStart || endNs < statsEnd)
            throw omnetpp::cRuntimeError("Invalid network observation window");
        compactMode = live_preview::compactRecording();
        journal.open("network-activity.ndjson");
    }

    bool compact() const { return compactMode; }

    void advance(int64_t now) {
        while (journal && windowStart < endNs) {
            const auto boundary = windowStart + std::min(intervalNs, endNs - windowStart);
            if (boundary > now) break;
            writeWindow(boundary);
        }
    }

    void packet(int64_t now, std::string_view node, int port, bool tx, bool error,
                int64_t bytes, std::string_view name) {
        advance(now);
        if (!journal || now >= endNs || (!startsWith(name, "high_media-") && !startsWith(name, "ordinary_media-")))
            return;
        // Ports ordered by media path, with separate sending and reception ends.
        constexpr std::string_view nodes[2][4] = {
            {"sender", "r1", "r2", "receiver"}, {"receiver", "r2", "r1", "sender"}
        };
        constexpr int ports[2][2][3] = {{{0, 0, 0}, {0, 1, 1}}, {{1, 1, 0}, {0, 0, 0}}};
        for (int direction = 0; direction < 2; ++direction) {
            for (int n = 0; n < 3; ++n) {
                if (node != nodes[direction][n + (tx ? 0 : 1)] || port != ports[direction][tx][n])
                    continue;
                auto& hop = hops[direction][n];
                if (tx) hop.txBytes += bytes;
                else if (error) ++hop.errors;
                else hop.rxBytes += bytes;
                return;
            }
        }
    }

    void queue(int64_t now, bool uplink, std::string_view action, std::string_view service,
               std::string_view traffic, int64_t bytes, int64_t waitNs, int64_t occupancy) {
        advance(now);
        const bool enqueued = action == "enqueue", dropped = action == "drop";
        if (journal && now < endNs) {
            auto& core = cores[uplink ? 0 : 1];
            core.occupancy = occupancy;
            core.peak = std::max(core.peak, occupancy);
            if (dropped) ++core.drops;
            if (enqueued && traffic == "background") core.background = true;
        }
        if (!compactMode || now >= statsEnd) return;
        auto& row = queues[{uplink, service, traffic}];
        const int64_t delta = enqueued ? bytes : dropped ? 0 : -bytes;
        row.occupancy += delta;
        if (now < statsStart) {
            row.startOccupancy += delta;
        } else if (enqueued) {
            row.offered += bytes;
            row.admitted += bytes;
        } else if (dropped) {
            row.offered += bytes;
            row.dropped += bytes;
        } else {
            row.dequeued += bytes;
            row.waitNs += waitNs;
            ++row.count;
        }
    }

    void finish() {
        advance(endNs);
        if (compactMode) writeQueueTotals();
    }

    static bool startsWith(std::string_view text, std::string_view prefix) {
        return text.substr(0, prefix.size()) == prefix;
    }
};
