// The DualSense feature reports hid-playstation reads when a USB DualSense
// is probed: 0x05 calibration (41 bytes), 0x09 pairing info (20) and 0x20
// firmware info (64), each including the report ID. The receiver serves the
// bytes it read from the real controller over Bluetooth. Their last four
// bytes are the Bluetooth CRC, which hid-playstation does not check on USB.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace bc250::sony {

class Ds5Features {
public:
    static constexpr size_t kCalibrationLen = 41;
    static constexpr size_t kPairingLen = 20;
    static constexpr size_t kFirmwareLen = 64;
    static constexpr size_t kTotalLen = kCalibrationLen + kPairingLen + kFirmwareLen;

    // `report` starts at the report ID. Keeps one of the three reports above,
    // cut to its size; false for any other ID or a truncated report.
    bool store(std::span<const uint8_t> report);
    bool complete() const { return present_ == kAll; }
    // The stored report, or empty when it has not arrived.
    std::span<const uint8_t> get(uint8_t id) const;

    // All three reports back to back, for persistence. Only meaningful when complete().
    std::span<const uint8_t, kTotalLen> bytes() const { return std::span<const uint8_t, kTotalLen>(data_); }
    // Restores what bytes() produced; false unless the report IDs fit.
    bool restore(std::span<const uint8_t, kTotalLen> bytes);

    bool operator==(const Ds5Features&) const = default;

private:
    static constexpr uint8_t kAll = 0x07;
    std::array<uint8_t, kTotalLen> data_{};
    uint8_t present_ = 0;
};

}  // namespace bc250::sony
