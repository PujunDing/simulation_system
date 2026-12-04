#pragma once

#include "archive.h"

#include <algorithm>
#include <optional>

struct FrameMetricSample {
    qint64 timeNs;
    qint64 sourceId;
    std::optional<double> latencyMs;
    std::optional<double> completenessPct;
    bool late = false;
};

// Return independent samples ordered by receiver decision time on the run's
// nanosecond clock. For older rows, fall back to delivery or the hard deadline.
// Latency spans first source packet transmission to media delivery. Completeness
// is the delivered share of the source bytes, including any configured grace.
// Missing evidence remains absent. An explicitly empty closed frame is 0%.
inline QVector<FrameMetricSample> frameMetricSamples(const Archive& archive)
{
    QVector<FrameMetricSample> samples;
    samples.reserve(archive.frames.size());
    for (const auto& frame : archive.frames) {
        const auto sourceId = frame["source_frame_id"].toInteger(-1);
        const auto closed = frame["frame_closed_ns"].toInteger(-1);
        const auto deliveryValue = frame["delivered_ns"];
        const auto delivered = deliveryValue.toInteger(-1);
        const auto deadline = frame["hard_deadline_ns"].toInteger(-1);
        const auto time = closed >= 0 ? closed : delivered >= 0 ? delivered : deadline;
        if (sourceId < 0 || time < 0)
            continue;

        FrameMetricSample sample{time, sourceId, {}, {}, deadline >= 0 && delivered > deadline};
        const auto firstSent = frame["first_source_sent_ns"].toInteger(-1);
        if (firstSent >= 0 && delivered >= firstSent)
            sample.latencyMs = (delivered - firstSent) / 1e6;

        const auto bytes = frame["source_bytes"].toInteger(-1);
        const auto total = frame["total_source_bytes"].toInteger(-1);
        if (total > 0 && delivered >= 0 && bytes > 0 && bytes <= total) {
            sample.completenessPct = 100. * bytes / total;
        } else if (total > 0 && closed >= 0 && deliveryValue.isNull() && bytes == 0) {
            sample.completenessPct = 0.;
        }
        samples.append(sample);
    }
    std::stable_sort(samples.begin(), samples.end(), [](const auto& left, const auto& right) {
        return left.timeNs < right.timeNs;
    });
    return samples;
}
