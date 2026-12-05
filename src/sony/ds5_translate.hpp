// Pure translators between DualSense Bluetooth reports and the USB reports
// hid-playstation expects from a wired DualSense. Both directions carry the
// same "common" block, so translation is reframing, not field mapping. No SDK
// includes, so they build for both firmware and host tests.
//
// Layouts follow Linux drivers/hid/hid-playstation.c (struct
// dualsense_input_report, dualsense_output_report_common) and Bluepad32's
// uni_hid_parser_ds5.c.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "core/battery.hpp"

namespace bc250::sony {

// Bluetooth input 0x31: id, a Bluetooth-only byte, the 63-byte common block,
// then Bluetooth-only bytes and CRC.
constexpr size_t kBtInputLen = 78;
// USB input 0x01: id plus the 63-byte common block.
constexpr size_t kUsbInputLen = 64;
// Bluetooth output: HID transaction header 0xa2, id 0x31, sequence, tag 0x10,
// 47-byte common block, 24 reserved bytes, CRC32 (little-endian).
constexpr size_t kBtOutputLen = 79;
// USB output 0x02: id plus at least the 47-byte common block.
constexpr size_t kUsbOutputMin = 48;

// Offset of the battery/charging status byte in the USB input report.
constexpr size_t kUsbStatusOffset = 53;
// A charging state hid-playstation does not list, so it reports the battery
// as unknown. Used while no controller is connected.
constexpr uint8_t kStatusUnknown = 0xe0;

// CRC-32 (reflected, polynomial 0xedb88320) without the final inversion, the
// form Bluepad32's uni_crc32_le and the kernel's crc32_le use.
uint32_t crc32(uint32_t seed, std::span<const uint8_t> data);

// `report` starts at the Bluetooth report ID. Anything but a 78-byte 0x31
// yields nullopt.
std::optional<std::array<uint8_t, kUsbInputLen>> usb_input_from_bt(std::span<const uint8_t> report);

// Sticks centred, triggers and buttons released, touch points inactive.
// `status` fills the battery byte so a neutral report does not fake a level.
std::array<uint8_t, kUsbInputLen> usb_neutral_input(uint8_t status);

bool ps_pressed(std::span<const uint8_t, kUsbInputLen> usb);

// Battery from the status byte; nullopt for charging errors and unknown
// states.
std::optional<BatteryState> battery_from_status(uint8_t status);

// USB output 0x02 from the host to the Bluetooth output report to send on
// the HID interrupt channel. `seq` is a per-controller counter; only its low
// four bits are used.
std::optional<std::array<uint8_t, kBtOutputLen>> bt_output_from_usb(std::span<const uint8_t> usb, uint8_t seq);

// Stops the rumble motors and switches both adaptive trigger effects off.
std::array<uint8_t, kBtOutputLen> bt_output_stop(uint8_t seq);

}  // namespace bc250::sony
