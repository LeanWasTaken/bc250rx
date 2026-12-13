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

// ---- idle shutoff ---------------------------------------------------------

namespace {

std::vector<uint8_t> set_idle_request(uint16_t xbox, uint16_t ds) {
    return {0xbc,
            0x01,
            kSetIdleRequest,
            6,
            'I',
            'D',
            static_cast<uint8_t>(xbox),
            static_cast<uint8_t>(xbox >> 8),
            static_cast<uint8_t>(ds),
            static_cast<uint8_t>(ds >> 8)};
}

StatusView four_slot_status() {
    static const Slot slots[4] = {{addr(1), Family::xbox_series, 1},
                                  {addr(2), Family::dualsense, 2},
                                  {addr(3), Family::xbox_series, 3},
                                  {addr(4), Family::dualsense, 4}};
    StatusView v{1, 1, 50, 3, addr(9), slots};
    return v;
}

std::optional<IdleStatus> accept_all(const IdleRequest& r) {
    return IdleStatus{r.xbox_min == 0xffff ? uint16_t{7} : r.xbox_min,
                      r.ds_min == 0xffff ? uint16_t{15} : r.ds_min, 0x03, 4};
}

std::optional<IdleStatus> reject_all(const IdleRequest&) { return std::nullopt; }

}  // namespace

TEST(status_without_idle_is_unchanged) {
    const auto out = encode_status(four_slot_status());
    CHECK_EQ(out.size(), size_t{50});
}

TEST(status_with_idle_appends_six_bytes_at_offset_18_plus_7n) {
    StatusView v = four_slot_status();
    v.idle = IdleStatus{0x0102, 0x0304, 0x05, 0x06};
    const auto out = encode_status(v);
    CHECK_EQ(out.size(), size_t{56});
    CHECK_EQ(out[3], uint8_t{52});
    const size_t at = kHeaderLen + 18 + 7 * 4;
    CHECK(out.size() == at + 6);
    CHECK_EQ(out[at + 0], uint8_t{0x02});
    CHECK_EQ(out[at + 1], uint8_t{0x01});
    CHECK_EQ(out[at + 2], uint8_t{0x04});
    CHECK_EQ(out[at + 3], uint8_t{0x03});
    CHECK_EQ(out[at + 4], uint8_t{0x05});
    CHECK_EQ(out[at + 5], uint8_t{0x06});
    CHECK(out.size() <= kMaxFrame);
}

TEST(hello_advertises_the_idle_capability_only_with_a_handler) {
    const auto none = bytes({0xbc, 0x01, kHelloRequest, 0});
    const auto plain = handle_request(none, "v", [] { return four_slot_status(); });
    CHECK_EQ(plain[5 + 0], uint8_t{0x0f});
    const auto with = handle_request(none, "v", [] { return four_slot_status(); }, accept_all);
    CHECK_EQ(with[5 + 0], uint8_t{0x1f});
    CHECK_EQ(kCapIdle, uint32_t{1u << 4});
}

TEST(set_idle_without_a_handler_is_an_error) {
    const auto req = set_idle_request(5, 20);
    const auto out = handle_request(req, "v", [] { return four_slot_status(); });
    CHECK_EQ(out, encode_error(kSetIdleRequest));
}

TEST(set_idle_decodes_the_high_bytes_of_both_minutes) {
    const auto out =
        handle_request(set_idle_request(720, 300), "v", [] { return four_slot_status(); }, accept_all);
    const auto f = parse_frame(out);
    CHECK(f.has_value());
    CHECK_EQ(f->payload[0], uint8_t{0xd0});  // 720 = 0x02d0
    CHECK_EQ(f->payload[1], uint8_t{0x02});
    CHECK_EQ(f->payload[2], uint8_t{0x2c});  // 300 = 0x012c
    CHECK_EQ(f->payload[3], uint8_t{0x01});
}

TEST(set_idle_reply_carries_the_resulting_settings) {
    const auto out =
        handle_request(set_idle_request(5, 20), "v", [] { return four_slot_status(); }, accept_all);
    const auto f = parse_frame(out);
    CHECK(f.has_value());
    CHECK_EQ(f->type, kSetIdleReply);
    CHECK_EQ(f->payload.size(), size_t{6});
    CHECK_EQ(f->payload[0], uint8_t{5});
    CHECK_EQ(f->payload[2], uint8_t{20});
    CHECK_EQ(f->payload[4], uint8_t{0x03});
    CHECK_EQ(f->payload[5], uint8_t{4});
}

TEST(set_idle_query_with_ffff_reaches_the_handler_unchanged) {
    const auto out = handle_request(set_idle_request(0xffff, 0xffff), "v",
                                    [] { return four_slot_status(); }, accept_all);
    const auto f = parse_frame(out);
    CHECK(f.has_value());
    CHECK_EQ(f->type, kSetIdleReply);
    CHECK_EQ(f->payload[0], uint8_t{7});
    CHECK_EQ(f->payload[2], uint8_t{15});
}

TEST(set_idle_with_a_wrong_length_is_an_error) {
    auto req = set_idle_request(5, 20);
    req.push_back(0);
    req[3] = 7;
    const auto st = [] { return four_slot_status(); };
    CHECK_EQ(handle_request(req, "v", st, accept_all), encode_error(kSetIdleRequest));
    const auto shorter = bytes({0xbc, 0x01, kSetIdleRequest, 5, 'I', 'D', 1, 0, 2});
    CHECK_EQ(handle_request(shorter, "v", st, accept_all), encode_error(kSetIdleRequest));
    const auto empty = bytes({0xbc, 0x01, kSetIdleRequest, 0});
    CHECK_EQ(handle_request(empty, "v", st, accept_all), encode_error(kSetIdleRequest));
}

TEST(set_idle_with_a_wrong_tag_is_an_error_and_never_reaches_the_handler) {
    auto req = set_idle_request(5, 20);
    const auto st = [] { return four_slot_status(); };
    req[4] = 'X';
    CHECK_EQ(handle_request(req, "v", st, accept_all), encode_error(kSetIdleRequest));
    req = set_idle_request(5, 20);
    req[5] = 'd';
    CHECK_EQ(handle_request(req, "v", st, accept_all), encode_error(kSetIdleRequest));
    // The old untagged 4-byte form is not accepted either.
    const auto untagged = bytes({0xbc, 0x01, kSetIdleRequest, 4, 5, 0, 20, 0});
    CHECK_EQ(handle_request(untagged, "v", st, accept_all), encode_error(kSetIdleRequest));
}

TEST(set_idle_rejected_by_the_handler_is_an_error) {
    const auto out =
        handle_request(set_idle_request(1, 20), "v", [] { return four_slot_status(); }, reject_all);
    CHECK_EQ(out, encode_error(kSetIdleRequest));
}

TEST(make_idle_status_packs_the_support_and_session_flags) {
    const IdleConfig cfg{5, 15};
    const IdleStatus both = make_idle_status(cfg, Supported{true, true}, false, false, 0);
    CHECK_EQ(both.flags, uint8_t{0x03});
    CHECK_EQ(both.xbox_min, uint16_t{5});
    CHECK_EQ(both.ds_min, uint16_t{15});
    CHECK_EQ(make_idle_status(cfg, Supported{true, false}, false, false, 0).flags, uint8_t{0x01});
    CHECK_EQ(make_idle_status(cfg, Supported{false, true}, false, false, 0).flags, uint8_t{0x02});
    CHECK_EQ(make_idle_status(cfg, Supported{false, false}, true, false, 0).flags, uint8_t{0x04});
    CHECK_EQ(make_idle_status(cfg, Supported{false, false}, false, true, 0).flags, uint8_t{0x08});
    CHECK_EQ(make_idle_status(cfg, Supported{true, true}, true, true, 9).flags, uint8_t{0x0f});
    CHECK_EQ(make_idle_status(cfg, Supported{true, true}, true, true, 9).idle_drops, uint8_t{9});
}
