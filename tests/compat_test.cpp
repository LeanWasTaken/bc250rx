// Compatibility fixtures: the bytes a released firmware wrote to flash, and the
// requests a released host tool sends. They are written out by hand from the
// documented formats and are never regenerated from the code under test.
//
// A failure here means an update would lose a user's stored settings or
// pairings, or break an older tool: that is a breaking change. Fix the code so
// the old bytes still read (add a migration), or, when the break is deliberate,
// bump the version as described in CONTRIBUTING.md and add the new layout as a
// further fixture. Do not edit an existing fixture to make this pass.
#include "test_main.hpp"

#include <vector>

#include "core/identity_record.hpp"
#include "core/idle_config.hpp"
#include "core/pairing_slots.hpp"
#include "core/side_protocol.hpp"

using namespace bc250;

namespace {

BtAddr addr(uint8_t last) { return BtAddr{0xc0, 0xff, 0xee, 0x00, 0x00, last}; }

// A request frame: magic, protocol 1, type, payload length, payload.
std::vector<uint8_t> request(uint8_t type, std::vector<uint8_t> payload = {}) {
    std::vector<uint8_t> out{0xbc, 0x01, type, static_cast<uint8_t>(payload.size())};
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

}  // namespace

// ---- Pairing slots: format 0x01, count, then addr[6] family last_used[4, LE]

TEST(pairing_slots_written_by_the_first_release_still_load) {
    const std::vector<uint8_t> stored = {
        0x01, 0x02,                                                    // format, two entries
        0xc0, 0xff, 0xee, 0x00, 0x00, 0x01, 0x01, 0x10, 0x00, 0x00, 0x00,  // Xbox, counter 16
        0xc0, 0xff, 0xee, 0x00, 0x00, 0x02, 0x02, 0x04, 0x03, 0x02, 0x01,  // DualSense, counter 0x01020304
    };
    const auto slots = PairingSlots::deserialize(stored);
    CHECK(slots.has_value());
    CHECK_EQ(slots->slots().size(), size_t{2});
    CHECK(slots->slots()[0].addr == addr(1));
    CHECK(slots->slots()[0].family == Family::xbox_series);
    CHECK_EQ(slots->slots()[0].last_used, uint32_t{16});
    CHECK(slots->slots()[1].addr == addr(2));
    CHECK(slots->slots()[1].family == Family::dualsense);
    CHECK_EQ(slots->slots()[1].last_used, uint32_t{0x01020304});
    CHECK(slots->serialize() == stored);
}

TEST(an_empty_slot_list_from_the_first_release_still_loads) {
    const auto slots = PairingSlots::deserialize(std::vector<uint8_t>{0x01, 0x00});
    CHECK(slots.has_value());
    CHECK_EQ(slots->slots().size(), size_t{0});
}

// ---- Identity record: format 0x01, family, addr[6], DualSense feature reports

TEST(xbox_identity_record_from_the_first_release_still_loads) {
    const std::vector<uint8_t> stored = {0x01, 0x01, 0xc0, 0xff, 0xee, 0x00, 0x00, 0x07};
    const IdentityRecord r = IdentityRecord::load(stored);
    CHECK(r.family == Family::xbox_series);
    CHECK(r.addr == addr(7));
    CHECK(r.serialize() == stored);
}

TEST(dualsense_identity_record_from_the_first_release_still_loads) {
    // Report 0x05 (41 bytes), 0x09 (20) and 0x20 (64), back to back after the
    // 8-byte header. Only the report IDs are checked on load, so the filler
    // bytes stand in for a real controller's calibration data.
    std::vector<uint8_t> stored = {0x01, 0x02, 0xc0, 0xff, 0xee, 0x00, 0x00, 0x09};
    std::vector<uint8_t> reports(41 + 20 + 64, 0xa5);
    reports[0] = 0x05;
    reports[41] = 0x09;
    reports[61] = 0x20;
    stored.insert(stored.end(), reports.begin(), reports.end());
    CHECK_EQ(stored.size(), size_t{8 + 125});
    const IdentityRecord r = IdentityRecord::load(stored);
    CHECK(r.family == Family::dualsense);
    CHECK(r.addr == addr(9));
    CHECK(r.features.complete());
    CHECK(r.serialize() == stored);
}

// ---- Idle settings: format 0x01, xbox minutes u16 LE, dualsense minutes u16 LE

TEST(idle_record_from_the_first_idle_release_still_loads) {
    const std::vector<uint8_t> stored = {0x01, 0x00, 0x00, 0x0f, 0x00};  // Xbox off, DualSense 15 min
    const auto c = parse_idle(stored);
    CHECK(c.has_value());
    CHECK_EQ(c->xbox_min, uint16_t{0});
    CHECK_EQ(c->ds_min, uint16_t{15});
    CHECK(serialize_idle(*c) == stored);

    const auto big = parse_idle(std::vector<uint8_t>{0x01, 0xd0, 0x02, 0x58, 0x02});  // 720 and 600
    CHECK(big.has_value());
    CHECK_EQ(big->xbox_min, uint16_t{720});
    CHECK_EQ(big->ds_min, uint16_t{600});
}

// ---- Side channel: frames an older host tool sends

TEST(hello_request_is_answered_with_the_documented_layout) {
    // payload: protocol 1, capability bits u32 LE, firmware version text
    const auto reply = side::handle_request(request(0x01), "v0.1.0", [] { return side::StatusView{}; },
                                            [](const IdleRequest&) -> std::optional<side::IdleStatus> {
                                                return std::nullopt;
                                            });
    const std::vector<uint8_t> expected = {0xbc, 0x01, 0x81, 11, 0x01, 0x1f, 0x00, 0x00, 0x00,
                                           'v',  '0',  '.',  '1', '.',  '0'};
    CHECK(reply == expected);
}

TEST(a_tool_that_knows_only_the_first_four_capabilities_still_gets_them) {
    const auto reply = side::handle_request(request(0x01), "x", [] { return side::StatusView{}; });
    CHECK_EQ(reply.size(), size_t{4 + 5 + 1});
    CHECK_EQ(reply[5], uint8_t{0x0f});  // status, battery detail, info reader, BOOTSEL
}

TEST(status_request_reply_keeps_the_first_release_prefix) {
    side::StatusView view;
    view.family = 1;
    view.connected = 1;
    view.battery = 80;
    view.power = 2;
    view.local_addr = addr(0x42);
    const auto reply = side::handle_request(request(0x02), "v", [&] { return view; });
    const auto frame = side::parse_frame(reply);
    CHECK(frame.has_value());
    CHECK_EQ(frame->type, uint8_t{0x82});
    // family, connected, battery, power, local address (6), slot count: the
    // layout the very first status tool reads.
    CHECK_EQ(frame->payload[0], uint8_t{1});
    CHECK_EQ(frame->payload[1], uint8_t{1});
    CHECK_EQ(frame->payload[2], uint8_t{80});
    CHECK_EQ(frame->payload[3], uint8_t{2});
    CHECK_EQ(frame->payload[4], uint8_t{0xc0});
    CHECK_EQ(frame->payload[9], uint8_t{0x42});
    CHECK_EQ(frame->payload[10], uint8_t{0});
}

TEST(set_idle_request_layout_is_the_tag_and_two_little_endian_values) {
    side::IdleStatus seen{};
    static side::IdleStatus* out;
    out = &seen;
    const auto reply = side::handle_request(
        request(0x04, {'I', 'D', 0x0f, 0x00, 0xff, 0xff}), "v", [] { return side::StatusView{}; },
        [](const IdleRequest& r) -> std::optional<side::IdleStatus> {
            out->xbox_min = r.xbox_min;
            out->ds_min = r.ds_min;
            return *out;
        });
    CHECK_EQ(seen.xbox_min, uint16_t{15});
    CHECK_EQ(seen.ds_min, uint16_t{0xffff});  // 0xFFFF means unchanged
    const auto frame = side::parse_frame(reply);
    CHECK(frame.has_value());
    CHECK_EQ(frame->type, uint8_t{0x84});
}
