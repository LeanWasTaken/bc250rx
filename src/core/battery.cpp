#include "core/battery.hpp"

namespace bc250 {

BatteryState battery_from_bas_level(uint8_t level) {
    return BatteryState{level > 100 ? uint8_t{100} : level, PowerSource::unknown};
}

}  // namespace bc250
