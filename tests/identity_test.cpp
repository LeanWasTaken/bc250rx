#include "test_main.hpp"

#include <cstdint>
#include <cstring>
#include <vector>

#include "usb/identity.hpp"

using namespace bc250;
using namespace bc250::usb;

namespace {

struct Endpoint {
    uint8_t address;
    uint8_t attributes;
    uint16_t max_packet;
    uint8_t interval;
};

struct Interface {
    uint8_t number;
    uint8_t alt;
    uint8_t cls, sub, proto;
    std::vector<Endpoint> endpoints;
};

struct ParsedConfig {
    bool well_formed = true;
    uint16_t total_length = 0;
    uint8_t num_interfaces = 0;
    std::vector<Interface> interfaces;
};

// Walks the descriptor chain; every bLength must keep the walk inside the buffer.
ParsedConfig parse(std::span<const uint8_t> cfg) {
    ParsedConfig out;
    if (cfg.size() < 9 || cfg[0] != 9 || cfg[1] != 2) {
        out.well_formed = false;
        return out;
    }
    out.total_length = static_cast<uint16_t>(cfg[2] | (cfg[3] << 8));
    out.num_interfaces = cfg[4];
    size_t i = 0;
    while (i < cfg.size()) {
        const uint8_t len = cfg[i];
        if (len < 2 || i + len > cfg.size()) {
            out.well_formed = false;
            return out;
        }
        if (cfg[i + 1] == 4 && len == 9) {
            out.interfaces.push_back({cfg[i + 2], cfg[i + 3], cfg[i + 5], cfg[i + 6], cfg[i + 7], {}});
        } else if (cfg[i + 1] == 5 && len == 7 && !out.interfaces.empty()) {
            out.interfaces.back().endpoints.push_back(
                {cfg[i + 2], cfg[i + 3], static_cast<uint16_t>(cfg[i + 4] | (cfg[i + 5] << 8)), cfg[i + 6]});
        }
        i += len;
    }
    return out;
}

const Interface* find_interface(const ParsedConfig& c, uint8_t number) {
    for (const Interface& itf : c.interfaces) {
        if (itf.number == number) {
            return &itf;
        }
    }
    return nullptr;
}

void check_gip_and_side(const ParsedConfig& c) {
    const Interface* gip = find_interface(c, 0);
    CHECK(gip != nullptr);
    if (gip != nullptr) {
        CHECK_EQ(gip->cls, 0xff);
        CHECK_EQ(gip->sub, 0x47);
        CHECK_EQ(gip->proto, 0xd0);
        CHECK_EQ(gip->endpoints.size(), 2u);
        if (gip->endpoints.size() == 2) {
            CHECK_EQ(gip->endpoints[0].address, 0x02);
            CHECK_EQ(gip->endpoints[1].address, 0x82);
            for (const Endpoint& ep : gip->endpoints) {
                CHECK_EQ(ep.attributes, 0x03);  // interrupt
                CHECK_EQ(ep.max_packet, 64);
                CHECK_EQ(ep.interval, 4);
            }
        }
    }
    const Interface* side = find_interface(c, 1);
    CHECK(side != nullptr);
    if (side != nullptr) {
        CHECK_EQ(side->cls, 0xff);
        CHECK_EQ(side->sub, 0x00);
        CHECK_EQ(side->proto, 0x00);
        CHECK_EQ(side->endpoints.size(), 2u);
        for (const Endpoint& ep : side->endpoints) {
            CHECK_EQ(ep.attributes, 0x02);  // bulk
            CHECK_EQ(ep.max_packet, 64);
        }
        if (side->endpoints.size() == 2) {
            CHECK((side->endpoints[0].address & 0x80) != (side->endpoints[1].address & 0x80));
        }
    }
}

}  // namespace

TEST(series_device_descriptor) {
    const Identity id = identity_for(Family::xbox_series);
    const uint8_t expected[] = {0x12, 0x01, 0x00, 0x02, 0xff, 0x47, 0xd0, 0x40, 0x5e,
                                0x04, 0x12, 0x0b, 0x0f, 0x05, 0x01, 0x02, 0x03, 0x01};
    CHECK_EQ(id.device.size(), sizeof(expected));
    CHECK(id.device.size() == sizeof(expected) &&
          std::memcmp(id.device.data(), expected, sizeof(expected)) == 0);
    CHECK(std::strcmp(id.manufacturer, "Microsoft") == 0);
    CHECK(std::strcmp(id.product, "Controller") == 0);
}

TEST(series_config_has_gip_and_vendor) {
    const Identity id = identity_for(Family::xbox_series, false);
    const ParsedConfig c = parse(id.config);
    CHECK(c.well_formed);
    CHECK_EQ(c.total_length, id.config.size());
    CHECK_EQ(c.num_interfaces, 2);
    CHECK_EQ(c.interfaces.size(), 2u);
    check_gip_and_side(c);
    CHECK(id.cdc_name == nullptr);
}

TEST(series_dev_config_keeps_gip_at_interface_zero) {
    const Identity id = identity_for(Family::xbox_series, true);
    const ParsedConfig c = parse(id.config);
    CHECK(c.well_formed);
    CHECK_EQ(c.total_length, id.config.size());
    CHECK_EQ(c.num_interfaces, 4);
    CHECK_EQ(c.interfaces.size(), 4u);
    CHECK(!c.interfaces.empty() && c.interfaces[0].number == 0 && c.interfaces[0].cls == 0xff &&
          c.interfaces[0].sub == 0x47);
    check_gip_and_side(c);
    const Interface* comm = find_interface(c, 2);
    CHECK(comm != nullptr && comm->cls == 0x02 && comm->sub == 0x02);
    const Interface* data = find_interface(c, 3);
    CHECK(data != nullptr && data->cls == 0x0a && data->endpoints.size() == 2);
    CHECK(id.cdc_name != nullptr);
}

// Linux does not bind generic class drivers (cdc_acm) on a device whose
// device class is vendor-specific, so the CDC layout declares IAD classes.
TEST(dev_device_descriptor_allows_cdc) {
    const Identity id = identity_for(Family::xbox_series, true);
    const uint8_t expected[] = {0x12, 0x01, 0x00, 0x02, 0xef, 0x02, 0x01, 0x40, 0x5e,
                                0x04, 0x12, 0x0b, 0x0f, 0x05, 0x01, 0x02, 0x03, 0x01};
    CHECK_EQ(id.device.size(), sizeof(expected));
    CHECK(id.device.size() == sizeof(expected) &&
          std::memcmp(id.device.data(), expected, sizeof(expected)) == 0);
}

TEST(idle_has_only_management_and_optional_log) {
    for (bool cdc : {false, true}) {
        const Identity id = identity_for(Family::none, cdc);
        CHECK_EQ(id.device.size(), 18u);
        if (id.device.size() == 18) {
            CHECK_EQ(id.device[4], cdc ? 0xef : 0);
            CHECK_EQ(id.device[8] | (id.device[9] << 8), 0xcafe);
            CHECK_EQ(id.device[10] | (id.device[11] << 8), 0xbc25);
            CHECK_EQ(id.device[16], kStrSerial);
        }
        CHECK(id.hid_report.empty());
        CHECK_EQ(id.cdc_name != nullptr, cdc);
        const ParsedConfig c = parse(id.config);
        CHECK(c.well_formed);
        CHECK_EQ(c.total_length, id.config.size());
        CHECK_EQ(c.num_interfaces, cdc ? 3 : 1);
        CHECK_EQ(c.interfaces.size(), c.num_interfaces);
        const Interface* side = find_interface(c, 0);
        CHECK(side && side->cls == 0xff && side->sub == 0 && side->proto == 0);
        CHECK(side && side->endpoints.size() == 2);
        if (side && side->endpoints.size() == 2) {
            CHECK_EQ(side->endpoints[0].address, 0x05);
            CHECK_EQ(side->endpoints[1].address, 0x85);
            for (const Endpoint& ep : side->endpoints) {
                CHECK_EQ(ep.attributes, 0x02);
                CHECK_EQ(ep.max_packet, 64);
            }
        }
        if (cdc) {
            const Interface* comm = find_interface(c, 1);
            const Interface* data = find_interface(c, 2);
            CHECK(comm && comm->cls == 0x02 && comm->sub == 0x02);
            CHECK(data && data->cls == 0x0a && data->endpoints.size() == 2);
        }
    }
}

TEST(endpoint_addresses_are_unique) {
    for (bool cdc : {false, true}) {
        const ParsedConfig c = parse(identity_for(Family::xbox_series, cdc).config);
        std::vector<uint8_t> seen;
        for (const Interface& itf : c.interfaces) {
            for (const Endpoint& ep : itf.endpoints) {
                for (uint8_t s : seen) {
                    CHECK(s != ep.address);
                }
                seen.push_back(ep.address);
            }
        }
    }
}

TEST(dualsense_device_descriptor) {
    const Identity id = identity_for(Family::dualsense, false);
    const uint8_t expected[] = {0x12, 0x01, 0x00, 0x02, 0x00, 0x00, 0x00, 0x40, 0x4c,
                                0x05, 0xe6, 0x0c, 0x00, 0x01, 0x01, 0x02, 0x03, 0x01};
    CHECK_EQ(id.device.size(), sizeof(expected));
    CHECK(id.device.size() == sizeof(expected) &&
          std::memcmp(id.device.data(), expected, sizeof(expected)) == 0);
    CHECK(std::strcmp(id.manufacturer, "Sony Interactive Entertainment") == 0);
    CHECK(std::strcmp(id.product, "DualSense Wireless Controller") == 0);
    CHECK(identity_for(Family::xbox_series).hid_report.empty());
}

TEST(dualsense_config_has_hid_and_side) {
    for (bool cdc : {false, true}) {
        const Identity id = identity_for(Family::dualsense, cdc);
        const ParsedConfig c = parse(id.config);
        CHECK(c.well_formed);
        CHECK_EQ(c.total_length, id.config.size());
        CHECK_EQ(c.num_interfaces, cdc ? 4 : 2);
        const Interface* hid = find_interface(c, 0);
        CHECK(hid != nullptr && hid->cls == 0x03 && hid->endpoints.size() == 2);
        if (hid != nullptr && hid->endpoints.size() == 2) {
            CHECK_EQ(hid->endpoints[0].address, 0x84);
            CHECK_EQ(hid->endpoints[1].address, 0x03);
            CHECK_EQ(hid->endpoints[0].max_packet, 64);
        }
        const Interface* side = find_interface(c, 1);
        CHECK(side != nullptr && side->cls == 0xff && side->endpoints.size() == 2);
    }
}

// The HID class descriptor announces the report descriptor's length, and
// hid-playstation needs report IDs 0x01 (input), 0x02 (output) and the
// feature reports 0x05, 0x09 and 0x20 with the sizes it reads.
TEST(dualsense_report_descriptor_matches_hid_descriptor) {
    const Identity id = identity_for(Family::dualsense, false);
    CHECK_EQ(id.hid_report.size(), size_t{337});
    const auto cfg = id.config;
    size_t i = 0;
    uint16_t announced = 0;
    while (i + 1 < cfg.size()) {
        if (cfg[i + 1] == 0x21) {
            announced = static_cast<uint16_t>(cfg[i + 7] | (cfg[i + 8] << 8));
        }
        i += cfg[i];
    }
    CHECK_EQ(announced, id.hid_report.size());
    CHECK_EQ(id.hid_report.back(), uint8_t{0xc0});
    // Report ID followed by usage and count: 85 id 09 usage 95 count.
    auto count_of = [&](uint8_t report_id) -> int {
        for (size_t k = 0; k + 5 < id.hid_report.size(); ++k) {
            if (id.hid_report[k] == 0x85 && id.hid_report[k + 1] == report_id && id.hid_report[k + 4] == 0x95) {
                return id.hid_report[k + 5];
            }
        }
        return -1;
    };
    CHECK_EQ(count_of(0x02), 47);
    CHECK_EQ(count_of(0x05), 40);
    CHECK_EQ(count_of(0x09), 19);
    CHECK_EQ(count_of(0x20), 63);
}

TEST(dualsense_endpoint_addresses_are_unique) {
    for (bool cdc : {false, true}) {
        const ParsedConfig c = parse(identity_for(Family::dualsense, cdc).config);
        std::vector<uint8_t> seen;
        for (const Interface& itf : c.interfaces) {
            for (const Endpoint& ep : itf.endpoints) {
                for (uint8_t s : seen) {
                    CHECK(s != ep.address);
                }
                seen.push_back(ep.address);
            }
        }
    }
}
