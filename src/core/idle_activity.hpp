// Decides whether an input report is deliberate user input, for the idle
// timer. Pure and host-testable: no Bluetooth, USB or clock access.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace bc250 {

// Compares each report with an anchor report. A report that is activity
// becomes the new anchor; one that is not re-anchors once the anchor is more
// than five seconds old. Held input is therefore one activity, a slow creep
// never accumulates past the threshold, and a change after long silence counts.
class ActivityDetector {
public:
    // Forgets every anchor: the next report only sets the baseline.
    void rebase();

    // Xbox BLE report: id 0x01 (16 or 17 bytes) or the 2-byte Guide report
    // 0x02. Anything else is ignored. True means activity.
    bool on_xbox(std::span<const uint8_t> ble_report, uint32_t now_ms);

    // DualSense input in its 64-byte USB form (sony::usb_input_from_bt).
    bool on_ds5(std::span<const uint8_t> usb_report, uint32_t now_ms);

private:
    struct XboxAnchor {
        uint16_t sticks[4];
        uint16_t triggers[2];  // clamped to 1023 like the USB translation
        uint8_t hat;
        uint8_t b14;
        uint8_t b15;  // without the Guide bit
        uint8_t share;
    };
    struct DsAnchor {
        uint8_t axes[6];  // sticks [1..4], triggers [5..6]
        uint8_t b8;
        uint8_t b9;
        uint8_t b10;  // & 0x07
        uint8_t touch[2];
    };

    bool update_guide(bool down);
    bool stale(uint32_t now_ms) const;

    bool have_xbox_ = false;
    bool have_ds_ = false;
    XboxAnchor xbox_{};
    DsAnchor ds_{};
    uint32_t anchor_ms_ = 0;
    // One Guide state shared by both Xbox report ids, so a single edge that
    // arrives in both counts once. The first Guide value is only a baseline.
    bool guide_known_ = false;
    bool guide_ = false;
};

}  // namespace bc250
