#include "test_main.hpp"

#include "core/info_reader_guard.hpp"

using namespace bc250;

TEST(fresh_guard_needs_no_reset) {
    InfoReaderGuard g;
    CHECK(!g.needs_reset());
    CHECK_EQ(g.resets(), uint16_t{0});
    CHECK_EQ(g.refused(), uint16_t{0});
}

TEST(completed_query_frees_the_reader) {
    InfoReaderGuard g;
    g.on_query(0x40, true);
    g.on_done(0x40);
    g.on_disconnect(0x40);
    CHECK(!g.needs_reset());
}

// The bug: the link drops while the query is queued or running and BTstack
// never finishes it, so the reader stays held by a dead connection.
TEST(owner_lost_mid_query_needs_reset) {
    InfoReaderGuard g;
    g.on_query(0x40, true);
    g.on_disconnect(0x40);
    CHECK(g.needs_reset());
    g.on_reset();
    CHECK(!g.needs_reset());
    CHECK_EQ(g.resets(), uint16_t{1});
}

// GATT may report the aborted query after our disconnect handler ran; BTstack
// then finalizes the reader itself.
TEST(done_after_disconnect_frees_the_reader) {
    InfoReaderGuard g;
    g.on_query(0x40, true);
    g.on_disconnect(0x40);
    g.on_done(0x40);
    CHECK(!g.needs_reset());
}

TEST(other_connections_do_not_affect_the_owner) {
    InfoReaderGuard g;
    g.on_query(0x40, true);
    g.on_disconnect(0x41);
    g.on_done(0x41);
    CHECK(!g.needs_reset());
    g.on_disconnect(0x40);
    CHECK(g.needs_reset());
}

// The controller may hand the next connection the same handle, so a live
// handle does not prove the owner is still connected.
TEST(reused_handle_still_needs_reset) {
    InfoReaderGuard g;
    g.on_query(0x40, true);
    g.on_disconnect(0x40);
    // New connection with handle 0x40 arrives; nothing clears the stale owner.
    CHECK(g.needs_reset());
}

TEST(refused_query_is_counted_and_keeps_owner) {
    InfoReaderGuard g;
    g.on_query(0x40, true);
    g.on_query(0x41, false);
    CHECK_EQ(g.refused(), uint16_t{1});
    g.on_disconnect(0x41);
    CHECK(!g.needs_reset());
    g.on_disconnect(0x40);
    CHECK(g.needs_reset());
}

TEST(new_owner_after_reset) {
    InfoReaderGuard g;
    g.on_query(0x40, true);
    g.on_disconnect(0x40);
    g.on_reset();
    g.on_query(0x40, true);
    CHECK(!g.needs_reset());
    g.on_done(0x40);
    g.on_disconnect(0x40);
    CHECK(!g.needs_reset());
}

TEST(counters_saturate) {
    InfoReaderGuard g;
    for (uint32_t i = 0; i < 70000; ++i) {
        g.on_query(1, false);
        g.on_reset();
    }
    CHECK_EQ(g.refused(), uint16_t{0xffff});
    CHECK_EQ(g.resets(), uint16_t{0xffff});
}
