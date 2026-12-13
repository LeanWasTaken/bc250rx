#include "test_main.hpp"

#include <vector>

#include "core/pairing_slots.hpp"

using namespace bc250;

namespace {

BtAddr addr(uint8_t last) { return BtAddr{0xc0, 0xff, 0xee, 0x00, 0x00, last}; }

PairingSlots full_slots() {
    PairingSlots s;
    for (uint8_t i = 1; i <= 4; ++i) {
        s.admit(addr(i), Family::xbox_series, i * 10);
    }
    return s;
}

}  // namespace

TEST(admit_into_empty_then_contains) {
    PairingSlots s;
    CHECK(!s.contains(addr(1)));
    CHECK(!s.admit(addr(1), Family::xbox_series, 5).has_value());
    CHECK(s.contains(addr(1)));
    CHECK_EQ(s.slots().size(), size_t{1});
    CHECK_EQ(s.slots()[0].last_used, uint32_t{5});
}

TEST(fifth_admit_evicts_smallest_last_used) {
    PairingSlots s = full_slots();
    auto evicted = s.admit(addr(5), Family::xbox_series, 100);
    CHECK(evicted.has_value() && *evicted == addr(1));
    CHECK(!s.contains(addr(1)));
    CHECK(s.contains(addr(5)));
    CHECK_EQ(s.slots().size(), PairingSlots::kMax);
}

TEST(touch_changes_the_eviction_victim) {
    PairingSlots s = full_slots();
    s.touch(addr(1), 90);
    auto evicted = s.admit(addr(5), Family::xbox_series, 100);
    CHECK(evicted.has_value() && *evicted == addr(2));
    CHECK(s.contains(addr(1)));
}

TEST(touch_of_unknown_address_is_ignored) {
    PairingSlots s = full_slots();
    s.touch(addr(9), 500);
    CHECK_EQ(s.slots().size(), PairingSlots::kMax);
    CHECK(!s.contains(addr(9)));
}

TEST(readmit_present_does_not_grow_or_evict) {
    PairingSlots s = full_slots();
    CHECK(!s.admit(addr(2), Family::xbox_series, 200).has_value());
    CHECK_EQ(s.slots().size(), PairingSlots::kMax);
    for (const Slot& slot : s.slots()) {
        if (slot.addr == addr(2)) {
            CHECK_EQ(slot.last_used, uint32_t{200});
        }
    }
}

TEST(remove_present_and_absent) {
    PairingSlots s = full_slots();
    CHECK(s.remove(addr(3)));
    CHECK(!s.contains(addr(3)));
    CHECK(!s.remove(addr(3)));
    CHECK_EQ(s.slots().size(), size_t{3});
}

TEST(next_counter_follows_largest_last_used) {
    PairingSlots s;
    CHECK_EQ(s.next_counter(), uint32_t{1});
    s = full_slots();
    CHECK_EQ(s.next_counter(), uint32_t{41});
}

TEST(serialize_round_trip_is_equal) {
    PairingSlots s = full_slots();
    s.touch(addr(2), 77);
    const std::vector<uint8_t> bytes = s.serialize();
    CHECK_EQ(bytes[0], uint8_t{0x01});
    CHECK_EQ(bytes[1], uint8_t{4});
    auto back = PairingSlots::deserialize(bytes);
    CHECK(back.has_value());
    CHECK(back->serialize() == bytes);
    CHECK_EQ(back->slots().size(), s.slots().size());
    for (size_t i = 0; i < s.slots().size(); ++i) {
        CHECK(back->slots()[i].addr == s.slots()[i].addr);
        CHECK(back->slots()[i].family == s.slots()[i].family);
        CHECK_EQ(back->slots()[i].last_used, s.slots()[i].last_used);
    }
}

TEST(empty_round_trip) {
    PairingSlots s;
    auto back = PairingSlots::deserialize(s.serialize());
    CHECK(back.has_value());
    CHECK_EQ(back->slots().size(), size_t{0});
}

TEST(deserialize_rejects_wrong_format_byte) {
    std::vector<uint8_t> bytes = full_slots().serialize();
    bytes[0] = 0x02;
    CHECK(!PairingSlots::deserialize(bytes).has_value());
}

TEST(deserialize_rejects_count_above_max) {
    std::vector<uint8_t> bytes = full_slots().serialize();
    bytes[1] = 5;
    bytes.resize(2 + 5 * (bytes.size() - 2) / 4, 0x01);
    CHECK(!PairingSlots::deserialize(bytes).has_value());
}

TEST(deserialize_rejects_truncated_and_trailing_bytes) {
    const std::vector<uint8_t> good = full_slots().serialize();
    std::vector<uint8_t> shorter(good.begin(), good.end() - 1);
    CHECK(!PairingSlots::deserialize(shorter).has_value());
    CHECK(!PairingSlots::deserialize(std::vector<uint8_t>{}).has_value());
    CHECK(!PairingSlots::deserialize(std::vector<uint8_t>{0x01}).has_value());
    std::vector<uint8_t> longer = good;
    longer.push_back(0);
    CHECK(!PairingSlots::deserialize(longer).has_value());
}

TEST(dualsense_slot_round_trips) {
    PairingSlots s;
    s.admit(addr(1), Family::xbox_series, 1);
    s.admit(addr(2), Family::dualsense, 2);
    const auto back = PairingSlots::deserialize(s.serialize());
    CHECK(back.has_value());
    CHECK(back->slots()[1].family == Family::dualsense);
}

TEST(deserialize_rejects_duplicates_and_unknown_family) {
    PairingSlots s;
    s.admit(addr(1), Family::xbox_series, 1);
    s.admit(addr(2), Family::xbox_series, 2);
    std::vector<uint8_t> dup = s.serialize();
    for (size_t i = 0; i < 6; ++i) {
        dup[2 + 11 + i] = dup[2 + i];
    }
    CHECK(!PairingSlots::deserialize(dup).has_value());
    std::vector<uint8_t> fam = s.serialize();
    fam[2 + 6] = 0x7f;
    CHECK(!PairingSlots::deserialize(fam).has_value());
    fam[2 + 6] = 0x00;  // Family::none is never stored
    CHECK(!PairingSlots::deserialize(fam).has_value());
}

TEST(stranger_rejected_with_window_closed) {
    PairingSlots s = full_slots();
    CHECK(!admit_discovery(addr(9), false, s));
}

TEST(bonded_accepted_with_window_closed) {
    PairingSlots s = full_slots();
    CHECK(admit_discovery(addr(3), false, s));
}

TEST(stranger_accepted_with_window_open) {
    PairingSlots s = full_slots();
    CHECK(admit_discovery(addr(9), true, s));
}

// The Pico W has one radio: a BLE scan or classic inquiry running beside a
// connected DualSense left its link one report per 30 ms scan window.
TEST(full_scan_only_while_idle_or_pairing) {
    CHECK(scan_mode(false, 0) == ScanMode::full);        // catch a remembered controller reconnecting
    CHECK(scan_mode(false, 1) == ScanMode::background);  // the connected controller gets the radio
    CHECK(scan_mode(true, 1) == ScanMode::full);         // pairing window: look for new controllers
    CHECK(scan_mode(true, 0) == ScanMode::full);
}

TEST(scan_switch_applies_the_first_mode_at_once) {
    ScanSwitch s;
    CHECK(s.poll(0, ScanMode::full) == std::optional<ScanMode>(ScanMode::full));
    s.done(ScanMode::full, 0, true);
    CHECK(!s.poll(1, ScanMode::full).has_value());
}

// BTstack refuses an inquiry start or stop while the previous inquiry command
// is still in flight, so changes are spaced by kMinGapMs.
TEST(scan_switch_spaces_changes) {
    ScanSwitch s;
    s.done(ScanMode::full, 1000, true);
    CHECK(!s.poll(1000 + ScanSwitch::kMinGapMs - 1, ScanMode::background).has_value());
    CHECK(s.poll(1000 + ScanSwitch::kMinGapMs, ScanMode::background) ==
          std::optional<ScanMode>(ScanMode::background));
}

TEST(scan_switch_retries_a_refused_change) {
    ScanSwitch s;
    s.done(ScanMode::background, 0, true);
    s.done(ScanMode::full, 500, false);  // inquiry start refused
    CHECK(!s.poll(500 + ScanSwitch::kMinGapMs - 1, ScanMode::full).has_value());
    CHECK(s.poll(500 + ScanSwitch::kMinGapMs, ScanMode::full) == std::optional<ScanMode>(ScanMode::full));
    s.done(ScanMode::full, 600, true);
    CHECK(!s.poll(10000, ScanMode::full).has_value());
}

TEST(supported_bluetooth_identities_map_to_families) {
    CHECK(family_for(0x045e, 0x0b13) == Family::xbox_series);
    CHECK(family_for(0x054c, 0x0ce6) == Family::dualsense);
    CHECK(family_for(0x045e, 0x0b12) == Family::none);  // the USB identity, never a Bluetooth peer
    CHECK(family_for(0x054c, 0x0b13) == Family::none);
    CHECK(family_for(0x054c, 0x0df2) == Family::none);  // DualSense Edge: not yet supported
}

TEST(identity_prefers_resolved_over_connection_address) {
    const BtAddr rpa{0x4a, 0x11, 0x22, 0x33, 0x44, 0x55};
    CHECK(select_identity(addr(7), rpa) == addr(7));
    CHECK(select_identity(std::nullopt, rpa) == rpa);
}

TEST(resolvable_private_address_has_top_bits_01) {
    CHECK(is_resolvable_private(BtAddr{0x40, 0, 0, 0, 0, 0}));
    CHECK(is_resolvable_private(BtAddr{0x7f, 0, 0, 0, 0, 0}));
    CHECK(!is_resolvable_private(BtAddr{0xc0, 0xff, 0xee, 0, 0, 1}));  // static random
    CHECK(!is_resolvable_private(BtAddr{0x00, 0, 0, 0, 0, 0}));
    CHECK(!is_resolvable_private(BtAddr{0x80, 0, 0, 0, 0, 0}));  // non-resolvable random
}

TEST(reconnect_hold_refuses_a_dropped_controller_for_its_duration) {
    ReconnectHold hold;
    CHECK(!hold.held(addr(1), 0));
    hold.hold(addr(1), 1000);
    CHECK(hold.held(addr(1), 1000));
    CHECK(hold.held(addr(1), 1000 + ReconnectHold::kHoldMs - 1));
    CHECK(!hold.held(addr(1), 1000 + ReconnectHold::kHoldMs));
    CHECK(!hold.held(addr(2), 1000));
}

TEST(reconnect_hold_survives_the_millisecond_counter_wrapping) {
    ReconnectHold hold;
    const uint32_t start = 0xffffffffu - 10;
    hold.hold(addr(1), start);
    CHECK(hold.held(addr(1), start + 100));  // wrapped past zero
    CHECK(!hold.held(addr(1), start + ReconnectHold::kHoldMs));
}

TEST(reconnect_hold_keeps_several_and_renews_one) {
    ReconnectHold hold;
    hold.hold(addr(1), 0);
    hold.hold(addr(2), 10);
    CHECK(hold.held(addr(1), 20));
    CHECK(hold.held(addr(2), 20));
    hold.hold(addr(1), 5000);  // dropped again: the hold starts over
    CHECK(hold.held(addr(1), 5000 + ReconnectHold::kHoldMs - 1));
    CHECK(!hold.held(addr(2), 10 + ReconnectHold::kHoldMs));
}

TEST(reconnect_hold_replaces_the_oldest_when_full) {
    ReconnectHold hold;
    for (uint8_t i = 0; i < ReconnectHold::kCapacity; ++i) {
        hold.hold(addr(i), i);
    }
    hold.hold(addr(99), 100);
    CHECK(!hold.held(addr(0), 100));
    CHECK(hold.held(addr(1), 100));
    CHECK(hold.held(addr(99), 100));
}

TEST(reconnect_hold_takes_a_per_entry_duration) {
    ReconnectHold hold;
    hold.hold(addr(1), 1000, 20000);
    CHECK(hold.held(addr(1), 1000 + 20000 - 1));
    CHECK(!hold.held(addr(1), 1000 + 20000));
    hold.hold(addr(2), 1000);  // the default stays the takeover hold
    CHECK(hold.held(addr(2), 1000 + ReconnectHold::kHoldMs - 1));
    CHECK(!hold.held(addr(2), 1000 + ReconnectHold::kHoldMs));
}

TEST(reconnect_hold_keeps_the_longer_remaining_time) {
    ReconnectHold hold;
    hold.hold(addr(1), 0, 60000);
    hold.hold(addr(1), 10000, 20000);  // 50 s left beats a fresh 20 s
    CHECK(hold.held(addr(1), 59999));
    CHECK(!hold.held(addr(1), 60000));
    ReconnectHold other;
    other.hold(addr(1), 0, 20000);
    other.hold(addr(1), 10000, 60000);  // the fresh 60 s is longer
    CHECK(other.held(addr(1), 69999));
    CHECK(!other.held(addr(1), 70000));
}

TEST(reconnect_hold_replaces_an_expired_entry_with_a_shorter_one) {
    ReconnectHold hold;
    hold.hold(addr(1), 0, 60000);
    hold.hold(addr(1), 100000, 20000);  // the old hold ended long ago
    CHECK(hold.held(addr(1), 100000 + 19999));
    CHECK(!hold.held(addr(1), 100000 + 20000));
}

TEST(reconnect_hold_prune_stops_an_old_entry_aliasing_after_the_counter_wraps) {
    ReconnectHold hold;
    hold.hold(addr(1), 5000, 20000);
    CHECK(!hold.held(addr(1), 30000));
    // 2^32 ms later the counter shows 5000 again: an entry that was never
    // pruned would read as held once more.
    hold.prune(30000);
    CHECK(!hold.held(addr(1), 5000));
    hold.hold(addr(2), 5000, 20000);
    hold.prune(10000);  // still active: kept
    CHECK(hold.held(addr(2), 10000));
}

TEST(reconnect_hold_prune_frees_a_slot_for_a_new_address) {
    ReconnectHold hold;
    for (uint8_t i = 0; i < ReconnectHold::kCapacity; ++i) {
        hold.hold(addr(i), 0, 1000 * (i + 1));
    }
    hold.prune(2500);  // addr 0 and 1 have ended
    hold.hold(addr(50), 2500, 20000);
    CHECK(hold.held(addr(50), 2500));
    CHECK(hold.held(addr(2), 2500));
    CHECK(hold.held(addr(3), 2500));
}

TEST(reconnect_hold_full_table_evicts_expired_first_then_least_remaining) {
    ReconnectHold hold;
    hold.hold(addr(0), 0, 5000);
    hold.hold(addr(1), 0, 60000);
    hold.hold(addr(2), 0, 30000);
    hold.hold(addr(3), 0, 60000);
    hold.hold(addr(9), 10000, 40000);  // addr 0 expired at 5000: evicted first
    CHECK(!hold.held(addr(0), 10000));
    CHECK(hold.held(addr(1), 10000));
    CHECK(hold.held(addr(2), 10000));
    CHECK(hold.held(addr(3), 10000));
    hold.hold(addr(8), 10000, 20000);  // none expired: addr 2 has the least left
    CHECK(!hold.held(addr(2), 10000));
    CHECK(hold.held(addr(1), 10000));
    CHECK(hold.held(addr(3), 10000));
    CHECK(hold.held(addr(9), 10000));
    CHECK(hold.held(addr(8), 10000));
}

TEST(reconnect_hold_full_table_ties_evict_the_lowest_index) {
    ReconnectHold hold;
    for (uint8_t i = 0; i < ReconnectHold::kCapacity; ++i) {
        hold.hold(addr(i), 0, 60000);
    }
    hold.hold(addr(9), 1000, 60000);
    CHECK(!hold.held(addr(0), 1000));
    CHECK(hold.held(addr(1), 1000));
    CHECK(hold.held(addr(9), 1000));
}

TEST(idle_hold_and_return_window_constants) {
    CHECK_EQ(kIdleHoldMs, uint32_t{20000});
    CHECK_EQ(kReturnWindowMs, uint32_t{60000});
    CHECK_EQ(ReconnectHold::kHoldMs, uint32_t{60000});
}
