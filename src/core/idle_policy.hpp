// Per-session idle timeout. Pure: the caller supplies the clock.
#pragma once

#include <cstdint>

#include "core/family.hpp"

namespace bc250 {

class IdlePolicy {
public:
    // Minutes per family; 0 is off. A change to the ACTIVE family's value
    // restarts the timer from now_ms; an unchanged value or the other
    // family's value never does.
    void set_timeouts(uint16_t xbox_min, uint16_t ds_min, uint32_t now_ms);

    // A new session starts the timer and clears any hold.
    void start(Family family, uint32_t now_ms);
    void activity(uint32_t now_ms);
    void stop();

    // A DualSense that is charging cannot be relied on to power off, so the
    // timer is held. Releasing a hold (unplug) restarts the full timeout from
    // now_ms. start() and stop() clear the hold without counting as a release.
    void set_held(bool held, uint32_t now_ms);

    // Level-triggered. False with no session, a zero or out-of-range timeout,
    // or a hold. The elapsed time is signed, so a stamp that is ahead of
    // now_ms is not expired.
    bool expired(uint32_t now_ms) const;

    static constexpr uint16_t kMaxMinutes = 720;

private:
    uint32_t timeout_ms() const;

    uint16_t xbox_min_ = 0;
    uint16_t ds_min_ = 0;
    Family family_ = Family::none;
    uint32_t stamp_ms_ = 0;
    bool held_ = false;
};

}  // namespace bc250
