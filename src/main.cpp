#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <vector>
#include <string_view>
#include <span>

#include "bc250/config.hpp"
#include "bc250/version.hpp"
#include "bt/platform.hpp"
#include "board/board.hpp"
#include "core/bootsel_timer.hpp"
#include "core/identity_record.hpp"
#include "core/idle_config.hpp"
#include "core/idle_store.hpp"
#include "core/power_policy.hpp"
#include "core/side_protocol.hpp"
#include "core/supervisor.hpp"
#include "pico/async_context.h"
#include "pico/bootrom.h"
#include "pico/cyw43_arch.h"
#include "hardware/watchdog.h"
#include "pico/stdlib.h"
#include "tusb.h"
#include "usb/gip_driver.hpp"
#include "usb/hid_ds5.hpp"
#include "usb/identity.hpp"
#include "usb/identity_switch.hpp"

// uni.h would pull in BTstack's HID definitions, which clash with TinyUSB's
// HID class header; only Bluepad32's init entry point is needed here.
extern "C" {
#include <btstack_run_loop.h>
#include <btstack_tlv.h>
#include <uni_init.h>
}

#if BC250_DEV_LOG
#include "pico/stdio/driver.h"
#endif

namespace {

btstack_timer_source_t g_usb_timer;

#if BC250_DEV_LOG
// Logs the start of every host HID output report (hid-playstation's lightbar,
// LEDs and rumble): report ID, valid flags, motors.
void log_hid_out(std::span<const uint8_t> report) {
    std::printf("hid out (%u):", static_cast<unsigned>(report.size()));
    for (size_t i = 0; i < report.size() && i < 8; ++i) {
        std::printf(" %02x", report[i]);
    }
    std::printf("\n");
}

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
    [](std::span<const uint8_t> report) { return bc250::usb::hid_send(report); },
    [](uint32_t session, uint32_t hold_ms) { bt::disconnect(session, hold_ms); },
}};

// The presented USB identity and the record of it kept in flash (BTstack's
// TLV store, the one that holds the bonds). Loaded before USB starts, written
// when it changes; see core/identity_record.hpp.
constexpr uint32_t kIdentityTag = (uint32_t{'B'} << 24) | (uint32_t{'C'} << 16) | (uint32_t{'I'} << 8) | uint32_t{'D'};
bc250::IdentityRecord g_record;
bc250::usb::IdentitySwitch g_switch{bc250::Family::xbox_series};
// Between the switch's disconnect and the host configuring the new identity,
// no controller interface counts as mounted.
bool g_usb_detached = false;
bool g_configured = false;   // SET_CONFIGURATION seen since the last reset
bool g_hid_reported = false; // last DualSense mount state given to the supervisor
constexpr uint32_t kWatchdogMs = 3000;
// Whether the TinyUSB stack should be initialised. The run loop sets it, the
// main thread applies it (see apply_usb_state).
volatile bool g_usb_want_up = true;

const btstack_tlv_t* identity_tlv(void** ctx) {
    const btstack_tlv_t* impl = nullptr;
    btstack_tlv_get_instance(&impl, ctx);
    return impl;
}

void load_identity() {
    void* ctx = nullptr;
    const btstack_tlv_t* tlv = identity_tlv(&ctx);
    if (tlv == nullptr) {
        return;
    }
    std::array<uint8_t, 8 + bc250::sony::Ds5Features::kTotalLen> buf{};
    const int n = tlv->get_tag(ctx, kIdentityTag, buf.data(), buf.size());
    g_record = bc250::IdentityRecord::load(std::span<const uint8_t>(buf.data(), n > 0 ? static_cast<size_t>(n) : 0));
}

void save_identity() {
    void* ctx = nullptr;
    const btstack_tlv_t* tlv = identity_tlv(&ctx);
    if (tlv == nullptr) {
        return;
    }
    const std::vector<uint8_t> bytes = g_record.serialize();
    if (tlv->store_tag(ctx, kIdentityTag, bytes.data(), static_cast<uint32_t>(bytes.size())) != 0) {
        std::printf("identity: storing the USB identity failed\n");
    }
}

// Idle shutoff settings, in their own TLV record so a change never rewrites
// the identity or the bonds. Boot loads and never writes: only a SET_IDLE
// marks the store dirty, so an unconfigured receiver keeps following the
// build defaults.
constexpr uint32_t kIdleTag = (uint32_t{'B'} << 24) | (uint32_t{'C'} << 16) | (uint32_t{'I'} << 8) | uint32_t{'L'};
constexpr bc250::IdleConfig kIdleDefaults{config::kIdleXboxMin, config::kIdleDsMin};
static_assert(bc250::valid_idle_minutes(config::kIdleXboxMin) && bc250::valid_idle_minutes(config::kIdleDsMin),
              "BC250_IDLE_*_MIN must be 0 or 2..720");
std::optional<bc250::IdleStore> g_idle_store;

void load_idle() {
    void* ctx = nullptr;
    const btstack_tlv_t* tlv = identity_tlv(&ctx);
    std::optional<bc250::IdleConfig> stored;
    if (tlv != nullptr) {
        // Larger than the record so a longer, corrupt one is not truncated into
        // a valid-looking one.
        std::array<uint8_t, 8> buf{};
        const int n = tlv->get_tag(ctx, kIdleTag, buf.data(), buf.size());
        if (n > 0) {
            stored = bc250::parse_idle(std::span<const uint8_t>(buf.data(), static_cast<size_t>(n)));
        }
    }
    g_supervisor.set_idle_config(bc250::resolve_boot_config(stored, kIdleDefaults, bc250::kSupported));
    g_idle_store.emplace(stored);
    if (tlv == nullptr) {
        g_idle_store->give_up();
    }
}

bool save_idle() {
    void* ctx = nullptr;
    const btstack_tlv_t* tlv = identity_tlv(&ctx);
    if (tlv == nullptr) {
        return false;
    }
    const std::vector<uint8_t> bytes = bc250::serialize_idle(g_idle_store->config());
    if (tlv->store_tag(ctx, kIdleTag, bytes.data(), static_cast<uint32_t>(bytes.size())) != 0) {
        std::printf("idle: storing the settings failed\n");
        return false;
    }
    return true;
}

// A SET_IDLE took effect: the supervisor uses it now (cached clock), the
// store schedules the flash write.
void apply_idle(bc250::IdleConfig config) {
    g_supervisor.set_idle_config(config);
    g_idle_store->set(config, board::now_ms());
}

std::span<const uint8_t> feature_report(uint8_t report_id) {
    if (g_switch.presented() != bc250::Family::dualsense) {
        return {};
    }
    return g_record.features.get(report_id);
}

// A controller became active: keep or change the presented identity, and
// remember it (with a DualSense's feature reports) for the next boot.
void present_for(const bt::Event& e) {
    const bool change = bc250::needs_switch(g_record, e.family, e.addr);
    bc250::IdentityRecord next = g_record;
    if (e.family == bc250::Family::dualsense) {
        const bc250::sony::Ds5Features* features = bt::ds5_features(e.session);
        if (features == nullptr || !features->complete()) {
            return;  // the link went away; nothing to present
        }
        next.family = e.family;
        next.addr = e.addr;
        next.features = *features;  // refreshed even when unchanged in use
    } else if (change) {
        next = bc250::IdentityRecord{};
        next.family = e.family;
        next.addr = e.addr;
    }
    if (next == g_record) {
        return;
    }
    g_record = next;
    save_identity();
    if (change) {
        std::printf("identity: switching to family %u\n", static_cast<unsigned>(e.family));
        // A different DualSense is the same family; force the re-probe.
        g_switch.request(e.family, board::now_ms(), true);
    }
}

// The switch leaves the bus with tud_deinit, not tud_disconnect. Dropping the
// pull-up with the USB interrupt live makes the RP2040 port take a bus reset
// that wipes every non-control endpoint in the interrupt, while TinyUSB still
// has transfer completions queued from before it; a class driver handling
// one re-arms a wiped endpoint (cdc_device.c, hid_device.c, vendor_device.c)
// and panics "ep 00 was already available". tud_deinit masks the
// interrupt first and discards the queue; tud_init starts from clean state.
void identity_poll(uint32_t now) {
    const bool down = !g_usb_want_up && !tud_inited();
    switch (g_switch.poll(now, g_supervisor.drained(), down)) {
        case bc250::usb::IdentitySwitch::Action::disconnect:
            g_usb_detached = true;
            g_configured = false;
            g_supervisor.on_usb_mounted(false);
            g_hid_reported = false;
            bc250::usb::set_usb_online(false);
            g_usb_want_up = false;
            break;
        case bc250::usb::IdentitySwitch::Action::connect:
            // tud_init pulls up at once, so the descriptors come first.
            bc250::usb::set_presented(g_switch.presented());
            g_usb_detached = false;
            bc250::usb::set_usb_online(true);
            g_usb_want_up = true;
            break;
        case bc250::usb::IdentitySwitch::Action::none:
            break;
    }
    // The GIP driver reports its own mount edges; the HID interface is
    // mounted once the host configured the DualSense identity.
    const bool hid = !g_usb_detached && g_configured && g_switch.presented() == bc250::Family::dualsense;
    if (hid != g_hid_reported) {
        g_hid_reported = hid;
        g_supervisor.on_usb_mounted(hid, bc250::Family::dualsense);
    }
}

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

bc250::side::IdleStatus idle_status() {
    return bc250::side::make_idle_status(g_supervisor.idle_config(), bc250::kSupported,
                                         g_idle_store && g_idle_store->pending(), g_supervisor.ineffective(),
                                         g_supervisor.idle_drops());
}

// SET_IDLE handler. A request of all 0xFFFF is a query and changes nothing; any
// other valid request goes through the store, which persists an explicit choice
// once even when it equals the build default.
std::optional<bc250::side::IdleStatus> on_set_idle(const bc250::IdleRequest& request) {
    const auto applied = bc250::apply_request(g_supervisor.idle_config(), request, bc250::kSupported);
    if (!applied) {
        return std::nullopt;
    }
    if (request.xbox_min != 0xffff || request.ds_min != 0xffff) {
        apply_idle(*applied);
    }
    return idle_status();
}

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
    v.idle = idle_status();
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
    const auto reply = bc250::side::handle_request(packet, config::kFirmwareVersion, side_status, on_set_idle);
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

void drain_bt_events(uint32_t now) {
    bt::Event e;
    while (bt::pop_event(e)) {
        switch (e.type) {
            case bt::EventType::ready:
                g_supervisor.on_ready(e.session, e.family, e.addr, now);
                present_for(e);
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
                    g_supervisor.on_battery(e.session, e.battery, now);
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
// share one execution context. That context is the async context's
// low-priority interrupt, not thread mode.
#if BC250_DEV_LOG
void log_drain();
#endif

void usb_poll(btstack_timer_source_t* timer) {
    const uint32_t now = board::now_ms();
    // The supervisor stamps reports and sessions with this poll's time, so the
    // clock moves before anything is delivered to it.
    g_supervisor.advance(now);
    watchdog_update();
    bc250::usb::usb_task();
#if BC250_DEV_LOG
    log_drain();
#endif
    drain_bt_events(now);
    g_supervisor.tick(now);
    if (g_idle_store && g_idle_store->should_write(now, g_supervisor.quiet(now))) {
        g_idle_store->wrote(save_idle(), now);
    }
    identity_poll(now);
    power_poll(now);
    bc250::usb::gip_poll(now);
    side_flush();
    bootsel_poll(now);
    btstack_run_loop_set_timer(timer, 1);
    btstack_run_loop_add_timer(timer);
}

#if BC250_DEV_LOG

btstack_timer_source_t g_status_timer;

// DIAGNOSTIC: the last 4 KiB of log, kept across a watchdog reboot.
struct CrashLog {
    uint32_t magic;
    uint32_t head;
    char buf[4096];
};
CrashLog __uninitialized_ram(g_crash_log);
char g_prev_log[4096];
uint32_t g_prev_len = 0;
bool g_dump_pending = false;

constexpr uint32_t kCrashMagic = 0x4c4f4721;

void crash_log_boot() {
    // watchdog_enable_caused_reboot: a timeout of our watchdog, not a reboot
    // the bootrom or picotool made through the watchdog block.
    if (watchdog_enable_caused_reboot() && g_crash_log.magic == kCrashMagic) {
        const uint32_t n = sizeof(g_crash_log.buf);
        for (uint32_t i = 0; i < n; ++i) {
            g_prev_log[i] = g_crash_log.buf[(g_crash_log.head + i) % n];
        }
        g_prev_len = n;
        g_dump_pending = true;
    }
    g_crash_log.magic = kCrashMagic;
    g_crash_log.head = 0;
    std::fill(std::begin(g_crash_log.buf), std::end(g_crash_log.buf), '\0');
}

// Log output waiting for the serial port. A controller connecting logs
// several KiB within milliseconds, and an identity switch keeps USB down until
// the host reopens the port; both outran the 512-byte TinyUSB FIFO and lost
// exactly the lines around a takeover. Output waits here and log_drain() sends
// it as the FIFO frees. Never blocks: when the queue is full, new output is
// counted and reported rather than overwriting what is queued.
struct LogQueue {
    static constexpr uint32_t kSize = 32 * 1024;
    std::array<char, kSize> buf;
    uint32_t head = 0;  // free-running; index with % kSize
    uint32_t tail = 0;
    uint32_t dropped = 0;  // bytes refused since the last report
};
LogQueue g_log_queue;

void cdc_out_chars(const char* buf, int len) {
    const uint32_t irq = save_and_disable_interrupts();
    for (int i = 0; i < len; ++i) {
        g_crash_log.buf[g_crash_log.head] = buf[i];
        g_crash_log.head = (g_crash_log.head + 1) % sizeof(g_crash_log.buf);
        if (g_log_queue.head - g_log_queue.tail < LogQueue::kSize) {
            g_log_queue.buf[g_log_queue.head++ % LogQueue::kSize] = buf[i];
        } else {
            ++g_log_queue.dropped;
        }
    }
    restore_interrupts(irq);
}

// Sends queued log output while the port is open and has room.
void log_drain() {
    bc250::usb::UsbSendGuard guard;
    if (!guard.clear() || !tud_cdc_connected()) {
        return;
    }
    if (g_log_queue.dropped != 0 && tud_cdc_write_available() >= 48) {
        char note[48];
        const int n = std::snprintf(note, sizeof(note), "\r\n[log: %lu bytes dropped]\r\n",
                                    static_cast<unsigned long>(g_log_queue.dropped));
        tud_cdc_write(note, static_cast<uint32_t>(n));
        g_log_queue.dropped = 0;
    }
    while (g_log_queue.tail != g_log_queue.head) {
        const uint32_t start = g_log_queue.tail % LogQueue::kSize;
        const uint32_t contiguous = std::min(g_log_queue.head - g_log_queue.tail, LogQueue::kSize - start);
        const uint32_t written = tud_cdc_write(&g_log_queue.buf[start], contiguous);
        if (written == 0) {
            break;
        }
        g_log_queue.tail += written;
    }
    tud_cdc_write_flush();
}

stdio_driver_t g_cdc_driver;

void status_poll(btstack_timer_source_t* timer) {
    if (g_dump_pending && bc250::usb::usb_online() && tud_cdc_connected()) {
        g_dump_pending = false;
        std::printf("=== watchdog reboot, log before it ===\n");
        for (uint32_t i = 0; i < g_prev_len; i += 64) {
            const uint32_t deadline = board::now_ms() + 100;
            while (tud_cdc_write_available() < 128 && board::now_ms() < deadline) {
                watchdog_update();
                bc250::usb::usb_task();
            }
            for (uint32_t j = i; j < i + 64; ++j) {
                if (g_prev_log[j] != '\0') {
                    std::putchar(g_prev_log[j]);
                }
            }
        }
        std::printf("\n=== end ===\n");
    }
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

extern "C" void tud_mount_cb() { g_configured = true; }

extern "C" void tud_umount_cb() { g_configured = false; }

#if BC250_DEV_LOG
extern "C" void tud_cdc_line_coding_cb(uint8_t, cdc_line_coding_t const* coding) {
    // A 1200-baud open/close is the conventional "reboot into BOOTSEL" touch.
    if (coding->bit_rate == 1200) {
        reset_usb_boot(0, 0);
    }
}
#endif

namespace {

// tud_deinit removes the USB interrupt handler, which hard-asserts unless it
// runs in thread mode or the USB interrupt itself (irq.c irq_remove_handler),
// so the switch only requests it and this runs it from the main thread. The
// async-context lock keeps usb_poll and every other run-loop callback out
// meanwhile.
void apply_usb_state(async_context_t* ctx) {
    if (g_usb_want_up == tud_inited()) {
        return;
    }
    async_context_acquire_lock_blocking(ctx);
    if (g_usb_want_up && !tud_inited()) {
        if (!tud_init(BOARD_TUD_RHPORT)) {
            // A retry would claim another spin lock (osal queue create) and
            // usb_poll keeps feeding the watchdog, so restart instead. The new
            // identity is already in flash, so the restart presents it.
            watchdog_reboot(0, 0, 0);
            for (;;) {
            }
        }
    } else if (!g_usb_want_up && tud_inited()) {
        tud_deinit(BOARD_TUD_RHPORT);
    }
    async_context_release_lock(ctx);
}

}  // namespace

int main() {
#if BC250_DEV_LOG
    crash_log_boot();
#endif
    stdio_init_all();
#if BC250_DEV_LOG
    g_cdc_driver.out_chars = cdc_out_chars;
    g_cdc_driver.crlf_enabled = true;
    stdio_set_driver_enabled(&g_cdc_driver, true);
#endif

    bc250::usb::gip_set_out_handler(on_gip_out);
    bc250::usb::side_set_rx_handler(on_side_request);
    bc250::usb::hid_set_out_handler([](std::span<const uint8_t> report) {
#if BC250_DEV_LOG
        log_hid_out(report);
#endif
        g_supervisor.on_hid_out(report);
    });
    bc250::usb::hid_set_feature_source(feature_report);
    bc250::usb::gip_set_mount_handler([](bool mounted) {
        // While another identity is presented, or the switch has the
        // receiver off the bus, the GIP interface is not the input path.
        // A late "unmounted" edge from the old GIP interface after a switch
        // to the DualSense must not unmount the HID path either.
        if (g_switch.presented() == bc250::Family::xbox_series && !g_usb_detached) {
            g_supervisor.on_usb_mounted(mounted, bc250::Family::xbox_series);
        }
    });

    // CYW43 init brings up BTstack's flash store, which holds the identity
    // to enumerate as, so USB starts after it.
    if (!board::init()) {
        std::printf("board init failed (CYW43)\n");
        return 1;
    }
    load_identity();
    load_idle();
    g_switch = bc250::usb::IdentitySwitch{g_record.family};
    bc250::usb::set_presented(g_record.family);
    if (!tud_init(BOARD_TUD_RHPORT)) {
#if BC250_DEV_LOG
        // A dev board without USB can only be recovered by hand; drop back
        // into BOOTSEL so the remote flash loop keeps working.
        reset_usb_boot(0, 0);
#endif
        std::printf("tud_init failed\n");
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

    // A stalled run loop reboots into the remembered identity instead of
    // hanging until replugged. TinyUSB's RP2040 port can still panic when a
    // host-side bus reset races its class drivers (see BusResetFence). The
    // longest normal stall is a TLV flash sector write (~400 ms); 3 s leaves
    // margin. Fed from usb_poll every 1 ms.
    watchdog_enable(kWatchdogMs, true);
    // btstack_run_loop_execute() for the async context, plus the USB stack
    // changes that must run in thread mode.
    async_context_t* ctx = cyw43_arch_async_context();
    for (;;) {
        async_context_poll(ctx);
        async_context_wait_for_work_ms(ctx, 1);
        apply_usb_state(ctx);
    }
}
