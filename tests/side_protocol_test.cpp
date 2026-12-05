#include "test_main.hpp"

#include <vector>

#include "core/side_protocol.hpp"

using namespace bc250;
using namespace bc250::side;

namespace {

std::vector<uint8_t> bytes(std::initializer_list<uint8_t> b) { return b; }

BtAddr addr(uint8_t last) { return BtAddr{0xc0, 0xff, 0xee, 0x00, 0x00, last}; }

}  // namespace

TEST(hello_reply_has_exact_bytes) {
    const auto out = encode_hello(0x00000001, "v1.2");
    CHECK_EQ(out, bytes({0xbc, 0x01, 0x81, 9, 1, 0x01, 0, 0, 0, 'v', '1', '.', '2'}));
}

TEST(hello_round_trip_through_parse) {
    const auto out = encode_hello(kCapStatus, "abc");
    const auto f = parse_frame(out);
    CHECK(f.has_value());
    CHECK_EQ(f->type, kHelloReply);
    CHECK_EQ(f->payload.size(), size_t{8});
    CHECK_EQ(f->payload[0], uint8_t{1});
}

TEST(hello_version_is_clamped_to_32_bytes) {
    const auto out = encode_hello(1, std::string(50, 'x'));
    CHECK_EQ(out.size(), size_t{4 + 5 + 32});
    CHECK_EQ(out[3], uint8_t{37});
}

// The first 11 + 7*n payload bytes are the M1 layout; hosts that ignore
// trailing bytes must keep seeing exactly these.
TEST(status_v1_prefix_unchanged) {
    StatusView v{1, 1, 0xff, 3, addr(0x99), {}};
    const auto out = encode_status(v);
    const auto m1 = bytes({0xbc, 0x01, 0x82, 11 + 3, 1, 1, 0xff, 3, 0xc0, 0xff, 0xee, 0, 0, 0x99, 0});
    CHECK(out.size() >= m1.size());
    // Byte 3 (payload length) grows by the trailer; everything else is M1.
    CHECK_EQ(std::vector<uint8_t>(out.begin() + 4, out.begin() + 4 + 11), std::vector<uint8_t>(m1.begin() + 4, m1.end()));
    CHECK_EQ(std::vector<uint8_t>(out.begin(), out.begin() + 3), std::vector<uint8_t>(m1.begin(), m1.begin() + 3));

    std::vector<Slot> slots;
    for (uint8_t i = 1; i <= 4; ++i) {
        slots.push_back(Slot{addr(i), Family::xbox_series, 1000u + i});
    }
    StatusView v4{1, 0, 87, 6, addr(0x99), slots};
    const auto out4 = encode_status(v4);
    std::vector<uint8_t> want = {0xbc, 0x01, 0x82, 11 + 28 + 7, 1, 0, 87, 6, 0xc0, 0xff, 0xee, 0, 0, 0x99, 4};
    for (uint8_t i = 1; i <= 4; ++i) {
        const std::vector<uint8_t> s = {0xc0, 0xff, 0xee, 0, 0, i, 1};
        want.insert(want.end(), s.begin(), s.end());
    }
    CHECK_EQ(std::vector<uint8_t>(out4.begin(), out4.begin() + want.size()), want);
}

TEST(status_appends_battery_detail) {
    StatusView v{1, 1, 70, 3, addr(0x99), {}, 2, 0x1234};
    const auto out = encode_status(v);
    CHECK_EQ(out.size(), size_t{4 + 11 + 3 + 4});
    CHECK_EQ(out[3], uint8_t{18});
    CHECK_EQ(std::vector<uint8_t>(out.begin() + 15, out.begin() + 18), bytes({2, 0x34, 0x12}));
}

TEST(status_appends_info_reader_counters) {
    StatusView v{1, 1, 70, 3, addr(0x99), {}, 2, 0x1234};
    v.info_resets = 0x0102;
    v.info_refused = 0xa0b0;
    const auto out = encode_status(v);
    CHECK_EQ(std::vector<uint8_t>(out.end() - 4, out.end()), bytes({0x02, 0x01, 0xb0, 0xa0}));
    const auto empty = encode_status(StatusView{});
    CHECK_EQ(std::vector<uint8_t>(empty.end() - 4, empty.end()), bytes({0, 0, 0, 0}));
}

TEST(status_unknown_battery) {
    const auto out = encode_status(StatusView{});
    CHECK_EQ(out[6], uint8_t{0xff});
    CHECK_EQ(std::vector<uint8_t>(out.begin() + 15, out.begin() + 18), bytes({0x00, 0xff, 0xff}));
}

TEST(hello_advertises_battery_capability) {
    const auto f = handle_request(bytes({0xbc, 0x01, 0x01, 0}), "fw", []() { return StatusView{}; });
    CHECK_EQ(std::vector<uint8_t>(f.begin() + 5, f.begin() + 9), bytes({0x0f, 0, 0, 0}));
    CHECK_EQ(kCapStatus | kCapBatteryDetail | kCapInfoReader | kCapBootsel, uint32_t{0x0f});
}

TEST(status_never_exceeds_max_frame_for_max_slots) {
    std::vector<Slot> slots(4, Slot{addr(1), Family::xbox_series, 0xdeadbeef});
    StatusView v{1, 1, 50, 3, addr(9), slots};
    CHECK_EQ(encode_status(v).size(), size_t{50});
    CHECK(encode_status(v).size() <= kMaxFrame);
}

TEST(parse_accepts_a_valid_request) {
    const auto f = parse_frame(bytes({0xbc, 0x01, 0x02, 0}));
    CHECK(f.has_value());
    CHECK_EQ(f->type, kStatusRequest);
    CHECK(f->payload.empty());
}

TEST(parse_rejects_bad_magic) { CHECK(!parse_frame(bytes({0xbd, 0x01, 0x01, 0})).has_value()); }

TEST(parse_rejects_version_2) { CHECK(!parse_frame(bytes({0xbc, 0x02, 0x01, 0})).has_value()); }

TEST(parse_rejects_length_beyond_buffer) { CHECK(!parse_frame(bytes({0xbc, 0x01, 0x01, 5, 1, 2})).has_value()); }

TEST(parse_rejects_trailing_bytes) { CHECK(!parse_frame(bytes({0xbc, 0x01, 0x01, 0, 7})).has_value()); }

TEST(parse_rejects_short_and_oversize_frames) {
    CHECK(!parse_frame(bytes({0xbc, 0x01, 0x01})).has_value());
    std::vector<uint8_t> big(65, 0);
    big[0] = 0xbc;
    big[1] = 1;
    big[2] = 1;
    big[3] = 61;
    CHECK(!parse_frame(big).has_value());
}

TEST(handle_replies_to_hello_and_status) {
    int status_calls = 0;
    auto get = [&]() {
        ++status_calls;
        return StatusView{1, 1, 40, 3, addr(1), {}};
    };
    const auto hello = handle_request(bytes({0xbc, 0x01, 0x01, 0}), "fw", get);
    CHECK_EQ(hello, encode_hello(kCapStatus | kCapBatteryDetail | kCapInfoReader | kCapBootsel, "fw"));
    CHECK_EQ(status_calls, 0);
    const auto st = handle_request(bytes({0xbc, 0x01, 0x02, 0}), "fw", get);
    CHECK_EQ(st, encode_status(StatusView{1, 1, 40, 3, addr(1), {}}));
}

TEST(unknown_type_produces_error_with_the_type) {
    auto get = []() { return StatusView{}; };
    const auto out = handle_request(bytes({0xbc, 0x01, 0x7e, 0}), "fw", get);
    CHECK_EQ(out, bytes({0xbc, 0x01, 0xff, 1, 0x7e}));
    CHECK_EQ(encode_error(0x7e), out);
}

TEST(unparsable_request_gets_no_reply) {
    auto get = []() { return StatusView{}; };
    CHECK(handle_request(bytes({0x00, 0x01, 0x01, 0}), "fw", get).empty());
}

TEST(status_carries_slot_addresses_and_families_only) {
    // 7 bytes per slot: a link key (16 bytes) cannot fit, and Slot has none.
    std::vector<Slot> slots{Slot{addr(5), Family::xbox_series, 1}};
    const auto out = encode_status(StatusView{1, 1, 1, 3, addr(9), slots});
    CHECK_EQ(out.size(), size_t{4 + 11 + 7 + 3 + 4});
}

TEST(battery_age_is_whole_seconds_and_saturates) {
    CHECK_EQ(battery_age_seconds(5999, 5000), uint16_t{0});
    CHECK_EQ(battery_age_seconds(6000, 5000), uint16_t{1});
    CHECK_EQ(battery_age_seconds(0xffffffffu, 0), uint16_t{kBatteryAgeMax});
    // Millisecond counter wrap: 2 s elapsed across 2^32.
    CHECK_EQ(battery_age_seconds(1000, 0xfffffc18u), uint16_t{2});
}

TEST(bootsel_request_with_magic_is_acknowledged) {
    auto get = []() { return StatusView{}; };
    const auto req = bytes({0xbc, 0x01, 0x03, 4, 'B', 'O', 'O', 'T'});
    CHECK(is_bootsel_request(req));
    CHECK_EQ(handle_request(req, "fw", get), bytes({0xbc, 0x01, 0x83, 0}));
}

// A stray or truncated packet must never reboot the receiver.
TEST(bootsel_request_without_exact_magic_is_rejected) {
    auto get = []() { return StatusView{}; };
    for (const auto& req : {bytes({0xbc, 0x01, 0x03, 0}), bytes({0xbc, 0x01, 0x03, 4, 'B', 'O', 'O', 't'}),
                            bytes({0xbc, 0x01, 0x03, 5, 'B', 'O', 'O', 'T', 0}),
                            bytes({0xbc, 0x02, 0x03, 4, 'B', 'O', 'O', 'T'})}) {
        CHECK(!is_bootsel_request(req));
    }
    CHECK_EQ(handle_request(bytes({0xbc, 0x01, 0x03, 0}), "fw", get), bytes({0xbc, 0x01, 0xff, 1, 0x03}));
    CHECK(!is_bootsel_request(bytes({0xbc, 0x01, 0x02, 0})));
}
