// The USB identity the receiver presents, kept in flash so it comes up as the
// last active controller's own device after a power cycle. A DualSense
// identity needs that controller's feature reports, because hid-playstation
// reads them as soon as the device enumerates, before any controller connects.
// Pure data and rules; no flash access here.
#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "core/family.hpp"
#include "core/pairing_slots.hpp"
#include "sony/ds5_features.hpp"

namespace bc250 {

struct IdentityRecord {
    Family family = Family::xbox_series;
    BtAddr addr{};                // the controller the identity came from (zeros: none)
    sony::Ds5Features features;  // DualSense only

    std::vector<uint8_t> serialize() const;
    // A missing, corrupt or unusable record yields the Series identity, the
    // first-boot default.
    static IdentityRecord load(std::span<const uint8_t> bytes);

    bool operator==(const IdentityRecord&) const = default;
};

// True when a controller of `family` at `addr` becoming active needs the
// receiver to re-enumerate. Same-family reconnects keep the identity, except a
// different DualSense, whose calibration differs and is read only at probe.
bool needs_switch(const IdentityRecord& presented, Family family, const BtAddr& addr);

}  // namespace bc250
