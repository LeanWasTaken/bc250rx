#include "test_main.hpp"

#include <array>
#include <vector>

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
        [this](uint32_t session) {
            // The stop must already have gone out on the link being dropped.
            CHECK(!bt.empty() && bt.back().first == session);
            dropped.push_back(session);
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
