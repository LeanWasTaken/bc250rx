#include "test_main.hpp"

#include <cstdint>

#include "core/idle_store.hpp"

using namespace bc250;

namespace {
constexpr IdleConfig kStored{0, 15};
constexpr IdleConfig kOther{5, 30};
}  // namespace

TEST(boot_with_a_record_or_without_one_is_not_dirty) {
    IdleStore with(kStored);
    CHECK(!with.pending());
    CHECK(with.config() == kStored);
    IdleStore none(std::nullopt);
    CHECK(!none.pending());
    CHECK(none.config() == (IdleConfig{}));
    CHECK(!none.should_write(1000000, true));
}

TEST(a_config_equal_to_the_persisted_record_does_not_dirty) {
    IdleStore s(kStored);
    s.set(kStored, 0);
    CHECK(!s.pending());
    CHECK(!s.should_write(100000, true));
}

TEST(an_explicit_default_with_no_record_dirties_once) {
    IdleStore s(std::nullopt);
    s.set(IdleConfig{0, 15}, 0);
    CHECK(s.pending());
    CHECK(s.should_write(3000, true));
    s.wrote(true, 3000);
    CHECK(!s.pending());
    s.set(IdleConfig{0, 15}, 4000);  // now equal to the persisted record
    CHECK(!s.pending());
}

TEST(a_change_waits_three_seconds_of_stability) {
    IdleStore s(kStored);
    s.set(kOther, 1000);
    CHECK(!s.should_write(3999, true));
    CHECK(s.should_write(4000, true));
}

TEST(a_set_during_the_wait_resets_the_stability_timer) {
    IdleStore s(kStored);
    s.set(kOther, 0);
    s.set(IdleConfig{7, 30}, 2500);
    CHECK(!s.should_write(5000, true));
    CHECK(s.should_write(5500, true));
    CHECK(s.config() == (IdleConfig{7, 30}));
}

TEST(a_write_is_blocked_while_not_quiet) {
    IdleStore s(kStored);
    s.set(kOther, 0);
    CHECK(!s.should_write(10000, false));
    CHECK(s.should_write(10000, true));
}

TEST(changed_twice_within_sixty_seconds_writes_only_the_latest_value_once) {
    IdleStore s(kStored);
    s.set(kOther, 0);
    CHECK(s.should_write(3000, true));
    s.wrote(true, 3000);                       // first write at t = 3 s
    s.set(IdleConfig{9, 45}, 13000);           // second change 10 s later
    CHECK(!s.should_write(13000 + 3000, true));  // stable but too soon after the write
    CHECK(!s.should_write(3000 + 60000 - 1, true));
    CHECK(s.should_write(3000 + 60000, true));
    s.wrote(true, 3000 + 60000);
    CHECK(!s.pending());
    CHECK(s.config() == (IdleConfig{9, 45}));
}

TEST(a_failed_write_is_retried_after_the_spacing) {
    IdleStore s(kStored);
    s.set(kOther, 0);
    s.wrote(false, 3000);
    CHECK(s.pending());
    CHECK(!s.should_write(3000 + 59999, true));
    CHECK(s.should_write(3000 + 60000, true));
}

TEST(the_first_attempt_is_not_held_back_by_the_spacing_rule) {
    IdleStore s(kStored);
    s.set(kOther, 0);
    CHECK(s.should_write(3000, true));  // never attempted: no 60 s wait
}

TEST(a_change_back_to_the_persisted_value_clears_the_pending_write) {
    IdleStore s(kStored);
    s.set(kOther, 0);
    CHECK(s.pending());
    s.set(kStored, 1000);
    CHECK(!s.pending());
    CHECK(!s.should_write(100000, true));
}

TEST(give_up_stops_retries_and_the_pending_flag) {
    IdleStore s(kStored);
    s.set(kOther, 0);
    s.give_up();
    CHECK(!s.pending());
    CHECK(!s.should_write(100000, true));
}

TEST(the_spacing_and_stability_compares_survive_the_clock_wrap) {
    IdleStore s(kStored);
    s.set(kOther, 0xfffffff0u);
    CHECK(!s.should_write(0xfffffff0u + 2999, true));
    CHECK(s.should_write(0xfffffff0u + 3000, true));
    s.wrote(true, 0xfffffff0u + 3000);
    s.set(IdleConfig{9, 45}, 0xfffffff0u + 4000);
    CHECK(!s.should_write(0xfffffff0u + 63000 - 1, true));
    CHECK(s.should_write(0xfffffff0u + 63000, true));
}

TEST(a_change_weeks_after_the_last_write_is_still_persisted) {
    // 0x90000000 ms is about 26.8 days: a signed elapsed time would be negative
    // and the setting would stay pending until the 49.7 day wrap.
    IdleStore s(kStored);
    s.set(kOther, 0);
    s.wrote(true, 3000);
    s.set(IdleConfig{9, 45}, 0x90000000u);
    CHECK(!s.should_write(0x90000000u + 2999, true));
    CHECK(s.should_write(0x90000000u + 3000, true));
}

TEST(a_set_stamped_slightly_ahead_of_the_poll_is_not_taken_for_old) {
    // The SET_IDLE handler stamps with board::now_ms(), a few ms after the
    // poll's time; the stability wait must not read that as 2^32 ms ago.
    IdleStore s(kStored);
    s.set(kOther, 1005);
    CHECK(!s.should_write(1000, true));
    CHECK(!s.should_write(4004, true));
    CHECK(s.should_write(4005, true));
}
