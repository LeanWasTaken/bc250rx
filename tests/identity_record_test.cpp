#include "test_main.hpp"

#include <vector>

#include "core/identity_record.hpp"

using namespace bc250;
using sony::Ds5Features;

namespace {

using Bytes = std::vector<uint8_t>;

Bytes feature(uint8_t id, size_t len, uint8_t fill) {
    Bytes r(len, fill);
    r[0] = id;
    return r;
}

Ds5Features full_features() {
    Ds5Features f;
    f.store(feature(0x05, 41, 0xa1));
    f.store(feature(0x09, 20, 0xb2));
    f.store(feature(0x20, 64, 0xc3));
    return f;
}

BtAddr addr(uint8_t last) { return BtAddr{0x10, 0x20, 0x30, 0x40, 0x50, last}; }

}  // namespace

TEST(features_complete_only_with_all_three_reports) {
    Ds5Features f;
    CHECK(!f.complete());
    f.store(feature(0x05, 41, 1));
    f.store(feature(0x09, 20, 2));
    CHECK(!f.complete());
    f.store(feature(0x20, 64, 3));
    CHECK(f.complete());
}

TEST(features_serve_the_stored_bytes) {
    const auto f = full_features();
    const auto cal = f.get(0x05);
    CHECK_EQ(Bytes(cal.begin(), cal.end()), feature(0x05, 41, 0xa1));
    CHECK_EQ(f.get(0x20).size(), size_t{64});
    CHECK(f.get(0x08).empty());
}

// Bluepad32 accepts longer replies; only the size hid-playstation reads is kept.
TEST(features_keep_known_ids_at_their_size) {
    Ds5Features f;
    CHECK(f.store(feature(0x09, 25, 7)));
    CHECK_EQ(f.get(0x09).size(), size_t{20});
    CHECK(!f.store(feature(0x09, 19, 7)));  // truncated
    CHECK(!f.store(feature(0x22, 64, 7)));  // not read at probe
    CHECK(!f.store({}));
}

TEST(default_record_is_the_series_identity) {
    const auto r = IdentityRecord::load({});
    CHECK(r.family == Family::xbox_series);
}

TEST(dualsense_record_round_trips) {
    IdentityRecord r;
    r.family = Family::dualsense;
    r.addr = addr(7);
    r.features = full_features();
    const auto bytes = r.serialize();
    const auto back = IdentityRecord::load(bytes);
    CHECK(back.family == Family::dualsense);
    CHECK(back.addr == addr(7));
    CHECK(back.features == r.features);
    CHECK(back == r);
}

TEST(series_record_round_trips_without_features) {
    IdentityRecord r;
    r.addr = addr(3);
    const auto back = IdentityRecord::load(r.serialize());
    CHECK(back.family == Family::xbox_series);
    CHECK(back.addr == addr(3));
}

// Without every feature report hid-playstation would fail its probe, so such
// a record falls back to the Series identity.
TEST(corrupt_or_incomplete_records_fall_back_to_series) {
    IdentityRecord r;
    r.family = Family::dualsense;
    r.addr = addr(7);
    r.features = full_features();
    auto bytes = r.serialize();
    bytes.pop_back();
    CHECK(IdentityRecord::load(bytes).family == Family::xbox_series);
    bytes = r.serialize();
    bytes[0] = 0x7f;  // unknown format
    CHECK(IdentityRecord::load(bytes).family == Family::xbox_series);
    bytes = r.serialize();
    bytes[1] = 0x09;  // unknown family
    CHECK(IdentityRecord::load(bytes).family == Family::xbox_series);
    IdentityRecord partial;
    partial.family = Family::dualsense;
    partial.features.store(feature(0x05, 41, 1));
    CHECK(IdentityRecord::load(partial.serialize()).family == Family::xbox_series);
}

TEST(switch_only_for_another_family_or_another_dualsense) {
    IdentityRecord series;
    series.addr = addr(1);
    CHECK(!needs_switch(series, Family::xbox_series, addr(2)));
    CHECK(needs_switch(series, Family::dualsense, addr(1)));

    IdentityRecord ds;
    ds.family = Family::dualsense;
    ds.addr = addr(5);
    ds.features = full_features();
    CHECK(!needs_switch(ds, Family::dualsense, addr(5)));
    // Another DualSense has its own calibration, read only at probe.
    CHECK(needs_switch(ds, Family::dualsense, addr(6)));
    CHECK(needs_switch(ds, Family::xbox_series, addr(5)));
}
