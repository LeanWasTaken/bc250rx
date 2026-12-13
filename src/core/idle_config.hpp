// Idle shutoff settings: the persisted record, request validation and the
// boot-time resolution. Pure and host-testable; config.hpp is not included so
// the build defaults are passed in.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace bc250 {

// Minutes per family; 0 turns the receiver timer off.
struct IdleConfig {
    uint16_t xbox_min;
    uint16_t ds_min;
    bool operator==(const IdleConfig&) const = default;
};

// Which families can be shut off by the receiver. A family that cannot power
// off on a host disconnect is forced to 0 and rejects a non-zero request.
struct Supported {
    bool xbox;
    bool ds;
};
inline constexpr Supported kSupported{true, true};

// 0 (off) or 2..720 minutes; 720 min is below 2^31 ms, the limit of the
// signed elapsed compare, and 2 keeps a mistake from making the pad unusable.
inline constexpr bool valid_idle_minutes(uint16_t m) { return m == 0 || (m >= 2 && m <= 720); }

// A SET_IDLE request; 0xFFFF leaves that field unchanged.
struct IdleRequest {
    uint16_t xbox_min;
    uint16_t ds_min;
};

// Persisted record: [0x01 version, xbox minutes LE16, ds minutes LE16].
std::vector<uint8_t> serialize_idle(const IdleConfig& c);

// nullopt for a record of the wrong length or version. Out-of-range values
// are returned as stored; resolve_boot_config handles them per field.
std::optional<IdleConfig> parse_idle(std::span<const uint8_t> bytes);

// No record: the defaults. Otherwise the stored value, with each field that is
// out of range replaced by its default. A family that is not supported is 0.
IdleConfig resolve_boot_config(std::optional<IdleConfig> stored, IdleConfig defaults,
                               Supported supported);

// Atomic: both fields are validated before either is applied. nullopt rejects
// the request (out of range, or non-zero for an unsupported family). A request
// with both fields 0xFFFF is a query and returns current.
std::optional<IdleConfig> apply_request(IdleConfig current, IdleRequest request,
                                        Supported supported);

}  // namespace bc250
