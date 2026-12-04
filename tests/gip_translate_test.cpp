#include "test_main.hpp"

#include <array>
#include <cstdint>
#include <vector>

#include "xbox/gip_translate.hpp"

using namespace bc250::xbox;

namespace {

// BLE input report layout (SDL_hidapi_xboxone.c); index 0 is the report ID.
std::vector<uint8_t> ble_report(bool share_byte = false) {
    std::vector<uint8_t> r(share_byte ? 17 : 16, 0);
    r[0] = 0x01;
    for (int i : {1, 3, 5, 7}) {
        r[i] = 0x00;
        r[i + 1] = 0x80;
    }
    return r;
}

void set_u16(std::vector<uint8_t>& r, size_t i, uint16_t v) {
    r[i] = v & 0xff;
    r[i + 1] = v >> 8;
}

uint16_t gip_u16(const std::array<uint8_t, kGipInputLen>& g, size_t i) {
    return static_cast<uint16_t>(g[i] | (g[i + 1] << 8));
}

std::array<uint8_t, kGipInputLen> translate(const std::vector<uint8_t>& r, uint8_t seq = 1) {
    auto g = gip_input_from_ble(r, seq);
    CHECK(g.has_value());
    return g.value_or(std::array<uint8_t, kGipInputLen>{});
}

}  // namespace

TEST(neutral_ble_maps_to_neutral_gip) {
    const auto g = translate(ble_report(), 7);
    CHECK_EQ(g[0], 0x20);
    CHECK_EQ(g[1], 0x00);
    CHECK_EQ(g[2], 7);
    CHECK_EQ(g[3], 0x2c);
    for (size_t i = 4; i <= 9; ++i) {
        CHECK_EQ(g[i], 0);
    }
    CHECK_EQ(gip_u16(g, 10), 0);
    CHECK_EQ(gip_u16(g, 12), 0xffff);
    CHECK_EQ(gip_u16(g, 14), 0);
    CHECK_EQ(gip_u16(g, 16), 0xffff);
    CHECK_EQ(g[22], 0);
    CHECK(g == gip_neutral_input(7));
}

TEST(stick_extremes) {
    struct Case {
        size_t ble;
        size_t gip;
        bool invert;
    };
    const Case cases[] = {{1, 10, false}, {3, 12, true}, {5, 14, false}, {7, 16, true}};
    for (const Case& c : cases) {
        auto r = ble_report();
        set_u16(r, c.ble, 0x0000);
        CHECK_EQ(gip_u16(translate(r), c.gip), c.invert ? 0x7fff : 0x8000);
        set_u16(r, c.ble, 0xffff);
        CHECK_EQ(gip_u16(translate(r), c.gip), c.invert ? 0x8000 : 0x7fff);
    }
}

TEST(every_button_bit) {
    struct Case {
        size_t ble_byte;
        uint8_t ble_mask;
        size_t gip_byte;
        uint8_t gip_mask;
    };
    const Case cases[] = {
        {14, 0x01, 4, 1 << 4},  // A
        {14, 0x02, 4, 1 << 5},  // B
        {14, 0x08, 4, 1 << 6},  // X
        {14, 0x10, 4, 1 << 7},  // Y
        {14, 0x40, 5, 1 << 4},  // LB
        {14, 0x80, 5, 1 << 5},  // RB
        {15, 0x04, 4, 1 << 3},  // View
        {15, 0x08, 4, 1 << 2},  // Menu
        {15, 0x20, 5, 1 << 6},  // LS
        {15, 0x40, 5, 1 << 7},  // RS
    };
    for (const Case& c : cases) {
        auto r = ble_report();
        r[c.ble_byte] = c.ble_mask;
        const auto g = translate(r);
        for (size_t i = 4; i <= 9; ++i) {
            CHECK_EQ(g[i], i == c.gip_byte ? c.gip_mask : 0);
        }
    }
}

TEST(hat_values_0_to_15) {
    // up, down, left, right bits of GIP byte 5.
    const uint8_t expected[16] = {0, 0x01, 0x09, 0x08, 0x0a, 0x02, 0x06, 0x04, 0x05,
                                  0,    0,    0,    0,    0,    0,    0};
    for (uint8_t hat = 0; hat < 16; ++hat) {
        auto r = ble_report();
        r[13] = hat;
        const auto g = translate(r);
        CHECK_EQ(g[5], expected[hat]);
        CHECK_EQ(g[4], 0);
    }
}

TEST(triggers_pass_through) {
    auto r = ble_report();
    set_u16(r, 9, 1023);
    set_u16(r, 11, 512);
    auto g = translate(r);
    CHECK_EQ(gip_u16(g, 6), 1023);
    CHECK_EQ(gip_u16(g, 8), 512);
    set_u16(r, 9, 0x07ff);
    set_u16(r, 11, 0xffff);
    g = translate(r);
    CHECK_EQ(gip_u16(g, 6), 1023);
    CHECK_EQ(gip_u16(g, 8), 1023);
}

TEST(share_only_with_17_byte_report) {
    auto r17 = ble_report(true);
    r17[16] = 0x01;
    CHECK_EQ(translate(r17)[22], 1);
    auto r16 = ble_report();
    CHECK_EQ(translate(r16)[22], 0);
    // A 16-byte report cannot carry Share, whatever the other bytes hold.
    r16[15] = 0xff;
    CHECK_EQ(translate(r16)[22], 0);
}

TEST(rejects_malformed) {
    auto bad_id = ble_report();
    bad_id[0] = 0x03;
    CHECK(!gip_input_from_ble(bad_id, 0).has_value());
    CHECK(!gip_input_from_ble(std::vector<uint8_t>(15, 0x01), 0).has_value());
    auto r18 = ble_report();
    r18.resize(18);
    CHECK(!gip_input_from_ble(r18, 0).has_value());
    CHECK(!gip_input_from_ble(std::span<const uint8_t>{}, 0).has_value());
}

TEST(guide_from_both_report_ids) {
    auto r = ble_report();
    CHECK_EQ(ble_guide(r).value_or(true), false);
    r[15] = 0x10;
    CHECK_EQ(ble_guide(r).value_or(false), true);
    auto r17 = ble_report(true);
    r17[15] = 0x10;
    CHECK_EQ(ble_guide(r17).value_or(false), true);

    const std::vector<uint8_t> down{0x02, 0x01};
    const std::vector<uint8_t> up{0x02, 0x00};
    CHECK_EQ(ble_guide(down).value_or(false), true);
    CHECK_EQ(ble_guide(up).value_or(true), false);

    CHECK(!ble_guide(std::vector<uint8_t>{0x02, 0x01, 0x00}).has_value());
    auto r15 = ble_report();
    r15.resize(15);
    CHECK(!ble_guide(r15).has_value());

    const auto p = gip_guide_packet(true, 9);
    const std::array<uint8_t, 6> want{0x07, 0x20, 9, 0x02, 1, 0x5b};
    CHECK(p == want);
    CHECK_EQ(gip_guide_packet(false, 9)[4], 0);
}

TEST(rumble_from_xpad_packet) {
    const std::vector<uint8_t> in{0x09, 0x00, 0x03, 0x09, 0x00, 0x0f, 0x00, 0x00, 0x20, 0x60, 0xff, 0x00, 0xff};
    const std::array<uint8_t, 9> want{0x03, 0x0f, 0x00, 0x00, 0x20, 0x60, 0xff, 0x00, 0xff};
    const auto out = ble_rumble_from_gip(in);
    CHECK(out.has_value());
    CHECK(out.value_or(std::array<uint8_t, 9>{}) == want);
}

TEST(rumble_from_sdl_packet) {
    const std::vector<uint8_t> in{0x09, 0x00, 0x00, 0x09, 0x00, 0x0f, 0x32, 0x64, 0x19, 0x4b, 0xff, 0x00, 0xeb};
    const std::array<uint8_t, 9> want{0x03, 0x0f, 0x32, 0x64, 0x19, 0x4b, 0xff, 0x00, 0xeb};
    const auto out = ble_rumble_from_gip(in);
    CHECK(out.has_value());
    CHECK(out.value_or(std::array<uint8_t, 9>{}) == want);
}

TEST(rumble_clamps_and_rejects) {
    std::vector<uint8_t> in{0x09, 0x00, 0x00, 0x09, 0x00, 0xff, 200, 200, 200, 200, 1, 2, 3};
    const auto out = ble_rumble_from_gip(in);
    CHECK(out.has_value());
    const std::array<uint8_t, 9> want{0x03, 0x0f, 100, 100, 100, 100, 1, 2, 3};
    CHECK(out.value_or(std::array<uint8_t, 9>{}) == want);

    auto wrong_id = in;
    wrong_id[0] = 0x0a;
    CHECK(!ble_rumble_from_gip(wrong_id).has_value());
    in.resize(12);
    CHECK(!ble_rumble_from_gip(in).has_value());
}

TEST(rumble_stop_payload) {
    // All four motors addressed, every magnitude and timing field zero.
    const std::array<uint8_t, 9> want{0x03, 0x0f, 0, 0, 0, 0, 0, 0, 0};
    CHECK(ble_rumble_stop() == want);
}
