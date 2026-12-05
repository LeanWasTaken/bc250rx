#include "test_main.hpp"

#include <array>
#include <vector>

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
        [](uint32_t) {},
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
