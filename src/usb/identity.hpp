// USB identity per controller family: device and configuration descriptor
// bytes plus the fixed strings. Pure data, no SDK includes, so host tests can
// inspect the exact bytes the firmware serves.
#pragma once

#include <cstdint>
#include <span>

#include "core/family.hpp"

#ifndef BC250_DEV_LOG
#define BC250_DEV_LOG 0
#endif

namespace bc250::usb {

// Interface and endpoint numbering shared by the descriptors and the drivers.
constexpr uint8_t kItfGip = 0;
constexpr uint8_t kItfHid = 0;  // DualSense identity: HID in place of GIP
constexpr uint8_t kItfSide = 1;
constexpr uint8_t kItfCdc = 2;  // dev builds only; CDC data is kItfCdc + 1.

constexpr uint8_t kEpGipOut = 0x02;
constexpr uint8_t kEpGipIn = 0x82;
constexpr uint8_t kEpHidOut = 0x03;  // as on a wired DualSense
constexpr uint8_t kEpHidIn = 0x84;
constexpr uint8_t kEpSideOut = 0x05;
constexpr uint8_t kEpSideIn = 0x85;
constexpr uint8_t kEpCdcNotif = 0x86;
constexpr uint8_t kEpCdcOut = 0x07;
constexpr uint8_t kEpCdcIn = 0x87;

// String descriptor indices referenced by the descriptors. The serial string
// (kStrSerial) is generated at runtime from the board's unique ID.
constexpr uint8_t kStrManufacturer = 1;
constexpr uint8_t kStrProduct = 2;
constexpr uint8_t kStrSerial = 3;
constexpr uint8_t kStrCdc = 4;

struct Identity {
    std::span<const uint8_t> device;
    std::span<const uint8_t> config;
    const char* manufacturer;
    const char* product;
    const char* cdc_name;  // null when the layout has no CDC log interface
    std::span<const uint8_t> hid_report;  // HID report descriptor; empty without HID
};

// Family::none exposes just the side channel. The optional CDC log always
// follows the side channel, leaving interface zero for a connected pad.
Identity identity_for(Family family, bool with_cdc);

// The identity the TinyUSB descriptor callbacks serve. Firmware only
// (usb_descriptors.cpp); change it only while detached from the bus.
Family presented();
void set_presented(Family family);

// Layout of this build: CDC present only in BC250_DEV_LOG builds.
inline Identity identity_for(Family family) { return identity_for(family, BC250_DEV_LOG != 0); }

}  // namespace bc250::usb
