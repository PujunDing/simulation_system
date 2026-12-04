#ifndef HOLO_BASELINE_RTC_WIRE_H
#define HOLO_BASELINE_RTC_WIRE_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <set>
#include <stdexcept>
#include <vector>

namespace holo_baseline {

inline constexpr size_t kRtcMaxDatagramBytes = 1472;
inline constexpr size_t kRtcFixedBytes = 60;

enum class RtcKind : uint8_t { Media = 96, Rtx = 97, Fec = 98, Probe = 99, Feedback = 204, Nack = 205 };

struct RtcMessage {
    RtcKind kind = RtcKind::Media;
    uint32_t seq = 0, frame = 0, baseSeq = 0;
    uint16_t recordCount = 0;
    uint64_t sentNs = 0, generatedNs = 0;
    uint32_t rateBps = 0;
    std::vector<uint32_t> ids;
    std::vector<uint16_t> lengths;
    std::vector<uint8_t> body;
};

namespace rtc_wire_detail {

inline bool validKind(RtcKind kind) {
    switch (kind) {
        case RtcKind::Media: case RtcKind::Rtx: case RtcKind::Fec: case RtcKind::Probe:
        case RtcKind::Feedback: case RtcKind::Nack: return true;
    }
    return false;
}

inline uint32_t timestamp90k(uint64_t generatedNs) {
    return static_cast<uint32_t>((generatedNs / 1000000000ULL) * 90000ULL +
                                 ((generatedNs % 1000000000ULL) * 90000ULL) / 1000000000ULL);
}

inline void put(std::vector<uint8_t>& bytes, uint64_t value, unsigned width) {
    for (unsigned i = width; i > 0; --i)
        bytes.push_back(static_cast<uint8_t>(value >> ((i - 1) * 8)));
}

inline uint64_t get(const std::vector<uint8_t>& bytes, size_t offset, unsigned width) {
    if (offset > bytes.size() || width > bytes.size() - offset)
        throw std::invalid_argument("truncated RTC datagram");
    uint64_t value = 0;
    for (unsigned i = 0; i < width; ++i) value = (value << 8) | bytes[offset + i];
    return value;
}

// CRC-32/ISO-HDLC over the entire datagram with the checksum field zeroed.
inline uint32_t checksum(const std::vector<uint8_t>& bytes) {
    uint32_t crc = 0xffffffffU;
    for (size_t i = 0; i < bytes.size(); ++i) {
        crc ^= (i >= 56 && i < 60) ? 0U : bytes[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320U : 0U);
    }
    return crc ^ 0xffffffffU;
}

inline void validate(const RtcMessage& message) {
    if (!validKind(message.kind)) throw std::invalid_argument("unknown experimental RTC kind");
    if (message.ids.size() > 65535 || message.lengths.size() > 65535 || message.body.size() > 65535)
        throw std::invalid_argument("RTC field length exceeds wire representation");
    if (kRtcFixedBytes + message.ids.size() * 4 + message.lengths.size() * 2 + message.body.size() >
        kRtcMaxDatagramBytes)
        throw std::invalid_argument("RTC datagram exceeds 1472-byte UDP payload limit");
    if (!message.lengths.empty() && message.lengths.size() != message.ids.size())
        throw std::invalid_argument("RTC manifest ids and lengths differ in count");
    if (message.kind != RtcKind::Fec) return;
    if (message.ids.empty() || message.ids.size() != message.lengths.size() ||
        message.recordCount < message.ids.size())
        throw std::invalid_argument("invalid FEC group or frame record count");
    const std::set<uint32_t> uniqueIds(message.ids.begin(), message.ids.end());
    if (uniqueIds.size() != message.ids.size())
        throw std::invalid_argument("duplicate FEC member id");
    uint16_t longest = 0;
    for (const auto length : message.lengths) {
        if (!length || length > message.body.size())
            throw std::invalid_argument("invalid FEC member length");
        longest = std::max(longest, length);
    }
    if (longest != message.body.size())
        throw std::invalid_argument("FEC parity length differs from longest member");
}

} // namespace rtc_wire_detail

// Experimental simulator format, not a browser-interoperable RTP/RTCP/TWCC implementation.
// Media/RTX/FEC start with an RTP-shaped 12-byte header: V=2, PT, seq16,
// source-generation timestamp at 90 kHz, and SSRC="HOLO". The remaining payload
// carries the full seq32 and frame metadata. Feedback/NACK reuse this envelope
// with an experimental full-byte kind 204/205, not an RTP payload type or RTCP body.
// All integer fields are network byte order. Fixed offsets:
// 12 magic("HBR1"), 16 seq32, 20 frame, 24 frame baseSeq, 28 frame recordCount,
// 30 sentNs, 38 generatedNs, 46 rateBps, 50 idsCount, 52 lengthsCount,
// 54 bodyLength, 56 CRC32; then ids32[], lengths16[], body[].
inline std::vector<uint8_t> encodeRtc(const RtcMessage& message) {
    rtc_wire_detail::validate(message);
    using rtc_wire_detail::put;
    std::vector<uint8_t> bytes;
    bytes.reserve(kRtcFixedBytes + message.ids.size() * 4 + message.lengths.size() * 2 + message.body.size());
    put(bytes, 0x80, 1);
    put(bytes, static_cast<uint8_t>(message.kind), 1);
    put(bytes, message.seq & 0xffffU, 2);
    put(bytes, rtc_wire_detail::timestamp90k(message.generatedNs), 4);
    put(bytes, 0x484f4c4fU, 4);
    put(bytes, 0x48425231U, 4);
    put(bytes, message.seq, 4);
    put(bytes, message.frame, 4);
    put(bytes, message.baseSeq, 4);
    put(bytes, message.recordCount, 2);
    put(bytes, message.sentNs, 8);
    put(bytes, message.generatedNs, 8);
    put(bytes, message.rateBps, 4);
    put(bytes, message.ids.size(), 2);
    put(bytes, message.lengths.size(), 2);
    put(bytes, message.body.size(), 2);
    put(bytes, 0, 4);
    for (const auto id : message.ids) put(bytes, id, 4);
    for (const auto length : message.lengths) put(bytes, length, 2);
    bytes.insert(bytes.end(), message.body.begin(), message.body.end());
    const auto crc = rtc_wire_detail::checksum(bytes);
    for (unsigned i = 0; i < 4; ++i) bytes[56 + i] = static_cast<uint8_t>(crc >> ((3 - i) * 8));
    return bytes;
}

inline RtcMessage decodeRtc(const std::vector<uint8_t>& bytes) {
    using rtc_wire_detail::get;
    if (bytes.size() < kRtcFixedBytes || bytes.size() > kRtcMaxDatagramBytes)
        throw std::invalid_argument("invalid RTC datagram size");
    if (bytes[0] != 0x80 || get(bytes, 8, 4) != 0x484f4c4fU || get(bytes, 12, 4) != 0x48425231U)
        throw std::invalid_argument("invalid experimental RTC fixed header");
    if (get(bytes, 56, 4) != rtc_wire_detail::checksum(bytes))
        throw std::invalid_argument("RTC datagram checksum mismatch");
    const auto idCount = get(bytes, 50, 2);
    const auto lengthCount = get(bytes, 52, 2);
    const auto bodyLength = get(bytes, 54, 2);
    if (kRtcFixedBytes + idCount * 4 + lengthCount * 2 + bodyLength != bytes.size())
        throw std::invalid_argument("RTC variable field lengths do not match datagram");
    RtcMessage message;
    message.kind = static_cast<RtcKind>(bytes[1]);
    message.seq = static_cast<uint32_t>(get(bytes, 16, 4));
    message.frame = static_cast<uint32_t>(get(bytes, 20, 4));
    message.baseSeq = static_cast<uint32_t>(get(bytes, 24, 4));
    message.recordCount = static_cast<uint16_t>(get(bytes, 28, 2));
    message.sentNs = get(bytes, 30, 8);
    message.generatedNs = get(bytes, 38, 8);
    message.rateBps = static_cast<uint32_t>(get(bytes, 46, 4));
    if (get(bytes, 2, 2) != (message.seq & 0xffffU) ||
        get(bytes, 4, 4) != rtc_wire_detail::timestamp90k(message.generatedNs))
        throw std::invalid_argument("inconsistent RTC sequence or generation timestamp");
    size_t offset = kRtcFixedBytes;
    for (size_t i = 0; i < idCount; ++i, offset += 4)
        message.ids.push_back(static_cast<uint32_t>(get(bytes, offset, 4)));
    for (size_t i = 0; i < lengthCount; ++i, offset += 2)
        message.lengths.push_back(static_cast<uint16_t>(get(bytes, offset, 2)));
    message.body.assign(bytes.begin() + offset, bytes.end());
    rtc_wire_detail::validate(message);
    return message;
}

// Feedback optionally echoes the last original-media receive time as one uint64
// in network byte order. Empty feedback has no RTT sample. Subtract the receiver
// wait between that arrival and feedback transmission from the echo duration.
inline bool rtcFeedbackRttSeconds(const RtcMessage& feedback, uint64_t feedbackArrivalNs,
                                  double& seconds) {
    if (feedback.kind != RtcKind::Feedback || feedback.body.size() != 8) return false;
    const auto mediaArrivalNs = rtc_wire_detail::get(feedback.body, 0, 8);
    if (feedback.generatedNs > mediaArrivalNs || mediaArrivalNs > feedback.sentNs ||
        feedback.sentNs > feedbackArrivalNs) return false;
    const auto elapsed = feedbackArrivalNs - feedback.generatedNs;
    const auto receiverWait = feedback.sentNs - mediaArrivalNs;
    seconds = static_cast<double>(elapsed - receiverWait) * 1e-9;
    return true;
}

} // namespace holo_baseline
#endif
