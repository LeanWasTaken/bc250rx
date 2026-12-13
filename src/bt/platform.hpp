#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/battery.hpp"
#include "core/family.hpp"
#include "core/pairing_slots.hpp"
#include "sony/ds5_features.hpp"

namespace bt {

// One Bluetooth session is one connection of one controller. Ids increase
// monotonically from 1 and are never reused, so anything that remembers an id
// can tell a stale connection from the current one.
enum class EventType : uint8_t {
    connected,     // link up; identity not yet checked
    ready,         // supported controller accepted; reports follow
    report,        // raw input report, starting at the report ID
    overflow,      // reports were dropped; state derived so far may be stale
    battery,       // battery level, or a dropped reading, for the session
    disconnected,  // session over; no further events carry this id
};

struct Event {
    // Largest raw input report: the DualSense's 78-byte Bluetooth 0x31.
    static constexpr size_t kMaxReport = 80;

    EventType type = EventType::connected;
    uint32_t session = 0;
    uint8_t len = 0;  // valid bytes of data (report events only)
    std::array<uint8_t, kMaxReport> data{};
    // battery events: the level, or battery_failed when the reading is lost.
    bc250::BatteryState battery{};
    bool battery_failed = false;
    // ready events: the controller's family and identity address.
    bc250::Family family = bc250::Family::none;
    bc250::BtAddr addr{};

    std::span<const uint8_t> report() const { return {data.data(), len}; }
};

// Installs the Bluepad32 platform. Must run before uni_init().
void platform_register();

// Single consumer side of the single-producer event queue filled from the
// Bluetooth callbacks. Returns false when empty. Lifecycle events
// (connected/ready/overflow/battery/disconnected) keep a reserve and are not displaced
// by report floods; report events are dropped first and announced by an
// overflow event.
bool pop_event(Event& out);

// Sends an HID output report to a live session. Returns false and sends
// nothing when the session is unknown, stale or not ready.
// - BLE: `report` starts at the report ID (e.g. 0x03 for Xbox rumble). If the
//   link is momentarily busy the newest report is held and retried from the
//   poll timer (latest wins, so a rumble stop is never lost behind a start).
// - Classic (DualSense): `report` starts at the 0xa2 HID transaction header;
//   Bluepad32 copies it and queues it when the channel is busy.
bool send_output(uint32_t session, std::span<const uint8_t> report);

// Drops a session's link. A ready one's controller is then refused for
// hold_ms (core/pairing_slots.hpp: ReconnectHold::kHoldMs after a takeover,
// kIdleHoldMs after an idle drop). False when unknown.
bool disconnect(uint32_t session, uint32_t hold_ms);

// The DualSense feature reports read from a live session's controller during
// setup; null when the session is unknown. Valid until the next poll.
const bc250::sony::Ds5Features* ds5_features(uint32_t session);

// Read-only views for the side channel. All run on the BTstack run loop.
// The remembered controllers; valid until the next poll may change them.
std::span<const bc250::Slot> slots();
// This adapter's Bluetooth address (zeros until BTstack is up).
bc250::BtAddr local_address();
// Device Information reader counters: stuck readers freed, refused queries.
struct InfoReaderCounters {
    uint16_t resets = 0;
    uint16_t refused = 0;
};
InfoReaderCounters info_reader_counters();
// Logs the local Bluetooth address and discovery counters.
void log_status();

}  // namespace bt
