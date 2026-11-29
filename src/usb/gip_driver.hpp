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

// Vendor side channel (interface 1, bulk 0x05 OUT / 0x85 IN). One call to
// side_send queues one chunk of at most 64 bytes; false if it does not fit.
bool side_send(std::span<const uint8_t> data);
void side_set_rx_handler(void (*handler)(std::span<const uint8_t>));

}  // namespace bc250::usb
