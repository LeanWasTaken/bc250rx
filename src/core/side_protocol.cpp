#include "core/side_protocol.hpp"

#include <algorithm>

namespace bc250::side {

namespace {

std::vector<uint8_t> start(uint8_t type, size_t payload_len) {
    std::vector<uint8_t> out;
    out.reserve(kHeaderLen + payload_len);
    out.push_back(kMagic);
    out.push_back(kProto);
    out.push_back(type);
    out.push_back(static_cast<uint8_t>(payload_len));
    return out;
}

void append_idle(std::vector<uint8_t>& out, const IdleStatus& idle) {
    out.push_back(static_cast<uint8_t>(idle.xbox_min));
    out.push_back(static_cast<uint8_t>(idle.xbox_min >> 8));
    out.push_back(static_cast<uint8_t>(idle.ds_min));
    out.push_back(static_cast<uint8_t>(idle.ds_min >> 8));
    out.push_back(idle.flags);
    out.push_back(idle.idle_drops);
}

}  // namespace

std::optional<Frame> parse_frame(std::span<const uint8_t> bytes) {
    if (bytes.size() < kHeaderLen || bytes.size() > kMaxFrame) {
        return std::nullopt;
    }
    if (bytes[0] != kMagic || bytes[1] != kProto || bytes.size() != kHeaderLen + bytes[3]) {
        return std::nullopt;
    }
    return Frame{bytes[2], bytes.subspan(kHeaderLen)};
}

bool is_bootsel_request(std::span<const uint8_t> packet) {
    const auto frame = parse_frame(packet);
    return frame && frame->type == kBootselRequest && frame->payload.size() == sizeof(kBootselMagic) &&
           std::equal(frame->payload.begin(), frame->payload.end(), kBootselMagic,
                      [](uint8_t a, char b) { return a == static_cast<uint8_t>(b); });
}

std::vector<uint8_t> encode_hello(uint32_t capabilities, std::string_view firmware_version) {
    const std::string_view v = firmware_version.substr(0, kMaxVersionLen);
    auto out = start(kHelloReply, 5 + v.size());
    out.push_back(kProto);
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<uint8_t>(capabilities >> (8 * i)));
    }
    out.insert(out.end(), v.begin(), v.end());
    return out;
}

std::vector<uint8_t> encode_status(const StatusView& s) {
    const size_t count = std::min(s.slots.size(), PairingSlots::kMax);
    auto out = start(kStatusReply, 11 + 7 * count + 3 + 4 + (s.idle ? 6 : 0));
    out.push_back(s.family);
    out.push_back(s.connected);
    out.push_back(s.battery);
    out.push_back(s.power);
    out.insert(out.end(), s.local_addr.begin(), s.local_addr.end());
    out.push_back(static_cast<uint8_t>(count));
    for (size_t i = 0; i < count; ++i) {
        out.insert(out.end(), s.slots[i].addr.begin(), s.slots[i].addr.end());
        out.push_back(static_cast<uint8_t>(s.slots[i].family));
    }
    out.push_back(s.power_source);
    out.push_back(static_cast<uint8_t>(s.battery_age_s));
    out.push_back(static_cast<uint8_t>(s.battery_age_s >> 8));
    out.push_back(static_cast<uint8_t>(s.info_resets));
    out.push_back(static_cast<uint8_t>(s.info_resets >> 8));
    out.push_back(static_cast<uint8_t>(s.info_refused));
    out.push_back(static_cast<uint8_t>(s.info_refused >> 8));
    if (s.idle) {
        append_idle(out, *s.idle);
    }
    return out;
}

std::vector<uint8_t> encode_bootsel_ack() { return start(kBootselReply, 0); }

std::vector<uint8_t> encode_set_idle_reply(const IdleStatus& idle) {
    auto out = start(kSetIdleReply, 6);
    append_idle(out, idle);
    return out;
}

std::vector<uint8_t> encode_error(uint8_t offending_type) {
    auto out = start(kError, 1);
    out.push_back(offending_type);
    return out;
}

}  // namespace bc250::side
