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

// Family of a supported Bluetooth controller, Family::none for anything else:
// Xbox Series over BLE (045e:0b13) and DualSense over classic Bluetooth
// (054c:0ce6). 045e:0b12 is the USB identity this receiver presents to the
// host, never a Bluetooth peer.
Family family_for(uint16_t vid, uint16_t pid);

}  // namespace bc250
