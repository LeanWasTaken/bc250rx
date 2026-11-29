// Decides when the BC250 power button may be pressed. A pulse needs a stable
// "off" reading on the sense input, no active USB bus (mounted and not
// suspended: an active bus means the BC250 is up whatever the sense pin says,
// e.g. unwired and floating low), and a request from the controller. A
// suspended bus does not block: after an OS shutdown the BC250's port stays
// powered and the device only ever sees SUSPEND, never a disconnect. Pure logic
// on a caller-supplied clock; all times are milliseconds and may wrap.
#pragma once

#include <cstdint>

namespace bc250 {

enum class PowerStatus : uint8_t { disabled, unknown, off, on, pulsing, confirming, fault };

class PowerPolicy {
public:
    struct Config {
        bool enabled;
        uint32_t pulse_ms = 200;
        uint32_t debounce_ms = 50;
        uint32_t confirm_ms = 10000;
    };

    explicit PowerPolicy(Config config) : config_(config) {}

    // Feed the raw sense level on every loop pass.
    void on_sense(bool raw, uint32_t now_ms);
    void on_host_active(bool active);
    // A controller asked for power. Ignored unless a pulse is allowed right now.
    void request(uint32_t now_ms);
    // Level to drive on the pulse output; also advances the pulse/confirm timers.
    bool pulse_output(uint32_t now_ms);
    PowerStatus status() const;

private:
    enum class Phase : uint8_t { idle, pulsing, confirming, fault };

    void advance(uint32_t now_ms);

    Config config_;
    bool raw_ = false;
    bool seen_ = false;
    uint32_t raw_since_ = 0;
    bool known_ = false;   // raw level held for debounce_ms
    bool on_ = false;      // debounced level, valid when known_
    bool host_ = false;
    Phase phase_ = Phase::idle;
    uint32_t started_ = 0;  // pulse start
};

}  // namespace bc250
