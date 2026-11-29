#include "core/battery_poll.hpp"

namespace bc250 {

namespace {

// Wrap-safe: true when `now` is at or after `deadline`.
bool reached(uint32_t now, uint32_t deadline) { return static_cast<int32_t>(now - deadline) >= 0; }

}  // namespace

std::optional<BatteryPoll::Action> BatteryPoll::poll(uint32_t now_ms, bool rumble_pending) {
    if (in_flight_) {
        if (!reached(now_ms, sent_ms_ + kTimeoutMs)) {
            return std::nullopt;
        }
        in_flight_ = false;
        on_result(false);
        return std::nullopt;  // the next read keeps the regular spacing
    }
    if (rumble_pending) {
        return std::nullopt;
    }
    if (started_ && !reached(now_ms, due_ms_)) {
        return std::nullopt;
    }
    return Action::bas_read;
}

void BatteryPoll::on_sent(uint32_t now_ms) {
    started_ = true;
    in_flight_ = true;
    sent_ms_ = now_ms;
    due_ms_ = now_ms + interval_ms_;
}

void BatteryPoll::on_result(bool ok) {
    in_flight_ = false;
    if (ok) {
        failures_ = 0;
        return;
    }
    if (failures_ < kMaxFailures && ++failures_ == kMaxFailures) {
        invalidated_ = true;
    }
}

bool BatteryPoll::take_invalidated() {
    const bool pending = invalidated_;
    invalidated_ = false;
    return pending;
}

}  // namespace bc250
