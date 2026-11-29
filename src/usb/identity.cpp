#include "usb/identity.hpp"

#include <array>

namespace bc250::usb {

namespace {

// Captured from a wired Xbox Series controller (045e:0b12, bcdDevice 0x050f).
constexpr std::array<uint8_t, 18> kSeriesDevice = {
    0x12, 0x01, 0x00, 0x02, 0xff, 0x47, 0xd0, 0x40, 0x5e,
    0x04, 0x12, 0x0b, 0x0f, 0x05, kStrManufacturer, kStrProduct, kStrSerial, 0x01,
};

// Dev layout: the device class is Miscellaneous/IAD because Linux does not bind
// generic class drivers such as cdc_acm on a vendor-specific device class.
// xpad matches on VID/PID and interface class, so it is unaffected.
constexpr std::array<uint8_t, 18> kSeriesDeviceCdc = {
    0x12, 0x01, 0x00, 0x02, 0xef, 0x02, 0x01, 0x40, 0x5e,
    0x04, 0x12, 0x0b, 0x0f, 0x05, kStrManufacturer, kStrProduct, kStrSerial, 0x01,
};

// Only the GIP interface and the vendor side channel are present; the real
// controller's audio interfaces are omitted (xpad binds without them, checked
// against dummy_hcd). Bus powered with remote wakeup, 500 mA, as captured.
#define BC250_CONFIG_HEADER(total_len, num_itf) \
    0x09, 0x02, (total_len), 0x00, (num_itf), 0x01, 0x00, 0xa0, 0xfa

#define BC250_GIP_AND_SIDE                                                          \
    /* interface 0: GIP ff/47/d0, interrupt 64 bytes, bInterval 4 */                \
    0x09, 0x04, kItfGip, 0x00, 0x02, 0xff, 0x47, 0xd0, 0x00,                        \
        0x07, 0x05, kEpGipOut, 0x03, 0x40, 0x00, 0x04,                              \
        0x07, 0x05, kEpGipIn, 0x03, 0x40, 0x00, 0x04,                               \
    /* interface 1: vendor side channel ff/00/00, two bulk endpoints */             \
    0x09, 0x04, kItfSide, 0x00, 0x02, 0xff, 0x00, 0x00, 0x00,                       \
        0x07, 0x05, kEpSideOut, 0x02, 0x40, 0x00, 0x00,                             \
        0x07, 0x05, kEpSideIn, 0x02, 0x40, 0x00, 0x00

constexpr std::array<uint8_t, 55> kSeriesConfig = {
    BC250_CONFIG_HEADER(55, 2),
    BC250_GIP_AND_SIDE,
};

constexpr std::array<uint8_t, 121> kSeriesConfigCdc = {
    BC250_CONFIG_HEADER(121, 4),
    BC250_GIP_AND_SIDE,
    // CDC-ACM log: interface association, communications interface with its
    // functional descriptors (call management, ACM, union), notification
    // endpoint, then the data interface with bulk endpoints.
    0x08, 0x0b, kItfCdc, 0x02, 0x02, 0x02, 0x00, kStrCdc,
    0x09, 0x04, kItfCdc, 0x00, 0x01, 0x02, 0x02, 0x00, kStrCdc,
    0x05, 0x24, 0x00, 0x20, 0x01,
    0x05, 0x24, 0x01, 0x00, kItfCdc + 1,
    0x04, 0x24, 0x02, 0x02,
    0x05, 0x24, 0x06, kItfCdc, kItfCdc + 1,
    0x07, 0x05, kEpCdcNotif, 0x03, 0x08, 0x00, 0x10,
    0x09, 0x04, kItfCdc + 1, 0x00, 0x02, 0x0a, 0x00, 0x00, 0x00,
    0x07, 0x05, kEpCdcOut, 0x02, 0x40, 0x00, 0x00,
    0x07, 0x05, kEpCdcIn, 0x02, 0x40, 0x00, 0x00,
};

}  // namespace

Identity identity_for(Family family, bool with_cdc) {
    switch (family) {
        case Family::xbox_series:
            return Identity{with_cdc ? std::span<const uint8_t>(kSeriesDeviceCdc) : std::span<const uint8_t>(kSeriesDevice),
                            with_cdc ? std::span<const uint8_t>(kSeriesConfigCdc)
                                                    : std::span<const uint8_t>(kSeriesConfig),
                            "Microsoft", "Controller", with_cdc ? "BC250 receiver log" : nullptr};
        case Family::none:
            break;
    }
    return Identity{};
}

}  // namespace bc250::usb
