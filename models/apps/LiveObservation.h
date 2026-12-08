#pragma once

#include <omnetpp.h>
#include <cstdint>
#include <cstdlib>
#include <string_view>

namespace live_preview {

inline bool enabled() {
    const auto* setting = std::getenv("SIM_WORKBENCH_LIVE");
    return setting && std::string_view(setting) == "1";
}

inline bool compactRecording() {
    const auto* setting = std::getenv("SIM_WORKBENCH_COMPACT");
    return setting && std::string_view(setting) == "1";
}

inline omnetpp::simsignal_t signal() {
    static const auto id = omnetpp::cComponent::registerSignal("simWorkbenchLiveObservation");
    return id;
}

inline bool isMilestone(std::string_view kind) {
    return kind == "frame_generated" || kind == "frame_released" ||
           kind == "frame_delivered" || kind == "frame_closed" ||
           kind == "decode_ready" || kind == "display_slot";
}

// Internal observation delivered synchronously through the simulator. The string
// views are borrowed until emit() returns. IDs use -1 for non-frame milestones.
struct Observation final : omnetpp::cObject {
    std::string_view kind;
    int64_t txId, sourceId;
    std::string_view payload;

    Observation(std::string_view event, int64_t tx, int64_t source, std::string_view detail)
        : kind(event), txId(tx), sourceId(source), payload(detail) {}
};

inline void publish(omnetpp::cComponent& component, std::string_view kind,
                    int64_t txId, int64_t sourceId, std::string_view details) {
    Observation observation(kind, txId, sourceId, details);
    component.emit(signal(), &observation);
}

} // namespace live_preview
