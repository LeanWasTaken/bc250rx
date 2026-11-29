// Side-channel protocol v1 framing (see docs/side-channel.md). Pure encoding
// and request handling with no USB or Bluetooth access, so it is host-testable.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "core/pairing_slots.hpp"

namespace bc250::side {

inline constexpr uint8_t kMagic = 0xbc;
inline constexpr uint8_t kProto = 1;
inline constexpr size_t kHeaderLen = 4;
// One bulk packet; a frame is never split across packets.
inline constexpr size_t kMaxFrame = 64;
inline constexpr size_t kMaxVersionLen = 32;

inline constexpr uint8_t kHelloRequest = 0x01;
inline constexpr uint8_t kStatusRequest = 0x02;
inline constexpr uint8_t kHelloReply = 0x81;
inline constexpr uint8_t kStatusReply = 0x82;
inline constexpr uint8_t kError = 0xff;

inline constexpr uint32_t kCapStatus = 1u << 0;

inline constexpr uint8_t kBatteryUnknown = 0xff;

struct Frame {
    uint8_t type;
    std::span<const uint8_t> payload;  // points into the parsed buffer
};

// Accepts exactly one whole frame: magic, version 1, a length that matches the
// buffer, at most kMaxFrame bytes.
std::optional<Frame> parse_frame(std::span<const uint8_t> bytes);

struct StatusView {
    uint8_t family = 0;     // Family value of the active session, 0 when none
    uint8_t connected = 0;  // 1 when a controller session is ready
    uint8_t battery = kBatteryUnknown;  // 0-100, or kBatteryUnknown
    uint8_t power = 0;      // PowerStatus numeric value
    BtAddr local_addr{};
    std::span<const Slot> slots;  // at most PairingSlots::kMax
};

// The version string is cut to kMaxVersionLen bytes.
std::vector<uint8_t> encode_hello(uint32_t capabilities, std::string_view firmware_version);
std::vector<uint8_t> encode_status(const StatusView& status);
std::vector<uint8_t> encode_error(uint8_t offending_type);

// Returns the reply to one request packet, or an empty vector when the packet
// is not a valid frame (nothing is sent in that case). `status` is only called
// for a STATUS request.
template <typename StatusFn>
std::vector<uint8_t> handle_request(std::span<const uint8_t> packet, std::string_view firmware_version,
                                    StatusFn&& status) {
    const auto frame = parse_frame(packet);
    if (!frame) {
        return {};
    }
    switch (frame->type) {
        case kHelloRequest:
            return encode_hello(kCapStatus, firmware_version);
        case kStatusRequest:
            return encode_status(status());
        default:
            return encode_error(frame->type);
    }
}

}  // namespace bc250::side
