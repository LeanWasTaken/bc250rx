#include "test_main.hpp"

#include <array>
#include <vector>

#include "sony/ds5_translate.hpp"

using namespace bc250;
using namespace bc250::sony;

namespace {

using Bytes = std::vector<uint8_t>;

// A Bluetooth 0x31 input report whose common part (bytes 2..64) counts up
// from 0x10, so every byte's destination is visible.
std::array<uint8_t, kBtInputLen> bt_input() {
    std::array<uint8_t, kBtInputLen> r{};
    r[0] = 0x31;
    r[1] = 0xa5;  // Bluetooth-only sequence/tag byte, not forwarded
    for (size_t i = 2; i < r.size(); ++i) {
        r[i] = static_cast<uint8_t>(0x10 + i);
    }
    return r;
}

}  // namespace

TEST(crc32_matches_the_standard_check_value) {
    const Bytes data = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    CHECK_EQ(crc32(0xffffffffu, data), uint32_t{0xcbf43926u ^ 0xffffffffu});
}

TEST(bt_input_becomes_usb_report_1) {
    const auto bt = bt_input();
    const auto usb = usb_input_from_bt(bt);
    CHECK(usb.has_value());
    CHECK_EQ((*usb)[0], uint8_t{0x01});
    for (size_t i = 1; i < kUsbInputLen; ++i) {
        CHECK_EQ((*usb)[i], bt[i + 1]);
    }
}

TEST(bt_input_rejects_wrong_id_or_length) {
    auto bt = bt_input();
    bt[0] = 0x01;
    CHECK(!usb_input_from_bt(bt).has_value());
    const auto ok = bt_input();
    CHECK(!usb_input_from_bt(std::span<const uint8_t>(ok.data(), ok.size() - 1)).has_value());
    CHECK(!usb_input_from_bt({}).has_value());
}

TEST(neutral_report_centres_sticks_and_releases_everything) {
    const auto n = usb_neutral_input(0x2a);
    CHECK_EQ(n[0], uint8_t{0x01});
    for (size_t i = 1; i <= 4; ++i) {
        CHECK_EQ(n[i], uint8_t{0x80});
    }
    CHECK_EQ(n[5], uint8_t{0});      // L2 analog
    CHECK_EQ(n[6], uint8_t{0});      // R2 analog
    CHECK_EQ(n[8], uint8_t{0x08});   // hat released, no face buttons
    CHECK_EQ(n[9], uint8_t{0});
    CHECK_EQ(n[10], uint8_t{0});
    CHECK_EQ(n[33], uint8_t{0x80});  // touch point 1 inactive
    CHECK_EQ(n[37], uint8_t{0x80});  // touch point 2 inactive
    CHECK_EQ(n[kUsbStatusOffset], uint8_t{0x2a});
    CHECK(!ps_pressed(n));
}

TEST(ps_button_is_byte_10_bit_0) {
    auto n = usb_neutral_input(kStatusUnknown);
    n[10] = 0x01;
    CHECK(ps_pressed(n));
    n[10] = 0x02;  // touchpad click
    CHECK(!ps_pressed(n));
}

// hid-playstation dualsense_parse_report: low nibble is level/10, high nibble
// the charging state.
TEST(battery_from_status_follows_hid_playstation) {
    auto b = battery_from_status(0x04);  // discharging, 45 %
    CHECK(b.has_value());
    CHECK_EQ(b->percent, uint8_t{45});
    CHECK(b->source == PowerSource::battery);
    b = battery_from_status(0x1a);  // charging, capped at 100
    CHECK_EQ(b->percent, uint8_t{100});
    CHECK(b->source == PowerSource::usb);
    b = battery_from_status(0x23);  // full
    CHECK_EQ(b->percent, uint8_t{100});
    CHECK(b->source == PowerSource::usb);
    CHECK(!battery_from_status(kStatusUnknown).has_value());
    CHECK(!battery_from_status(0xb5).has_value());  // temperature error
}

TEST(usb_output_becomes_bt_0x31_with_crc) {
    Bytes usb(63, 0);
    usb[0] = 0x02;
    for (size_t i = 1; i <= 47; ++i) {
        usb[i] = static_cast<uint8_t>(i);
    }
    usb[48] = 0xee;  // USB reserved tail is not forwarded
    const auto bt = bt_output_from_usb(usb, 3);
    CHECK(bt.has_value());
    CHECK_EQ((*bt)[0], uint8_t{0xa2});
    CHECK_EQ((*bt)[1], uint8_t{0x31});
    CHECK_EQ((*bt)[2], uint8_t{0x30});
    CHECK_EQ((*bt)[3], uint8_t{0x10});
    for (size_t i = 1; i <= 47; ++i) {
        CHECK_EQ((*bt)[3 + i], static_cast<uint8_t>(i));
    }
    for (size_t i = 51; i < 75; ++i) {
        CHECK_EQ((*bt)[i], uint8_t{0});
    }
    const uint32_t crc = ~crc32(0xffffffffu, std::span<const uint8_t>(bt->data(), 75));
    CHECK_EQ((*bt)[75], static_cast<uint8_t>(crc));
    CHECK_EQ((*bt)[76], static_cast<uint8_t>(crc >> 8));
    CHECK_EQ((*bt)[77], static_cast<uint8_t>(crc >> 16));
    CHECK_EQ((*bt)[78], static_cast<uint8_t>(crc >> 24));
}

// hid-playstation's USB output report is 63 bytes, but only the 47-byte common
// part matters; a shorter one still carries all of it.
TEST(usb_output_length_and_id_are_checked) {
    Bytes usb(48, 0);
    usb[0] = 0x02;
    CHECK(bt_output_from_usb(usb, 0).has_value());
    usb.pop_back();
    CHECK(!bt_output_from_usb(usb, 0).has_value());
    Bytes wrong(63, 0);
    wrong[0] = 0x05;
    CHECK(!bt_output_from_usb(wrong, 0).has_value());
}

TEST(output_sequence_uses_the_high_nibble) {
    Bytes usb(48, 0);
    usb[0] = 0x02;
    CHECK_EQ((*bt_output_from_usb(usb, 15))[2], uint8_t{0xf0});
    CHECK_EQ((*bt_output_from_usb(usb, 16))[2], uint8_t{0x00});
}

// A controller that is no longer the active one must not keep a motor or a
// trigger effect the host left running.
TEST(stop_report_turns_off_motors_and_trigger_effects) {
    const auto bt = bt_output_stop(1);
    CHECK_EQ(bt[1], uint8_t{0x31});
    CHECK_EQ(bt[4], uint8_t{0x0f});  // valid_flag0: rumble, haptics select, both triggers
    CHECK_EQ(bt[6], uint8_t{0});     // motor right
    CHECK_EQ(bt[7], uint8_t{0});     // motor left
    CHECK_EQ(bt[14], uint8_t{0x05}); // right trigger effect: off
    CHECK_EQ(bt[25], uint8_t{0x05}); // left trigger effect: off
    CHECK_EQ(bt[42], uint8_t{0x04}); // valid_flag2: vibration2 for firmware 2.21+
    const uint32_t crc = ~crc32(0xffffffffu, std::span<const uint8_t>(bt.data(), 75));
    CHECK_EQ(bt[75], static_cast<uint8_t>(crc));
}
