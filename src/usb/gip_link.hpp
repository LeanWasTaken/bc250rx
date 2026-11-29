// Timing policy for the keepalive the receiver originates on the GIP
// interface: one every second after mount. The first input packets after a
// mount belong to the Supervisor, so a late neutral here can never wipe a held
// button. Pure logic with caller-supplied time so host tests run on fake time.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "xbox/gip_translate.hpp"

namespace bc250::usb {

class GipLink {
public:
    static constexpr uint32_t kKeepaliveMs = 1000;

    struct Packet {
        std::array<uint8_t, xbox::kGipInputLen> data{};
        size_t len = 0;
        std::span<const uint8_t> bytes() const { return {data.data(), len}; }
    };

    // The packet to try to send now, if any. Repeats the same proposal until
    // sent() confirms it was queued. While unmounted nothing is proposed; the
    // first keepalive is due one interval after the mount is first seen.
    std::optional<Packet> poll(uint32_t now_ms, bool mounted);

    // The last proposal was queued on the endpoint at now_ms.
    void sent(uint32_t now_ms);

    // Bus reset or unplug: the next mount restarts the keepalive interval.
    void reset();

private:
    bool mounted_ = false;
    uint32_t last_sent_ms_ = 0;
    uint8_t keepalive_seq_ = 0;
};

}  // namespace bc250::usb
