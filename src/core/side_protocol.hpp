// Side-channel protocol v1 framing (see docs/side-channel.md). Pure encoding
// and request handling with no USB or Bluetooth access, so it is host-testable.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "core/idle_config.hpp"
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
inline constexpr uint8_t kBootselRequest = 0x03;
inline constexpr uint8_t kSetIdleRequest = 0x04;
inline constexpr uint8_t kHelloReply = 0x81;
inline constexpr uint8_t kStatusReply = 0x82;
inline constexpr uint8_t kBootselReply = 0x83;
inline constexpr uint8_t kSetIdleReply = 0x84;
inline constexpr uint8_t kError = 0xff;

inline constexpr uint32_t kCapStatus = 1u << 0;
// STATUS carries power_source and battery_age_s after the slot list.
inline constexpr uint32_t kCapBatteryDetail = 1u << 1;
// STATUS carries the Device Information reader counters after battery_age_s.
inline constexpr uint32_t kCapInfoReader = 1u << 2;
// BOOTSEL request supported.
inline constexpr uint32_t kCapBootsel = 1u << 3;
// STATUS carries the idle settings after the info-reader counters, and the
// SET_IDLE request is supported.
inline constexpr uint32_t kCapIdle = 1u << 4;

// The BOOTSEL request must carry exactly this payload, so a stray or
// truncated packet cannot reboot the receiver.
inline constexpr char kBootselMagic[4] = {'B', 'O', 'O', 'T'};

inline constexpr uint8_t kBatteryUnknown = 0xff;
// battery_age_s is seconds since the last battery update, saturating here;
// kBatteryAgeNever means no reading has arrived.
inline constexpr uint16_t kBatteryAgeMax = 0xfffe;
inline constexpr uint16_t kBatteryAgeNever = 0xffff;

struct Frame {
    uint8_t type;
    std::span<const uint8_t> payload;  // points into the parsed buffer
};

// Accepts exactly one whole frame: magic, version 1, a length that matches the
// buffer, at most kMaxFrame bytes.
std::optional<Frame> parse_frame(std::span<const uint8_t> bytes);

// True for a valid BOOTSEL request with the exact magic payload. The caller
// reboots into the USB bootloader after the acknowledgement has been sent.
bool is_bootsel_request(std::span<const uint8_t> packet);

// The idle shutoff settings as reported in STATUS and in the SET_IDLE reply.
// flags: bit 0 Xbox supported, bit 1 DualSense supported, bit 2 a change is
// waiting to be written to flash, bit 3 the session is a return that has not
// shown activity yet. idle_drops counts expiries, saturating at 255.
struct IdleStatus {
    uint16_t xbox_min;
    uint16_t ds_min;
    uint8_t flags;
    uint8_t idle_drops;
};

inline IdleStatus make_idle_status(IdleConfig config, Supported supported, bool persist_pending,
                                   bool ineffective, uint8_t idle_drops) {
    const uint8_t flags = static_cast<uint8_t>((supported.xbox ? 0x01 : 0) | (supported.ds ? 0x02 : 0) |
                                               (persist_pending ? 0x04 : 0) | (ineffective ? 0x08 : 0));
    return IdleStatus{config.xbox_min, config.ds_min, flags, idle_drops};
}

struct StatusView {
    uint8_t family = 0;     // Family value of the active session, 0 when none
    uint8_t connected = 0;  // 1 when a controller session is ready
    uint8_t battery = kBatteryUnknown;  // 0-100, or kBatteryUnknown
    uint8_t power = 0;      // PowerStatus numeric value
    BtAddr local_addr{};
    std::span<const Slot> slots;  // at most PairingSlots::kMax
    uint8_t power_source = 0;     // PowerSource value; 0 unknown
    uint16_t battery_age_s = kBatteryAgeNever;
    uint16_t info_resets = 0;   // stuck DIS reader freed (InfoReaderGuard)
    uint16_t info_refused = 0;  // DIS queries BTstack refused
    std::optional<IdleStatus> idle{};  // appended only when present
};

// Seconds since `last_update_ms` for the wire field, saturating at kBatteryAgeMax.
// Unsigned subtraction keeps it correct across the 32-bit millisecond wrap.
inline uint16_t battery_age_seconds(uint32_t now_ms, uint32_t last_update_ms) {
    const uint32_t s = (now_ms - last_update_ms) / 1000;
    return s > kBatteryAgeMax ? kBatteryAgeMax : static_cast<uint16_t>(s);
}

// The version string is cut to kMaxVersionLen bytes.
std::vector<uint8_t> encode_hello(uint32_t capabilities, std::string_view firmware_version);
std::vector<uint8_t> encode_status(const StatusView& status);
std::vector<uint8_t> encode_error(uint8_t offending_type);
std::vector<uint8_t> encode_bootsel_ack();
std::vector<uint8_t> encode_set_idle_reply(const IdleStatus& idle);

// A SET_IDLE request: the ASCII tag `ID`, then xbox and ds minutes as
// little-endian u16, 0xFFFF = unchanged. The tag keeps a stray or truncated
// packet from changing the settings, as the BOOTSEL magic does for a reboot.
// The handler applies it and returns the resulting settings, or nullopt to
// refuse it. A plain function (no capture), so the template stays simple.
using SetIdleFn = std::optional<IdleStatus> (*)(const IdleRequest&);

// Returns the reply to one request packet, or an empty vector when the packet
// is not a valid frame (nothing is sent in that case). `status` is only called
// for a STATUS request. The idle capability and SET_IDLE exist only when a
// handler is given; without one a SET_IDLE request is answered with ERROR.
template <typename StatusFn>
std::vector<uint8_t> handle_request(std::span<const uint8_t> packet, std::string_view firmware_version,
                                    StatusFn&& status, SetIdleFn set_idle = nullptr) {
    const auto frame = parse_frame(packet);
    if (!frame) {
        return {};
    }
    switch (frame->type) {
        case kHelloRequest:
            return encode_hello(kCapStatus | kCapBatteryDetail | kCapInfoReader | kCapBootsel |
                                    (set_idle != nullptr ? kCapIdle : 0),
                                firmware_version);
        case kStatusRequest:
            return encode_status(status());
        case kBootselRequest:
            return is_bootsel_request(packet) ? encode_bootsel_ack() : encode_error(frame->type);
        case kSetIdleRequest: {
            if (set_idle == nullptr || frame->payload.size() != 6 || frame->payload[0] != 'I' ||
                frame->payload[1] != 'D') {
                return encode_error(frame->type);
            }
            const IdleRequest request{static_cast<uint16_t>(frame->payload[2] | (frame->payload[3] << 8)),
                                      static_cast<uint16_t>(frame->payload[4] | (frame->payload[5] << 8))};
            const auto applied = set_idle(request);
            return applied ? encode_set_idle_reply(*applied) : encode_error(frame->type);
        }
        default:
            return encode_error(frame->type);
    }
}

}  // namespace bc250::side
