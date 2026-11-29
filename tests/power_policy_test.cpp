#include "test_main.hpp"

#include "core/power_policy.hpp"

using namespace bc250;

namespace {

constexpr uint32_t kPulse = 200;
constexpr uint32_t kDebounce = 50;
constexpr uint32_t kConfirm = 10000;

PowerPolicy make(bool enabled = true) {
    return PowerPolicy(PowerPolicy::Config{enabled, kPulse, kDebounce, kConfirm});
}

// Feeds a steady sense level every 10 ms like the main loop, leaving the
// policy with a debounced reading at `to`.
void sense(PowerPolicy& p, bool raw, uint32_t from, uint32_t to) {
    for (uint32_t t = from; t <= to; t += 10) {
        p.on_sense(raw, t);
    }
}

// Runs the output sampler every ms and reports whether it was ever high.
bool ever_high(PowerPolicy& p, uint32_t from, uint32_t to) {
    bool high = false;
    for (uint32_t t = from; t <= to; ++t) {
        high = p.pulse_output(t) || high;
    }
    return high;
}

}  // namespace

TEST(disabled_never_pulses) {
    PowerPolicy p = make(false);
    sense(p, false, 0, 200);
    p.request(200);
    CHECK(!ever_high(p, 200, 12000));
    CHECK(p.status() == PowerStatus::disabled);
}

TEST(unknown_until_debounced) {
    PowerPolicy p = make();
    p.on_sense(false, 0);
    CHECK(p.status() == PowerStatus::unknown);
    p.request(10);
    CHECK(!ever_high(p, 10, 49));
    p.on_sense(false, 49);
    CHECK(p.status() == PowerStatus::unknown);
    p.on_sense(false, 50);
    CHECK(p.status() == PowerStatus::off);
}

TEST(request_before_debounce_is_not_remembered) {
    PowerPolicy p = make();
    p.on_sense(false, 0);
    p.request(10);
    sense(p, false, 10, 400);
    CHECK(!ever_high(p, 400, 12000));
}

TEST(request_while_on_does_nothing) {
    PowerPolicy p = make();
    sense(p, true, 0, 100);
    CHECK(p.status() == PowerStatus::on);
    p.request(100);
    CHECK(!ever_high(p, 100, 12000));
    CHECK(p.status() == PowerStatus::on);
}

TEST(request_while_host_active_does_nothing) {
    PowerPolicy p = make();
    p.on_host_active(true);
    sense(p, false, 0, 100);
    p.request(100);
    CHECK(!ever_high(p, 100, 12000));
    CHECK(p.status() == PowerStatus::off);
}

TEST(host_active_aborts_a_pulse_in_flight) {
    PowerPolicy p = make();
    sense(p, false, 0, 100);
    p.request(100);
    CHECK(p.pulse_output(100));
    p.on_host_active(true);
    CHECK(!p.pulse_output(101));
    CHECK(!ever_high(p, 102, 12000));
}

TEST(request_while_off_pulses_200ms) {
    PowerPolicy p = make();
    sense(p, false, 0, 100);
    p.request(100);
    CHECK(p.pulse_output(100));
    CHECK(p.status() == PowerStatus::pulsing);
    CHECK(p.pulse_output(100 + kPulse - 1));
    CHECK(!p.pulse_output(100 + kPulse));
    CHECK(p.status() == PowerStatus::confirming);
}

TEST(confirm_on_within_timeout) {
    PowerPolicy p = make();
    sense(p, false, 0, 100);
    p.request(100);
    CHECK(ever_high(p, 100, 150));
    for (uint32_t t = 150; t < 3100; t += 10) {
        p.on_sense(false, t);
        p.pulse_output(t);
    }
    for (uint32_t t = 3100; t <= 3200; t += 10) {
        p.on_sense(true, t);
        CHECK(!p.pulse_output(t));
    }
    CHECK(p.status() == PowerStatus::on);
}

TEST(timeout_sets_fault_no_retry) {
    PowerPolicy p = make();
    sense(p, false, 0, 100);
    p.request(100);
    bool later_pulse = false;
    for (uint32_t t = 100; t <= 30000; t += 10) {
        p.on_sense(false, t);
        const bool out = p.pulse_output(t);
        later_pulse = later_pulse || (out && t >= 100 + kPulse);
        if (t == 100 + kConfirm - 10) {
            CHECK(p.status() == PowerStatus::confirming);
        }
        if (t == 100 + kConfirm) {
            CHECK(p.status() == PowerStatus::fault);
        }
    }
    CHECK(!later_pulse);
    CHECK(p.status() == PowerStatus::fault);
}

TEST(new_request_after_fault_pulses_again) {
    PowerPolicy p = make();
    sense(p, false, 0, 100);
    p.request(100);
    for (uint32_t t = 100; t <= 11000; t += 10) {
        p.on_sense(false, t);
        p.pulse_output(t);
    }
    CHECK(p.status() == PowerStatus::fault);
    p.request(11000);
    CHECK(p.pulse_output(11000));
    CHECK(p.status() == PowerStatus::pulsing);
}

TEST(flicker_does_not_trigger) {
    PowerPolicy p = make();
    bool level = false;
    bool high = false;
    for (uint32_t t = 0; t <= 5000; t += 10) {
        level = !level;
        p.on_sense(level, t);
        p.request(t);
        high = p.pulse_output(t) || high;
        CHECK(p.status() != PowerStatus::off);
    }
    CHECK(!high);
}

TEST(flicker_after_stable_off_does_not_trigger) {
    PowerPolicy p = make();
    sense(p, false, 0, 100);
    CHECK(p.status() == PowerStatus::off);
    p.on_sense(true, 110);
    p.on_sense(false, 120);
    p.on_sense(true, 130);
    p.request(130);
    CHECK(p.status() != PowerStatus::off);
    CHECK(!ever_high(p, 130, 400));
}

TEST(request_during_pulse_ignored) {
    PowerPolicy p = make();
    sense(p, false, 0, 100);
    p.request(100);
    CHECK(p.pulse_output(100));
    p.request(150);
    CHECK(!p.pulse_output(100 + kPulse));
    CHECK(!ever_high(p, 100 + kPulse, 100 + kPulse + 500));
}

TEST(request_during_confirming_ignored) {
    PowerPolicy p = make();
    sense(p, false, 0, 100);
    p.request(100);
    ever_high(p, 100, 400);
    p.request(500);
    CHECK(!ever_high(p, 500, 900));
}

TEST(suspended_host_with_sense_off_pulses) {
    PowerPolicy p = make();
    p.on_host_active(false);  // mounted but suspended after an OS shutdown
    sense(p, false, 0, 100);
    p.request(100);
    CHECK(p.pulse_output(100));
    CHECK(p.status() == PowerStatus::pulsing);
}

TEST(pulse_ends_early_when_sense_goes_on) {
    PowerPolicy p = make();
    sense(p, false, 0, 100);
    p.request(100);
    CHECK(p.pulse_output(100));
    p.on_sense(true, 120);
    CHECK(!p.pulse_output(120));
    CHECK(!ever_high(p, 121, 400));
}

TEST(pulse_ends_early_when_sense_goes_unstable) {
    PowerPolicy p = make();
    sense(p, false, 0, 100);
    p.request(100);
    CHECK(p.pulse_output(100));
    p.on_sense(true, 110);
    p.on_sense(false, 120);
    CHECK(!p.pulse_output(120));
    CHECK(!ever_high(p, 121, 400));
}

TEST(pulse_ends_early_when_bus_becomes_active) {
    PowerPolicy p = make();
    sense(p, false, 0, 100);
    p.request(100);
    CHECK(p.pulse_output(100));
    p.on_host_active(true);
    CHECK(!p.pulse_output(110));
    CHECK(!ever_high(p, 111, 400));
}
