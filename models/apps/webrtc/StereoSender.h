#pragma once

#include "sim/media.hpp"
#include "RtcWire.h"
#include <algorithm>
#include <cmath>
#include <deque>
#include <map>

namespace webrtc {

// One session owns the media/RTX queue and original-packet ledger. All times are
// nanoseconds from the OMNeT++ origin. The caller sends each ready packet exactly once.
class StereoSender final : public sim::IWebRtcSender {
    struct Pending {
        sim::MediaPacket packet;
        int64_t deadline;
    };
    std::vector<unsigned> bases;
    const unsigned maxBody;
    double pacingBps;
    int64_t forwardNs;
    double minBps,maxBps;
    uint64_t lastSampleSentNs=0;
    const uint8_t highCode;
    int64_t nextSend = 0;
    uint64_t repairs = 0;
    std::deque<Pending> pending;
    std::map<uint32_t, Pending> history;

    int64_t interval(const sim::MediaPacket& p) const {
        return std::max<int64_t>(1, std::ceil((p.ip_payload_bytes.bytes+28)*8.0e9/pacingBps));
    }
    sim::SenderStep next(int64_t now) const {
        sim::SenderStep step{};
        if (!pending.empty()) step.wake_at = sim::SimTime{std::max(now,nextSend)};
        return step;
    }
  public:
    StereoSender(std::vector<unsigned> firstSeq, unsigned fragmentBytes, double rateBps,
                 int64_t estimatedForwardNs, uint8_t highDscp, double minimumBps=0, double maximumBps=0)
        : bases(std::move(firstSeq)), maxBody(fragmentBytes), pacingBps(rateBps),
          forwardNs(estimatedForwardNs), minBps(minimumBps), maxBps(maximumBps), highCode(highDscp) {}

    double rateBps() const { return pacingBps; }
    int64_t nextPacedSendNs() const { return nextSend; }

    sim::Result<sim::SenderStep> release(const sim::StereoAccessUnit& au) override {
        auto tx = au.frame.transmission.value;
        if (tx >= bases.size() || !au.encoded_bytes.bytes)
            return sim::PortError{sim::ErrorCode::InvalidInput,"stereo.release","Unknown or empty AU"};
        uint32_t seq = bases.at(tx);
        for (uint64_t offset = 0; offset < au.encoded_bytes.bytes; offset += maxBody, ++seq) {
            auto size = std::min<uint64_t>(maxBody, au.encoded_bytes.bytes - offset);
            sim::RtpFragment frag{0x484f4c4f, uint16_t(seq), {}, offset+size == au.encoded_bytes.bytes};
            sim::MediaPacket packet{sim::PacketId{seq}, au.frame, frag,
                sim::ByteCount{size+holo_baseline::kRtcFixedBytes},
                {{{offset},{size}}}, static_cast<uint8_t>(au.random_access ? highCode : 0)};
            pending.push_back({std::move(packet),au.timing.hard_deadline.ns});
        }
        return next(au.timing.released_at.ns);
    }
    sim::Result<sim::SenderStep> on_feedback(sim::SimTime now, const sim::WebRtcFeedback& feedback) override {
        const auto message = holo_baseline::decodeRtc(feedback.rtcp_payload);
        if (message.kind == holo_baseline::RtcKind::Feedback && minBps>0) {
            pacingBps=std::clamp(double(message.rateBps),minBps,maxBps);
            double rttSeconds;
            if (message.generatedNs>lastSampleSentNs && holo_baseline::rtcFeedbackRttSeconds(message,now.ns,rttSeconds)) {
                const auto arrived=holo_baseline::rtc_wire_detail::get(message.body,0,8);
                forwardNs=std::clamp<int64_t>(arrived-message.generatedNs,100000,1000000000);
                lastSampleSentNs=message.generatedNs;
            }
            return next(now.ns);
        }
        if (message.kind != holo_baseline::RtcKind::Nack)
            return sim::PortError{sim::ErrorCode::Unsupported,"stereo.feedback","Expected RTC NACK"};
        for (auto seq : message.ids) {
            auto hit = history.find(seq);
            if (hit == history.end()) continue;
            auto copy = hit->second;
            if (std::max(nextSend,now.ns)+interval(copy.packet)+forwardNs >= copy.deadline) continue;
            std::get<sim::RtpFragment>(copy.packet.fragment).retransmits = sim::PacketId{seq};
            pending.push_front(std::move(copy));
        }
        return next(now.ns);
    }
    sim::Result<sim::SenderStep> on_timer(sim::SimTime now) override {
        while (!pending.empty() && now.ns >= pending.front().deadline) pending.pop_front();
        if (pending.empty() || now.ns < nextSend) return next(now.ns);
        auto item = std::move(pending.front());
        pending.pop_front();
        if (std::get<sim::RtpFragment>(item.packet.fragment).retransmits)
            item.packet.id.value = (uint64_t{1} << 40) + ++repairs;
        else history.emplace(static_cast<uint32_t>(item.packet.id.value),item);
        nextSend = now.ns + interval(item.packet);
        auto result = next(now.ns);
        result.ready.push_back(std::move(item.packet));
        return result;
    }
};
} // namespace webrtc
