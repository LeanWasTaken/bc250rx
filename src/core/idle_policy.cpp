#include "core/idle_policy.hpp"

namespace bc250 {

uint32_t IdlePolicy::timeout_ms() const {
    uint16_t minutes = 0;
    if (family_ == Family::xbox_series) {
        minutes = xbox_min_;
    } else if (family_ == Family::dualsense) {
        minutes = ds_min_;
    }
    // Above the maximum is treated as off: 720 min is below 2^31 ms, the
    // limit of the signed elapsed compare.
    if (minutes > kMaxMinutes) {
        return 0;
    }
    return static_cast<uint32_t>(minutes) * 60000u;
}

void IdlePolicy::set_timeouts(uint16_t xbox_min, uint16_t ds_min, uint32_t now_ms) {
    const uint32_t before = timeout_ms();
    xbox_min_ = xbox_min;
    ds_min_ = ds_min;
    if (family_ != Family::none && timeout_ms() != before) {
        stamp_ms_ = now_ms;
    }
}

void IdlePolicy::start(Family family, uint32_t now_ms) {
    family_ = family;
    stamp_ms_ = now_ms;
    held_ = false;
}

void IdlePolicy::activity(uint32_t now_ms) { stamp_ms_ = now_ms; }

void IdlePolicy::stop() {
    family_ = Family::none;
    held_ = false;
}

void IdlePolicy::set_held(bool held, uint32_t now_ms) {
    if (family_ == Family::none) {
        return;
    }
    if (held_ && !held) {
        stamp_ms_ = now_ms;
    }
    held_ = held;
}

bool IdlePolicy::expired(uint32_t now_ms) const {
    const uint32_t timeout = timeout_ms();
    if (timeout == 0 || held_) {
        return false;
    }
    const int32_t elapsed = static_cast<int32_t>(now_ms - stamp_ms_);
    return elapsed >= 0 && static_cast<uint32_t>(elapsed) >= timeout;
}

}  // namespace bc250
