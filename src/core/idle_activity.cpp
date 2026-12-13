#include "core/idle_activity.hpp"

#include <algorithm>

namespace bc250 {

namespace {

// 8 % of each axis range: Xbox sticks are 16-bit, Xbox triggers 10-bit
// (clamped to 1023 as in xbox/gip_translate.cpp), DualSense axes 8-bit.
constexpr uint16_t kXboxStick = 5243;
constexpr uint16_t kXboxTrigger = 82;
constexpr uint8_t kDsAxis = 20;
constexpr uint16_t kTriggerMax = 1023;
constexpr uint32_t kReanchorMs = 5000;

constexpr size_t kBleLen = 16;
constexpr size_t kBleLenShare = 17;
constexpr uint8_t kBleInputId = 0x01;
constexpr uint8_t kBleGuideId = 0x02;
constexpr uint8_t kGuideBit = 0x10;

constexpr size_t kDsLen = 64;
constexpr uint8_t kTouchContactNone = 0x80;  // bit 7 set: no finger
constexpr uint8_t kTouchIdMask = 0x7f;

uint16_t u16le(std::span<const uint8_t> r, size_t i) {
    return static_cast<uint16_t>(r[i] | (r[i + 1] << 8));
}

uint16_t diff(uint16_t a, uint16_t b) { return a > b ? a - b : b - a; }

}  // namespace

void ActivityDetector::rebase() {
    have_xbox_ = false;
    have_ds_ = false;
    guide_known_ = false;
    guide_ = false;
}

// The elapsed time is signed so a stamp from the wrap-ambiguous half of the
// clock (older than 2^31 ms) counts as stale rather than as a future stamp.
bool ActivityDetector::stale(uint32_t now_ms) const {
    const int32_t elapsed = static_cast<int32_t>(now_ms - anchor_ms_);
    return elapsed < 0 || static_cast<uint32_t>(elapsed) > kReanchorMs;
}

bool ActivityDetector::update_guide(bool down) {
    const bool edge = guide_known_ && down != guide_;
    guide_known_ = true;
    guide_ = down;
    return edge;
}

bool ActivityDetector::on_xbox(std::span<const uint8_t> r, uint32_t now_ms) {
    if (r.size() == 2 && r[0] == kBleGuideId) {
        return update_guide((r[1] & 0x01) != 0);
    }
    if ((r.size() != kBleLen && r.size() != kBleLenShare) || r[0] != kBleInputId) {
        return false;
    }

    XboxAnchor now{};
    for (size_t i = 0; i < 4; ++i) now.sticks[i] = u16le(r, 1 + i * 2);
    now.triggers[0] = std::min<uint16_t>(u16le(r, 9), kTriggerMax);
    now.triggers[1] = std::min<uint16_t>(u16le(r, 11), kTriggerMax);
    now.hat = r[13];
    now.b14 = r[14];
    now.b15 = r[15] & static_cast<uint8_t>(~kGuideBit);
    now.share = r.size() == kBleLenShare ? r[16] : 0;

    // The Guide bit is evaluated even on the first report so the shared state
    // has a baseline; it only counts as activity once that baseline exists.
    bool active = update_guide((r[15] & kGuideBit) != 0);

    if (!have_xbox_) {
        have_xbox_ = true;
        xbox_ = now;
        anchor_ms_ = now_ms;
        return false;
    }

    for (size_t i = 0; i < 4 && !active; ++i) {
        active = diff(now.sticks[i], xbox_.sticks[i]) >= kXboxStick;
    }
    for (size_t i = 0; i < 2 && !active; ++i) {
        active = diff(now.triggers[i], xbox_.triggers[i]) >= kXboxTrigger;
    }
    active = active || now.hat != xbox_.hat || now.b14 != xbox_.b14 || now.b15 != xbox_.b15 ||
             now.share != xbox_.share;

    if (active || stale(now_ms)) {
        xbox_ = now;
        anchor_ms_ = now_ms;
    }
    return active;
}

bool ActivityDetector::on_ds5(std::span<const uint8_t> r, uint32_t now_ms) {
    if (r.size() != kDsLen) {
        return false;
    }

    DsAnchor now{};
    std::copy_n(r.begin() + 1, 6, now.axes);
    now.b8 = r[8];
    now.b9 = r[9];
    now.b10 = r[10] & 0x07;
    now.touch[0] = r[33];
    now.touch[1] = r[37];

    if (!have_ds_) {
        have_ds_ = true;
        ds_ = now;
        anchor_ms_ = now_ms;
        return false;
    }

    bool active = false;
    for (size_t i = 0; i < 6 && !active; ++i) {
        const int d = now.axes[i] - ds_.axes[i];
        active = (d < 0 ? -d : d) >= kDsAxis;
    }
    active = active || now.b8 != ds_.b8 || now.b9 != ds_.b9 || now.b10 != ds_.b10;
    for (size_t i = 0; i < 2 && !active; ++i) {
        const bool was_down = (ds_.touch[i] & kTouchContactNone) == 0;
        const bool is_down = (now.touch[i] & kTouchContactNone) == 0;
        // A finger landing, or a different finger while one is down. Sliding
        // with a constant tracking id and lifting are not activity.
        active = is_down && (!was_down || (now.touch[i] & kTouchIdMask) != (ds_.touch[i] & kTouchIdMask));
    }

    if (active || stale(now_ms)) {
        ds_ = now;
        anchor_ms_ = now_ms;
    }
    return active;
}

}  // namespace bc250
