#include "test_main.hpp"

#include <array>
#include <vector>

#include "core/pairing_slots.hpp"
#include "core/supervisor.hpp"
#include "xbox/gip_translate.hpp"

using namespace bc250;

namespace {

using Bytes = std::vector<uint8_t>;

// A 16-byte Series input report: sticks centred, hat released.
std::array<uint8_t, 16> idle_report() {
    std::array<uint8_t, 16> r{};
    r[0] = 0x01;
    for (size_t i : {1, 3, 5, 7}) {
        r[i + 1] = 0x80;  // 0x8000 little-endian
    }
    return r;
}

std::array<uint8_t, 16> report_with(uint8_t b14, uint8_t b15 = 0) {
    auto r = idle_report();
    r[14] = b14;
    r[15] = b15;
    return r;
}

constexpr uint8_t kBleA = 0x01;
constexpr uint8_t kBleGuide = 0x10;  // byte 15 bit 4

struct Rig {
    std::vector<Bytes> usb;
    std::vector<std::pair<uint32_t, Bytes>> bt;
    std::vector<uint32_t> dropped;
    std::vector<uint32_t> hold_ms;
    bool usb_ok = true;
    Supervisor sup{Supervisor::Io{
        [this](std::span<const uint8_t> p) {
            if (!usb_ok) {
                return false;
            }
            usb.emplace_back(p.begin(), p.end());
            return true;
        },
        [this](uint32_t session, std::span<const uint8_t> p) { bt.emplace_back(session, Bytes(p.begin(), p.end())); },
        [](std::span<const uint8_t>) { return false; },  // no HID interface on the Series identity
        [this](uint32_t session, uint32_t hold) {
            // The stop must already have gone out on the link being dropped.
            CHECK(!bt.empty() && bt.back().first == session);
            dropped.push_back(session);
            hold_ms.push_back(hold);
        },
    }};

    void connect(uint32_t session = 1) {
        sup.on_usb_mounted(true);
        sup.on_connected(session, Family::xbox_series);
        sup.tick(0);
        usb.clear();
    }
    void report(uint32_t session, std::span<const uint8_t> r) {
        sup.on_bt_report(session, r);
        sup.tick(0);
    }
};

bool is_input(const Bytes& p) { return p.size() == xbox::kGipInputLen && p[0] == 0x20; }
bool is_neutral(const Bytes& p) {
    if (!is_input(p)) {
        return false;
    }
    const auto n = xbox::gip_neutral_input(p[2]);
    return Bytes(n.begin(), n.end()) == p;
}
bool is_guide(const Bytes& p, bool pressed) {
    return p.size() == 6 && p[0] == 0x07 && p[1] == 0x20 && p[3] == 0x02 && p[4] == (pressed ? 1 : 0) && p[5] == 0x5b;
}

}  // namespace

TEST(report_forwarded_as_gip) {
    Rig r;
    r.connect();
    r.report(1, report_with(kBleA));
    CHECK_EQ(r.usb.size(), size_t{1});
    CHECK(r.usb.size() == 1 && is_input(r.usb[0]) && (r.usb[0][4] & 0x10));
}

TEST(stale_session_ignored) {
    Rig r;
    r.connect(2);
    r.report(1, report_with(kBleA));
    r.sup.on_disconnected(1);
    r.sup.tick(0);
    CHECK(r.usb.empty());
    // The live session is untouched by the stale disconnect.
    r.report(2, report_with(kBleA));
    CHECK_EQ(r.usb.size(), size_t{1});
}

TEST(disconnect_sends_neutral_first) {
    Rig r;
    r.connect();
    r.usb_ok = false;
    r.report(1, report_with(kBleA));  // queued behind a busy endpoint
    r.sup.on_disconnected(1);
    r.usb_ok = true;
    r.sup.tick(0);
    CHECK_EQ(r.usb.size(), size_t{1});
    CHECK(!r.usb.empty() && is_neutral(r.usb[0]));
}

TEST(disconnect_with_guide_held_releases_guide) {
    Rig r;
    r.connect();
    r.report(1, report_with(0, kBleGuide));
    r.usb.clear();
    r.sup.on_disconnected(1);
    r.sup.tick(0);
    CHECK_EQ(r.usb.size(), size_t{2});
    CHECK(r.usb.size() == 2 && is_neutral(r.usb[0]) && is_guide(r.usb[1], false));
    r.usb.clear();
    r.sup.tick(1);
    CHECK(r.usb.empty());
}

TEST(overflow_with_guide_held_releases_guide) {
    Rig r;
    r.connect();
    r.report(1, report_with(0, kBleGuide));
    r.usb.clear();
    r.usb_ok = false;
    for (int i = 0; i < 40; ++i) {
        r.sup.on_bt_report(1, report_with(i % 2 ? kBleA : 0, kBleGuide));
    }
    r.usb_ok = true;
    r.sup.tick(0);
    // The overflow clears the queue; whatever follows is newer than the
    // neutral and guide release, which come first.
    CHECK(r.usb.size() >= 2);
    CHECK(r.usb.size() >= 2 && is_neutral(r.usb[0]) && is_guide(r.usb[1], false));
}

TEST(overflow_without_guide_sends_only_neutral) {
    Rig r;
    r.connect();
    r.usb_ok = false;
    for (int i = 0; i < 33; ++i) {
        r.sup.on_bt_report(1, report_with(i % 2 ? kBleA : 0));
    }
    r.usb_ok = true;
    r.sup.tick(0);
    CHECK(!r.usb.empty() && is_neutral(r.usb[0]));
    CHECK(r.usb.size() < 2 || !is_guide(r.usb[1], false));
}

TEST(overflow_resends_current_state_after_recovery) {
    Rig r;
    r.connect();
    r.usb_ok = false;
    for (int i = 0; i < 40; ++i) {
        r.sup.on_bt_report(1, report_with(kBleA));
    }
    r.usb_ok = true;
    r.sup.tick(0);
    r.sup.tick(1);
    // A held button must not stay neutral just because reports stopped changing.
    CHECK(!r.usb.empty() && is_input(r.usb.back()) && (r.usb.back()[4] & 0x10));
}

TEST(guide_edge_sends_guide_packet) {
    Rig r;
    r.connect();
    r.report(1, report_with(0, kBleGuide));
    r.report(1, report_with(0, kBleGuide));  // still held: no second press
    r.report(1, report_with(0, 0));
    std::vector<Bytes> guides;
    for (const Bytes& p : r.usb) {
        if (p.size() == 6) {
            guides.push_back(p);
        }
    }
    CHECK_EQ(guides.size(), size_t{2});
    CHECK(guides.size() == 2 && is_guide(guides[0], true) && is_guide(guides[1], false));
    if (guides.size() == 2) {
        CHECK_EQ(guides[1][2], static_cast<uint8_t>(guides[0][2] + 1));
    }
}

TEST(guide_only_report_sends_guide_without_input) {
    Rig r;
    r.connect();
    const std::array<uint8_t, 2> down = {0x02, 0x01};
    r.report(1, down);
    CHECK_EQ(r.usb.size(), size_t{1});
    CHECK(r.usb.size() == 1 && is_guide(r.usb[0], true));
}

TEST(power_request_on_connect_and_guide_press) {
    Rig r;
    CHECK(!r.sup.take_power_request());
    r.connect();
    CHECK(r.sup.take_power_request());
    CHECK(!r.sup.take_power_request());
    r.report(1, report_with(0, kBleGuide));
    CHECK(r.sup.take_power_request());
    r.report(1, report_with(0, 0));  // release is not a request
    CHECK(!r.sup.take_power_request());
}

TEST(rumble_goes_to_active_session_only) {
    Rig r;
    // Host rumble: 09 00 seq len 00 mask lt rt strong weak duration delay loop
    const std::array<uint8_t, 13> rumble = {0x09, 0x00, 0x01, 0x09, 0x00, 0x0f, 10, 20, 30, 40, 50, 0, 1};
    r.sup.on_usb_out(rumble);
    CHECK(r.bt.empty());
    r.sup.on_connected(7, Family::xbox_series);
    r.sup.on_usb_out(rumble);
    CHECK_EQ(r.bt.size(), size_t{1});
    if (r.bt.size() == 1) {
        CHECK_EQ(r.bt[0].first, uint32_t{7});
        CHECK_EQ(r.bt[0].second.size(), size_t{9});
        CHECK_EQ(r.bt[0].second[0], uint8_t{0x03});
    }
    // After the controller leaves, rumble is dropped again.
    r.sup.on_disconnected(7);
    r.sup.on_usb_out(rumble);
    CHECK_EQ(r.bt.size(), size_t{1});
}

TEST(rumble_never_reaches_a_replaced_session) {
    Rig r;
    const std::array<uint8_t, 13> rumble = {0x09, 0x00, 0x01, 0x09, 0x00, 0x0f, 10, 20, 30, 40, 50, 0, 1};
    r.sup.on_connected(7, Family::xbox_series);
    r.sup.on_disconnected(7);
    r.sup.on_connected(8, Family::xbox_series);
    r.sup.on_usb_out(rumble);
    CHECK_EQ(r.bt.size(), size_t{1});
    CHECK(r.bt.size() == 1 && r.bt[0].first == 8);
}

TEST(replaced_session_gets_rumble_stop) {
    Rig r;
    r.sup.on_connected(7, Family::xbox_series);
    r.bt.clear();
    r.sup.on_connected(8, Family::xbox_series);
    // The old controller is still connected, so it is told to stop before the
    // role moves; nothing is sent to the new one.
    CHECK_EQ(r.bt.size(), size_t{1});
    if (r.bt.size() == 1) {
        const auto stop = xbox::ble_rumble_stop();
        CHECK_EQ(r.bt[0].first, uint32_t{7});
        CHECK(r.bt[0].second == Bytes(stop.begin(), stop.end()));
    }
}

// Only one controller drives input, so a replaced one is dropped rather than
// left connected and idle (its link and reports cost radio time and battery).
TEST(replaced_session_is_disconnected_after_its_stop) {
    Rig r;
    r.sup.on_connected(7, Family::xbox_series);
    r.sup.on_connected(8, Family::xbox_series);
    CHECK(r.dropped == std::vector<uint32_t>{7});
}

TEST(a_controller_that_disconnects_itself_is_not_dropped_again) {
    Rig r;
    r.sup.on_connected(7, Family::xbox_series);
    r.sup.on_disconnected(7);
    r.sup.on_connected(8, Family::xbox_series);
    CHECK(r.dropped.empty());
}

TEST(same_session_ready_again_is_not_dropped) {
    Rig r;
    r.sup.on_connected(7, Family::xbox_series);
    r.sup.on_connected(7, Family::xbox_series);
    CHECK(r.dropped.empty());
}

TEST(disconnect_sends_no_rumble_stop) {
    Rig r;
    r.sup.on_connected(7, Family::xbox_series);
    r.sup.on_disconnected(7);
    r.sup.on_connected(8, Family::xbox_series);
    CHECK(r.bt.empty());
}

TEST(first_connect_with_no_active_session_sends_none) {
    Rig r;
    r.sup.on_connected(7, Family::xbox_series);
    CHECK(r.bt.empty());
}

TEST(non_rumble_host_packets_are_not_forwarded) {
    Rig r;
    r.sup.on_connected(7, Family::xbox_series);
    const std::array<uint8_t, 4> init = {0x05, 0x20, 0x01, 0x00};
    r.sup.on_usb_out(init);
    CHECK(r.bt.empty());
}

TEST(malformed_report_keeps_last_state) {
    Rig r;
    r.connect();
    r.report(1, report_with(kBleA));
    r.usb.clear();
    auto bad = report_with(0);
    r.report(1, std::span<const uint8_t>(bad.data(), 15));
    auto wrong_id = report_with(0);
    wrong_id[0] = 0x05;
    r.report(1, wrong_id);
    CHECK(r.usb.empty());
    // The retained state is the valid one: it is what a remount replays.
    r.sup.on_usb_mounted(false);
    r.sup.on_usb_mounted(true);
    r.sup.tick(0);
    CHECK_EQ(r.usb.size(), size_t{2});
    CHECK(r.usb.size() == 2 && (r.usb[1][4] & 0x10));
}

TEST(mount_sends_neutral_then_current) {
    Rig r;
    r.sup.on_connected(1, Family::xbox_series);
    r.sup.on_bt_report(1, report_with(kBleA));
    r.sup.tick(0);
    CHECK(r.usb.empty());  // host not mounted yet
    r.sup.on_usb_mounted(true);
    r.sup.tick(1);
    CHECK_EQ(r.usb.size(), size_t{2});
    CHECK(r.usb.size() == 2 && is_neutral(r.usb[0]) && is_input(r.usb[1]) && (r.usb[1][4] & 0x10));
}

TEST(mount_without_controller_sends_neutral_only) {
    Rig r;
    r.sup.on_usb_mounted(true);
    r.sup.tick(0);
    CHECK_EQ(r.usb.size(), size_t{1});
    CHECK(r.usb.size() == 1 && is_neutral(r.usb[0]));
}

TEST(usb_busy_keeps_order) {
    Rig r;
    r.connect();
    r.usb_ok = false;
    r.sup.on_bt_report(1, report_with(kBleA));
    r.sup.on_bt_report(1, report_with(0));
    r.sup.tick(0);
    CHECK(r.usb.empty());
    r.usb_ok = true;
    r.sup.tick(1);
    CHECK_EQ(r.usb.size(), size_t{2});
    CHECK(r.usb.size() == 2 && (r.usb[0][4] & 0x10) && !(r.usb[1][4] & 0x10));
    if (r.usb.size() == 2) {
        CHECK_EQ(r.usb[1][2], static_cast<uint8_t>(r.usb[0][2] + 1));
    }
}

TEST(input_sequence_counts_per_packet) {
    Rig r;
    r.connect();
    r.report(1, report_with(kBleA));
    r.report(1, report_with(0));
    CHECK_EQ(r.usb.size(), size_t{2});
    if (r.usb.size() == 2) {
        CHECK_EQ(r.usb[1][2], static_cast<uint8_t>(r.usb[0][2] + 1));
    }
}

TEST(unmount_drops_queue_and_remount_starts_over) {
    Rig r;
    r.connect();
    r.usb_ok = false;
    r.sup.on_bt_report(1, report_with(kBleA));
    r.sup.on_usb_mounted(false);
    r.usb_ok = true;
    r.sup.tick(0);
    CHECK(r.usb.empty());
}

TEST(reconnect_without_disconnect_neutralises_old_session) {
    Rig r;
    r.connect(1);
    r.report(1, report_with(kBleA));
    r.usb.clear();
    r.sup.on_connected(2, Family::xbox_series);
    r.sup.tick(0);
    CHECK(!r.usb.empty() && is_neutral(r.usb[0]));
    r.usb.clear();
    r.report(1, report_with(kBleA));
    CHECK(r.usb.empty());
}

namespace {

// Presses Guide so the host has accepted the press, then leaves the endpoint busy.
void guide_held_on_host(Rig& r) {
    r.connect();
    r.report(1, report_with(0, kBleGuide));
    CHECK_EQ(r.usb.size(), size_t{2});
    r.usb.clear();
}

size_t count_guide(const std::vector<Bytes>& v, bool pressed) {
    size_t n = 0;
    for (const Bytes& p : v) {
        n += is_guide(p, pressed) ? 1 : 0;
    }
    return n;
}

}  // namespace

TEST(queued_guide_release_survives_disconnect) {
    Rig r;
    guide_held_on_host(r);
    r.usb_ok = false;
    r.sup.on_bt_report(1, report_with(0, 0));  // release queued, not delivered
    r.sup.on_disconnected(1);
    r.usb_ok = true;
    r.sup.tick(0);
    CHECK_EQ(r.usb.size(), size_t{2});
    CHECK(r.usb.size() == 2 && is_neutral(r.usb[0]) && is_guide(r.usb[1], false));
    CHECK_EQ(count_guide(r.usb, true), size_t{0});
}

TEST(guide_release_as_overflowing_push_is_not_lost) {
    Rig r;
    guide_held_on_host(r);
    r.usb_ok = false;
    // 31 inputs fill all but one slot; the release's input packet is the 32nd
    // and the Guide release itself is the 33rd push.
    for (int i = 0; i < 31; ++i) {
        r.sup.on_bt_report(1, report_with(i % 2 ? kBleA : 0, kBleGuide));
    }
    r.sup.on_bt_report(1, report_with(0, 0));
    r.usb_ok = true;
    r.sup.tick(0);
    CHECK(r.usb.size() >= 2 && is_neutral(r.usb[0]) && is_guide(r.usb[1], false));
    CHECK_EQ(count_guide(r.usb, true), size_t{0});
}

TEST(undelivered_guide_press_needs_no_release) {
    Rig r;
    r.connect();
    r.usb_ok = false;
    r.sup.on_bt_report(1, report_with(0, kBleGuide));  // press queued only
    r.sup.on_disconnected(1);
    r.usb_ok = true;
    r.sup.tick(0);
    CHECK_EQ(r.usb.size(), size_t{1});
    CHECK(r.usb.size() == 1 && is_neutral(r.usb[0]));
}

TEST(mount_with_guide_pressed_on_host_releases_it_after_neutral) {
    Rig r;
    guide_held_on_host(r);
    r.sup.on_bt_report(1, report_with(0, 0));  // BLE released; release delivered
    r.usb.clear();
    r.sup.on_bt_report(1, report_with(0, kBleGuide));  // pressed again, delivered
    r.sup.on_bt_report(1, report_with(0, 0));
    r.usb_ok = false;
    r.sup.on_bt_report(1, report_with(0, kBleGuide));
    r.usb_ok = true;
    r.sup.tick(0);
    r.usb.clear();
    // A mount notification without a preceding unmount: the host may still
    // hold the press it accepted, so neutral is followed by a release.
    r.sup.on_usb_mounted(true);
    r.sup.tick(1);
    CHECK(r.usb.size() >= 2 && is_neutral(r.usb[0]) && is_guide(r.usb[1], false));
}

TEST(battery_kept_for_active_session) {
    Rig r;
    r.connect(1);
    r.sup.on_battery(1, BatteryState{70, PowerSource::unknown}, 1234);
    const auto b = r.sup.battery();
    CHECK(b.has_value());
    CHECK(b && b->first.percent == 70);
    CHECK(b && b->first.source == PowerSource::unknown);
    CHECK(b && b->second == 1234u);
}

TEST(battery_cleared_on_disconnect) {
    Rig r;
    r.connect(1);
    r.sup.on_battery(1, BatteryState{70, PowerSource::unknown}, 10);
    r.sup.on_disconnected(1);
    CHECK(!r.sup.battery().has_value());
}

TEST(battery_from_stale_session_ignored) {
    Rig r;
    r.connect(2);
    r.sup.on_battery(1, BatteryState{40, PowerSource::unknown}, 10);  // older session
    CHECK(!r.sup.battery().has_value());
    r.sup.on_battery(2, BatteryState{70, PowerSource::unknown}, 11);
    r.sup.on_battery_failed(1);  // a stale failure must not clear the live value
    CHECK(r.sup.battery().has_value());
    r.sup.on_disconnected(2);
    r.sup.on_battery(2, BatteryState{70, PowerSource::unknown}, 12);  // after disconnect
    CHECK(!r.sup.battery().has_value());
}

TEST(new_session_starts_unknown) {
    Rig r;
    r.connect(1);
    r.sup.on_battery(1, BatteryState{70, PowerSource::unknown}, 10);
    r.sup.on_connected(2, Family::xbox_series);  // replaces session 1 without a disconnect
    CHECK(!r.sup.battery().has_value());
}

TEST(read_failure_invalidates) {
    Rig r;
    r.connect(1);
    r.sup.on_battery(1, BatteryState{70, PowerSource::unknown}, 10);
    // The decision to invalidate (3 consecutive failed reads) belongs to
    // BatteryPoll; the supervisor only drops the value it is told to drop.
    r.sup.on_battery_failed(1);
    CHECK(!r.sup.battery().has_value());
    r.sup.on_battery(1, BatteryState{60, PowerSource::unknown}, 20);
    CHECK(r.sup.battery().has_value());
    CHECK(r.sup.battery() && r.sup.battery()->first.percent == 60);
}

TEST(quiet_source_keeps_value) {
    Rig r;
    r.connect(1);
    r.sup.on_battery(1, BatteryState{70, PowerSource::unknown}, 1000);
    r.sup.tick(1000 + 10 * 60 * 1000);
    const auto b = r.sup.battery();
    CHECK(b.has_value());
    CHECK(b && b->first.percent == 70);
    CHECK(b && b->second == 1000u);  // the update time stays, so the age grows
}

TEST(a_takeover_refuses_the_dropped_controller_for_the_takeover_hold) {
    Rig r;
    r.connect(1);
    r.sup.on_connected(2, Family::xbox_series);
    CHECK_EQ(r.dropped.size(), size_t{1});
    CHECK_EQ(r.hold_ms.size(), size_t{1});
    if (r.hold_ms.size() == 1) {
        CHECK_EQ(r.hold_ms[0], ReconnectHold::kHoldMs);
    }
}

// ---- idle shutoff ---------------------------------------------------------

namespace {

constexpr uint32_t kMin = 60000;

BtAddr pad(uint8_t last) { return BtAddr{0xc0, 0xff, 0xee, 0x00, 0x00, last}; }

// A ready Xbox session whose controller address is known, on a fake clock.
void ready(Rig& r, uint32_t session, uint8_t who, uint32_t now) {
    r.sup.on_usb_mounted(true);
    r.sup.on_ready(session, Family::xbox_series, pad(who), now);
    r.sup.tick(now);
}

// As main does: the poll's clock is set before the report is delivered.
void rep(Rig& r, uint32_t session, std::span<const uint8_t> report, uint32_t now) {
    r.sup.advance(now);
    r.sup.on_bt_report(session, report);
    r.sup.tick(now);
}

}  // namespace

TEST(idle_expiry_stops_the_motors_then_drops_the_link_once) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{2, 0});
    r.sup.tick(2 * kMin - 1);
    CHECK(r.sup.connected());
    CHECK(r.dropped.empty());
    r.sup.tick(2 * kMin);
    CHECK(!r.sup.connected());
    CHECK_EQ(r.dropped.size(), size_t{1});
    CHECK_EQ(r.hold_ms.size(), size_t{1});
    if (r.hold_ms.size() == 1) {
        CHECK_EQ(r.hold_ms[0], kIdleHoldMs);
    }
    const auto stop = xbox::ble_rumble_stop();
    CHECK(!r.bt.empty() && r.bt.back().second == Bytes(stop.begin(), stop.end()));
    CHECK_EQ(r.sup.idle_drops(), uint8_t{1});
    r.sup.tick(10 * kMin);
    CHECK_EQ(r.dropped.size(), size_t{1});
    CHECK_EQ(r.sup.idle_drops(), uint8_t{1});
}

TEST(idle_expiry_neutralises_the_host_even_if_the_platform_drop_does_nothing) {
    // The Rig's bt_disconnect only records, as a real drop that found no link.
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{2, 0});
    r.report(1, report_with(kBleA));
    r.usb.clear();
    r.sup.tick(2 * kMin);
    CHECK(!r.sup.connected());
    CHECK(!r.usb.empty() && is_neutral(r.usb.back()));
}

TEST(idle_activity_postpones_the_expiry_and_stale_sessions_do_not) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{2, 0});
    rep(r, 1, report_with(0), 10000);                        // baseline
    rep(r, 1, report_with(kBleA), 90000);                    // activity at 1:30
    CHECK(r.dropped.empty());
    r.sup.tick(90000 + 2 * kMin - 1);
    CHECK(r.dropped.empty());
    r.sup.on_bt_report(9, report_with(0));                   // another session: ignored
    r.sup.on_bt_report(9, report_with(kBleA));
    r.sup.tick(90000 + 2 * kMin);
    CHECK_EQ(r.dropped.size(), size_t{1});
}

TEST(idle_a_held_button_is_one_activity_and_then_idles) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{2, 0});
    rep(r, 1, report_with(0), 1000);
    rep(r, 1, report_with(kBleA), 2000);
    for (uint32_t t = 3000; t < 2000 + 2 * kMin; t += 1000) {
        rep(r, 1, report_with(kBleA), t);
    }
    CHECK(r.dropped.empty());
    rep(r, 1, report_with(kBleA), 2000 + 2 * kMin);
    CHECK_EQ(r.dropped.size(), size_t{1});
}

TEST(idle_a_new_session_restarts_the_timer_and_the_old_pad_gets_the_takeover_hold) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{2, 0});
    r.sup.on_ready(2, Family::xbox_series, pad(2), kMin);
    r.sup.tick(kMin);
    CHECK_EQ(r.dropped.size(), size_t{1});
    CHECK(r.hold_ms.size() == 1 && r.hold_ms[0] == ReconnectHold::kHoldMs);
    r.sup.tick(2 * kMin);  // would be the old deadline
    CHECK(r.sup.connected());
    r.sup.tick(3 * kMin);
    CHECK(!r.sup.connected());
    CHECK_EQ(r.dropped.size(), size_t{2});
}

TEST(idle_same_poll_expiry_and_a_ready_for_another_pad_keeps_the_new_session) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{2, 0});
    // The drain runs before tick: the new pad's ready replaces the session.
    r.sup.on_ready(2, Family::xbox_series, pad(2), 2 * kMin);
    r.sup.tick(2 * kMin);
    CHECK(r.sup.connected());
    CHECK_EQ(r.sup.idle_drops(), uint8_t{0});
    CHECK_EQ(r.dropped.size(), size_t{1});
    CHECK(r.hold_ms.size() == 1 && r.hold_ms[0] == ReconnectHold::kHoldMs);
}

TEST(idle_a_late_disconnect_event_for_the_dropped_session_is_ignored) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{2, 0});
    r.sup.tick(2 * kMin);
    r.sup.on_ready(2, Family::xbox_series, pad(2), 2 * kMin + 5);
    r.sup.on_disconnected(1);  // the platform's late event
    r.sup.tick(2 * kMin + 5);
    CHECK(r.sup.connected());
}

TEST(idle_runs_while_the_host_is_not_mounted) {
    Rig r;
    r.sup.on_ready(1, Family::xbox_series, pad(1), 0);
    r.sup.set_idle_config(IdleConfig{2, 0});
    r.sup.on_usb_mounted(false);
    r.sup.tick(2 * kMin);
    CHECK(!r.sup.connected());
    CHECK_EQ(r.dropped.size(), size_t{1});
}

TEST(idle_overflow_keeps_the_timer) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{2, 0});
    r.sup.advance(kMin);
    r.sup.on_bt_overflow(1);
    r.sup.tick(2 * kMin);
    CHECK_EQ(r.dropped.size(), size_t{1});
}

TEST(idle_a_changed_timeout_restarts_the_timer_only_when_the_active_value_changes) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{5, 0});
    r.sup.tick(4 * kMin);
    r.sup.set_idle_config(IdleConfig{5, 30});  // the other family: no restart
    r.sup.tick(5 * kMin);
    CHECK_EQ(r.dropped.size(), size_t{1});
}

TEST(idle_a_double_ready_of_the_same_session_restarts_the_timer_without_a_drop) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{2, 0});
    r.sup.on_ready(1, Family::xbox_series, pad(1), kMin);
    r.sup.tick(kMin);
    CHECK(r.dropped.empty());
    CHECK(r.sup.take_power_request());
    r.sup.tick(2 * kMin);
    CHECK(r.sup.connected());
    r.sup.tick(3 * kMin);
    CHECK(!r.sup.connected());
}

TEST(idle_the_clock_is_forward_only_and_wrap_safe) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{2, 0});
    r.sup.advance(3 * kMin);
    r.sup.tick(0);  // a late helper call must not rewind the clock
    CHECK(!r.sup.connected());

    Rig w;
    const uint32_t start = 0xfffffff0u;
    w.sup.on_usb_mounted(true);
    w.sup.on_ready(1, Family::xbox_series, pad(1), start);
    w.sup.set_idle_config(IdleConfig{2, 0});
    w.sup.tick(start + 2 * kMin - 1);
    CHECK(w.sup.connected());
    w.sup.tick(start + 2 * kMin);  // wrapped past 2^32
    CHECK(!w.sup.connected());
}

TEST(idle_the_first_clock_set_rebases_a_session_started_with_the_legacy_entry) {
    Rig r;
    r.sup.on_usb_mounted(true);
    r.sup.on_connected(1, Family::xbox_series);  // stamped at the cached time 0
    r.sup.set_idle_config(IdleConfig{2, 0});
    r.sup.tick(0x90000000u);  // a far first clock must not expire it
    CHECK(r.sup.connected());
    r.sup.tick(0x90000000u + 2 * kMin);
    CHECK(!r.sup.connected());
}

TEST(idle_a_config_set_before_any_clock_call_expires_nothing) {
    Rig r;
    r.sup.set_idle_config(IdleConfig{2, 0});
    r.sup.on_ready(1, Family::xbox_series, pad(1), 0x40000000u);
    r.sup.tick(0x40000000u);
    CHECK(r.sup.connected());
}

TEST(idle_a_huge_timeout_never_expires_and_is_clamped_to_off) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{65535, 65535});
    CHECK_EQ(r.sup.idle_config().xbox_min, uint16_t{0});
    r.sup.tick(0x70000000u);
    CHECK(r.sup.connected());
}

TEST(idle_disconnect_ends_the_timer_and_the_next_session_rebases_the_detector) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{2, 0});
    r.sup.on_disconnected(1);
    r.sup.tick(10 * kMin);
    CHECK_EQ(r.sup.idle_drops(), uint8_t{0});
    CHECK(r.dropped.empty());
}

TEST(idle_drops_saturate_at_255) {
    Rig r;
    r.sup.on_usb_mounted(true);
    r.sup.set_idle_config(IdleConfig{2, 0});
    uint32_t t = 0;
    for (int i = 0; i < 260; ++i) {
        r.sup.on_ready(1 + i, Family::xbox_series, pad(i & 1), t);  // not the pad just dropped
        r.sup.tick(t);
        t += 2 * kMin;
        r.sup.tick(t);
    }
    CHECK_EQ(r.sup.idle_drops(), uint8_t{255});
}

TEST(idle_return_inside_the_window_requests_no_wake_and_is_not_idle_dropped) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{2, 0});
    r.sup.take_power_request();
    r.sup.tick(2 * kMin);  // dropped at T = 2 min
    CHECK(!r.sup.connected());
    r.sup.take_power_request();
    const uint32_t t = 2 * kMin + kReturnWindowMs - 1;
    r.sup.on_ready(2, Family::xbox_series, pad(1), t);
    CHECK(!r.sup.take_power_request());
    CHECK(r.sup.ineffective());
    r.sup.tick(t + 10 * kMin);  // untouched: never dropped, never wakes
    CHECK(r.sup.connected());
    CHECK(!r.sup.take_power_request());
    CHECK_EQ(r.sup.idle_drops(), uint8_t{1});
}

TEST(idle_return_clears_the_mark_and_wakes_on_the_first_real_activity) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{2, 0});
    r.sup.tick(2 * kMin);
    const uint32_t t = 2 * kMin + 30000;
    r.sup.on_ready(2, Family::xbox_series, pad(1), t);
    r.sup.take_power_request();
    rep(r, 2, report_with(0), t + 1000);  // baseline: not activity
    CHECK(r.sup.ineffective());
    CHECK(!r.sup.take_power_request());
    rep(r, 2, report_with(kBleA), t + 2000);
    CHECK(!r.sup.ineffective());
    CHECK(r.sup.take_power_request());
    r.sup.tick(t + 2000 + 2 * kMin);  // idle drop works again
    CHECK(!r.sup.connected());
}

TEST(idle_a_session_at_the_window_is_a_normal_connect) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{2, 0});
    r.sup.tick(2 * kMin);
    r.sup.take_power_request();
    r.sup.on_ready(2, Family::xbox_series, pad(1), 2 * kMin + kReturnWindowMs);
    CHECK(r.sup.take_power_request());
    CHECK(!r.sup.ineffective());
}

TEST(idle_a_return_by_a_different_address_or_the_legacy_entry_is_normal) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{2, 0});
    r.sup.tick(2 * kMin);
    r.sup.take_power_request();
    r.sup.on_ready(2, Family::xbox_series, pad(7), 2 * kMin + 1000);
    CHECK(r.sup.take_power_request());
    CHECK(!r.sup.ineffective());

    Rig l;
    ready(l, 1, 1, 0);
    l.sup.set_idle_config(IdleConfig{2, 0});
    l.sup.tick(2 * kMin);
    l.sup.take_power_request();
    l.sup.on_connected(2, Family::xbox_series);
    CHECK(l.sup.take_power_request());
    CHECK(!l.sup.ineffective());
}

TEST(idle_the_drop_record_is_cleared_when_another_pad_became_active) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{2, 0});
    r.sup.tick(2 * kMin);                                           // pad 1 dropped
    r.sup.on_ready(2, Family::xbox_series, pad(2), 2 * kMin + 5000);  // pad 2 active
    r.sup.take_power_request();
    r.sup.on_ready(3, Family::xbox_series, pad(1), 2 * kMin + 10000);  // pad 1 returns
    CHECK(r.sup.take_power_request());  // a normal takeover session
    CHECK(!r.sup.ineffective());
    CHECK(!r.hold_ms.empty() && r.hold_ms.back() == ReconnectHold::kHoldMs);
}

TEST(idle_the_drop_record_does_not_alias_after_the_counter_wraps) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{2, 0});
    r.sup.tick(2 * kMin);  // dropped at T
    const uint32_t t = 2 * kMin;
    r.sup.tick(t + 0x70000000u);
    r.sup.tick(t + 0xe0000000u);
    r.sup.take_power_request();
    r.sup.on_ready(2, Family::xbox_series, pad(1), t);  // the counter shows T again
    CHECK(r.sup.take_power_request());
    CHECK(!r.sup.ineffective());
}

TEST(idle_a_guide_edge_still_requests_power_on_a_return_session) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{2, 0});
    r.sup.tick(2 * kMin);
    const uint32_t t = 2 * kMin + 1000;
    r.sup.on_ready(2, Family::xbox_series, pad(1), t);
    r.sup.take_power_request();
    rep(r, 2, report_with(0, 0), t + 100);
    rep(r, 2, report_with(0, kBleGuide), t + 200);
    CHECK(r.sup.take_power_request());
}

TEST(idle_quiet_follows_activity_host_output_and_overflow) {
    Rig r;
    CHECK(r.sup.quiet(0));  // no session
    ready(r, 1, 1, 0);
    CHECK(r.sup.quiet(0));  // nothing has happened yet
    rep(r, 1, report_with(0), 1000);
    rep(r, 1, report_with(kBleA), 2000);
    CHECK(!r.sup.quiet(2000 + 9999));
    CHECK(r.sup.quiet(2000 + 10000));
    // Host output within 10 s.
    r.sup.advance(100000);
    const uint8_t rumble[] = {0x09, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    r.sup.on_usb_out(rumble);
    CHECK(!r.sup.quiet(100000 + 9999));
    CHECK(r.sup.quiet(100000 + 10000));
    // An overflow within 10 s.
    r.sup.advance(200000);
    r.sup.on_bt_overflow(1);
    CHECK(!r.sup.quiet(200000 + 9999));
    CHECK(r.sup.quiet(200000 + 10000));
}

TEST(idle_quiet_stamps_activity_even_when_the_timeout_is_off) {
    Rig r;
    ready(r, 1, 1, 0);  // default config {0,0}
    rep(r, 1, report_with(0), 1000);
    rep(r, 1, report_with(kBleA), 2000);
    CHECK(!r.sup.quiet(5000));
}

TEST(idle_quiet_is_true_past_two_to_the_31_ms_with_unset_stamps) {
    Rig r;
    ready(r, 1, 1, 0);
    CHECK(r.sup.quiet(0x80000000u + 5));
}

TEST(idle_a_charging_xbox_is_not_exempt) {
    // Xbox reports no power source, so the timer just runs.
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{2, 0});
    r.sup.tick(2 * kMin);
    CHECK(!r.sup.connected());
}
