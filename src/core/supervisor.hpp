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
#include "core/idle_activity.hpp"
#include "core/idle_config.hpp"
#include "core/idle_policy.hpp"
#include "core/pairing_slots.hpp"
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
        // Drops a session's Bluetooth link and refuses that controller for
        // hold_ms (a controller another one replaced, or one that went idle).
        std::function<void(uint32_t session, uint32_t hold_ms)> bt_disconnect;
    };

    explicit Supervisor(Io io) : io_(std::move(io)) {}

    // A supported controller is ready. Any earlier session is neutralised first
    // and, being another controller, told to stop its motors and disconnected:
    // only one drives input, and an idle link costs radio time and battery.
    // This entry has no controller address, so it never starts a return (see
    // on_ready); production calls on_ready, tests that need no address use this.
    void on_connected(uint32_t session, Family family);
    // The same, with the controller's address and the time. A session that
    // starts within kReturnWindowMs of an idle drop of the same address is a
    // *return*: it requests no wake at connect and is exempt from idle drops
    // until the first real activity, which clears the mark and requests the
    // wake. That stops a pad that ignored its drop from looping and from
    // waking the BC250 on its own.
    void on_ready(uint32_t session, Family family, const BtAddr& addr, uint32_t now_ms);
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
    // Moves the clock the supervisor stamps reports and sessions with. The
    // clock only moves forward (the first call sets it), so a stale call, such
    // as a test helper's tick(0), cannot rewind it. Idle expiry is evaluated
    // only by tick, after the caller drained the Bluetooth events.
    void advance(uint32_t now_ms);
    // Retries queued packets, stamps the DualSense battery reading and ends a
    // session that has been idle for its family's timeout.
    void tick(uint32_t now_ms);

    // Idle shutoff minutes per family (0 = off); minutes above the maximum are
    // stored as 0. Restarts the timer only when the active family's value
    // changes. Uses the cached clock.
    void set_idle_config(IdleConfig config);
    IdleConfig idle_config() const { return idle_cfg_; }
    // Nothing the user or host did for 10 s: no session, or no activity, host
    // output or overflow within the last 10 s. A flash write that stalls the
    // run loop belongs in such a gap.
    bool quiet(uint32_t now_ms) const;
    // Idle expiries, saturating at 255 (the platform drop may still have
    // found no link).
    uint8_t idle_drops() const { return idle_drops_; }
    // The active session is a return that has not shown activity yet.
    bool ineffective() const { return ineffective_; }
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

    void begin_session(uint32_t session, Family family, const BtAddr* addr);
    void on_activity();
    void expire_idle();
    void set_clock(uint32_t now_ms);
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

    // Idle shutoff.
    struct Drop {
        BtAddr addr;
        uint32_t at_ms;
    };
    IdleConfig idle_cfg_{0, 0};
    IdlePolicy policy_;
    ActivityDetector detector_;
    uint32_t now_ms_ = 0;
    bool clock_set_ = false;
    std::optional<BtAddr> active_addr_;  // empty for a session without an address
    std::optional<Drop> drop_;           // the last idle drop, for the return rule
    bool ineffective_ = false;
    uint8_t idle_drops_ = 0;
    // The last time each thing happened, empty if it has not since boot; an
    // empty stamp counts as long ago so quiet() cannot stick after 2^31 ms.
    std::optional<uint32_t> last_activity_ms_;
    std::optional<uint32_t> last_host_out_ms_;
    std::optional<uint32_t> last_overflow_ms_;
};

}  // namespace bc250
