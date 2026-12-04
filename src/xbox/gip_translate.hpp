// Pure translators between Xbox Series BLE HID reports and GIP packets.
// No SDK includes, so they build for both firmware and host tests.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace bc250::xbox {

constexpr size_t kGipInputLen = 48;

// `report` starts at the BLE report ID. ID 0x01 with 16 bytes (no Share) or
// 17 bytes (Share); anything else yields nullopt.
std::optional<std::array<uint8_t, kGipInputLen>> gip_input_from_ble(
    std::span<const uint8_t> report, uint8_t seq);

std::array<uint8_t, kGipInputLen> gip_neutral_input(uint8_t seq);

// Guide state from report 0x01 (byte 15 bit 4) or report 0x02 (2 bytes, byte 1 bit 0).
std::optional<bool> ble_guide(std::span<const uint8_t> report);

// GIP virtual-key packet: 07 20 seq 02 pressed 5b.
std::array<uint8_t, 6> gip_guide_packet(bool pressed, uint8_t seq);

// Host GIP rumble (0x09) to BLE rumble output payload (0x03 ...).
std::optional<std::array<uint8_t, 9>> ble_rumble_from_gip(std::span<const uint8_t> packet);

// BLE rumble output payload (0x03 ...) that stops all four motors: every
// actuator addressed, magnitudes and timing zero. Same shape as the payload
// above, for a controller that is still connected but no longer the active one.
std::array<uint8_t, 9> ble_rumble_stop();

}  // namespace bc250::xbox
