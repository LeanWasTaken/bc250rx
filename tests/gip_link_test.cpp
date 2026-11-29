#include "test_main.hpp"

#include <vector>

#include "usb/gip_link.hpp"

using namespace bc250::usb;

namespace {

bool is_keepalive(const GipLink::Packet& p) {
    return p.len == 8 && p.data[0] == 0x03 && p.data[1] == 0x20 && p.data[3] == 0x04 && p.data[4] == 0x8b &&
           p.data[5] == 0x01 && p.data[6] == 0x00 && p.data[7] == 0x00;
}

// Polls and confirms immediately, as a successful gip_send would.
std::optional<GipLink::Packet> poll_send(GipLink& l, uint32_t now, bool mounted = true) {
    auto p = l.poll(now, mounted);
    if (p) {
        l.sent(now);
    }
    return p;
}

}  // namespace

TEST(nothing_sent_while_unmounted) {
    GipLink l;
    for (uint32_t t = 0; t < 5000; t += 100) {
        CHECK(!l.poll(t, false).has_value());
    }
}

TEST(first_keepalive_is_one_second_after_mount_and_never_a_neutral) {
    GipLink l;
    CHECK(!l.poll(100, true).has_value());  // mount seen at 100
    CHECK(!l.poll(1099, true).has_value());
    auto k = poll_send(l, 1100);
    CHECK(k.has_value() && is_keepalive(*k));
    CHECK(!l.poll(2099, true).has_value());
    CHECK(poll_send(l, 2100).has_value());
    CHECK(!l.poll(3099, true).has_value());
    CHECK(poll_send(l, 3100).has_value());
}

TEST(keepalive_sequence_advances_per_sent_packet) {
    GipLink l;
    l.poll(0, true);
    auto a = poll_send(l, 1000);
    auto b = poll_send(l, 2000);
    CHECK(a.has_value() && b.has_value());
    if (a && b) {
        CHECK_EQ(b->data[2], static_cast<uint8_t>(a->data[2] + 1));
    }
}

TEST(busy_send_retries_without_advancing_sequence) {
    GipLink l;
    l.poll(0, true);
    auto first = l.poll(1000, true);  // endpoint busy: never confirmed
    CHECK(first.has_value() && is_keepalive(*first));
    auto retry = l.poll(1001, true);
    CHECK(retry.has_value() && is_keepalive(*retry));
    if (first && retry) {
        CHECK_EQ(first->data[2], retry->data[2]);
    }
    l.sent(1001);
    CHECK(!l.poll(2000, true).has_value());
    auto k = l.poll(2001, true);
    CHECK(k.has_value() && retry && k->data[2] == static_cast<uint8_t>(retry->data[2] + 1));
}

TEST(keepalive_interval_restarts_after_unmount_and_remount) {
    GipLink l;
    l.poll(0, true);
    poll_send(l, 1000);
    CHECK(!l.poll(1500, false).has_value());
    CHECK(!l.poll(1600, true).has_value());  // remount seen at 1600
    CHECK(!l.poll(2599, true).has_value());
    CHECK(poll_send(l, 2600).has_value());
}

TEST(keepalive_interval_restarts_after_reset) {
    GipLink l;
    l.poll(0, true);
    poll_send(l, 1000);
    l.reset();
    CHECK(!l.poll(1200, true).has_value());
    CHECK(!l.poll(2199, true).has_value());
    CHECK(poll_send(l, 2200).has_value());
}

TEST(clock_wraparound_keeps_one_second_spacing) {
    GipLink l;
    const uint32_t start = 0xfffffe00u;  // 512 ms before the 32-bit wrap
    l.poll(start, true);
    CHECK(!l.poll(start + 999, true).has_value());
    auto k = poll_send(l, start + 1000);  // wraps to 488
    CHECK(k.has_value() && is_keepalive(*k));
    CHECK(!l.poll(start + 1999, true).has_value());
    CHECK(poll_send(l, start + 2000).has_value());
}
