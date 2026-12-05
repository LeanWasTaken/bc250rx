#include "sony/ds5_features.hpp"

#include <algorithm>

namespace bc250::sony {
namespace {

struct Layout {
    uint8_t id;
    size_t offset;
    size_t len;
    uint8_t bit;
};

constexpr std::array<Layout, 3> kLayout = {{
    {0x05, 0, Ds5Features::kCalibrationLen, 0x01},
    {0x09, Ds5Features::kCalibrationLen, Ds5Features::kPairingLen, 0x02},
    {0x20, Ds5Features::kCalibrationLen + Ds5Features::kPairingLen, Ds5Features::kFirmwareLen, 0x04},
}};

const Layout* find(uint8_t id) {
    for (const Layout& l : kLayout) {
        if (l.id == id) {
            return &l;
        }
    }
    return nullptr;
}

}  // namespace

bool Ds5Features::store(std::span<const uint8_t> report) {
    if (report.empty()) {
        return false;
    }
    const Layout* l = find(report[0]);
    if (l == nullptr || report.size() < l->len) {
        return false;
    }
    std::copy(report.begin(), report.begin() + l->len, data_.begin() + l->offset);
    present_ |= l->bit;
    return true;
}

std::span<const uint8_t> Ds5Features::get(uint8_t id) const {
    const Layout* l = find(id);
    if (l == nullptr || (present_ & l->bit) == 0) {
        return {};
    }
    return std::span<const uint8_t>(data_.data() + l->offset, l->len);
}

bool Ds5Features::restore(std::span<const uint8_t, kTotalLen> bytes) {
    for (const Layout& l : kLayout) {
        if (bytes[l.offset] != l.id) {
            return false;
        }
    }
    std::copy(bytes.begin(), bytes.end(), data_.begin());
    present_ = kAll;
    return true;
}

}  // namespace bc250::sony
