#include "test_main.hpp"

#include "core/pairing_window.hpp"

using namespace bc250;

namespace {

constexpr uint32_t kHold = 3000;
constexpr uint32_t kWindow = 30000;

// Samples the button every 10 ms like the main loop does.
void hold(PairingWindow& w, uint32_t from, uint32_t to) {
    for (uint32_t t = from; t <= to; t += 10) {
        w.on_button(true, t);
    }
}

PairingWindow armed_window() {
    PairingWindow w(kHold, kWindow);
    w.on_button(false, 0);
    return w;
}

}  // namespace

TEST(hold_of_2999_ms_does_not_open) {
    PairingWindow w = armed_window();
    w.on_button(true, 100);
    w.on_button(true, 100 + 2999);
    CHECK(!w.open(100 + 2999));
}

TEST(hold_of_3000_ms_opens) {
    PairingWindow w = armed_window();
    w.on_button(true, 100);
    w.on_button(true, 100 + 3000);
    CHECK(w.open(100 + 3000));
}

TEST(release_before_hold_completes_resets_the_timer) {
    PairingWindow w = armed_window();
    w.on_button(true, 0);
    w.on_button(true, 2000);
    w.on_button(false, 2010);
    w.on_button(true, 2020);
    w.on_button(true, 2020 + 2999);
    CHECK(!w.open(2020 + 2999));
    w.on_button(true, 2020 + 3000);
    CHECK(w.open(2020 + 3000));
}

TEST(button_held_from_boot_needs_release_first) {
    PairingWindow w(kHold, kWindow);
    hold(w, 0, 10000);
    CHECK(!w.open(10000));
    w.on_button(false, 10010);
    hold(w, 10020, 10020 + 2990);
    CHECK(!w.open(10020 + 2990));
    w.on_button(true, 10020 + 3000);
    CHECK(w.open(10020 + 3000));
}

TEST(continuous_hold_opens_once) {
    PairingWindow w = armed_window();
    hold(w, 0, 3000);
    CHECK(w.open(3000));
    w.close();
    CHECK(!w.open(3010));
    hold(w, 3010, 20000);
    CHECK(!w.open(20000));
    w.on_button(false, 20010);
    hold(w, 20020, 23020);
    CHECK(w.open(23020));
}

TEST(window_expires_30000_ms_after_opening) {
    PairingWindow w = armed_window();
    hold(w, 0, 3000);
    w.on_button(false, 3010);
    CHECK(w.open(3000 + kWindow - 1));
    CHECK(!w.open(3000 + kWindow));
}

TEST(expiry_while_still_held_does_not_reopen) {
    PairingWindow w = armed_window();
    hold(w, 0, 40000);
    CHECK(!w.open(40000));
}

TEST(window_survives_millisecond_counter_wrap) {
    PairingWindow w = armed_window();
    const uint32_t start = 0xffffffffu - 1000;
    w.on_button(false, start - 10);
    w.on_button(true, start);
    w.on_button(true, start + 3000);
    CHECK(w.open(start + 3000 + 100));
    CHECK(w.open(start + 3000 + kWindow - 1));
    CHECK(!w.open(start + 3000 + kWindow));
}

TEST(expired_window_stays_closed_after_counter_wraps) {
    PairingWindow w = armed_window();
    hold(w, 0, 3000);
    w.on_button(false, 3010);
    CHECK(w.open(3000 + kWindow - 1));
    CHECK(!w.open(3000 + kWindow + 1000));
    // 2^32 ms later the unsigned time is opened_at + 5000 again.
    const uint32_t wrapped = static_cast<uint32_t>(3000ull + (1ull << 32) + 5000ull);
    CHECK(!w.open(wrapped));
}

TEST(window_reopens_by_new_hold_after_expiry) {
    PairingWindow w = armed_window();
    hold(w, 0, 3000);
    w.on_button(false, 3010);
    CHECK(!w.open(3000 + kWindow + 1));
    hold(w, 40000, 43000);
    CHECK(w.open(43000));
}
