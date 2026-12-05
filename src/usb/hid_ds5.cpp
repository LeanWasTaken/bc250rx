#include "usb/hid_ds5.hpp"

#include <algorithm>
#include <array>

#include "core/family.hpp"
#include "tusb.h"
#include "usb/gip_driver.hpp"
#include "usb/identity.hpp"

namespace bc250::usb {
namespace {

void (*g_out_handler)(std::span<const uint8_t>) = nullptr;
std::span<const uint8_t> (*g_feature_source)(uint8_t) = nullptr;

}  // namespace

bool hid_mounted() { return tud_mounted() && presented() == Family::dualsense; }

bool hid_send(std::span<const uint8_t> report) {
    if (report.size() < 2 || report.size() > CFG_TUD_HID_EP_BUFSIZE || !hid_mounted() || !tud_hid_ready()) {
        return false;
    }
    UsbSendGuard guard;
    if (!guard.clear()) {
        return false;
    }
    // tud_hid_report puts the report ID in front of the data.
    return tud_hid_report(report[0], report.data() + 1, static_cast<uint16_t>(report.size() - 1));
}

void hid_set_out_handler(void (*handler)(std::span<const uint8_t>)) { g_out_handler = handler; }

void hid_set_feature_source(std::span<const uint8_t> (*source)(uint8_t)) { g_feature_source = source; }

}  // namespace bc250::usb

extern "C" {

uint8_t const* tud_hid_descriptor_report_cb(uint8_t) {
    return bc250::usb::identity_for(bc250::Family::dualsense).hid_report.data();
}

// TinyUSB has already written the report ID; `buffer` takes the rest.
uint16_t tud_hid_get_report_cb(uint8_t, uint8_t report_id, hid_report_type_t report_type, uint8_t* buffer,
                               uint16_t reqlen) {
    if (report_type != HID_REPORT_TYPE_FEATURE || bc250::usb::g_feature_source == nullptr) {
        return 0;
    }
    const auto report = bc250::usb::g_feature_source(report_id);
    if (report.size() < 2) {
        return 0;
    }
    const uint16_t len = std::min<uint16_t>(static_cast<uint16_t>(report.size() - 1), reqlen);
    std::copy(report.begin() + 1, report.begin() + 1 + len, buffer);
    return len;
}

// From the OUT endpoint: report_id 0 and the ID is the first byte. From a
// SET_REPORT request: TinyUSB has removed the ID, so it is put back.
void tud_hid_set_report_cb(uint8_t, uint8_t report_id, hid_report_type_t report_type, uint8_t const* buffer,
                           uint16_t bufsize) {
    if (bc250::usb::g_out_handler == nullptr || bufsize == 0) {
        return;
    }
    if (report_id == 0) {
        bc250::usb::g_out_handler(std::span<const uint8_t>(buffer, bufsize));
        return;
    }
    if (report_type != HID_REPORT_TYPE_OUTPUT) {
        return;  // feature writes (e.g. the 0x80 factory commands) are not forwarded
    }
    std::array<uint8_t, CFG_TUD_HID_EP_BUFSIZE + 1> full{};
    const uint16_t len = std::min<uint16_t>(bufsize, CFG_TUD_HID_EP_BUFSIZE);
    full[0] = report_id;
    std::copy(buffer, buffer + len, full.begin() + 1);
    bc250::usb::g_out_handler(std::span<const uint8_t>(full.data(), len + 1u));
}

}  // extern "C"
