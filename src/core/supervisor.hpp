// Bridges one Bluetooth controller session to the host: owns the order of
// every input-side packet the host sees, on the GIP interface (Xbox Series
// identity) or the HID interface (DualSense identity). Pure logic with injected transports
// so host tests drive the real translators on fake I/O. All methods run on one
// thread (the BTstack run loop in firmware), so no locking is needed.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <utility>

#include "core/battery.hpp"
#include "core/family.hpp"
#include "sony/ds5_translate.hpp"
#include "xbox/gip_translate.hpp"

namespace bc250 {

class Supervisor {
public:
    static constexpr size_t kQueueDepth = 32;

    struct Io {
        // Queues one packet on the GIP IN endpoint; false when it is busy or
        // the host is not ready. The packet is retried, in order, by tick().
        std::function<bool(std::span<const uint8_t>)> usb_send;
        // Sends an output report to a session: a BLE report starting at the
        // report ID, or a classic HID report starting at the 0xa2 header.
        std::function<void(uint32_t session, std::span<const uint8_t>)> bt_send;
        // Queues one input report on the HID IN endpoint; false when it is
        // busy or not configured. The newest state is retried by tick().
        std::function<bool(std::span<const uint8_t>)> hid_send;
        // Drops a session's Bluetooth link (a controller another one replaced).
        std::function<void(uint32_t session)> bt_disconnect;
    };

    explicit Supervisor(Io io) : io_(std::move(io)) {}

    // A supported controller is ready. Any earlier session is neutralised first
    // and, being another controller, told to stop its motors and disconnected:
    // only one drives input, and an idle link costs radio time and battery.
    void on_connected(uint32_t session, Family family);
    void on_disconnected(uint32_t session);
    // Reports were dropped upstream, so the state derived so far may be stale.
    void on_bt_overflow(uint32_t session);
    // `report` starts at the BLE report ID.
    void on_bt_report(uint32_t session, std::span<const uint8_t> report);
    // A GIP packet from the host (Series identity).
    void on_usb_out(std::span<const uint8_t> packet);
    // A HID output report from the host, report ID first (DualSense identity).
    void on_hid_out(std::span<const uint8_t> report);
    // The controller interface of `identity` became ready (true) or went
    // away (false). Input goes only to the identity that is mounted.
    void on_usb_mounted(bool mounted, Family identity = Family::xbox_series);
    // A battery level for a session; ignored unless it is the active one.
    // now_ms stamps the update so the host can be told its age.
    void on_battery(uint32_t session, BatteryState state, uint32_t now_ms);
    // The battery reading of the active session is no longer trustworthy
    // (BatteryPoll decided; see its failure rule).
    void on_battery_failed(uint32_t session);
    // Retries queued packets and stamps the DualSense battery reading.
    void tick(uint32_t now_ms);
    // Nothing is waiting to reach the host on the mounted identity, so it can
    // be dropped from the bus without losing the neutral it was last sent.
    bool drained() const { return count_ == 0 && !ds_pending_; }

    // Family of the active session (Family::none when no controller is ready).
    Family active_family() const { return family_; }
    bool connected() const { return active_ != 0; }
    // Last battery reading of the active session and when it arrived; empty
    // when none has arrived yet or it was invalidated. A source that merely
    // went quiet keeps its value, the caller derives the age from the time.
    std::optional<std::pair<BatteryState, uint32_t>> battery() const { return battery_; }

    // True once per pending request; set on connect and on each Guide press.
    bool take_power_request();

private:
    struct Entry {
        std::array<uint8_t, xbox::kGipInputLen> data{};
        size_t len = 0;
        int8_t guide = -1;  // 1: Guide press, 0: Guide release, -1: not a Guide packet
    };

    void push_input(std::array<uint8_t, xbox::kGipInputLen> packet);
    void push_guide(bool pressed);
    void push(const Entry& entry);
    void recover(bool resync);
    void neutralise_state();
    void flush();
    bool gip_mounted() const { return mounted_ && usb_family_ == Family::xbox_series; }
    bool hid_mounted() const { return mounted_ && usb_family_ == Family::dualsense; }
    void set_ds_state(const std::array<uint8_t, sony::kUsbInputLen>& report);

    Io io_;
    std::array<Entry, kQueueDepth> queue_{};
    size_t head_ = 0;
    size_t count_ = 0;

    std::optional<std::pair<BatteryState, uint32_t>> battery_;
    uint32_t active_ = 0;  // 0: no controller
    Family family_ = Family::none;
    bool mounted_ = false;
    Family usb_family_ = Family::none;  // identity of the mounted interface
    bool has_state_ = false;  // a valid input report arrived on this session
    std::array<uint8_t, xbox::kGipInputLen> current_ = xbox::gip_neutral_input(0);
    bool guide_ble_ = false;   // last Guide state the controller reported
    bool host_guide_ = false;  // the host accepted a Guide press and no release since
    bool resync_ = false;      // resend current_ once the queue drains after an overflow
    bool power_request_ = false;
    uint8_t input_seq_ = 0;
    uint8_t guide_seq_ = 0;

    // DualSense: HID is level-triggered, so only the newest report is kept
    // and resent until the endpoint takes it.
    std::array<uint8_t, sony::kUsbInputLen> ds_current_ = sony::usb_neutral_input(sony::kStatusUnknown);
    bool ds_pending_ = false;
    bool ds_ps_ = false;           // last PS state the controller reported
    bool ds_report_seen_ = false;  // a report arrived since the last tick
    uint8_t ds_out_seq_ = 0;
};

}  // namespace bc250
