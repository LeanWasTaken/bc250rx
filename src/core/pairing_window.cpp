#include "core/pairing_window.hpp"

namespace bc250 {

void PairingWindow::on_button(bool pressed, uint32_t now_ms) {
    if (!pressed) {
        armed_ = true;
        held_ = false;
        consumed_ = false;
        return;
    }
    if (!armed_) {
        return;
    }
    if (!held_) {
        held_ = true;
        hold_start_ = now_ms;
    }
    if (!consumed_ && now_ms - hold_start_ >= hold_ms_) {
        consumed_ = true;
        open_ = true;
        opened_at_ = now_ms;
    }
}

bool PairingWindow::open(uint32_t now_ms) {
    // Expiry is latched: the elapsed-time test alone would pass again after the
    // millisecond counter wraps (about 49.7 days) and re-admit strangers.
    if (open_ && now_ms - opened_at_ >= window_ms_) {
        open_ = false;
    }
    return open_;
}

void PairingWindow::close() {
    open_ = false;
    // A hold still in progress must not reopen the window it just closed.
    if (held_) {
        consumed_ = true;
    }
}

}  // namespace bc250
