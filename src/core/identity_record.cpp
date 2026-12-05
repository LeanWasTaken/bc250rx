#include "core/identity_record.hpp"

#include <algorithm>

namespace bc250 {
namespace {

// Layout: format, family, address (6), then for a DualSense the three feature
// reports (Ds5Features::bytes()).
constexpr uint8_t kFormat = 0x01;
constexpr size_t kHeaderLen = 2 + 6;

}  // namespace

std::vector<uint8_t> IdentityRecord::serialize() const {
    const bool ds = family == Family::dualsense;
    std::vector<uint8_t> out(kHeaderLen + (ds ? sony::Ds5Features::kTotalLen : 0));
    out[0] = kFormat;
    out[1] = static_cast<uint8_t>(family);
    std::copy(addr.begin(), addr.end(), out.begin() + 2);
    if (ds) {
        const auto f = features.bytes();
        std::copy(f.begin(), f.end(), out.begin() + kHeaderLen);
    }
    return out;
}

IdentityRecord IdentityRecord::load(std::span<const uint8_t> bytes) {
    IdentityRecord r;
    if (bytes.size() < kHeaderLen || bytes[0] != kFormat) {
        return IdentityRecord{};
    }
    std::copy(bytes.begin() + 2, bytes.begin() + kHeaderLen, r.addr.begin());
    switch (static_cast<Family>(bytes[1])) {
        case Family::xbox_series:
            if (bytes.size() != kHeaderLen) {
                return IdentityRecord{};
            }
            r.family = Family::xbox_series;
            return r;
        case Family::dualsense:
            if (bytes.size() != kHeaderLen + sony::Ds5Features::kTotalLen ||
                !r.features.restore(bytes.subspan(kHeaderLen).first<sony::Ds5Features::kTotalLen>())) {
                return IdentityRecord{};
            }
            r.family = Family::dualsense;
            return r;
        case Family::none:
            break;
    }
    return IdentityRecord{};
}

bool needs_switch(const IdentityRecord& presented, Family family, const BtAddr& addr) {
    if (family != presented.family) {
        return true;
    }
    return family == Family::dualsense && addr != presented.addr;
}

}  // namespace bc250
