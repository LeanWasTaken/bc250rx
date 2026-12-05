#include "test_main.hpp"

#include "usb/identity_switch.hpp"

using namespace bc250;
using namespace bc250::usb;
using Action = IdentitySwitch::Action;

TEST(same_family_request_does_nothing) {
    IdentitySwitch s(Family::xbox_series);
    s.request(Family::xbox_series, 0);
    CHECK(!s.switching());
    CHECK(s.poll(1000, true) == Action::none);
}

TEST(switch_waits_for_drain_then_detaches_then_connects) {
    IdentitySwitch s(Family::xbox_series);
    s.request(Family::dualsense, 1000);
    CHECK(s.switching());
    CHECK(s.poll(1010, false) == Action::none);
    CHECK(s.poll(1020, true) == Action::disconnect);
    CHECK(s.presented() == Family::xbox_series);
    CHECK(s.poll(1020 + IdentitySwitch::kDetachMs - 1, true) == Action::none);
    CHECK(s.poll(1020 + IdentitySwitch::kDetachMs, true) == Action::connect);
    CHECK(s.presented() == Family::dualsense);
    CHECK(!s.switching());
}

// A host that stopped reading must not hold the receiver on the old identity.
TEST(drain_wait_is_bounded) {
    IdentitySwitch s(Family::xbox_series);
    s.request(Family::dualsense, 0);
    CHECK(s.poll(IdentitySwitch::kDrainMaxMs - 1, false) == Action::none);
    CHECK(s.poll(IdentitySwitch::kDrainMaxMs, false) == Action::disconnect);
}

TEST(returning_before_disconnect_cancels) {
    IdentitySwitch s(Family::xbox_series);
    s.request(Family::dualsense, 0);
    s.request(Family::xbox_series, 5);
    CHECK(!s.switching());
    CHECK(s.poll(500, true) == Action::none);
}

TEST(request_while_detached_changes_the_target) {
    IdentitySwitch s(Family::dualsense);
    s.request(Family::xbox_series, 0);
    CHECK(s.poll(0, true) == Action::disconnect);
    s.request(Family::dualsense, 10);
    CHECK(s.poll(IdentitySwitch::kDetachMs, true) == Action::connect);
    CHECK(s.presented() == Family::dualsense);
}

TEST(none_is_never_a_target) {
    IdentitySwitch s(Family::dualsense);
    s.request(Family::none, 0);
    CHECK(!s.switching());
}

TEST(timing_survives_millisecond_wrap) {
    IdentitySwitch s(Family::xbox_series);
    s.request(Family::dualsense, 0xfffffff0u);
    CHECK(s.poll(0xfffffff8u, false) == Action::none);
    CHECK(s.poll(0x00000060u, false) == Action::disconnect);
}

// Another DualSense: same family, but the host must probe it again.
TEST(forced_request_reenumerates_into_the_same_family) {
    IdentitySwitch s(Family::dualsense);
    s.request(Family::dualsense, 0, true);
    CHECK(s.switching());
    CHECK(s.poll(0, true) == Action::disconnect);
    CHECK(s.poll(IdentitySwitch::kDetachMs, true) == Action::connect);
    CHECK(s.presented() == Family::dualsense);
    CHECK(!s.switching());
}

TEST(forced_request_is_not_cancelled_by_a_plain_one) {
    IdentitySwitch s(Family::dualsense);
    s.request(Family::dualsense, 0, true);
    s.request(Family::dualsense, 1);
    CHECK(s.switching());
}
