#include "usb/gip_driver.hpp"

#include <algorithm>
#include <array>

#include "device/dcd.h"
#include "device/usbd_pvt.h"
#include "hardware/sync.h"
#include "tusb.h"
#include "usb/gip_link.hpp"
#include "usb/identity.hpp"
#include "usb/identity_switch.hpp"

namespace bc250::usb {

namespace {

constexpr uint16_t kPacketMax = 64;

struct State {
    uint8_t ep_out = 0;
    uint8_t ep_in = 0;
    bool open = false;
    void (*out_handler)(std::span<const uint8_t>) = nullptr;
    // DMA-visible endpoint buffers must stay valid until the transfer completes.
    alignas(4) std::array<uint8_t, kPacketMax> out_buf{};
    alignas(4) std::array<uint8_t, kPacketMax> in_buf{};
};

State g;
GipLink g_link;
BusResetFence g_fence;
bool g_online = true;
void (*g_mount_handler)(bool) = nullptr;
// Counts class opens so a reset-and-reopen between two polls is still seen.
uint32_t g_open_count = 0;
bool g_reported_mounted = false;
uint32_t g_reported_open_count = 0;

// The out handler is registered by the application, possibly before tud_init(),
// so resets keep it.
void gip_reset(uint8_t) {
    auto handler = g.out_handler;
    g = State{};
    g.out_handler = handler;
    g_link.reset();
}

// tud_init after an identity switch's tud_deinit starts from a clean driver,
// like a bus reset (TinyUSB requires a non-null init).
void gip_init() { gip_reset(0); }

uint16_t gip_open(uint8_t rhport, const tusb_desc_interface_t* itf, uint16_t max_len) {
    if (itf->bInterfaceClass != 0xff || itf->bInterfaceSubClass != 0x47 || itf->bInterfaceProtocol != 0xd0) {
        return 0;
    }
    const uint16_t len = sizeof(tusb_desc_interface_t) + 2 * sizeof(tusb_desc_endpoint_t);
    TU_VERIFY(itf->bNumEndpoints == 2 && max_len >= len, 0);
    TU_ASSERT(usbd_open_edpt_pair(rhport, tu_desc_next(itf), 2, TUSB_XFER_INTERRUPT, &g.ep_out, &g.ep_in), 0);
    g.open = true;
    ++g_open_count;
    g_link.reset();
    TU_ASSERT(usbd_edpt_xfer(rhport, g.ep_out, g.out_buf.data(), kPacketMax), 0);
    return len;
}

bool gip_control(uint8_t rhport, uint8_t stage, const tusb_control_request_t* req) {
    // xpad selects alternate setting 0 of the audio interface and may do the
    // same here; there is only one setting, so accept 0 and refuse the rest.
    if (req->bmRequestType_bit.type == TUSB_REQ_TYPE_STANDARD && req->bRequest == TUSB_REQ_SET_INTERFACE) {
        if (req->wValue != 0) {
            return false;
        }
        if (stage == CONTROL_STAGE_SETUP) {
            tud_control_status(rhport, req);
        }
        return true;
    }
    return false;
}

bool gip_xfer(uint8_t rhport, uint8_t ep_addr, xfer_result_t result, uint32_t bytes) {
    if (ep_addr == g.ep_out) {
        if (result == XFER_RESULT_SUCCESS && g.out_handler != nullptr) {
            g.out_handler(std::span<const uint8_t>(g.out_buf.data(), std::min<uint32_t>(bytes, kPacketMax)));
        }
        UsbSendGuard guard;
        if (!guard.clear()) {
            return true;  // the pending reset reopens the interface, which re-arms OUT
        }
        return usbd_edpt_xfer(rhport, g.ep_out, g.out_buf.data(), kPacketMax);
    }
    return true;
}

const usbd_class_driver_t kGipDriver = {
    .name = "GIP",
    .init = gip_init,
    .deinit = nullptr,
    .reset = gip_reset,
    .open = gip_open,
    .control_xfer_cb = gip_control,
    .xfer_cb = gip_xfer,
    .sof = nullptr,
};

}  // namespace

bool gip_send(std::span<const uint8_t> packet) {
    if (!usb_online() || !g.open || packet.empty() || packet.size() > kPacketMax || !tud_mounted()) {
        return false;
    }
    UsbSendGuard guard;
    if (!guard.clear() || !usbd_edpt_claim(0, g.ep_in)) {
        return false;
    }
    std::copy(packet.begin(), packet.end(), g.in_buf.begin());
    if (!usbd_edpt_xfer(0, g.ep_in, g.in_buf.data(), static_cast<uint16_t>(packet.size()))) {
        usbd_edpt_release(0, g.ep_in);
        return false;
    }
    return true;
}

void gip_set_out_handler(void (*handler)(std::span<const uint8_t>)) { g.out_handler = handler; }

void gip_set_mount_handler(void (*handler)(bool)) { g_mount_handler = handler; }

void gip_poll(uint32_t now_ms) {
    const bool mounted = g.open && usb_online() && tud_mounted();
    if (g_reported_mounted && (!mounted || g_reported_open_count != g_open_count)) {
        g_reported_mounted = false;
        if (g_mount_handler != nullptr) {
            g_mount_handler(false);
        }
    }
    if (!g_reported_mounted && mounted) {
        g_reported_mounted = true;
        g_reported_open_count = g_open_count;
        if (g_mount_handler != nullptr) {
            g_mount_handler(true);
        }
    }
    if (const auto packet = g_link.poll(now_ms, mounted)) {
        if (gip_send(packet->bytes())) {
            g_link.sent(now_ms);
        }
    }
}

bool transfers_drained() {
    if (!usb_online() || !tud_mounted()) {
        return true;
    }
    return !usbd_edpt_busy(0, kEpSideIn) && !usbd_edpt_busy(0, kEpGipIn) && !usbd_edpt_busy(0, kEpHidIn);
}

bool host_active() { return usb_online() && tud_mounted() && !tud_suspended(); }

void set_usb_online(bool online) { g_online = online; }

bool usb_online() { return g_online && tud_inited(); }

void usb_task() {
    const uint32_t seen = g_fence.raised();
    tud_task();
    g_fence.processed(seen);
}

UsbSendGuard::UsbSendGuard() : irq_(save_and_disable_interrupts()) {}

UsbSendGuard::~UsbSendGuard() { restore_interrupts(irq_); }

bool UsbSendGuard::clear() const { return usb_online() && g_fence.clear(); }

}  // namespace bc250::usb

// TinyUSB calls this from the USB interrupt for every queued event, after the
// RP2040 port's reset handling has already cleared the endpoints.
extern "C" void tud_event_hook_cb(uint8_t, uint32_t eventid, bool) {
    if (eventid == DCD_EVENT_BUS_RESET) {
        bc250::usb::g_fence.reset_raised();
    }
}

extern "C" const usbd_class_driver_t* usbd_app_driver_get_cb(uint8_t* driver_count) {
    *driver_count = 1;
    return &bc250::usb::kGipDriver;
}
