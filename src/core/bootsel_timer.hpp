// When to reboot into BOOTSEL after a side-channel BOOTSEL request. Pure logic
// with caller-supplied time, polled every millisecond from the main loop.
//
// The device disappears the moment it reboots, so the acknowledgement must
// have been queued to USB and given kGraceMs for the host to read it. The
// grace counts from when the ack was queued, not from the request, so a late
// ack is not cut off. kCapMs bounds the wait if the host never reads it.
#pragma once

#include <cstdint>

namespace bc250 {

class BootselTimer {
public:
    static constexpr uint32_t kGraceMs = 50;
    static constexpr uint32_t kCapMs = 500;

    // A repeat request while one is pending does not restart the clock.
    void request(uint32_t now_ms) {
        if (pending_) {
            return;
        }
        pending_ = true;
        ack_queued_ = false;
        requested_at_ = now_ms;
    }

    bool pending() const { return pending_; }

    // `ack_queued`: the acknowledgement has been handed to the USB endpoint.
    // Unsigned differences keep it correct across the 32-bit millisecond wrap.
    bool due(uint32_t now_ms, bool ack_queued) {
        if (!pending_) {
            return false;
        }
        if (ack_queued && !ack_queued_) {
            ack_queued_ = true;
            ack_at_ = now_ms;
        }
        return (ack_queued_ && now_ms - ack_at_ >= kGraceMs) || now_ms - requested_at_ >= kCapMs;
    }

private:
    bool pending_ = false;
    bool ack_queued_ = false;
    uint32_t requested_at_ = 0;
    uint32_t ack_at_ = 0;
};

}  // namespace bc250
