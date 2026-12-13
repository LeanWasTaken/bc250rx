// Decides when the idle settings are written to flash. Pure: the caller does
// the write and reports the result. A write stalls the run loop, so it waits
// for the setting to stop changing and for a quiet moment, and a failure is
// retried no faster than once a minute.
#pragma once

#include <cstdint>
#include <optional>

#include "core/idle_config.hpp"

namespace bc250 {

class IdleStore {
public:
    // `stored` is the record read from flash; empty when there is none. Boot
    // never calls set(), so a receiver that has not been configured never
    // writes and keeps following the build defaults.
    explicit IdleStore(std::optional<IdleConfig> stored)
        : stored_(stored), config_(stored.value_or(IdleConfig{})) {}

    // A change is dirty when there is no record or the value differs from the
    // persisted one, so an explicit choice equal to the build default is still
    // stored once. now_ms restarts the stability wait.
    void set(IdleConfig config, uint32_t now_ms);
    // The value to write.
    const IdleConfig& config() const { return config_; }

    // Dirty, unchanged for 3 s, at least 60 s since the last attempt (the
    // first attempt is not held back) and a quiet moment. Elapsed times are
    // signed so a stamp a few ms ahead of now_ms is not taken for old.
    bool should_write(uint32_t now_ms, bool quiet) const;
    // Reports an attempt: on success the stored record is now config().
    void wrote(bool ok, uint32_t now_ms);
    // There is nowhere to write (no flash instance): stop asking.
    void give_up() { gave_up_ = true; }
    // A change is waiting to be written.
    bool pending() const { return dirty_ && !gave_up_; }

private:
    std::optional<IdleConfig> stored_;
    IdleConfig config_;
    bool dirty_ = false;
    bool gave_up_ = false;
    uint32_t changed_ms_ = 0;
    bool attempted_ = false;
    uint32_t attempt_ms_ = 0;
};

}  // namespace bc250
