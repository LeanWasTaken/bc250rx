// Remembered controllers (at most four) with least-recently-used eviction,
// plus the pure admission rules the Bluetooth platform applies to discoveries.
// No Bluetooth or flash access here so it is host-testable.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "core/family.hpp"

namespace bc250 {

using BtAddr = std::array<uint8_t, 6>;

struct Slot {
    BtAddr addr;
    Family family;
    // Value of a persisted monotonic counter, not wall time, so ordering
    // survives power cycles on a board with no clock.
    uint32_t last_used;
};

class PairingSlots {
public:
    static constexpr size_t kMax = 4;

    bool contains(const BtAddr& addr) const;

    // Adds addr, or refreshes it when already present. When all slots are
    // taken the least recently used one is replaced and its address returned
    // so the caller can delete that controller's bond.
    std::optional<BtAddr> admit(const BtAddr& addr, Family family, uint32_t counter);

    void touch(const BtAddr& addr, uint32_t counter);
    bool remove(const BtAddr& addr);
    std::span<const Slot> slots() const { return {slots_.data(), count_}; }

    // One more than the largest stored last_used (1 when empty); the value to
    // resume the counter from after a reload.
    uint32_t next_counter() const;

    // Format byte 0x01, entry count, then per entry: 6 address bytes, family,
    // last_used as 4 little-endian bytes.
    std::vector<uint8_t> serialize() const;
    static std::optional<PairingSlots> deserialize(std::span<const uint8_t> bytes);

private:
    std::array<Slot, kMax> slots_{};
    size_t count_ = 0;
};

// The address to key a controller on: the identity address BTstack resolved
// for the connection when there is one, otherwise the address it connected
// with. A controller using resolvable private addresses changes the latter.
BtAddr select_identity(const std::optional<BtAddr>& resolved, const BtAddr& connection);

// True when the top two bits (addr[0], most significant first) are 01, the
// resolvable-private-address pattern. Public addresses can match by chance, so
// this is only a hint for logging: the advert's address type is not available
// at the discovery callback.
bool is_resolvable_private(const BtAddr& addr);

// True when addr is already bonded or the pairing window is open.
bool admit_discovery(const BtAddr& addr, bool window_open, const PairingSlots& slots);

// Controllers recently dropped by the receiver. A dropped controller that is
// still on goes back to reconnecting (an Xbox advertises, a DualSense pages),
// and as a bonded controller it would be admitted and take control straight
// back, so it is refused for the hold's duration. One entry per bond slot;
// each entry has its own duration (takeover: kHoldMs, idle drop: kIdleHoldMs).
class ReconnectHold {
public:
    static constexpr uint32_t kHoldMs = 60000;
    static constexpr size_t kCapacity = 4;

    // Starts a hold, unless this address already has one with more time left.
    // A full table replaces an ended entry first, else the one with the least
    // time left (ties: the lowest index).
    void hold(const BtAddr& addr, uint32_t now_ms, uint32_t duration_ms = kHoldMs);
    bool held(const BtAddr& addr, uint32_t now_ms) const;
    // Frees ended entries, so one cannot read as held again when the 32-bit
    // millisecond counter wraps back to its start.
    void prune(uint32_t now_ms);

private:
    struct Entry {
        BtAddr addr{};
        uint32_t since_ms = 0;
        uint32_t duration_ms = 0;
        bool used = false;
    };
    static uint32_t remaining(const Entry& e, uint32_t now_ms);
    std::array<Entry, kCapacity> entries_{};
};

// How long an idle-dropped controller is refused. It is shorter than a
// takeover hold: it only has to outlast the controller powering itself off.
inline constexpr uint32_t kIdleHoldMs = 20000;
// A session that starts this soon after an idle drop, from the same address,
// is a return of the pad that was dropped rather than a fresh connection.
inline constexpr uint32_t kReturnWindowMs = 60000;

// Which scan to run. The radio is shared: Bluepad32's 100 % duty LE scan plus
// periodic classic inquiry beside a connected DualSense held its link to one
// report per 30 ms scan window.
// - full: classic inquiry and a 100 % duty LE scan, while no controller is
//   connected or the pairing window is open (finding new controllers).
// - background: no inquiry and a low-duty LE scan, while a controller is
//   connected outside the pairing window. A remembered Xbox reconnects only
//   by advertising (Bluepad32 connects from the advertising report), so it
//   can still take over; a bonded DualSense pages the receiver and needs no
//   scan at all.
enum class ScanMode : uint8_t { full, background };
ScanMode scan_mode(bool window_open, int connected_sessions);

// When to apply a wanted ScanMode. BTstack refuses an inquiry start or stop
// while the previous inquiry command is in flight (hci.c
// gap_inquiry_periodic_start, gap_inquiry_stop), so changes are kMinGapMs
// apart and a refused one is retried.
class ScanSwitch {
public:
    static constexpr uint32_t kMinGapMs = 100;

    // The mode to apply now, if any.
    std::optional<ScanMode> poll(uint32_t now_ms, ScanMode wanted) const;
    // After applying `mode`: `ok` false when BTstack refused it.
    void done(ScanMode mode, uint32_t now_ms, bool ok);

private:
    std::optional<ScanMode> applied_;
    std::optional<uint32_t> last_ms_;
};

// Family of a supported Bluetooth controller, Family::none for anything else:
// Xbox Series over BLE (045e:0b13) and DualSense over classic Bluetooth
// (054c:0ce6). 045e:0b12 is the USB identity this receiver presents to the
// host, never a Bluetooth peer.
Family family_for(uint16_t vid, uint16_t pid);

}  // namespace bc250
