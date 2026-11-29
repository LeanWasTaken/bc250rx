#include "test_main.hpp"

#include "core/battery.hpp"

using namespace bc250;

TEST(bas_level_passes_0_to_100) {
    for (unsigned level = 0; level <= 100; ++level) {
        const BatteryState s = battery_from_bas_level(static_cast<uint8_t>(level));
        CHECK(s.percent == level);
        CHECK(s.source == PowerSource::unknown);
    }
}

TEST(bas_level_clamps_above_100) {
    CHECK(battery_from_bas_level(101).percent == 100);
    CHECK(battery_from_bas_level(255).percent == 100);
    CHECK(battery_from_bas_level(255).source == PowerSource::unknown);
}

TEST(default_state_is_unknown) {
    const BatteryState s;
    CHECK(s.percent == 0xFF);
    CHECK(s.source == PowerSource::unknown);
}
