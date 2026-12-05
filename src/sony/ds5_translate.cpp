#include "sony/ds5_translate.hpp"

#include <algorithm>

namespace bc250::sony {
namespace {

constexpr uint8_t kBtInputId = 0x31;
constexpr uint8_t kUsbInputId = 0x01;
constexpr uint8_t kUsbOutputId = 0x02;
constexpr uint8_t kHidOutputHeader = 0xa2;  // DATA | OUTPUT
constexpr uint8_t kBtOutputTag = 0x10;      // required by the controller
constexpr size_t kCommonOutputLen = 47;
constexpr size_t kBtCommonOffset = 4;       // after header, id, sequence, tag
constexpr size_t kCrcOffset = kBtOutputLen - 4;

// valid_flag0 bits (hid-playstation DS_OUTPUT_VALID_FLAG0_*).
constexpr uint8_t kFlag0CompatibleVibration = 0x01;
constexpr uint8_t kFlag0HapticsSelect = 0x02;
constexpr uint8_t kFlag0RightTriggerEffect = 0x04;
constexpr uint8_t kFlag0LeftTriggerEffect = 0x08;
constexpr uint8_t kTriggerEffectOff = 0x05;
// valid_flag2 bit 2: the rumble emulation newer firmware (2.21+) and the
// Edge use instead of flag0 bit 0 (Bluepad32 use_vibration2).
constexpr uint8_t kFlag2CompatibleVibration2 = 0x04;
constexpr size_t kFlag2Offset = 38;
// Offsets within the output common block.
constexpr size_t kRightTriggerOffset = 10;
constexpr size_t kLeftTriggerOffset = 21;

void finish(std::array<uint8_t, kBtOutputLen>& out, uint8_t seq) {
    out[0] = kHidOutputHeader;
    out[1] = kBtInputId;  // the output report shares ID 0x31
    out[2] = static_cast<uint8_t>((seq & 0x0f) << 4);
    out[3] = kBtOutputTag;
    const uint32_t crc = ~crc32(0xffffffffu, std::span<const uint8_t>(out.data(), kCrcOffset));
    for (size_t i = 0; i < 4; ++i) {
        out[kCrcOffset + i] = static_cast<uint8_t>(crc >> (8 * i));
    }
}

}  // namespace

uint32_t crc32(uint32_t seed, std::span<const uint8_t> data) {
    uint32_t crc = seed;
    for (const uint8_t byte : data) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
    }
    return crc;
}

std::optional<std::array<uint8_t, kUsbInputLen>> usb_input_from_bt(std::span<const uint8_t> report) {
    if (report.size() != kBtInputLen || report[0] != kBtInputId) {
        return std::nullopt;
    }
    std::array<uint8_t, kUsbInputLen> out{};
    out[0] = kUsbInputId;
    std::copy(report.begin() + 2, report.begin() + 2 + (kUsbInputLen - 1), out.begin() + 1);
    return out;
}

std::array<uint8_t, kUsbInputLen> usb_neutral_input(uint8_t status) {
    std::array<uint8_t, kUsbInputLen> out{};
    out[0] = kUsbInputId;
    std::fill(out.begin() + 1, out.begin() + 5, uint8_t{0x80});
    out[8] = 0x08;   // hat: no direction
    out[33] = 0x80;  // touch point 1: inactive
    out[37] = 0x80;  // touch point 2: inactive
    out[kUsbStatusOffset] = status;
    return out;
}

bool ps_pressed(std::span<const uint8_t, kUsbInputLen> usb) { return (usb[10] & 0x01) != 0; }

std::optional<BatteryState> battery_from_status(uint8_t status) {
    const uint8_t level = status & 0x0f;
    const uint8_t percent = static_cast<uint8_t>(std::min(level * 10 + 5, 100));
    switch (status >> 4) {
        case 0x0:
            return BatteryState{percent, PowerSource::battery};
        case 0x1:
            return BatteryState{percent, PowerSource::usb};
        case 0x2:
            return BatteryState{100, PowerSource::usb};
        default:
            return std::nullopt;
    }
}

std::optional<std::array<uint8_t, kBtOutputLen>> bt_output_from_usb(std::span<const uint8_t> usb, uint8_t seq) {
    if (usb.size() < kUsbOutputMin || usb[0] != kUsbOutputId) {
        return std::nullopt;
    }
    std::array<uint8_t, kBtOutputLen> out{};
    std::copy(usb.begin() + 1, usb.begin() + 1 + kCommonOutputLen, out.begin() + kBtCommonOffset);
    finish(out, seq);
    return out;
}

std::array<uint8_t, kBtOutputLen> bt_output_stop(uint8_t seq) {
    std::array<uint8_t, kBtOutputLen> out{};
    out[kBtCommonOffset] = kFlag0CompatibleVibration | kFlag0HapticsSelect | kFlag0RightTriggerEffect |
                           kFlag0LeftTriggerEffect;
    out[kBtCommonOffset + kRightTriggerOffset] = kTriggerEffectOff;
    out[kBtCommonOffset + kLeftTriggerOffset] = kTriggerEffectOff;
    // Motors are zero either way, so both rumble modes can be addressed.
    out[kBtCommonOffset + kFlag2Offset] = kFlag2CompatibleVibration2;
    finish(out, seq);
    return out;
}

}  // namespace bc250::sony
