// The DualSense identity's HID interface, served by TinyUSB's HID class. All
// calls and handlers run in the TinyUSB task context (the BTstack run loop).
#pragma once

#include <cstdint>
#include <span>

namespace bc250::usb {

// Queues one input report (report ID first, at most 64 bytes) on the IN
// endpoint. False when the DualSense identity is not configured or the
// endpoint is still busy; nothing is buffered.
bool hid_send(std::span<const uint8_t> report);

// True while the host has configured the DualSense identity.
bool hid_mounted();

// Receives every output report from the host, report ID first, whether it
// came on the interrupt OUT endpoint or as a SET_REPORT control request. The
// span is only valid during the call.
void hid_set_out_handler(void (*handler)(std::span<const uint8_t>));

// Answers GET_REPORT(feature): returns the stored report, ID first, or an
// empty span when there is none.
void hid_set_feature_source(std::span<const uint8_t> (*source)(uint8_t report_id));

}  // namespace bc250::usb
