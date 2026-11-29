// Controller battery reading as reported to the host. The Xbox Series
// controller exposes only a level (no power-source information) over BLE, so
// `source` stays unknown for it; the field exists for sources that do report
// charging state.
#pragma once

#include <cstdint>

namespace bc250 {

enum class PowerSource : uint8_t { unknown = 0, battery = 1, usb = 2 };

struct BatteryState {
    uint8_t percent = 0xFF;  // 0-100, or 0xFF when no reading is available
    PowerSource source = PowerSource::unknown;
};

// Bluetooth Battery Service (0x180F), Battery Level characteristic (0x2A19):
// one octet, 0-100 percent. Values above 100 are out of spec and clamp to 100.
BatteryState battery_from_bas_level(uint8_t level);

}  // namespace bc250
