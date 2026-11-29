// BOOTSEL long-press that opens a timed pairing window. Pure logic with
// caller-supplied time; the main loop samples the button every 10 ms.
#pragma once

#include <cstdint>

namespace bc250 {

class PairingWindow {
public:
    PairingWindow(uint32_t hold_ms, uint32_t window_ms) : hold_ms_(hold_ms), window_ms_(window_ms) {}

    // Feed the sampled button level. A hold only counts once the button has
    // been seen released since boot, so a button stuck or held during power-up
    // cannot open the window.
    void on_button(bool pressed, uint32_t now_ms);

    // Must be polled at least once per window length so expiry is observed.
    bool open(uint32_t now_ms);
    void close();

private:
    uint32_t hold_ms_;
    uint32_t window_ms_;
    bool armed_ = false;       // a release has been seen since boot
    bool held_ = false;
    bool consumed_ = false;    // the current hold already opened (or closed) the window
    uint32_t hold_start_ = 0;
    bool open_ = false;
    uint32_t opened_at_ = 0;
};

}  // namespace bc250
