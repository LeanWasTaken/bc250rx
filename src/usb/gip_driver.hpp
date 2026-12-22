// GIP (Xbox One / Series wired protocol) USB interface 0 as a TinyUSB
// application class driver, plus host presence. All calls and the OUT handler
// run in the TinyUSB task context (the BTstack run loop here).
#pragma once

#include <cstdint>
#include <span>

namespace bc250::usb {

// Queues one packet (at most 64 bytes) on the interrupt IN endpoint 0x82.
// False when the host has not configured the device, the endpoint is still
// busy with the previous packet, or the packet is too long. Nothing is
// buffered: the caller keeps its own latest state and retries.
bool gip_send(std::span<const uint8_t> packet);

// Receives every packet the host sends on the interrupt OUT endpoint 0x02
// (xpad's `05 20`, `0a 20`, `06 20` startup commands, rumble). The span is
// only valid during the call.
void gip_set_out_handler(void (*handler)(std::span<const uint8_t>));

// Called from gip_poll() with true when the GIP interface becomes usable
// (configured and open) and with false when it goes away, including a bus
// reset that reopens it between two polls (reported as false then true). The
// first input packets after true belong to whoever handles it; this driver
// sends only the keepalive.
void gip_set_mount_handler(void (*handler)(bool mounted));

// Reports mount edges and sends the periodic keepalive. Call from the main
// loop after tud_task().
void gip_poll(uint32_t now_ms);

// True while the bus is mounted and not suspended, i.e. a host is actively
// talking to us. Stays false after an OS shutdown leaves the port suspended.
bool host_active();

// Whether the application may use TinyUSB at all: set_usb_online(false) goes
// before tud_deinit, and usb_online() also requires tud_inited(), so setting
// it true just before the switch's tud_init is safe. While deinitialised
// TinyUSB keeps the old mount state (_usbd_dev is cleared only by tud_init)
// and has no endpoint mutex, so any send would reach wiped hardware.
void set_usb_online(bool online);
bool usb_online();

// Runs tud_task and records the bus resets it handled. Call instead of
// tud_task so sends can tell whether a reset is still pending.
void usb_task();

// Holds every interrupt off for one send, so a bus reset cannot land between
// clear() and the transfer start. clear() is false while the stack is
// offline or a bus reset is waiting for usb_task (see BusResetFence): the
// caller must not start any endpoint transfer then.
class UsbSendGuard {
public:
    UsbSendGuard();
    ~UsbSendGuard();
    UsbSendGuard(const UsbSendGuard&) = delete;
    UsbSendGuard& operator=(const UsbSendGuard&) = delete;
    bool clear() const;

private:
    uint32_t irq_;
};

// A queued neutral report or management reply may still be on the wire.
bool transfers_drained();

// Vendor side channel (interface 0 while idle, 1 with a gamepad, bulk 0x05 OUT / 0x85 IN). One call to
// side_send queues one chunk of at most 64 bytes; false if it does not fit.
bool side_send(std::span<const uint8_t> data);
void side_set_rx_handler(void (*handler)(std::span<const uint8_t>));

}  // namespace bc250::usb
