#include "core/power_policy.hpp"

namespace bc250 {

void PowerPolicy::on_sense(bool raw, uint32_t now_ms) {
    if (!seen_ || raw != raw_) {
        seen_ = true;
        raw_ = raw;
        raw_since_ = now_ms;
        // Any change makes the reading untrusted until it holds again.
        known_ = false;
    } else if (!known_ && now_ms - raw_since_ >= config_.debounce_ms) {
        known_ = true;
        on_ = raw_;
    }
    advance(now_ms);
}

void PowerPolicy::on_host_active(bool active) { host_ = active; }

void PowerPolicy::request(uint32_t now_ms) {
    advance(now_ms);
    if (!config_.enabled || host_ || !known_ || on_) {
        return;
    }
    if (phase_ != Phase::idle && phase_ != Phase::fault) {
        return;
    }
    phase_ = Phase::pulsing;
    started_ = now_ms;
}

bool PowerPolicy::pulse_output(uint32_t now_ms) {
    advance(now_ms);
    return config_.enabled && phase_ == Phase::pulsing;
}

void PowerPolicy::advance(uint32_t now_ms) {
    if (known_ && on_) {
        // The BC250 is running: nothing left to press or wait for.
        phase_ = Phase::idle;
        return;
    }
    switch (phase_) {
        case Phase::pulsing:
            if (host_ || !known_) {
                // Bus active or sense moved/flickered: the machine is up or the
                // reading is untrusted, so release the button now.
                phase_ = Phase::idle;
            } else if (now_ms - started_ >= config_.pulse_ms) {
                phase_ = Phase::confirming;
            }
            break;
        case Phase::confirming:
            if (now_ms - started_ >= config_.confirm_ms) {
                phase_ = Phase::fault;
            }
            break;
        case Phase::idle:
        case Phase::fault:
            break;
    }
}

PowerStatus PowerPolicy::status() const {
    if (!config_.enabled) {
        return PowerStatus::disabled;
    }
    switch (phase_) {
        case Phase::pulsing:
            return PowerStatus::pulsing;
        case Phase::confirming:
            return PowerStatus::confirming;
        case Phase::fault:
            return PowerStatus::fault;
        case Phase::idle:
            break;
    }
    if (!known_) {
        return PowerStatus::unknown;
    }
    return on_ ? PowerStatus::on : PowerStatus::off;
}

}  // namespace bc250
