#include "core/info_reader_guard.hpp"

namespace bc250 {

namespace {

void bump(uint16_t& counter) {
    if (counter != UINT16_MAX) {
        ++counter;
    }
}

}  // namespace

void InfoReaderGuard::on_query(uint16_t handle, bool accepted) {
    if (!accepted) {
        bump(refused_);
        return;
    }
    owned_ = true;
    owner_gone_ = false;
    owner_ = handle;
}

// Also clears a gone owner: GATT may report the aborted query after the
// disconnect was seen, and BTstack finalizes the client on that report.
void InfoReaderGuard::on_done(uint16_t handle) {
    if (owned_ && owner_ == handle) {
        owned_ = false;
        owner_gone_ = false;
    }
}

void InfoReaderGuard::on_disconnect(uint16_t handle) {
    if (owned_ && owner_ == handle) {
        owner_gone_ = true;
    }
}

void InfoReaderGuard::on_reset() {
    owned_ = false;
    owner_gone_ = false;
    bump(resets_);
}

}  // namespace bc250
