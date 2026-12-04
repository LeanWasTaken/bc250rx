// Tracks which connection holds BTstack's Device Information Service client.
//
// BTstack has exactly one DIS client (device_information_service_client.c).
// It frees itself only when a query completes. If the link drops while the
// query is waiting for the GATT client, the GATT context is freed with the
// request still queued; if it drops mid-read, the client ignores the error and
// queues the next read on the dead handle. Either way the client keeps the old
// handle forever and refuses every later query with COMMAND_DISALLOWED.
// Bluepad32 only logs that refusal, so each later controller stalls before
// HID setup until its 20 s connection timeout disconnects it.
//
// Pure state with no BTstack access, so it is host-testable. The platform
// feeds it query results, DIS done events and HCI disconnects, and resets the
// client when needs_reset() says the owner is gone.
#pragma once

#include <cstdint>

namespace bc250 {

class InfoReaderGuard {
public:
    // True when the client is still held by a connection that has
    // disconnected. A handle can be reused by the next connection, so this
    // tracks the disconnect itself rather than whether the handle is live.
    bool needs_reset() const { return owned_ && owner_gone_; }

    void on_query(uint16_t handle, bool accepted);
    void on_done(uint16_t handle);
    void on_disconnect(uint16_t handle);
    void on_reset();

    // Saturating counters reported over the side channel.
    uint16_t resets() const { return resets_; }
    uint16_t refused() const { return refused_; }

private:
    bool owned_ = false;
    bool owner_gone_ = false;
    uint16_t owner_ = 0;
    uint16_t resets_ = 0;
    uint16_t refused_ = 0;
};

}  // namespace bc250
