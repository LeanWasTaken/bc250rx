#include "core/idle_config.hpp"

namespace bc250 {

namespace {
constexpr uint8_t kFormat = 0x01;
constexpr size_t kRecordBytes = 5;
constexpr uint16_t kUnchanged = 0xffff;

uint16_t resolve_field(uint16_t stored, uint16_t fallback, bool supported) {
    if (!supported) {
        return 0;
    }
    return valid_idle_minutes(stored) ? stored : fallback;
}

bool request_ok(uint16_t value, bool supported) {
    if (value == kUnchanged) {
        return true;
    }
    return valid_idle_minutes(value) && (supported || value == 0);
}
}  // namespace

std::vector<uint8_t> serialize_idle(const IdleConfig& c) {
    // Sized up front and filled by index; GCC 14 misreports push_back growth
    // as free-nonheap-object under -Werror (see PairingSlots::serialize).
    std::vector<uint8_t> out(kRecordBytes);
    out[0] = kFormat;
    out[1] = static_cast<uint8_t>(c.xbox_min & 0xff);
    out[2] = static_cast<uint8_t>(c.xbox_min >> 8);
    out[3] = static_cast<uint8_t>(c.ds_min & 0xff);
    out[4] = static_cast<uint8_t>(c.ds_min >> 8);
    return out;
}

std::optional<IdleConfig> parse_idle(std::span<const uint8_t> bytes) {
    if (bytes.size() != kRecordBytes || bytes[0] != kFormat) {
        return std::nullopt;
    }
    return IdleConfig{static_cast<uint16_t>(bytes[1] | (bytes[2] << 8)),
                      static_cast<uint16_t>(bytes[3] | (bytes[4] << 8))};
}

IdleConfig resolve_boot_config(std::optional<IdleConfig> stored, IdleConfig defaults,
                               Supported supported) {
    const IdleConfig from = stored.value_or(defaults);
    return IdleConfig{resolve_field(from.xbox_min, defaults.xbox_min, supported.xbox),
                      resolve_field(from.ds_min, defaults.ds_min, supported.ds)};
}

std::optional<IdleConfig> apply_request(IdleConfig current, IdleRequest request,
                                        Supported supported) {
    if (!request_ok(request.xbox_min, supported.xbox) ||
        !request_ok(request.ds_min, supported.ds)) {
        return std::nullopt;
    }
    if (request.xbox_min != kUnchanged) {
        current.xbox_min = request.xbox_min;
    }
    if (request.ds_min != kUnchanged) {
        current.ds_min = request.ds_min;
    }
    return current;
}

}  // namespace bc250
