// TinyUSB vendor instance zero serves the side channel in every USB layout.
#include <algorithm>
#include <array>

#include "tusb.h"
#include "usb/gip_driver.hpp"

namespace bc250::usb {

namespace {
void (*g_rx_handler)(std::span<const uint8_t>) = nullptr;
}

bool side_send(std::span<const uint8_t> data) {
    if (data.empty() || data.size() > CFG_TUD_VENDOR_TX_BUFSIZE || !tud_vendor_mounted()) {
        return false;
    }
    UsbSendGuard guard;
    // All or nothing so a chunk is never split across a full FIFO.
    if (!guard.clear() || tud_vendor_write_available() < data.size()) {
        return false;
    }
    tud_vendor_write(data.data(), static_cast<uint32_t>(data.size()));
    tud_vendor_write_flush();
    return true;
}

void side_set_rx_handler(void (*handler)(std::span<const uint8_t>)) { g_rx_handler = handler; }

}  // namespace bc250::usb

// Called per received packet. The FIFO copy is dropped afterwards so a slow or
// absent handler cannot stall the OUT endpoint.
extern "C" void tud_vendor_rx_cb(uint8_t itf, const uint8_t* buffer, uint16_t size) {
    if (bc250::usb::g_rx_handler != nullptr && size > 0) {
        bc250::usb::g_rx_handler(std::span<const uint8_t>(buffer, size));
    }
    tud_vendor_n_read_flush(itf);
}
