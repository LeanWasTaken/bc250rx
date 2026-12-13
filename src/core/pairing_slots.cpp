#include "core/pairing_slots.hpp"

#include <algorithm>

namespace bc250 {
namespace {

constexpr uint8_t kFormat = 0x01;
constexpr size_t kEntryBytes = 6 + 1 + 4;
constexpr uint16_t kMicrosoftVid = 0x045e;
constexpr uint16_t kSeriesBlePid = 0x0b13;
constexpr uint16_t kSonyVid = 0x054c;
constexpr uint16_t kDualSensePid = 0x0ce6;

bool storable(uint8_t family) {
    return family == static_cast<uint8_t>(Family::xbox_series) || family == static_cast<uint8_t>(Family::dualsense);
}

}  // namespace

bool PairingSlots::contains(const BtAddr& addr) const {
    return std::any_of(slots_.begin(), slots_.begin() + count_, [&](const Slot& s) { return s.addr == addr; });
}

std::optional<BtAddr> PairingSlots::admit(const BtAddr& addr, Family family, uint32_t counter) {
    for (size_t i = 0; i < count_; ++i) {
        if (slots_[i].addr == addr) {
            slots_[i].family = family;
            slots_[i].last_used = counter;
            return std::nullopt;
        }
    }
    if (count_ < kMax) {
        slots_[count_++] = Slot{addr, family, counter};
        return std::nullopt;
    }
    // Oldest counter loses. Ties go to the earlier slot.
    size_t victim = 0;
    for (size_t i = 1; i < count_; ++i) {
        if (slots_[i].last_used < slots_[victim].last_used) {
            victim = i;
        }
    }
    const BtAddr evicted = slots_[victim].addr;
    slots_[victim] = Slot{addr, family, counter};
    return evicted;
}

void PairingSlots::touch(const BtAddr& addr, uint32_t counter) {
    for (size_t i = 0; i < count_; ++i) {
        if (slots_[i].addr == addr) {
            slots_[i].last_used = counter;
            return;
        }
    }
}

bool PairingSlots::remove(const BtAddr& addr) {
    for (size_t i = 0; i < count_; ++i) {
        if (slots_[i].addr == addr) {
            for (size_t j = i + 1; j < count_; ++j) {
                slots_[j - 1] = slots_[j];
            }
            --count_;
            return true;
        }
    }
    return false;
}

uint32_t PairingSlots::next_counter() const {
    uint32_t largest = 0;
    for (const Slot& s : slots()) {
        largest = std::max(largest, s.last_used);
    }
    return largest + 1;
}

std::vector<uint8_t> PairingSlots::serialize() const {
    // Sized up front and filled by index; GCC 14 misreports push_back growth
    // here as free-nonheap-object under -Werror.
    std::vector<uint8_t> out(2 + count_ * kEntryBytes);
    out[0] = kFormat;
    out[1] = static_cast<uint8_t>(count_);
    uint8_t* p = out.data() + 2;
    for (const Slot& s : slots()) {
        std::copy(s.addr.begin(), s.addr.end(), p);
        p[6] = static_cast<uint8_t>(s.family);
        for (int i = 0; i < 4; ++i) {
            p[7 + i] = static_cast<uint8_t>(s.last_used >> (8 * i));
        }
        p += kEntryBytes;
    }
    return out;
}

std::optional<PairingSlots> PairingSlots::deserialize(std::span<const uint8_t> bytes) {
    if (bytes.size() < 2 || bytes[0] != kFormat) {
        return std::nullopt;
    }
    const size_t count = bytes[1];
    if (count > kMax || bytes.size() != 2 + count * kEntryBytes) {
        return std::nullopt;
    }
    PairingSlots result;
    for (size_t i = 0; i < count; ++i) {
        const uint8_t* p = bytes.data() + 2 + i * kEntryBytes;
        Slot s{};
        std::copy(p, p + 6, s.addr.begin());
        if (!storable(p[6])) {
            return std::nullopt;
        }
        s.family = static_cast<Family>(p[6]);
        s.last_used = static_cast<uint32_t>(p[7]) | static_cast<uint32_t>(p[8]) << 8 |
                      static_cast<uint32_t>(p[9]) << 16 | static_cast<uint32_t>(p[10]) << 24;
        if (result.contains(s.addr)) {
            return std::nullopt;
        }
        result.slots_[result.count_++] = s;
    }
    return result;
}

BtAddr select_identity(const std::optional<BtAddr>& resolved, const BtAddr& connection) {
    return resolved.value_or(connection);
}

bool is_resolvable_private(const BtAddr& addr) { return (addr[0] & 0xc0) == 0x40; }

bool admit_discovery(const BtAddr& addr, bool window_open, const PairingSlots& slots) {
    return window_open || slots.contains(addr);
}

// Time left on an entry, 0 once it ended. Unsigned elapsed time stays correct
// across the counter wrap.
uint32_t ReconnectHold::remaining(const Entry& e, uint32_t now_ms) {
    if (!e.used) {
        return 0;
    }
    const uint32_t elapsed = now_ms - e.since_ms;
    return elapsed < e.duration_ms ? e.duration_ms - elapsed : 0;
}

void ReconnectHold::hold(const BtAddr& addr, uint32_t now_ms, uint32_t duration_ms) {
    Entry* target = nullptr;
    for (Entry& e : entries_) {
        if (e.used && e.addr == addr) {
            target = &e;
            break;
        }
    }
    if (target != nullptr) {
        if (remaining(*target, now_ms) > duration_ms) {
            return;  // the existing hold outlasts this one
        }
    } else {
        // An ended or unused entry first, else the least time left; the lowest
        // index wins a tie.
        target = &entries_[0];
        for (Entry& e : entries_) {
            if (remaining(e, now_ms) < remaining(*target, now_ms)) {
                target = &e;
            }
        }
    }
    target->addr = addr;
    target->since_ms = now_ms;
    target->duration_ms = duration_ms;
    target->used = true;
}

bool ReconnectHold::held(const BtAddr& addr, uint32_t now_ms) const {
    for (const Entry& e : entries_) {
        if (e.used && e.addr == addr) {
            return remaining(e, now_ms) > 0;
        }
    }
    return false;
}

void ReconnectHold::prune(uint32_t now_ms) {
    for (Entry& e : entries_) {
        if (e.used && remaining(e, now_ms) == 0) {
            e = Entry{};
        }
    }
}

ScanMode scan_mode(bool window_open, int connected_sessions) {
    return window_open || connected_sessions == 0 ? ScanMode::full : ScanMode::background;
}

std::optional<ScanMode> ScanSwitch::poll(uint32_t now_ms, ScanMode wanted) const {
    if (applied_ == wanted) {
        return std::nullopt;
    }
    if (last_ms_ && now_ms - *last_ms_ < kMinGapMs) {
        return std::nullopt;
    }
    return wanted;
}

void ScanSwitch::done(ScanMode mode, uint32_t now_ms, bool ok) {
    last_ms_ = now_ms;
    if (ok) {
        applied_ = mode;
    }
}

Family family_for(uint16_t vid, uint16_t pid) {
    if (vid == kMicrosoftVid && pid == kSeriesBlePid) {
        return Family::xbox_series;
    }
    if (vid == kSonyVid && pid == kDualSensePid) {
        return Family::dualsense;
    }
    return Family::none;
}

}  // namespace bc250
