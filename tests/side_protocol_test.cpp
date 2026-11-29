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

TEST(status_with_no_slots_has_exact_bytes) {
    StatusView v{1, 1, 0xff, 3, addr(0x99), {}};
    CHECK_EQ(encode_status(v),
             bytes({0xbc, 0x01, 0x82, 11, 1, 1, 0xff, 3, 0xc0, 0xff, 0xee, 0, 0, 0x99, 0}));
}

TEST(status_with_four_slots_has_exact_bytes) {
    std::vector<Slot> slots;
    for (uint8_t i = 1; i <= 4; ++i) {
        slots.push_back(Slot{addr(i), Family::xbox_series, 1000u + i});
    }
    StatusView v{1, 0, 87, 6, addr(0x99), slots};
    const auto out = encode_status(v);
    std::vector<uint8_t> want = {0xbc, 0x01, 0x82, 11 + 28, 1, 0, 87, 6, 0xc0, 0xff, 0xee, 0, 0, 0x99, 4};
    for (uint8_t i = 1; i <= 4; ++i) {
        const std::vector<uint8_t> s = {0xc0, 0xff, 0xee, 0, 0, i, 1};
        want.insert(want.end(), s.begin(), s.end());
    }
    CHECK_EQ(out, want);
    CHECK(out.size() <= kMaxFrame);
}

TEST(status_never_exceeds_max_frame_for_max_slots) {
    std::vector<Slot> slots(4, Slot{addr(1), Family::xbox_series, 0xdeadbeef});
    StatusView v{1, 1, 50, 3, addr(9), slots};
    CHECK_EQ(encode_status(v).size(), size_t{4 + 11 + 28});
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
    CHECK_EQ(hello, encode_hello(kCapStatus, "fw"));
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
    CHECK_EQ(out.size(), size_t{4 + 11 + 7});
}
