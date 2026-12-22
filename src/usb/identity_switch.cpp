#include "usb/identity_switch.hpp"

namespace bc250::usb {

void IdentitySwitch::request(Family family, uint32_t now_ms, bool force) {
    // A reconnect during the neutral drain still ends the old USB session.
    force = force || (family == Family::none && presented_ != Family::none);
    target_ = family;
    switch (state_) {
        case State::idle:
            forced_ = force;
            if (target_ != presented_ || forced_) {
                state_ = State::draining;
                since_ms_ = now_ms;
            }
            break;
        case State::draining:
            forced_ = forced_ || force;
            if (target_ == presented_ && !forced_) {
                state_ = State::idle;
            }
            break;
        case State::detached:
            break;  // already off the bus; the connect presents the new target
    }
}

IdentitySwitch::Action IdentitySwitch::poll(uint32_t now_ms, bool drained, bool down) {
    switch (state_) {
        case State::idle:
            return Action::none;
        case State::draining:
            if (!drained && now_ms - since_ms_ < kDrainMaxMs) {
                return Action::none;
            }
            state_ = State::detached;
            since_ms_ = now_ms;
            return Action::disconnect;
        case State::detached:
            if (!down || now_ms - since_ms_ < kDetachMs) {
                return Action::none;
            }
            presented_ = target_;
            forced_ = false;
            state_ = State::idle;
            return Action::connect;
    }
    return Action::none;
}

}  // namespace bc250::usb
