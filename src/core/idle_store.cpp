#include "core/idle_store.hpp"

namespace bc250 {

namespace {
constexpr int32_t kStableMs = 3000;
constexpr int32_t kSpacingMs = 60000;
}  // namespace

void IdleStore::set(IdleConfig config, uint32_t now_ms) {
    config_ = config;
    dirty_ = !stored_ || config != *stored_;
    changed_ms_ = now_ms;
}

bool IdleStore::should_write(uint32_t now_ms, bool quiet) const {
    if (!pending() || !quiet) {
        return false;
    }
    if (static_cast<int32_t>(now_ms - changed_ms_) < kStableMs) {
        return false;
    }
    // Unsigned on purpose: the stamp comes from the poll clock and is never
    // ahead of a later poll, and a signed compare would read a stamp older than
    // 2^31 ms (24.9 days) as the future and block every later write.
    return !attempted_ || now_ms - attempt_ms_ >= static_cast<uint32_t>(kSpacingMs);
}

void IdleStore::wrote(bool ok, uint32_t now_ms) {
    attempted_ = true;
    attempt_ms_ = now_ms;
    if (ok) {
        stored_ = config_;
        dirty_ = false;
    }
}

}  // namespace bc250
