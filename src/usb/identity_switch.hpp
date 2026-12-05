// When to drop off the bus and come back as another USB identity. Pure logic
// on caller-supplied time; the caller performs the disconnect and connect.
//
// Sequence: wait until the supervisor's queue for the old identity has
// drained (so the host has seen neutral) or kDrainMaxMs passed, disconnect,
// stay detached for kDetachMs so the host notices the removal, then present
// the new identity and connect. A request made while detached replaces the
// target; one that returns to the presented identity before the disconnect
// cancels the switch. A forced request re-enumerates even into the same
// family (another DualSense, whose calibration the host reads only at probe).
#pragma once

#include <cstdint>

#include "core/family.hpp"

namespace bc250::usb {

class IdentitySwitch {
public:
    static constexpr uint32_t kDrainMaxMs = 100;
    static constexpr uint32_t kDetachMs = 200;

    enum class Action : uint8_t { none, disconnect, connect };

    explicit IdentitySwitch(Family presented) : presented_(presented), target_(presented) {}

    // The identity the descriptors describe. Changes only on Action::connect.
    Family presented() const { return presented_; }
    bool switching() const { return state_ != State::idle; }

    void request(Family family, uint32_t now_ms, bool force = false);
    // `drained`: nothing is waiting to reach the host on the old identity.
    Action poll(uint32_t now_ms, bool drained);

private:
    enum class State : uint8_t { idle, draining, detached };

    Family presented_;
    Family target_;
    bool forced_ = false;  // re-enumerate even if target_ == presented_
    State state_ = State::idle;
    uint32_t since_ms_ = 0;
};

}  // namespace bc250::usb
