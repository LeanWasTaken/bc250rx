// Live controller identity and DualSense calibration. The legacy flash
// format remains readable, but USB always starts in management mode.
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
