#include "test_main.hpp"

#include <cstdint>

#include "core/family.hpp"
#include "core/idle_policy.hpp"

using namespace bc250;

namespace {
constexpr uint32_t kMin = 60000;
}

TEST(never_expires_with_no_session_or_a_zero_timeout) {
    IdlePolicy p;
    p.set_timeouts(5, 5, 0);
    CHECK(!p.expired(100u * kMin));  // no session
    p.set_timeouts(0, 0, 0);
    p.start(Family::dualsense, 0);
    CHECK(!p.expired(1000u * kMin));
}

TEST(expires_at_the_boundary_of_the_active_familys_timeout) {
    IdlePolicy p;
    p.set_timeouts(3, 15, 0);
    p.start(Family::dualsense, 1000);
    CHECK(!p.expired(1000 + 15 * kMin - 1));
    CHECK(p.expired(1000 + 15 * kMin));
    CHECK(p.expired(1000 + 15 * kMin + 5));  // level-triggered
}

TEST(each_family_uses_its_own_timeout) {
    IdlePolicy p;
    p.set_timeouts(2, 30, 0);
    p.start(Family::xbox_series, 0);
    CHECK(p.expired(2 * kMin));
    p.start(Family::dualsense, 0);
    CHECK(!p.expired(2 * kMin));
    CHECK(p.expired(30 * kMin));
}

TEST(activity_restarts_the_timer) {
    IdlePolicy p;
    p.set_timeouts(0, 15, 0);
    p.start(Family::dualsense, 0);
    p.activity(10 * kMin);
    CHECK(!p.expired(24 * kMin));
    CHECK(p.expired(25 * kMin));
}

TEST(stop_ends_the_session) {
    IdlePolicy p;
    p.set_timeouts(0, 2, 0);
    p.start(Family::dualsense, 0);
    p.stop();
    CHECK(!p.expired(100 * kMin));
}

TEST(a_stamp_in_the_future_is_not_expired_and_the_32_bit_clock_wraps) {
    IdlePolicy p;
    p.set_timeouts(0, 2, 0);
    p.start(Family::dualsense, 500);
    CHECK(!p.expired(100));  // stamp is 400 ms ahead of now
    IdlePolicy w;
    w.set_timeouts(0, 2, 0);
    w.start(Family::dualsense, 0xfffffff0u);
    CHECK(!w.expired(0xfffffff0u + 2 * kMin - 1));
    CHECK(w.expired(0xfffffff0u + 2 * kMin));
}

TEST(set_timeouts_restarts_only_when_the_active_familys_value_changes) {
    IdlePolicy p;
    p.set_timeouts(0, 15, 0);
    p.start(Family::dualsense, 0);
    p.set_timeouts(0, 15, 10 * kMin);  // identical: no restart
    CHECK(p.expired(15 * kMin));
    p.set_timeouts(7, 15, 12 * kMin);  // other family changed: no restart
    CHECK(p.expired(15 * kMin));
    p.set_timeouts(7, 20, 12 * kMin);  // active family changed: restart at 12 min
    CHECK(!p.expired(31 * kMin));
    CHECK(p.expired(32 * kMin));
}

TEST(minutes_above_the_maximum_are_treated_as_off) {
    IdlePolicy p;
    p.set_timeouts(0, 721, 0);
    p.start(Family::dualsense, 0);
    CHECK(!p.expired(2000u * kMin));
    IdlePolicy q;
    q.set_timeouts(0, 65535, 0);
    q.start(Family::dualsense, 0);
    CHECK(!q.expired(0xffffffffu));
}

TEST(held_never_expires_even_past_two_to_the_31_ms) {
    IdlePolicy p;
    p.set_timeouts(0, 2, 0);
    p.start(Family::dualsense, 0);
    p.set_held(true, 1000);
    CHECK(!p.expired(2 * kMin));
    CHECK(!p.expired(0x7fffffffu));
    CHECK(!p.expired(0x90000000u));
}

TEST(releasing_a_hold_restarts_the_full_timeout) {
    IdlePolicy p;
    p.set_timeouts(0, 2, 0);
    p.start(Family::dualsense, 0);
    p.set_held(true, 0);
    p.set_held(false, 500 * kMin);
    CHECK(!p.expired(500 * kMin + 2 * kMin - 1));
    CHECK(p.expired(500 * kMin + 2 * kMin));
}

TEST(a_release_without_a_prior_hold_is_a_no_op) {
    IdlePolicy p;
    p.set_timeouts(0, 2, 0);
    p.start(Family::dualsense, 0);
    p.set_held(false, 1 * kMin);
    CHECK(p.expired(2 * kMin));
}

TEST(start_and_stop_clear_a_hold_without_counting_as_an_unplug) {
    IdlePolicy p;
    p.set_timeouts(2, 2, 0);
    p.start(Family::dualsense, 0);
    p.set_held(true, 0);
    p.stop();
    p.start(Family::xbox_series, 10 * kMin);
    CHECK(!p.expired(10 * kMin + 2 * kMin - 1));
    CHECK(p.expired(10 * kMin + 2 * kMin));
}

TEST(a_hold_set_while_no_session_is_ignored) {
    IdlePolicy p;
    p.set_timeouts(0, 2, 0);
    p.set_held(true, 0);
    p.start(Family::dualsense, 0);
    CHECK(p.expired(2 * kMin));
}
