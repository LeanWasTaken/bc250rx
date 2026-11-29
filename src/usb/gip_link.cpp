#include "usb/gip_link.hpp"

#include <algorithm>

namespace bc250::usb {

std::optional<GipLink::Packet> GipLink::poll(uint32_t now_ms, bool mounted) {
    if (!mounted) {
        mounted_ = false;
        return std::nullopt;
    }
    if (!mounted_) {
        mounted_ = true;
        last_sent_ms_ = now_ms;
    }
    Packet p;
    // Unsigned subtraction keeps the interval correct across the 32-bit wrap.
    if (now_ms - last_sent_ms_ < kKeepaliveMs) {
        return std::nullopt;
    }
    // A wired Series controller sends this once a second (captured 2026-11-29).
    const std::array<uint8_t, 8> keepalive = {0x03, 0x20, keepalive_seq_, 0x04, 0x8b, 0x01, 0x00, 0x00};
    std::copy(keepalive.begin(), keepalive.end(), p.data.begin());
    p.len = keepalive.size();
    return p;
}

void GipLink::sent(uint32_t now_ms) {
    ++keepalive_seq_;
    last_sent_ms_ = now_ms;
}

void GipLink::reset() {
    mounted_ = false;
}

}  // namespace bc250::usb
