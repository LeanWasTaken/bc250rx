#include "test_main.hpp"

#include "core/bootsel_timer.hpp"

using bc250::BootselTimer;

TEST(idle_timer_is_never_due) {
    BootselTimer t;
    CHECK(!t.pending());
    CHECK(!t.due(1000000, true));
}

TEST(reboots_grace_after_the_ack_is_queued) {
    BootselTimer t;
    t.request(1000);
    CHECK(t.pending());
    CHECK(!t.due(1000, true));
    CHECK(!t.due(1049, true));
    CHECK(t.due(1050, true));
}

// The grace counts from when the ack left, not from the request: a late ack
// must still get the full window before the device disappears.
TEST(late_ack_still_gets_the_full_grace) {
    BootselTimer t;
    t.request(1000);
    CHECK(!t.due(1100, false));
    CHECK(!t.due(1300, true));
    CHECK(!t.due(1349, true));
    CHECK(t.due(1350, true));
}

TEST(reboots_at_the_cap_when_the_ack_never_leaves) {
    BootselTimer t;
    t.request(1000);
    CHECK(!t.due(1499, false));
    CHECK(t.due(1500, false));
}

TEST(cap_wins_over_a_grace_started_late) {
    BootselTimer t;
    t.request(1000);
    CHECK(!t.due(1480, true));
    CHECK(t.due(1500, true));
}

TEST(repeat_request_does_not_restart_the_clock) {
    BootselTimer t;
    t.request(1000);
    t.request(1400);
    CHECK(t.due(1500, false));
}

TEST(survives_millisecond_wrap) {
    BootselTimer t;
    t.request(0xffffffe0u);
    CHECK(!t.due(0xfffffff0u, true));
    CHECK(t.due(0x00000030u, true));
}
