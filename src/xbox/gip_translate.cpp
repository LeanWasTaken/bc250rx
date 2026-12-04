#include "xbox/gip_translate.hpp"

#include <algorithm>

namespace bc250::xbox {

namespace {

constexpr uint8_t kBleInputId = 0x01;
constexpr uint8_t kBleGuideId = 0x02;
constexpr size_t kBleLenNoShare = 16;  // including the report ID
constexpr size_t kBleLenShare = 17;
constexpr uint16_t kTriggerMax = 1023;

// GIP byte 4 / byte 5 bits (Linux xpad.c xpadone_process_packet).
constexpr uint8_t kGipMenu = 1 << 2;
constexpr uint8_t kGipView = 1 << 3;
constexpr uint8_t kGipA = 1 << 4;
constexpr uint8_t kGipB = 1 << 5;
constexpr uint8_t kGipX = 1 << 6;
constexpr uint8_t kGipY = 1 << 7;
constexpr uint8_t kGipUp = 1 << 0;
constexpr uint8_t kGipDown = 1 << 1;
constexpr uint8_t kGipLeft = 1 << 2;
constexpr uint8_t kGipRight = 1 << 3;
constexpr uint8_t kGipLb = 1 << 4;
constexpr uint8_t kGipRb = 1 << 5;
constexpr uint8_t kGipLs = 1 << 6;
constexpr uint8_t kGipRs = 1 << 7;

bool is_input_report(std::span<const uint8_t> r) {
    return !r.empty() && r[0] == kBleInputId && (r.size() == kBleLenNoShare || r.size() == kBleLenShare);
}

uint16_t u16le(std::span<const uint8_t> r, size_t i) { return static_cast<uint16_t>(r[i] | (r[i + 1] << 8)); }

void put_u16le(std::array<uint8_t, kGipInputLen>& g, size_t i, uint16_t v) {
    g[i] = static_cast<uint8_t>(v & 0xff);
    g[i + 1] = static_cast<uint8_t>(v >> 8);
}

// BLE sticks are unsigned with 0x8000 centre; GIP is signed with Y inverted
// (xpad inverts Y, so evdev ABS_Y equals v - 32768).
void put_stick(std::array<uint8_t, kGipInputLen>& g, size_t i, uint16_t v, bool invert) {
    const auto s = static_cast<int16_t>(static_cast<uint16_t>(v - 0x8000));
    put_u16le(g, i, static_cast<uint16_t>(invert ? ~s : s));
}

uint8_t hat_to_dpad(uint8_t hat) {
    switch (hat) {
        case 1: return kGipUp;
        case 2: return kGipUp | kGipRight;
        case 3: return kGipRight;
        case 4: return kGipDown | kGipRight;
        case 5: return kGipDown;
        case 6: return kGipDown | kGipLeft;
        case 7: return kGipLeft;
        case 8: return kGipUp | kGipLeft;
        default: return 0;
    }
}

}  // namespace

std::array<uint8_t, kGipInputLen> gip_neutral_input(uint8_t seq) {
    std::array<uint8_t, kGipInputLen> g{};
    g[0] = 0x20;
    g[2] = seq;
    g[3] = 0x2c;
    put_stick(g, 10, 0x8000, false);
    put_stick(g, 12, 0x8000, true);
    put_stick(g, 14, 0x8000, false);
    put_stick(g, 16, 0x8000, true);
    return g;
}

std::optional<std::array<uint8_t, kGipInputLen>> gip_input_from_ble(std::span<const uint8_t> report,
                                                                    uint8_t seq) {
    if (!is_input_report(report)) {
        return std::nullopt;
    }
    std::array<uint8_t, kGipInputLen> g = gip_neutral_input(seq);

    put_stick(g, 10, u16le(report, 1), false);
    put_stick(g, 12, u16le(report, 3), true);
    put_stick(g, 14, u16le(report, 5), false);
    put_stick(g, 16, u16le(report, 7), true);
    put_u16le(g, 6, std::min<uint16_t>(u16le(report, 9), kTriggerMax));
    put_u16le(g, 8, std::min<uint16_t>(u16le(report, 11), kTriggerMax));

    const uint8_t b14 = report[14];
    const uint8_t b15 = report[15];
    uint8_t g4 = 0;
    uint8_t g5 = hat_to_dpad(report[13]);
    if (b14 & 0x01) g4 |= kGipA;
    if (b14 & 0x02) g4 |= kGipB;
    if (b14 & 0x08) g4 |= kGipX;
    if (b14 & 0x10) g4 |= kGipY;
    if (b14 & 0x40) g5 |= kGipLb;
    if (b14 & 0x80) g5 |= kGipRb;
    if (b15 & 0x04) g4 |= kGipView;
    if (b15 & 0x08) g4 |= kGipMenu;
    if (b15 & 0x20) g5 |= kGipLs;
    if (b15 & 0x40) g5 |= kGipRs;
    g[4] = g4;
    g[5] = g5;

    // Share is the only button in the optional 17th byte; xpad reads it at
    // packet[len - 26], which is [22] in a 48-byte packet.
    if (report.size() == kBleLenShare && (report[16] & 0x01)) {
        g[22] = 0x01;
    }
    return g;
}

std::optional<bool> ble_guide(std::span<const uint8_t> report) {
    if (is_input_report(report)) {
        return (report[15] & 0x10) != 0;
    }
    if (report.size() == 2 && report[0] == kBleGuideId) {
        return (report[1] & 0x01) != 0;
    }
    return std::nullopt;
}

std::array<uint8_t, 6> gip_guide_packet(bool pressed, uint8_t seq) {
    return {0x07, 0x20, seq, 0x02, static_cast<uint8_t>(pressed ? 1 : 0), 0x5b};
}

std::optional<std::array<uint8_t, 9>> ble_rumble_from_gip(std::span<const uint8_t> p) {
    if (p.size() < 13 || p[0] != 0x09 || p[4] != 0x00) {
        return std::nullopt;
    }
    constexpr uint8_t kMagMax = 100;
    return std::array<uint8_t, 9>{0x03,
                                  static_cast<uint8_t>(p[5] & 0x0f),
                                  std::min<uint8_t>(p[6], kMagMax),
                                  std::min<uint8_t>(p[7], kMagMax),
                                  std::min<uint8_t>(p[8], kMagMax),
                                  std::min<uint8_t>(p[9], kMagMax),
                                  p[10],
                                  p[11],
                                  p[12]};
}

std::array<uint8_t, 9> ble_rumble_stop() { return {0x03, 0x0f, 0, 0, 0, 0, 0, 0, 0}; }

}  // namespace bc250::xbox
