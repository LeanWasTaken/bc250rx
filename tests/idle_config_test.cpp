#include "test_main.hpp"

#include <cstdint>
#include <vector>

#include "core/idle_config.hpp"

using namespace bc250;

namespace {
constexpr IdleConfig kDefaults{0, 15};
constexpr Supported kBoth{true, true};
}  // namespace

TEST(valid_idle_minutes_is_zero_or_two_to_720) {
    CHECK(valid_idle_minutes(0));
    CHECK(!valid_idle_minutes(1));
    CHECK(valid_idle_minutes(2));
    CHECK(valid_idle_minutes(15));
    CHECK(valid_idle_minutes(720));
    CHECK(!valid_idle_minutes(721));
    CHECK(!valid_idle_minutes(0xffff));
    static_assert(valid_idle_minutes(15));
    static_assert(!valid_idle_minutes(1));
}

TEST(serialize_is_version_then_two_little_endian_values) {
    const std::vector<uint8_t> b = serialize_idle(IdleConfig{0x0102, 0x0304});
    CHECK_EQ(b.size(), size_t{5});
    CHECK_EQ(b[0], uint8_t{0x01});
    CHECK_EQ(b[1], uint8_t{0x02});
    CHECK_EQ(b[2], uint8_t{0x01});
    CHECK_EQ(b[3], uint8_t{0x04});
    CHECK_EQ(b[4], uint8_t{0x03});
}

TEST(parse_round_trips_and_keeps_out_of_range_values_raw) {
    const auto ok = parse_idle(serialize_idle(IdleConfig{5, 720}));
    CHECK(ok.has_value());
    CHECK(*ok == (IdleConfig{5, 720}));
    const auto raw = parse_idle(serialize_idle(IdleConfig{1, 9999}));
    CHECK(raw.has_value());
    CHECK(*raw == (IdleConfig{1, 9999}));
}

TEST(parse_rejects_short_long_and_wrong_version_records) {
    const std::vector<uint8_t> good = serialize_idle(IdleConfig{5, 15});
    CHECK(!parse_idle({}).has_value());
    CHECK(!parse_idle(std::span<const uint8_t>(good.data(), 3)).has_value());
    CHECK(!parse_idle(std::span<const uint8_t>(good.data(), 4)).has_value());
    std::vector<uint8_t> longer = good;
    longer.push_back(0);
    CHECK(!parse_idle(longer).has_value());
    longer = good;
    longer.resize(8, 0);
    CHECK(!parse_idle(longer).has_value());
    std::vector<uint8_t> wrong = good;
    wrong[0] = 0x02;
    CHECK(!parse_idle(wrong).has_value());
}

TEST(boot_with_no_record_uses_the_injected_defaults) {
    CHECK(resolve_boot_config(std::nullopt, kDefaults, kBoth) == kDefaults);
    CHECK(resolve_boot_config(std::nullopt, IdleConfig{7, 30}, kBoth) == (IdleConfig{7, 30}));
}

TEST(boot_keeps_a_valid_stored_record) {
    CHECK(resolve_boot_config(IdleConfig{3, 40}, kDefaults, kBoth) == (IdleConfig{3, 40}));
    CHECK(resolve_boot_config(IdleConfig{0, 0}, kDefaults, kBoth) == (IdleConfig{0, 0}));
}

TEST(boot_falls_back_per_field_for_an_out_of_range_value) {
    CHECK(resolve_boot_config(IdleConfig{1, 40}, kDefaults, kBoth) == (IdleConfig{0, 40}));
    CHECK(resolve_boot_config(IdleConfig{3, 9999}, kDefaults, kBoth) == (IdleConfig{3, 15}));
    CHECK(resolve_boot_config(IdleConfig{721, 1}, kDefaults, kBoth) == (IdleConfig{0, 15}));
}

TEST(boot_forces_an_unsupported_family_to_zero) {
    CHECK(resolve_boot_config(IdleConfig{5, 40}, kDefaults, Supported{false, true}) ==
          (IdleConfig{0, 40}));
    CHECK(resolve_boot_config(IdleConfig{5, 40}, kDefaults, Supported{true, false}) ==
          (IdleConfig{5, 0}));
    CHECK(resolve_boot_config(std::nullopt, kDefaults, Supported{true, false}) == (IdleConfig{0, 0}));
}

TEST(request_changes_only_the_named_fields) {
    const IdleConfig cur{5, 15};
    const auto a = apply_request(cur, IdleRequest{0xffff, 30}, kBoth);
    CHECK(a.has_value());
    CHECK(*a == (IdleConfig{5, 30}));
    const auto b = apply_request(cur, IdleRequest{0, 0xffff}, kBoth);
    CHECK(b.has_value());
    CHECK(*b == (IdleConfig{0, 15}));
}

TEST(request_of_all_ffff_is_a_query) {
    const IdleConfig cur{5, 15};
    const auto q = apply_request(cur, IdleRequest{0xffff, 0xffff}, kBoth);
    CHECK(q.has_value());
    CHECK(*q == cur);
}

TEST(request_is_atomic_when_one_field_is_invalid) {
    const IdleConfig cur{5, 15};
    CHECK(!apply_request(cur, IdleRequest{30, 1}, kBoth).has_value());
    CHECK(!apply_request(cur, IdleRequest{721, 30}, kBoth).has_value());
    CHECK(!apply_request(cur, IdleRequest{1, 0xffff}, kBoth).has_value());
}

TEST(request_for_an_unsupported_family_must_be_zero) {
    const IdleConfig cur{0, 15};
    const Supported no_xbox{false, true};
    CHECK(!apply_request(cur, IdleRequest{10, 0xffff}, no_xbox).has_value());
    CHECK(!apply_request(cur, IdleRequest{10, 20}, no_xbox).has_value());
    const auto zero = apply_request(cur, IdleRequest{0, 20}, no_xbox);
    CHECK(zero.has_value());
    CHECK(*zero == (IdleConfig{0, 20}));
    CHECK(!apply_request(cur, IdleRequest{0xffff, 5}, Supported{true, false}).has_value());
}
