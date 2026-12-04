#ifndef HOLO_BASELINE_GCC_ADAPTER_H
#define HOLO_BASELINE_GCC_ADAPTER_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>

#include "GCCEstimator.h"

namespace holo_baseline {

// Receiver-side Gymir5G/HRCC GCC model, not the libwebrtc implementation.
// The caller supplies only the first valid arrival of original media packets.
class GccAdapter {
public:
    GccAdapter(double minBps, double maxBps, double startBps)
        : minBps_(checkedMinimum(minBps, maxBps, startBps)),
          maxBps_(maxBps), rateBps_(std::clamp(startBps, minBps, maxBps)),
          model_(static_cast<int>(minBps), static_cast<int>(maxBps)) {
        model_.setEstimatedBandwidth(static_cast<int>(rateBps_));
    }

    void packet(uint32_t sequence, double sentSeconds, double arrivedSeconds,
                std::size_t udpPayloadBytes) {
        if (!validPacket(sentSeconds, arrivedSeconds, udpPayloadBytes)) return;

        uint32_t advance = 0;
        if (haveSequence_) {
            advance = sequence - highestSequence_;
            // Serial-number order permits a uint32 wrap but rejects late packets.
            if (advance == 0 || advance >= (uint32_t{1} << 31)) return;
            if (advance > static_cast<uint32_t>(std::numeric_limits<int>::max()) - modelSequence_)
                return;
        } else {
            timeOrigin_ = sentSeconds;
        }

        const double sentMs = (sentSeconds - timeOrigin_) * 1000.0;
        const double arrivedMs = (arrivedSeconds - timeOrigin_) * 1000.0;
        if (sentMs < 0.0 || !std::isfinite(arrivedMs) ||
            arrivedMs > std::numeric_limits<int>::max()) return;

        modelSequence_ += advance;
        highestSequence_ = sequence;
        haveSequence_ = true;
        model_.updateWithRtpPacket(static_cast<int>(modelSequence_), sentMs,
                                  arrivedMs, static_cast<int>(udpPayloadBytes));
        haveNewFeedback_ = true;
    }

    double estimate() {
        if (!haveNewFeedback_) return rateBps_;
        haveNewFeedback_ = false;
        const double estimateBps = model_.estimateBandwidth();
        if (std::isfinite(estimateBps))
            rateBps_ = std::clamp(estimateBps, minBps_, maxBps_);
        model_.setEstimatedBandwidth(static_cast<int>(rateBps_));
        return rateBps_;
    }

    void acceptProbe(double measuredBps) {
        rateBps_ = std::clamp(measuredBps, minBps_, maxBps_);
        model_.reset();
        model_.setEstimatedBandwidth(static_cast<int>(rateBps_));
        haveNewFeedback_ = false;
        haveSequence_ = false;
        modelSequence_ = 0;
    }

private:
    static double checkedMinimum(double minimum, double maximum, double start) {
        if (!std::isfinite(minimum) || !std::isfinite(maximum) ||
            !std::isfinite(start) || minimum < 1.0 || maximum < minimum ||
            maximum > std::numeric_limits<int>::max())
            throw std::invalid_argument("GCC requires finite rates, 1 <= min <= max <= INT_MAX");
        return minimum;
    }

    static bool validPacket(double sent, double arrived, std::size_t bytes) {
        return std::isfinite(sent) && std::isfinite(arrived) && sent >= 0.0 &&
               arrived >= sent && bytes > 0 &&
               bytes <= static_cast<std::size_t>(std::numeric_limits<int>::max() - 12);
    }

    double minBps_;
    double maxBps_;
    double rateBps_;
    gymir_gcc::GCCEstimator model_;
    bool haveNewFeedback_ = false;
    bool haveSequence_ = false;
    uint32_t highestSequence_ = 0;
    uint32_t modelSequence_ = 0;
    double timeOrigin_ = 0.0;
};

} // namespace holo_baseline

#endif // HOLO_BASELINE_GCC_ADAPTER_H
