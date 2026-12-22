// When to drop off the bus and come back as another USB identity. Pure logic
// on caller-supplied time; the caller performs the disconnect and connect.
//
// Sequence: wait until the supervisor's queue for the old identity has
// drained (so the host has seen neutral) or kDrainMaxMs passed, disconnect,
// stay detached for kDetachMs so the host notices the removal, then present
// the new identity and connect. A request made while detached replaces the
// target; one that returns to the presented identity before the disconnect
// cancels the switch unless the controller disconnected. A forced request
// re-enumerates even into the same family for a new DualSense calibration.
#pragma once

#include <cstdint>

#include "core/family.hpp"

namespace bc250::usb {

class IdentitySwitch {
public:
    static constexpr uint32_t kDrainMaxMs = 100;
    static constexpr uint32_t kDetachMs = 200;

    enum class Action : uint8_t { none, disconnect, connect };

    // Family::none exposes the management interface without a gamepad.
    explicit IdentitySwitch(Family presented = Family::none) : presented_(presented), target_(presented) {}

    // The identity the descriptors describe. Changes only on Action::connect.
    Family presented() const { return presented_; }
    bool switching() const { return state_ != State::idle; }

    void request(Family family, uint32_t now_ms, bool force = false);
    // `drained`: nothing is waiting to reach the host on the old identity.
    // `down`: the caller has finished taking the USB stack down after
    // Action::disconnect; the connect waits for it.
    Action poll(uint32_t now_ms, bool drained, bool down = true);

private:
    enum class State : uint8_t { idle, draining, detached };

    Family presented_;
    Family target_;
    bool forced_ = false;  // re-enumerate even if target_ == presented_
    State state_ = State::idle;
    uint32_t since_ms_ = 0;
};

// Bus resets the USB interrupt has taken that tud_task has not handled yet.
// TinyUSB's RP2040 port clears every non-control endpoint inside the reset
// interrupt (reset_non_control_endpoints, dcd_rp2040.c), but TinyUSB resets
// its own endpoint and mount state only when tud_task handles the queued
// event. A transfer started in between finds a zeroed endpoint whose
// buffer-control pointer is null, reads the boot ROM word at address 0
// (0x20041f00, AVAILABLE set) and panics "ep 00 was already available".
// Our own sends wait for the reset to be handled. TinyUSB's class drivers
// still re-arm endpoints by themselves while tud_task dispatches completions
// queued before the reset (cdc_device.c, hid_device.c, vendor_device.c): a
// host-side bus reset can still hit that, which only a TinyUSB change would
// close. The identity switch avoids it by leaving with tud_deinit (see
// main.cpp identity_poll).
class BusResetFence {
public:
    // From the USB interrupt.
    void reset_raised() { raised_ = raised_ + 1; }
    uint32_t raised() const { return raised_; }
    // After tud_task; `seen` is raised() read before that call. tud_task
    // drains the whole event queue, so resets counted in `seen` are handled.
    void processed(uint32_t seen) { processed_ = seen; }
    bool clear() const { return raised_ == processed_; }

private:
    volatile uint32_t raised_ = 0;
    uint32_t processed_ = 0;
};

}  // namespace bc250::usb
