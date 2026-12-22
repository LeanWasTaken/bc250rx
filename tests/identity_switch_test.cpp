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

TEST(management_only_between_controller_sessions) {
    for (Family family : {Family::xbox_series, Family::dualsense}) {
        IdentitySwitch s;
        CHECK(s.presented() == Family::none);
        CHECK(s.poll(0, true) == Action::none);
        s.request(family, 10);
        CHECK(s.poll(10, true) == Action::disconnect);
        CHECK(s.poll(210, true) == Action::connect);
        CHECK(s.presented() == family);
        s.request(Family::none, 300);
        CHECK(s.poll(300, false) == Action::none);
        s.request(Family::none, 350);
        CHECK(s.poll(400, false) == Action::disconnect);
        CHECK(s.poll(600, true) == Action::connect);
        CHECK(s.presented() == Family::none);
        CHECK(!s.switching());
    }
}

TEST(link_lost_during_detach_returns_to_management_only) {
    IdentitySwitch s(Family::none);
    s.request(Family::dualsense, 0);
    CHECK(s.poll(0, true) == Action::disconnect);
    s.request(Family::none, 10);
    CHECK(s.poll(IdentitySwitch::kDetachMs, true) == Action::connect);
    CHECK(s.presented() == Family::none);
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

TEST(bus_reset_fence_starts_clear) {
    BusResetFence f;
    CHECK(f.clear());
}

// The reset interrupt has wiped the endpoints; sends wait until a tud_task
// that started after it has handled the queued reset.
TEST(bus_reset_fence_holds_sends_until_the_reset_is_processed) {
    BusResetFence f;
    const uint32_t before = f.raised();
    f.reset_raised();
    CHECK(!f.clear());
    f.processed(before);  // that tud_task began before the reset
    CHECK(!f.clear());
    const uint32_t seen = f.raised();
    f.processed(seen);
    CHECK(f.clear());
}

TEST(bus_reset_during_tud_task_keeps_the_fence_closed) {
    BusResetFence f;
    const uint32_t seen = f.raised();
    f.reset_raised();
    f.reset_raised();
    f.processed(seen);
    CHECK(!f.clear());
    f.processed(f.raised());
    CHECK(f.clear());
}

// The stack is shut down outside the poll (tud_deinit cannot run in interrupt
// context); presenting and re-initialising before it is down would skip the
// re-enumeration, so the connect waits for it as well as for kDetachMs.
TEST(connect_waits_until_the_usb_stack_is_down) {
    IdentitySwitch s(Family::xbox_series);
    s.request(Family::dualsense, 0);
    CHECK(s.poll(0, true, false) == Action::disconnect);
    CHECK(s.poll(IdentitySwitch::kDetachMs + 50, true, false) == Action::none);
    CHECK(s.presented() == Family::xbox_series);
    CHECK(s.poll(IdentitySwitch::kDetachMs + 60, true, true) == Action::connect);
    CHECK(s.presented() == Family::dualsense);
}

TEST(reconnect_during_neutral_drain_still_removes_the_old_gamepad) {
    IdentitySwitch s(Family::xbox_series);
    s.request(Family::none, 0);
    CHECK(s.poll(1, false) == Action::none);
    s.request(Family::xbox_series, 2);
    CHECK(s.poll(3, true) == Action::disconnect);
    CHECK(s.poll(3 + IdentitySwitch::kDetachMs, true) == Action::connect);
    CHECK(s.presented() == Family::xbox_series);
}
