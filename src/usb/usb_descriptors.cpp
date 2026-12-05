// TinyUSB descriptor callbacks. All descriptor bytes live in usb/identity.
#include <cstdint>
#include <cstring>

#include "core/family.hpp"
#include "pico/unique_id.h"
#include "tusb.h"
#include "usb/identity.hpp"

namespace {

bc250::Family g_presented = bc250::Family::xbox_series;

}  // namespace

namespace bc250::usb {

Family presented() { return g_presented; }

void set_presented(Family family) { g_presented = family; }

}  // namespace bc250::usb

extern "C" {

const uint8_t* tud_descriptor_device_cb() { return bc250::usb::identity_for(g_presented).device.data(); }

const uint8_t* tud_descriptor_configuration_cb(uint8_t) {
    return bc250::usb::identity_for(g_presented).config.data();
}

const uint16_t* tud_descriptor_string_cb(uint8_t index, uint16_t) {
    // Large enough for the length/type header plus 31 UTF-16 code units.
    static uint16_t desc[32];
    char serial[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];
    const bc250::usb::Identity id = bc250::usb::identity_for(g_presented);
    const char* text = nullptr;
    size_t chars = 0;

    if (index == 0) {
        desc[1] = 0x0409;
        chars = 1;
    } else {
        switch (index) {
            case bc250::usb::kStrManufacturer:
                text = id.manufacturer;
                break;
            case bc250::usb::kStrProduct:
                text = id.product;
                break;
            case bc250::usb::kStrSerial:
                pico_get_unique_board_id_string(serial, sizeof(serial));
                text = serial;
                break;
            case bc250::usb::kStrCdc:
                text = id.cdc_name;
                break;
            default:
                break;
        }
        if (text == nullptr) {
            return nullptr;
        }
        chars = std::strlen(text);
        if (chars > 31) {
            chars = 31;
        }
        for (size_t i = 0; i < chars; ++i) {
            desc[1 + i] = static_cast<uint8_t>(text[i]);
        }
    }
    desc[0] = static_cast<uint16_t>((TUSB_DESC_STRING << 8) | (2 * chars + 2));
    return desc;
}

}  // extern "C"
