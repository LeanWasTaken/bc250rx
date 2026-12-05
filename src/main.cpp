#include <algorithm>
#include <array>
#include <cstdio>
#include <string_view>
#include <span>

#include "bc250/config.hpp"
#include "bc250/version.hpp"
#include "bt/platform.hpp"
#include "board/board.hpp"
#include "core/bootsel_timer.hpp"
#include "core/power_policy.hpp"
#include "core/side_protocol.hpp"
#include "core/supervisor.hpp"
#include "pico/bootrom.h"
#include "pico/stdlib.h"
#include "tusb.h"
#include "usb/gip_driver.hpp"

extern "C" {
#include <btstack_run_loop.h>
#include <uni.h>
}

#if BC250_DEV_LOG
#include "pico/stdio/driver.h"
#endif

namespace {

btstack_timer_source_t g_usb_timer;

#if BC250_DEV_LOG
// Logs the start of every host GIP packet (xpad's startup commands, rumble).
void log_gip_out(std::span<const uint8_t> packet) {
    std::printf("gip out (%u):", static_cast<unsigned>(packet.size()));
    for (size_t i = 0; i < packet.size() && i < 8; ++i) {
        std::printf(" %02x", packet[i]);
    }
    std::printf("\n");
}
#endif

// The supervisor is the only consumer of the Bluetooth event queue and the
// only sender of input packets. Everything runs on the BTstack run loop, so
// it needs no locking.
bc250::Supervisor g_supervisor{bc250::Supervisor::Io{
    [](std::span<const uint8_t> packet) { return bc250::usb::gip_send(packet); },
    [](uint32_t session, std::span<const uint8_t> report) { bt::send_output(session, report); },
}};

// With BC250_POWER_CONTROL=OFF the policy is disabled and main() never
// touches the pulse pin after board::init() drives it low, so GP16 cannot
// go high in that build.
bc250::PowerPolicy g_power{bc250::PowerPolicy::Config{
    config::kPowerControl, config::kPowerPulseMs, config::kSenseDebounceMs,
    config::kPowerOnConfirmMs}};

#if BC250_DEV_LOG
const char* power_status_name(bc250::PowerStatus s) {
    switch (s) {
        case bc250::PowerStatus::disabled: return "disabled";
        case bc250::PowerStatus::unknown: return "unknown";
        case bc250::PowerStatus::off: return "off";
        case bc250::PowerStatus::on: return "on";
        case bc250::PowerStatus::pulsing: return "pulsing";
        case bc250::PowerStatus::confirming: return "confirming";
        case bc250::PowerStatus::fault: return "fault";
    }
    return "?";
}
#endif

#if BC250_DEV_LOG
uint32_t g_pulse_count = 0;
uint32_t g_last_pulse_ms = 0;

void log_power(const char* why) {
    std::printf("power: status=%s pulses=%lu last_pulse_ms=%lu%s\n", power_status_name(g_power.status()),
                static_cast<unsigned long>(g_pulse_count), static_cast<unsigned long>(g_last_pulse_ms), why);
}
#endif

void power_poll(uint32_t now) {
    g_power.on_host_active(bc250::usb::host_active());
    g_power.on_sense(board::power_sense_raw(), now);
    if (g_supervisor.take_power_request()) {
        g_power.request(now);
    }
    const bool level = g_power.pulse_output(now);
    if constexpr (config::kPowerControl) {
        board::power_pulse_set(level);
    } else {
        (void)level;
    }
#if BC250_DEV_LOG
    static bool last_level = false;
    if (level && !last_level) {
        ++g_pulse_count;
        g_last_pulse_ms = now;
    }
    last_level = level;
    static bc250::PowerStatus last = bc250::PowerStatus::disabled;
    static bool logged = false;
    const bc250::PowerStatus now_status = g_power.status();
    if (!logged || now_status != last) {
        log_power("");
        last = now_status;
        logged = true;
    }
#endif
}

// Reply to the newest side-channel request that could not be sent yet. A
// request that arrives while one is pending replaces it (the host polls, so
// the latest answer is the useful one).
std::array<uint8_t, bc250::side::kMaxFrame> g_side_reply{};
size_t g_side_reply_len = 0;

bc250::side::StatusView side_status() {
    bc250::side::StatusView v;
    v.family = static_cast<uint8_t>(g_supervisor.active_family());
    v.connected = g_supervisor.connected() ? 1 : 0;
    const auto battery = g_supervisor.battery();
    v.battery = battery ? battery->first.percent : bc250::side::kBatteryUnknown;
    if (battery) {
        v.power_source = static_cast<uint8_t>(battery->first.source);
        v.battery_age_s = bc250::side::battery_age_seconds(board::now_ms(), battery->second);
    }
    v.power = static_cast<uint8_t>(g_power.status());
    v.local_addr = bt::local_address();
    v.slots = bt::slots();
    const auto info = bt::info_reader_counters();
    v.info_resets = info.resets;
    v.info_refused = info.refused;
    return v;
}

void side_flush() {
    if (g_side_reply_len != 0 &&
        bc250::usb::side_send(std::span<const uint8_t>(g_side_reply.data(), g_side_reply_len))) {
        g_side_reply_len = 0;
    }
}

bc250::BootselTimer g_bootsel;

void bootsel_poll(uint32_t now) {
    if (g_bootsel.due(now, g_side_reply_len == 0)) {
        reset_usb_boot(0, 0);
    }
}

// Runs from tud_task: build the reply, try to send it, otherwise keep it for
// the poll. Never blocks.
void on_side_request(std::span<const uint8_t> packet) {
    if (g_bootsel.pending()) {
        return;  // a newer reply would replace the BOOTSEL ack the host waits for
    }
    const auto reply = bc250::side::handle_request(packet, config::kFirmwareVersion, side_status);
    if (reply.empty() || reply.size() > g_side_reply.size()) {
        return;
    }
    if (bc250::side::is_bootsel_request(packet)) {
        g_bootsel.request(board::now_ms());
    }
    std::copy(reply.begin(), reply.end(), g_side_reply.begin());
    g_side_reply_len = reply.size();
    side_flush();
}

void drain_bt_events() {
    bt::Event e;
    while (bt::pop_event(e)) {
        switch (e.type) {
            case bt::EventType::ready:
                g_supervisor.on_connected(e.session, bc250::Family::xbox_series);
                break;
            case bt::EventType::report:
                g_supervisor.on_bt_report(e.session, e.report());
                break;
            case bt::EventType::overflow:
                g_supervisor.on_bt_overflow(e.session);
                break;
            case bt::EventType::battery:
                if (e.battery_failed) {
                    g_supervisor.on_battery_failed(e.session);
                } else {
                    g_supervisor.on_battery(e.session, e.battery, board::now_ms());
                }
                break;
            case bt::EventType::disconnected:
                g_supervisor.on_disconnected(e.session);
                break;
            case bt::EventType::connected:
                break;  // identity not yet checked; `ready` starts the session
        }
    }
}

void on_gip_out(std::span<const uint8_t> packet) {
#if BC250_DEV_LOG
    log_gip_out(packet);
#endif
    g_supervisor.on_usb_out(packet);
}

// TinyUSB is serviced from the BTstack run loop so USB and Bluetooth callbacks
// share one execution context.
void usb_poll(btstack_timer_source_t* timer) {
    const uint32_t now = board::now_ms();
    tud_task();
    drain_bt_events();
    g_supervisor.tick(now);
    power_poll(now);
    bc250::usb::gip_poll(now);
    side_flush();
    bootsel_poll(now);
    btstack_run_loop_set_timer(timer, 1);
    btstack_run_loop_add_timer(timer);
}

#if BC250_DEV_LOG

btstack_timer_source_t g_status_timer;

// Never blocks: output is dropped when no host is listening or the FIFO is full.
void cdc_out_chars(const char* buf, int len) {
    if (!tud_cdc_connected()) {
        return;
    }
    int offset = 0;
    while (offset < len) {
        const uint32_t written = tud_cdc_write(buf + offset, static_cast<uint32_t>(len - offset));
        if (written == 0) {
            break;
        }
        offset += static_cast<int>(written);
    }
    tud_cdc_write_flush();
}

stdio_driver_t g_cdc_driver;

void status_poll(btstack_timer_source_t* timer) {
    std::printf("alive t=%lu ms\n", static_cast<unsigned long>(board::now_ms()));
    bt::log_status();
    log_power(" (periodic)");
    // Dev-only status line: battery level (or unknown) and age in seconds.
    if (const auto b = g_supervisor.battery()) {
        std::printf("bat=%u age=%u\n", static_cast<unsigned>(b->first.percent),
                    static_cast<unsigned>(bc250::side::battery_age_seconds(board::now_ms(), b->second)));
    } else {
        std::printf("bat=unknown age=-\n");
    }
    btstack_run_loop_set_timer(timer, 2000);
    btstack_run_loop_add_timer(timer);
}

#endif  // BC250_DEV_LOG

}  // namespace

#if BC250_DEV_LOG
extern "C" void tud_cdc_line_coding_cb(uint8_t, cdc_line_coding_t const* coding) {
    // A 1200-baud open/close is the conventional "reboot into BOOTSEL" touch.
    if (coding->bit_rate == 1200) {
        reset_usb_boot(0, 0);
    }
}
#endif

int main() {
    stdio_init_all();
#if BC250_DEV_LOG
    g_cdc_driver.out_chars = cdc_out_chars;
    g_cdc_driver.crlf_enabled = true;
    stdio_set_driver_enabled(&g_cdc_driver, true);
#endif

    bc250::usb::gip_set_out_handler(on_gip_out);
    bc250::usb::side_set_rx_handler(on_side_request);
    bc250::usb::gip_set_mount_handler([](bool mounted) { g_supervisor.on_usb_mounted(mounted); });
    if (!tud_init(BOARD_TUD_RHPORT)) {
#if BC250_DEV_LOG
        // A dev board without USB can only be recovered by hand; drop back
        // into BOOTSEL so the remote flash loop keeps working.
        reset_usb_boot(0, 0);
#endif
        std::printf("tud_init failed\n");
        return 1;
    }

    if (!board::init()) {
        std::printf("board init failed (CYW43)\n");
        return 1;
    }
    board::led(true);
    std::printf("bc250_receiver: board up\n");

    bt::platform_register();
    uni_init(0, nullptr);

    btstack_run_loop_set_timer_handler(&g_usb_timer, usb_poll);
    btstack_run_loop_set_timer(&g_usb_timer, 1);
    btstack_run_loop_add_timer(&g_usb_timer);
#if BC250_DEV_LOG
    btstack_run_loop_set_timer_handler(&g_status_timer, status_poll);
    btstack_run_loop_set_timer(&g_status_timer, 2000);
    btstack_run_loop_add_timer(&g_status_timer);
#endif

    btstack_run_loop_execute();
    return 0;
}
