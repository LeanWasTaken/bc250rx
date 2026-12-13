#include "test_main.hpp"

#include <array>
#include <cstdint>
#include <vector>

#include "core/idle_activity.hpp"
#include "sony/ds5_translate.hpp"
#include "xbox/gip_translate.hpp"

using namespace bc250;

namespace {

// Raw Xbox BLE input report 0x01 (no translator produces one, so it is built
// by hand): sticks [1..8], triggers [9..12], hat [13], buttons [14] [15],
// Share [16] on the 17-byte form.
struct XReport {
    std::array<uint8_t, 17> b{};
    size_t len = 16;
    XReport() { b[0] = 0x01; b[13] = 0; }
    XReport& stick(int axis, uint16_t v) {
        b[1 + axis * 2] = static_cast<uint8_t>(v & 0xff);
        b[2 + axis * 2] = static_cast<uint8_t>(v >> 8);
        return *this;
    }
    XReport& trig(int i, uint16_t v) {
        b[9 + i * 2] = static_cast<uint8_t>(v & 0xff);
        b[10 + i * 2] = static_cast<uint8_t>(v >> 8);
        return *this;
    }
    XReport& share(uint8_t v) { len = 17; b[16] = v; return *this; }
    std::span<const uint8_t> span() const { return {b.data(), len}; }
};

constexpr uint32_t kSec = 1000;

using Ds = std::array<uint8_t, 64>;
Ds ds_neutral() { return sony::usb_neutral_input(0x00); }

}  // namespace

TEST(xbox_first_report_is_the_anchor_not_activity) {
    ActivityDetector d;
    XReport r;
    CHECK(!d.on_xbox(r.span(), 0));
}

TEST(xbox_button_press_is_activity) {
    ActivityDetector d;
    XReport r;
    d.on_xbox(r.span(), 0);
    r.b[14] = 0x01;  // A
    CHECK(d.on_xbox(r.span(), 6 * kSec));
}

TEST(xbox_trigger_threshold_is_82_of_1023) {
    ActivityDetector d;
    XReport r;
    d.on_xbox(r.span(), 0);
    CHECK(!d.on_xbox(XReport().trig(0, 81).span(), 1 * kSec));
    ActivityDetector e;
    e.on_xbox(r.span(), 0);
    CHECK(e.on_xbox(XReport().trig(0, 82).span(), 1 * kSec));
}

TEST(xbox_trigger_is_compared_after_clamping_to_1023) {
    ActivityDetector d;
    d.on_xbox(XReport().trig(0, 1023).span(), 0);
    // 1023 -> 1500 is the same clamped value the host sees.
    CHECK(!d.on_xbox(XReport().trig(0, 1500).span(), 1 * kSec));
}

TEST(xbox_stick_threshold_is_5243_of_65535) {
    ActivityDetector d;
    d.on_xbox(XReport().stick(0, 32768).span(), 0);
    CHECK(!d.on_xbox(XReport().stick(0, 32768 + 5242).span(), 1 * kSec));
    ActivityDetector e;
    e.on_xbox(XReport().stick(0, 32768).span(), 0);
    CHECK(e.on_xbox(XReport().stick(0, 32768 + 5243).span(), 1 * kSec));
}

TEST(xbox_any_single_axis_counts_each_stick_axis) {
    for (int axis = 0; axis < 4; ++axis) {
        ActivityDetector d;
        d.on_xbox(XReport().span(), 0);
        CHECK(d.on_xbox(XReport().stick(axis, 6000).span(), 1 * kSec));
    }
}

TEST(xbox_hat_and_each_button_bit_are_activity) {
    ActivityDetector d;
    d.on_xbox(XReport().span(), 0);
    XReport hat;
    hat.b[13] = 1;
    CHECK(d.on_xbox(hat.span(), 1 * kSec));
    for (uint8_t bit : {0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80}) {
        ActivityDetector e;
        e.on_xbox(XReport().span(), 0);
        XReport r;
        r.b[14] = bit;
        CHECK(e.on_xbox(r.span(), 1 * kSec));
    }
}

TEST(xbox_button_byte_15_ignores_the_guide_bit_but_counts_the_others) {
    // Bits the translator ignores (0x01 0x02 0x80) still count as input.
    for (uint8_t bit : {0x01, 0x02, 0x04, 0x08, 0x20, 0x40, 0x80}) {
        ActivityDetector d;
        d.on_xbox(XReport().span(), 0);
        XReport r;
        r.b[15] = bit;
        CHECK(d.on_xbox(r.span(), 1 * kSec));
    }
}

TEST(xbox_share_byte_is_activity_and_16_17_byte_switching_is_not) {
    ActivityDetector d;
    d.on_xbox(XReport().span(), 0);
    CHECK(!d.on_xbox(XReport().share(0).span(), 1 * kSec));  // 16 -> 17 bytes, same state
    CHECK(!d.on_xbox(XReport().span(), 2 * kSec));           // and back
    CHECK(d.on_xbox(XReport().share(1).span(), 3 * kSec));
}

TEST(xbox_guide_baseline_then_edge_in_either_report_counts_once) {
    ActivityDetector d;
    const uint8_t up[2] = {0x02, 0x00};
    const uint8_t down[2] = {0x02, 0x01};
    CHECK(!d.on_xbox(up, 0));  // first Guide-only report: baseline only
    CHECK(d.on_xbox(down, 1 * kSec));
    // The same edge delivered again in report 0x01 is not a second activity.
    XReport r;
    r.b[15] = 0x10;
    CHECK(!d.on_xbox(r.span(), 1 * kSec));
    CHECK(d.on_xbox(up, 2 * kSec));
}

TEST(xbox_guide_in_report_01_after_baseline_is_an_edge) {
    ActivityDetector d;
    d.on_xbox(XReport().span(), 0);
    XReport r;
    r.b[15] = 0x10;
    CHECK(d.on_xbox(r.span(), 1 * kSec));
}

TEST(xbox_wrong_id_or_length_is_ignored) {
    ActivityDetector d;
    d.on_xbox(XReport().span(), 0);
    const uint8_t short_report[10] = {0x01};
    CHECK(!d.on_xbox(short_report, 1 * kSec));
    std::array<uint8_t, 18> long_report{};
    long_report[0] = 0x01;
    CHECK(!d.on_xbox(long_report, 1 * kSec));
    XReport r;
    r.b[0] = 0x07;
    r.b[14] = 0xff;
    CHECK(!d.on_xbox(r.span(), 1 * kSec));
    CHECK(!d.on_xbox({}, 1 * kSec));
}

TEST(held_input_is_one_activity_then_idle) {
    ActivityDetector d;
    d.on_xbox(XReport().span(), 0);
    XReport held;
    held.b[14] = 0x01;
    held.trig(0, 900);
    held.stick(0, 60000);
    int activities = 0;
    for (uint32_t t = 1 * kSec; t <= 20u * 60 * kSec; t += 50) {
        if (d.on_xbox(held.span(), t)) ++activities;
    }
    CHECK_EQ(activities, 1);
}

TEST(slow_creep_of_one_count_per_second_never_reaches_the_threshold) {
    ActivityDetector d;
    uint16_t v = 30000;
    d.on_xbox(XReport().stick(0, v).span(), 0);
    int activities = 0;
    for (uint32_t s = 1; s <= 20u * 60; ++s) {
        ++v;
        if (d.on_xbox(XReport().stick(0, v).span(), s * kSec)) ++activities;
    }
    CHECK_EQ(activities, 0);
}

TEST(off_centre_resting_stick_is_not_activity_after_the_first_report) {
    ActivityDetector d;
    int activities = 0;
    for (uint32_t s = 0; s < 600; ++s) {
        if (d.on_xbox(XReport().stick(0, 52000).stick(1, 9000).span(), s * kSec)) ++activities;
    }
    CHECK_EQ(activities, 0);
}

TEST(fast_sweep_and_a_move_inside_five_seconds_are_activity) {
    ActivityDetector d;
    d.on_xbox(XReport().stick(0, 30000).span(), 0);
    CHECK(d.on_xbox(XReport().stick(0, 40000).span(), 100));
    CHECK(d.on_xbox(XReport().stick(0, 52000).span(), 200));
    // Inside five seconds of the anchor an 8 % move still counts.
    CHECK(d.on_xbox(XReport().stick(0, 60000).span(), 4 * kSec));
}

TEST(a_change_after_long_silence_counts) {
    ActivityDetector d;
    d.on_xbox(XReport().span(), 0);
    for (uint32_t s = 1; s <= 30; ++s) d.on_xbox(XReport().span(), s * kSec);
    XReport r;
    r.b[14] = 0x02;
    CHECK(d.on_xbox(r.span(), 31 * kSec));
}

TEST(sub_threshold_drift_is_re_anchored_after_five_seconds) {
    ActivityDetector d;
    d.on_xbox(XReport().stick(0, 30000).span(), 0);
    // Each step is below the threshold against the anchor that was set within
    // the last 5 s, so the creep never accumulates.
    CHECK(!d.on_xbox(XReport().stick(0, 33000).span(), 6 * kSec));
    CHECK(!d.on_xbox(XReport().stick(0, 36000).span(), 12 * kSec));
    CHECK(!d.on_xbox(XReport().stick(0, 39000).span(), 18 * kSec));
}

TEST(first_report_after_rebase_is_the_anchor) {
    ActivityDetector d;
    d.on_xbox(XReport().span(), 0);
    d.rebase();
    XReport r;
    r.b[14] = 0xff;
    CHECK(!d.on_xbox(r.span(), 1 * kSec));
    r.b[14] = 0x00;
    CHECK(d.on_xbox(r.span(), 2 * kSec));
}

TEST(rebase_forgets_the_guide_baseline) {
    ActivityDetector d;
    const uint8_t down[2] = {0x02, 0x01};
    d.on_xbox(down, 0);
    d.rebase();
    CHECK(!d.on_xbox(down, 1 * kSec));
}

TEST(xbox_activity_survives_the_32_bit_clock_wrap) {
    ActivityDetector d;
    d.on_xbox(XReport().span(), 0xfffffff0u);
    XReport r;
    r.b[14] = 0x01;
    CHECK(d.on_xbox(r.span(), 0x00000010u));
    // A stamp that is 'ahead' of now (older than 2^31 ms) counts as stale.
    ActivityDetector e;
    e.on_xbox(XReport().stick(0, 30000).span(), 0);
    CHECK(!e.on_xbox(XReport().stick(0, 31000).span(), 0x90000000u));
    CHECK(e.on_xbox(XReport().stick(0, 40000).span(), 0x90000001u));
}

TEST(xbox_detector_agrees_with_the_translator) {
    // A change of at least the threshold must change the packet the host sees.
    auto packet = [](const XReport& r) { return *xbox::gip_input_from_ble(r.span(), 0); };
    const XReport base;
    CHECK(packet(base) != packet(XReport().stick(0, 5243 + 32768)));
    CHECK(packet(base) != packet(XReport().trig(0, 82)));
    XReport a;
    a.b[14] = 0x01;
    CHECK(packet(base) != packet(a));
    XReport hat;
    hat.b[13] = 1;
    CHECK(packet(base) != packet(hat));
    XReport view;
    view.b[15] = 0x04;
    CHECK(packet(base) != packet(view));
    CHECK(packet(base) != packet(XReport().share(1)));
}

TEST(ds_first_report_is_the_anchor_and_neutral_stays_idle) {
    ActivityDetector d;
    const Ds n = ds_neutral();
    CHECK(!d.on_ds5(n, 0));
    CHECK(!d.on_ds5(n, 1 * kSec));
}

TEST(ds_stick_and_trigger_threshold_is_20) {
    for (int idx : {1, 2, 3, 4, 5, 6}) {
        ActivityDetector d;
        Ds n = ds_neutral();
        d.on_ds5(n, 0);
        Ds below = n;
        below[idx] = static_cast<uint8_t>(n[idx] + 19);
        CHECK(!d.on_ds5(below, 1 * kSec));
        ActivityDetector e;
        e.on_ds5(n, 0);
        Ds at = n;
        at[idx] = static_cast<uint8_t>(n[idx] + 20);
        CHECK(e.on_ds5(at, 1 * kSec));
    }
}

TEST(ds_buttons_are_activity_but_the_ps_bits_above_the_mask_are_not) {
    for (int idx : {8, 9}) {
        ActivityDetector d;
        Ds n = ds_neutral();
        d.on_ds5(n, 0);
        n[idx] ^= 0x04;
        CHECK(d.on_ds5(n, 1 * kSec));
    }
    ActivityDetector d;
    Ds n = ds_neutral();
    d.on_ds5(n, 0);
    n[10] ^= 0x01;  // PS
    CHECK(d.on_ds5(n, 1 * kSec));
    ActivityDetector e;
    Ds m = ds_neutral();
    e.on_ds5(m, 0);
    m[10] ^= 0x08;  // a bit outside [10] & 0x07
    CHECK(!e.on_ds5(m, 1 * kSec));
}

TEST(ds_imu_sequence_timestamp_and_status_are_not_activity) {
    ActivityDetector d;
    Ds n = ds_neutral();
    d.on_ds5(n, 0);
    for (uint32_t s = 1; s <= 600; ++s) {
        n[7] = static_cast<uint8_t>(s);
        for (int i = 16; i < 28; ++i) n[i] = static_cast<uint8_t>(s * 7 + i);
        for (int i = 28; i < 32; ++i) n[i] = static_cast<uint8_t>(s + i);
        n[53] = static_cast<uint8_t>(s);
        CHECK(!d.on_ds5(n, s * kSec));
    }
}

TEST(ds_touch_contact_transition_and_tracking_id_change_are_activity) {
    for (int idx : {33, 37}) {
        ActivityDetector d;
        Ds n = ds_neutral();
        d.on_ds5(n, 0);
        n[idx] = 0x05;  // contact (bit 7 clear), id 5
        CHECK(d.on_ds5(n, 1 * kSec));
        n[idx] = 0x06;  // a new tracking id
        CHECK(d.on_ds5(n, 2 * kSec));
    }
}

TEST(ds_resting_finger_and_a_drag_with_a_constant_id_are_not_activity) {
    ActivityDetector d;
    Ds n = ds_neutral();
    n[33] = 0x05;
    d.on_ds5(n, 0);
    for (uint32_t s = 1; s <= 600; ++s) {
        n[34] = static_cast<uint8_t>(s);  // x moves, id constant
        n[35] = static_cast<uint8_t>(s >> 1);
        CHECK(!d.on_ds5(n, s * kSec));
    }
}

TEST(ds_lifting_a_finger_is_not_activity_by_itself) {
    ActivityDetector d;
    Ds n = ds_neutral();
    n[33] = 0x05;
    d.on_ds5(n, 0);
    n[33] = 0x85;  // bit 7 set: no contact, id bits unchanged
    CHECK(!d.on_ds5(n, 1 * kSec));
    n[33] = 0x86;  // an id change while lifted is not a touch
    CHECK(!d.on_ds5(n, 2 * kSec));
}

TEST(ds_wrong_length_is_ignored) {
    ActivityDetector d;
    Ds n = ds_neutral();
    d.on_ds5(n, 0);
    n[8] = 0xff;
    CHECK(!d.on_ds5(std::span<const uint8_t>(n.data(), 63), 1 * kSec));
    CHECK(!d.on_ds5({}, 1 * kSec));
}

TEST(ds_held_stick_for_twenty_minutes_is_one_activity) {
    ActivityDetector d;
    Ds n = ds_neutral();
    d.on_ds5(n, 0);
    n[1] = 255;
    n[8] |= 0x10;
    int activities = 0;
    for (uint32_t t = 100; t <= 20u * 60 * kSec; t += 100) {
        if (d.on_ds5(n, t)) ++activities;
    }
    CHECK_EQ(activities, 1);
}

TEST(a_stick_jittering_across_the_threshold_every_report_never_idles) {
    // Documented limit: a worn stick whose jitter exceeds the threshold keeps
    // the pad awake.
    ActivityDetector d;
    Ds n = ds_neutral();
    d.on_ds5(n, 0);
    int activities = 0;
    for (uint32_t s = 1; s <= 120; ++s) {
        n[1] = static_cast<uint8_t>((s & 1) ? 128 + 25 : 128);
        if (d.on_ds5(n, s * kSec)) ++activities;
    }
    CHECK_EQ(activities, 120);
}

TEST(ds_and_xbox_anchors_do_not_mix) {
    ActivityDetector d;
    d.on_xbox(XReport().span(), 0);
    Ds n = ds_neutral();
    CHECK(!d.on_ds5(n, 1 * kSec));  // first DS report after Xbox is an anchor
}
