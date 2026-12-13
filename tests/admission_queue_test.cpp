#include "test_main.hpp"

#include <string>
#include <vector>

#include "core/admission_queue.hpp"

using namespace bc250;

namespace {

BtAddr addr(uint8_t last) { return BtAddr{0xc0, 0xff, 0xee, 0x00, 0x00, last}; }

PairingSlots full_slots() {
    PairingSlots s;
    for (uint8_t i = 1; i <= 4; ++i) {
        s.admit(addr(i), Family::xbox_series, i);
    }
    return s;
}

// Records what the platform was asked to do, in order.
struct Effects {
    std::vector<std::string> log;
    bool save_ok = true;
    PairingSlots saved;
    const PairingSlots* live = nullptr;
    bool live_had_peer_at_save = false;
    BtAddr watch{};

    auto save() {
        return [this](const PairingSlots& staged) {
            log.push_back("save");
            if (live != nullptr) {
                live_had_peer_at_save = live->contains(watch);
            }
            if (save_ok) {
                saved = staged;
            }
            return save_ok;
        };
    }
    auto forget() {
        return [this](const BtAddr& a) { log.push_back("forget " + std::to_string(a[5])); };
    }
};

}  // namespace

TEST(a_new_controller_is_admitted_and_the_oldest_bond_deleted_after_the_save) {
    PairingSlots slots = full_slots();
    uint32_t counter = 10;
    AdmissionQueue q;
    CHECK(q.admit(addr(9), Family::dualsense) == AdmissionQueue::Queued::ok);
    Effects fx;
    fx.live = &slots;
    fx.watch = addr(9);
    const auto r = q.process(slots, counter, fx.save(), fx.forget());
    CHECK(r.admitted);
    CHECK_EQ(r.refused_count, size_t{0});
    CHECK(slots.contains(addr(9)));
    CHECK(!slots.contains(addr(1)));  // lowest counter evicted
    CHECK(fx.saved.serialize() == slots.serialize());
    CHECK(!fx.live_had_peer_at_save);  // not exposed before it was durable
    CHECK(fx.log == (std::vector<std::string>{"save", "forget 1"}));
}

TEST(a_failed_save_keeps_the_old_table_and_the_evicted_bond) {
    PairingSlots slots = full_slots();
    const std::vector<uint8_t> before = slots.serialize();
    uint32_t counter = 10;
    AdmissionQueue q;
    CHECK(q.admit(addr(9), Family::xbox_series) == AdmissionQueue::Queued::ok);
    Effects fx;
    fx.save_ok = false;
    const auto r = q.process(slots, counter, fx.save(), fx.forget());
    CHECK(!r.admitted);
    CHECK_EQ(r.refused_count, size_t{1});
    CHECK(r.refused[0] == addr(9));
    CHECK(slots.serialize() == before);
    // Only the new controller's bond goes; the four stored ones stay usable.
    CHECK(fx.log == (std::vector<std::string>{"save", "forget 9"}));
    // A reload from storage (the unchanged table) still knows all four.
    const auto reloaded = PairingSlots::deserialize(before);
    CHECK(reloaded.has_value());
    for (uint8_t i = 1; i <= 4; ++i) {
        CHECK(reloaded->contains(addr(i)));
    }
}

TEST(only_one_new_controller_per_window_while_it_waits) {
    PairingSlots slots;
    uint32_t counter = 1;
    AdmissionQueue q;
    CHECK(!q.reserved());
    CHECK(q.admit(addr(7), Family::xbox_series) == AdmissionQueue::Queued::ok);
    CHECK(q.reserved());
    CHECK(q.admit(addr(8), Family::dualsense) == AdmissionQueue::Queued::window_taken);
    // The same controller reporting ready twice is not a second device.
    CHECK(q.admit(addr(7), Family::xbox_series) == AdmissionQueue::Queued::ok);
    Effects fx;
    const auto r = q.process(slots, counter, fx.save(), fx.forget());
    CHECK(r.admitted);
    CHECK(slots.contains(addr(7)));
    CHECK(!slots.contains(addr(8)));
    CHECK_EQ(slots.slots().size(), size_t{1});
    CHECK(!q.reserved());
}

TEST(a_known_reconnect_is_not_blocked_by_the_reservation) {
    PairingSlots slots = full_slots();
    uint32_t counter = 10;
    AdmissionQueue q;
    CHECK(q.admit(addr(9), Family::xbox_series) == AdmissionQueue::Queued::ok);
    CHECK(q.touch(addr(2)) == AdmissionQueue::Queued::ok);
    Effects fx;
    const auto r = q.process(slots, counter, fx.save(), fx.forget());
    CHECK(r.admitted);
    CHECK(slots.contains(addr(2)));
    CHECK(slots.contains(addr(9)));
    CHECK(!slots.contains(addr(1)));
}

TEST(a_touch_is_only_kept_when_it_was_saved) {
    PairingSlots slots = full_slots();
    const std::vector<uint8_t> before = slots.serialize();
    uint32_t counter = 10;
    AdmissionQueue q;
    CHECK(q.touch(addr(1)) == AdmissionQueue::Queued::ok);
    Effects fx;
    fx.save_ok = false;
    const auto r = q.process(slots, counter, fx.save(), fx.forget());
    CHECK(!r.admitted);
    CHECK_EQ(r.refused_count, size_t{0});  // a known controller is never dropped for this
    CHECK(slots.serialize() == before);
    CHECK(fx.log == (std::vector<std::string>{"save"}));
}

TEST(forget_entries_delete_the_bond_without_touching_the_table) {
    PairingSlots slots = full_slots();
    const std::vector<uint8_t> before = slots.serialize();
    uint32_t counter = 10;
    AdmissionQueue q;
    CHECK(q.forget(addr(42)) == AdmissionQueue::Queued::ok);
    Effects fx;
    q.process(slots, counter, fx.save(), fx.forget());
    CHECK(slots.serialize() == before);
    CHECK(fx.log == (std::vector<std::string>{"forget 42"}));
}

TEST(a_full_queue_is_reported) {
    AdmissionQueue q;
    for (uint8_t i = 0; i < AdmissionQueue::kCapacity; ++i) {
        CHECK(q.forget(addr(i)) == AdmissionQueue::Queued::ok);
    }
    CHECK(q.forget(addr(99)) == AdmissionQueue::Queued::full);
    CHECK(q.touch(addr(98)) == AdmissionQueue::Queued::full);
    CHECK(q.admit(addr(97), Family::xbox_series) == AdmissionQueue::Queued::full);
    CHECK(!q.reserved());
}

TEST(processing_empties_the_queue) {
    PairingSlots slots;
    uint32_t counter = 1;
    AdmissionQueue q;
    q.admit(addr(5), Family::xbox_series);
    Effects fx;
    q.process(slots, counter, fx.save(), fx.forget());
    Effects again;
    const auto r = q.process(slots, counter, again.save(), again.forget());
    CHECK(!r.admitted);
    CHECK(again.log.empty());
    // The next window may admit a new controller again.
    CHECK(q.admit(addr(6), Family::xbox_series) == AdmissionQueue::Queued::ok);
}
