// Schedules Battery Service reads for one controller session. Pure logic: the
// caller supplies the clock and carries out the read, so host tests drive the
// real rules. Reads share the GATT client with HID rumble writes, so they are
// held back while a rumble write is pending.
#pragma once

#include <cstdint>
#include <optional>

namespace bc250 {

class BatteryPoll {
public:
    enum class Action : uint8_t { bas_read };

    static constexpr uint32_t kIntervalMs = 60'000;  // between reads
    static constexpr uint32_t kTimeoutMs = 1'000;    // an unanswered read is a failure
    static constexpr uint8_t kMaxFailures = 3;       // consecutive failures that invalidate

    explicit BatteryPoll(uint32_t interval_ms = kIntervalMs) : interval_ms_(interval_ms) {}

    // The read to issue now, if any. The first read is due immediately; later
    // ones `interval_ms` after the previous was sent. Expires an unanswered
    // read first (counted as a failure). After issuing the read call on_sent();
    // if the transport was busy call nothing and poll() offers it again.
    std::optional<Action> poll(uint32_t now_ms, bool rumble_pending);
    void on_sent(uint32_t now_ms);
    // A level or an ATT error arrived (read response or notification). An ATT
    // error is a failure, never a 0 % level.
    void on_result(bool ok);

    // False once kMaxFailures consecutive reads failed; the next success restores it.
    bool valid() const { return failures_ < kMaxFailures; }
    // True once each time valid() turns false: the reading must be dropped.
    bool take_invalidated();

private:
    uint32_t interval_ms_;
    bool started_ = false;  // a read has been sent this session
    bool in_flight_ = false;
    uint32_t sent_ms_ = 0;
    uint32_t due_ms_ = 0;
    uint8_t failures_ = 0;
    bool invalidated_ = false;
};

}  // namespace bc250
