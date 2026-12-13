#include "test_main.hpp"

#include <array>
#include <vector>

#include "core/pairing_slots.hpp"
#include "core/supervisor.hpp"
#include "sony/ds5_translate.hpp"
#include "xbox/gip_translate.hpp"

using namespace bc250;

namespace {

using Bytes = std::vector<uint8_t>;

// A Bluetooth 0x31 report: sticks centred, hat released, `status` battery.
std::array<uint8_t, sony::kBtInputLen> ds_report(uint8_t buttons0 = 0x08, uint8_t buttons2 = 0, uint8_t status = 0x05) {
    std::array<uint8_t, sony::kBtInputLen> r{};
    r[0] = 0x31;
    for (size_t i = 2; i <= 5; ++i) {
        r[i] = 0x80;
    }
    r[2 + 7] = buttons0;  // common offset 7: buttons[0]
    r[2 + 9] = buttons2;  // buttons[2]: PS at bit 0
    r[2 + 52] = status;
    return r;
}

constexpr uint8_t kCross = 0x28;  // hat released (8) plus Cross (bit 5)

struct Rig {
    std::vector<Bytes> gip;
    std::vector<Bytes> hid;
    std::vector<std::pair<uint32_t, Bytes>> bt;
    std::vector<uint32_t> dropped;
    std::vector<uint32_t> hold_ms;
    bool hid_ok = true;
    Supervisor sup{Supervisor::Io{
        [this](std::span<const uint8_t> p) {
            gip.emplace_back(p.begin(), p.end());
            return true;
        },
        [this](uint32_t session, std::span<const uint8_t> p) { bt.emplace_back(session, Bytes(p.begin(), p.end())); },
        [this](std::span<const uint8_t> p) {
            if (!hid_ok) {
                return false;
            }
            hid.emplace_back(p.begin(), p.end());
            return true;
        },
        [this](uint32_t session, uint32_t hold) {
            // The stop must already have gone out on the link being dropped.
            CHECK(!bt.empty() && bt.back().first == session);
            dropped.push_back(session);
            hold_ms.push_back(hold);
        },
    }};

    void connect(uint32_t session = 1) {
        sup.on_usb_mounted(true, Family::dualsense);
        sup.on_connected(session, Family::dualsense);
        sup.tick(0);
        hid.clear();
    }
    void report(uint32_t session, std::span<const uint8_t> r, uint32_t now = 0) {
        sup.on_bt_report(session, r);
        sup.tick(now);
    }
};

bool is_neutral(const Bytes& p, uint8_t status) {
    const auto n = sony::usb_neutral_input(status);
    return Bytes(n.begin(), n.end()) == p;
}

}  // namespace

TEST(ds_report_forwarded_as_usb_report_1) {
    Rig r;
    r.connect();
    r.report(1, ds_report(kCross));
    CHECK_EQ(r.hid.size(), size_t{1});
    CHECK(r.hid.size() == 1 && r.hid[0].size() == sony::kUsbInputLen && r.hid[0][0] == 0x01 &&
          r.hid[0][8] == kCross);
    CHECK(r.gip.empty());
}

TEST(ds_mount_sends_neutral_with_unknown_battery) {
    Rig r;
    r.sup.on_usb_mounted(true, Family::dualsense);
    r.sup.tick(0);
    CHECK_EQ(r.hid.size(), size_t{1});
    CHECK(r.hid.size() == 1 && is_neutral(r.hid[0], sony::kStatusUnknown));
}

// HID is level-triggered: only the newest state matters, so a busy endpoint
// keeps the latest report instead of a queue.
TEST(ds_busy_endpoint_sends_only_the_latest_state) {
    Rig r;
    r.connect();
    r.hid_ok = false;
    r.report(1, ds_report(kCross));
    r.report(1, ds_report(0x08));
    r.hid_ok = true;
    r.sup.tick(0);
    CHECK_EQ(r.hid.size(), size_t{1});
    CHECK(r.hid.size() == 1 && r.hid[0][8] == 0x08);
    r.sup.tick(1);
    CHECK_EQ(r.hid.size(), size_t{1});
}

TEST(ds_disconnect_replaces_pending_state_with_neutral) {
    Rig r;
    r.connect();
    r.hid_ok = false;
    r.report(1, ds_report(kCross));
    r.sup.on_disconnected(1);
    r.hid_ok = true;
    r.sup.tick(0);
    CHECK_EQ(r.hid.size(), size_t{1});
    CHECK(r.hid.size() == 1 && is_neutral(r.hid[0], sony::kStatusUnknown));
}

TEST(ds_overflow_sends_neutral_keeping_the_battery) {
    Rig r;
    r.connect();
    r.report(1, ds_report(kCross, 0, 0x07));
    r.hid.clear();
    r.sup.on_bt_overflow(1);
    r.sup.tick(0);
    CHECK_EQ(r.hid.size(), size_t{1});
    CHECK(r.hid.size() == 1 && is_neutral(r.hid[0], 0x07));
}

TEST(ds_ps_press_requests_power_once_per_press) {
    Rig r;
    r.connect();
    CHECK(r.sup.take_power_request());  // the connect itself
    r.report(1, ds_report(0x08, 0x01));
    CHECK(r.sup.take_power_request());
    r.report(1, ds_report(0x08, 0x01));
    CHECK(!r.sup.take_power_request());
    r.report(1, ds_report(0x08, 0x00));
    r.report(1, ds_report(0x08, 0x01));
    CHECK(r.sup.take_power_request());
}

TEST(ds_battery_comes_from_the_status_byte) {
    Rig r;
    r.connect();
    CHECK(!r.sup.battery().has_value());
    r.report(1, ds_report(0x08, 0, 0x14), 500);  // charging, 45 %
    const auto b = r.sup.battery();
    CHECK(b.has_value());
    CHECK(b.has_value() && b->first.percent == 45 && b->first.source == PowerSource::usb && b->second == 500);
    r.report(1, ds_report(0x08, 0, 0xb4), 600);  // temperature error: no reading
    CHECK(!r.sup.battery().has_value());
}

TEST(ds_host_output_goes_to_the_controller) {
    Rig r;
    r.connect();
    Bytes out(63, 0);
    out[0] = 0x02;
    out[3] = 0x40;  // motor right
    r.sup.on_hid_out(out);
    CHECK_EQ(r.bt.size(), size_t{1});
    CHECK(r.bt.size() == 1 && r.bt[0].first == 1 && r.bt[0].second.size() == sony::kBtOutputLen &&
          r.bt[0].second[1] == 0x31 && r.bt[0].second[6] == 0x40);
    r.sup.on_hid_out(out);
    CHECK(r.bt.size() == 2 && r.bt[1].second[2] == 0x10);  // sequence advances
}

TEST(ds_host_output_ignored_without_a_dualsense) {
    Rig r;
    r.sup.on_usb_mounted(true, Family::dualsense);
    r.sup.on_connected(1, Family::xbox_series);
    Bytes out(63, 0);
    out[0] = 0x02;
    r.sup.on_hid_out(out);
    CHECK(r.bt.empty());
}

TEST(superseded_dualsense_gets_a_stop) {
    Rig r;
    r.connect(1);
    r.sup.on_connected(2, Family::dualsense);
    CHECK_EQ(r.bt.size(), size_t{1});
    CHECK(r.bt.size() == 1 && r.bt[0].first == 1 && r.bt[0].second[4] == 0x0f);
}

// While the host sees the Series identity, a DualSense session sends nothing
// on GIP; the old identity only gets its neutral.
TEST(dualsense_on_gip_identity_sends_neutral_only) {
    Rig r;
    r.sup.on_usb_mounted(true, Family::xbox_series);
    r.sup.on_connected(1, Family::xbox_series);
    r.sup.tick(0);
    r.gip.clear();
    r.sup.on_connected(2, Family::dualsense);
    r.sup.tick(0);
    CHECK_EQ(r.gip.size(), size_t{1});
    const auto n = xbox::gip_neutral_input(r.gip.empty() ? 0 : r.gip[0][2]);
    CHECK(!r.gip.empty() && r.gip[0] == Bytes(n.begin(), n.end()));
    r.report(2, ds_report(kCross));
    CHECK_EQ(r.gip.size(), size_t{1});
    CHECK(r.hid.empty());
    CHECK(r.sup.drained());
}

TEST(xbox_session_sends_nothing_on_the_dualsense_identity) {
    Rig r;
    r.sup.on_usb_mounted(true, Family::dualsense);
    r.sup.tick(0);
    r.hid.clear();
    r.sup.on_connected(1, Family::xbox_series);
    r.sup.tick(0);
    std::array<uint8_t, 16> xr{};
    xr[0] = 0x01;
    r.sup.on_bt_report(1, xr);
    r.sup.tick(0);
    CHECK(r.gip.empty());
    // Only the neutral the connect produced reaches the HID interface.
    for (const Bytes& p : r.hid) {
        CHECK(is_neutral(p, sony::kStatusUnknown));
    }
}

TEST(drained_reports_pending_hid_state) {
    Rig r;
    r.connect();
    r.hid_ok = false;
    r.report(1, ds_report(kCross));
    CHECK(!r.sup.drained());
    r.hid_ok = true;
    r.sup.tick(0);
    CHECK(r.sup.drained());
}

TEST(a_takeover_stops_the_dualsense_then_drops_it_with_the_takeover_hold) {
    Rig r;
    r.connect(1);
    r.sup.on_connected(2, Family::dualsense);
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

void ready(Rig& r, uint32_t session, uint8_t who, uint32_t now) {
    r.sup.on_usb_mounted(true, Family::dualsense);
    r.sup.on_ready(session, Family::dualsense, pad(who), now);
    r.sup.tick(now);
    r.hid.clear();
}

// status: high nibble 0 discharging, 1 charging, 2 full, others fault/unknown.
void rep(Rig& r, uint8_t buttons0, uint8_t status, uint32_t now) {
    r.sup.advance(now);  // as main does: the clock is set before the report
    r.sup.on_bt_report(1, ds_report(buttons0, 0, status));
    r.sup.tick(now);
}

}  // namespace

TEST(ds_idle_expiry_stops_the_output_then_drops_with_the_idle_hold) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{0, 15});
    r.sup.tick(15 * kMin - 1);
    CHECK(r.dropped.empty());
    r.sup.tick(15 * kMin);
    CHECK(!r.sup.connected());
    CHECK_EQ(r.dropped.size(), size_t{1});
    CHECK(r.hold_ms.size() == 1 && r.hold_ms[0] == kIdleHoldMs);
    const auto stop = sony::bt_output_stop(0);
    CHECK(!r.bt.empty() && r.bt.back().second.size() == stop.size());
    CHECK(!r.hid.empty() && is_neutral(r.hid.back(), sony::kStatusUnknown));
    CHECK_EQ(r.sup.idle_drops(), uint8_t{1});
}

TEST(ds_idle_imu_and_status_noise_do_not_postpone_the_expiry) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{0, 15});
    rep(r, 0x08, 0x05, 1000);  // baseline
    for (uint32_t t = 2000; t < 15 * kMin; t += 1000) {
        auto rpt = ds_report(0x08, 0, 0x05 + (t / 1000) % 8);
        rpt[2 + 16] = static_cast<uint8_t>(t);  // IMU byte
        r.sup.advance(t);
        r.sup.on_bt_report(1, rpt);
        r.sup.tick(t);
    }
    CHECK(r.sup.connected());  // streaming noise right up to the timeout
    r.sup.tick(15 * kMin);
    CHECK(!r.sup.connected());
}

TEST(ds_idle_a_button_press_among_noise_postpones_the_expiry) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{0, 15});
    rep(r, 0x08, 0x05, 1000);  // baseline
    for (uint32_t t = 2000; t < 10 * kMin; t += 1000) {
        auto rpt = ds_report(0x08, 0, 0x05 + (t / 1000) % 8);
        rpt[2 + 16] = static_cast<uint8_t>(t);
        r.sup.advance(t);
        r.sup.on_bt_report(1, rpt);
        r.sup.tick(t);
    }
    rep(r, kCross, 0x05, 10 * kMin);  // a real press at 10 min
    r.sup.tick(25 * kMin - 1);
    CHECK(r.sup.connected());
    r.sup.tick(25 * kMin);
    CHECK(!r.sup.connected());
}

TEST(ds_idle_a_charging_pad_is_never_dropped_and_unplug_restarts_the_timeout) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{0, 15});
    rep(r, 0x08, 0x15, 1000);  // charging
    r.sup.tick(40 * kMin);
    CHECK(r.sup.connected());
    rep(r, 0x08, 0x05, 40 * kMin);  // unplugged, no input
    r.sup.tick(40 * kMin + 15 * kMin - 1);
    CHECK(r.sup.connected());
    r.sup.tick(40 * kMin + 15 * kMin);
    CHECK(!r.sup.connected());
}

TEST(ds_idle_full_and_fault_status_nibbles_also_hold_the_timer) {
    for (uint8_t status : {0x25, 0xa5, 0xb5}) {
        Rig r;
        ready(r, 1, 1, 0);
        r.sup.set_idle_config(IdleConfig{0, 15});
        rep(r, 0x08, status, 1000);
        r.sup.tick(60 * kMin);
        CHECK(r.sup.connected());
    }
}

TEST(ds_idle_input_after_unplug_behaves_normally) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{0, 15});
    rep(r, 0x08, 0x15, 1000);
    rep(r, 0x08, 0x05, 30 * kMin);       // unplug
    rep(r, kCross, 0x05, 35 * kMin);     // a press 5 min later
    r.sup.tick(35 * kMin + 15 * kMin - 1);
    CHECK(r.sup.connected());
    r.sup.tick(35 * kMin + 15 * kMin);
    CHECK(!r.sup.connected());
}

TEST(ds_idle_a_charging_hold_does_not_touch_the_quiet_stamp) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{0, 15});
    rep(r, 0x08, 0x15, 1000);
    rep(r, 0x08, 0x15, 20 * kMin);
    CHECK(r.sup.quiet(20 * kMin));
}

TEST(ds_idle_the_neutral_status_after_a_double_ready_is_not_read_as_charging) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{0, 15});
    rep(r, 0x08, 0x05, 1000);
    r.sup.on_ready(1, Family::dualsense, pad(1), 5 * kMin);  // neutralise_state: status 0xe0
    r.sup.tick(5 * kMin);
    r.sup.on_bt_overflow(1);
    rep(r, 0x08, 0x05, 5 * kMin + 1000);  // the real, discharging status follows
    r.sup.tick(20 * kMin - 1);
    CHECK(r.sup.connected());
    r.sup.tick(20 * kMin);  // 5 min + 15 min: the pad is not held
    CHECK(!r.sup.connected());
}

TEST(ds_idle_a_charging_session_then_an_xbox_takeover_does_not_inherit_the_hold) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{2, 15});
    rep(r, 0x08, 0x15, 1000);  // held
    r.sup.on_ready(2, Family::xbox_series, pad(2), 2000);
    r.sup.tick(2000 + 2 * kMin);
    CHECK(!r.sup.connected());
}

TEST(ds_idle_return_wake_rules_apply_to_a_dualsense_too) {
    Rig r;
    ready(r, 1, 1, 0);
    r.sup.set_idle_config(IdleConfig{0, 15});
    r.sup.tick(15 * kMin);
    r.sup.take_power_request();
    r.sup.on_ready(2, Family::dualsense, pad(1), 15 * kMin + 5000);
    CHECK(!r.sup.take_power_request());
    CHECK(r.sup.ineffective());
}
