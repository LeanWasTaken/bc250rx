#include "test_main.hpp"

#include "core/battery_poll.hpp"

using namespace bc250;

namespace {

// Sends one read at `now` and answers it.
void read_once(BatteryPoll& p, uint32_t now, bool ok) {
    CHECK(p.poll(now, false).has_value());
    p.on_sent(now);
    p.on_result(ok);
}

}  // namespace

TEST(first_read_immediately) {
    BatteryPoll p;
    const auto a = p.poll(0, false);
    CHECK(a.has_value() && *a == BatteryPoll::Action::bas_read);
}

TEST(first_read_retried_until_sent) {
    BatteryPoll p;  // transport busy: on_sent() is not called
    CHECK(p.poll(10, false).has_value());
    CHECK(p.poll(20, false).has_value());
    p.on_sent(20);
    CHECK(!p.poll(30, false).has_value());
}

TEST(poll_spacing_60s) {
    BatteryPoll p;
    read_once(p, 100, true);
    CHECK(!p.poll(100, false).has_value());
    CHECK(!p.poll(60'099, false).has_value());
    CHECK(p.poll(60'100, false).has_value());
    p.on_sent(60'100);
    p.on_result(true);
    CHECK(!p.poll(60'101, false).has_value());
    CHECK(p.poll(120'100, false).has_value());
}

TEST(spacing_survives_clock_wrap) {
    BatteryPoll p;
    const uint32_t t0 = 0xFFFFFFFFu - 1000;
    read_once(p, t0, true);
    CHECK(!p.poll(t0 + 59'999, false).has_value());
    CHECK(p.poll(t0 + 60'000, false).has_value());
}

TEST(no_poll_while_rumble_pending) {
    BatteryPoll p;
    CHECK(!p.poll(0, true).has_value());
    CHECK(p.poll(1, false).has_value());
    p.on_sent(1);
    p.on_result(true);
    CHECK(!p.poll(70'000, true).has_value());
    CHECK(p.poll(70'010, false).has_value());
}

TEST(no_second_read_while_one_is_in_flight) {
    BatteryPoll p;
    p.on_sent(0);
    CHECK(!p.poll(500, false).has_value());
    CHECK(!p.poll(999, false).has_value());
}

TEST(timeout_1000ms_counts_failure) {
    BatteryPoll p;
    p.on_sent(0);
    CHECK(!p.poll(999, false).has_value());  // still waiting, no failure yet
    CHECK(!p.poll(1000, false).has_value());  // expired: one failure, next read at +60 s
    // Two more timeouts invalidate, which shows the first was counted.
    CHECK(p.valid());
    CHECK(p.poll(60'000, false).has_value());
    p.on_sent(60'000);
    CHECK(!p.poll(61'000, false).has_value());
    CHECK(p.valid());
    CHECK(p.poll(120'000, false).has_value());
    p.on_sent(120'000);
    CHECK(!p.poll(121'000, false).has_value());
    CHECK(!p.valid());
}

TEST(late_result_after_timeout_still_counts_once_as_result) {
    BatteryPoll p;
    p.on_sent(0);
    CHECK(!p.poll(1000, false).has_value());  // failure 1
    p.on_result(true);                        // late reply: restores
    CHECK(p.valid());
    // One failure was forgiven, so two further failures do not invalidate.
    read_once(p, 60'000, false);
    read_once(p, 120'000, false);
    CHECK(p.valid());
}

TEST(three_failures_invalidate_then_success_restores) {
    BatteryPoll p;
    read_once(p, 0, false);
    CHECK(p.valid());
    CHECK(!p.take_invalidated());
    read_once(p, 60'000, false);
    CHECK(p.valid());
    read_once(p, 120'000, false);
    CHECK(!p.valid());
    CHECK(p.take_invalidated());
    CHECK(!p.take_invalidated());  // reported once
    read_once(p, 180'000, true);
    CHECK(p.valid());
    CHECK(!p.take_invalidated());
}

TEST(success_resets_failure_streak) {
    BatteryPoll p;
    read_once(p, 0, false);
    read_once(p, 60'000, false);
    read_once(p, 120'000, true);
    read_once(p, 180'000, false);
    read_once(p, 240'000, false);
    CHECK(p.valid());
}

TEST(att_error_is_failure_not_zero) {
    BatteryPoll p;
    for (int i = 0; i < 3; ++i) {
        read_once(p, static_cast<uint32_t>(i) * 60'000, false);
    }
    CHECK(!p.valid());
    CHECK(p.take_invalidated());
}

TEST(custom_interval) {
    BatteryPoll p(2000);
    read_once(p, 0, true);
    CHECK(!p.poll(1999, false).has_value());
    CHECK(p.poll(2000, false).has_value());
}

// A connect or read call that fails outright (not busy) is recorded as an
// attempt that failed immediately: it waits the regular interval and three in
// a row invalidate.
TEST(failed_attempt_is_spaced_and_counts) {
    BatteryPoll p;
    for (uint32_t i = 0; i < 3; ++i) {
        const uint32_t t = i * 60'000;
        CHECK(p.poll(t, false).has_value());
        CHECK(p.valid());
        p.on_sent(t);
        p.on_result(false);
        CHECK(!p.poll(t + 59'999, false).has_value());
    }
    CHECK(!p.valid());
    CHECK(p.take_invalidated());
}

TEST(busy_attempt_is_not_counted) {
    BatteryPoll p;
    for (uint32_t t = 0; t < 1000; t += 10) {
        CHECK(p.poll(t, false).has_value());  // nothing recorded: offered again
    }
    CHECK(p.valid());
}
