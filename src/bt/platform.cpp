#include "bt/platform.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <vector>

#include "bc250/config.hpp"
#include "board/board.hpp"
#include "core/pairing_slots.hpp"
#include "core/pairing_window.hpp"

extern "C" {
#include <btstack.h>
#include <btstack_tlv.h>
#include <uni.h>
}

namespace bt {
namespace {

// BTstack TLV tag holding PairingSlots::serialize().
constexpr uint32_t kSlotsTag = (uint32_t{'B'} << 24) | (uint32_t{'C'} << 16) | (uint32_t{'2'} << 8) | uint32_t{'5'};
constexpr uint32_t kPollMs = 10;

// Single-producer ring: written by Bluetooth callbacks, read by the consumer.
// Both run on the BTstack run loop thread, so the atomics only document and
// enforce the ordering a second context would need.
constexpr uint32_t kQueueSize = 32;
constexpr uint32_t kLifecycleReserve = 4;
std::array<Event, kQueueSize> g_queue;
std::atomic<uint32_t> g_head{0};  // next slot to write
std::atomic<uint32_t> g_tail{0};  // next slot to read
uint32_t g_dropped = 0;

uint32_t queue_used() { return g_head.load(std::memory_order_acquire) - g_tail.load(std::memory_order_acquire); }

Event* queue_claim(bool lifecycle) {
    const uint32_t used = queue_used();
    const uint32_t limit = lifecycle ? kQueueSize : kQueueSize - kLifecycleReserve;
    if (used >= limit) {
        return nullptr;
    }
    return &g_queue[g_head.load(std::memory_order_relaxed) % kQueueSize];
}

void queue_commit() { g_head.store(g_head.load(std::memory_order_relaxed) + 1, std::memory_order_release); }

void push_lifecycle(EventType type, uint32_t session) {
    Event* e = queue_claim(true);
    if (e == nullptr) {
        loge("platform: event queue full, lifecycle event %d lost\n", static_cast<int>(type));
        return;
    }
    e->type = type;
    e->session = session;
    e->len = 0;
    queue_commit();
}

// One entry per Bluepad32 device slot that currently has a live session.
struct Link {
    uni_hid_device_t* dev = nullptr;
    uint32_t session = 0;
    bool ready = false;
    bool overflowed = false;  // an overflow event is outstanding for this session
    void (*chained_parse)(uni_hid_device_t*, const uint8_t*, uint16_t) = nullptr;
    // Newest output report that hit a busy link; report ID first.
    std::array<uint8_t, 16> pending_out{};
    uint8_t pending_out_len = 0;
};
std::array<Link, CONFIG_BLUEPAD32_MAX_DEVICES> g_links;
uint32_t g_next_session = 1;

Link* link_for(const uni_hid_device_t* d) {
    for (Link& l : g_links) {
        if (l.dev == d) {
            return &l;
        }
    }
    return nullptr;
}

void note_dropped_report(Link& link) {
    ++g_dropped;
    if (!link.overflowed) {
        link.overflowed = true;
        push_lifecycle(EventType::overflow, link.session);
    }
}

// Installed over report_parser.parse_input_report. Bluepad32 calls it with the
// raw HID input report before its own usage parsing; BTstack's HIDS host puts
// the report ID in front of the payload.
void on_raw_report(uni_hid_device_t* d, const uint8_t* report, uint16_t len) {
    Link* link = link_for(d);
    if (link == nullptr) {
        return;
    }
    if (len > Event::kMaxReport) {
        note_dropped_report(*link);
    } else if (Event* e = queue_claim(false)) {
        e->type = EventType::report;
        e->session = link->session;
        e->len = static_cast<uint8_t>(len);
        std::copy(report, report + len, e->data.begin());
        queue_commit();
        link->overflowed = false;
    } else {
        note_dropped_report(*link);
    }
    if (link->chained_parse != nullptr) {
        link->chained_parse(d, report, len);
    }
}

// Pairing state. Callbacks read slots/window; only poll() (main loop) mutates
// them, and BTstack runs both on one thread.
bc250::PairingSlots g_slots;
bc250::PairingWindow g_window(config::kPairHoldMs, config::kPairWindowMs);
uint32_t g_counter = 1;

struct PendingAdmission {
    bc250::BtAddr addr;
    bool admit;  // false: forget this peer's bond instead
};
std::array<PendingAdmission, 4> g_pending;
size_t g_pending_count = 0;
// Set when a pending entry could not be queued. The next quiet moment deletes
// every LE bond that is not in the slots, so a dropped admit or forget never
// leaves a usable but unrecorded bond.
bool g_sweep_unrecorded = false;

bool queue_pending(const bc250::BtAddr& addr, bool admit) {
    if (g_pending_count < g_pending.size()) {
        g_pending[g_pending_count++] = PendingAdmission{addr, admit};
        return true;
    }
    loge("platform: pending admission queue full, will sweep unrecorded bonds\n");
    g_sweep_unrecorded = true;
    return false;
}

unsigned g_discovered = 0;
bool g_init_complete = false;
int g_connected_sessions = 0;
btstack_timer_source_t g_poll_timer;

bc250::BtAddr to_addr(const bd_addr_t a) {
    bc250::BtAddr out;
    std::copy(a, a + 6, out.begin());
    return out;
}

bool tlv(const btstack_tlv_t** impl, void** ctx) {
    btstack_tlv_get_instance(impl, ctx);
    return *impl != nullptr;
}

void load_slots() {
    const btstack_tlv_t* impl = nullptr;
    void* ctx = nullptr;
    if (!tlv(&impl, &ctx)) {
        loge("platform: no BTstack TLV; pairing slots will not persist\n");
        return;
    }
    uint8_t buf[2 + bc250::PairingSlots::kMax * 11];
    const int n = impl->get_tag(ctx, kSlotsTag, buf, sizeof(buf));
    if (n <= 0) {
        logi("platform: no stored pairing slots\n");
        return;
    }
    if (auto s = bc250::PairingSlots::deserialize({buf, static_cast<size_t>(n)})) {
        g_slots = *s;
        g_counter = g_slots.next_counter();
        logi("platform: loaded %u pairing slot(s)\n", static_cast<unsigned>(g_slots.slots().size()));
    } else {
        loge("platform: stored pairing slots unreadable, starting empty\n");
    }
}

void save_slots() {
    const btstack_tlv_t* impl = nullptr;
    void* ctx = nullptr;
    if (!tlv(&impl, &ctx)) {
        return;
    }
    const std::vector<uint8_t> bytes = g_slots.serialize();
    if (impl->store_tag(ctx, kSlotsTag, bytes.data(), static_cast<uint32_t>(bytes.size())) != 0) {
        loge("platform: storing pairing slots failed\n");
    }
}

// Removes every BTstack record of a peer: LE bond under both identity address
// types, and any classic link key.
void forget_bond(const bc250::BtAddr& addr) {
    bd_addr_t a;
    std::copy(addr.begin(), addr.end(), a);
    gap_delete_bonding(BD_ADDR_TYPE_LE_PUBLIC, a);
    gap_delete_bonding(BD_ADDR_TYPE_LE_RANDOM, a);
    gap_drop_link_key_for_bd_addr(a);
    logi("platform: deleted bond of %s\n", bd_addr_to_str(a));
}

// Identity address BTstack's security manager holds for this connection (the
// resolved address for a peer using private addresses), if any.
std::optional<bc250::BtAddr> resolved_identity(const uni_hid_device_t* d) {
    const int index = sm_le_device_index(d->conn.handle);
    if (index < 0) {
        return std::nullopt;
    }
    int type = BD_ADDR_TYPE_UNKNOWN;
    bd_addr_t a;
    sm_key_t irk;
    le_device_db_info(index, &type, a, irk);
    if (type == BD_ADDR_TYPE_UNKNOWN) {
        return std::nullopt;
    }
    return to_addr(a);
}

void sweep_unrecorded_bonds() {
    for (int i = 0; i < le_device_db_max_count(); ++i) {
        int type = BD_ADDR_TYPE_UNKNOWN;
        bd_addr_t a;
        sm_key_t irk;
        le_device_db_info(i, &type, a, irk);
        if (type == BD_ADDR_TYPE_UNKNOWN || g_slots.contains(to_addr(a))) {
            continue;
        }
        logi("platform: sweeping unrecorded bond %s\n", bd_addr_to_str(a));
        gap_delete_bonding(static_cast<bd_addr_type_t>(type), a);
    }
}

void process_pending() {
    for (size_t i = 0; i < g_pending_count; ++i) {
        const PendingAdmission& p = g_pending[i];
        if (!p.admit) {
            forget_bond(p.addr);
            continue;
        }
        if (g_slots.contains(p.addr)) {
            g_slots.touch(p.addr, g_counter++);
            save_slots();
            continue;
        }
        if (auto evicted = g_slots.admit(p.addr, bc250::Family::xbox_series, g_counter++)) {
            forget_bond(*evicted);
        }
        save_slots();
        g_window.close();
        logi("platform: slot admitted, %u in use, pairing window closed\n",
             static_cast<unsigned>(g_slots.slots().size()));
    }
    g_pending_count = 0;
    // A bond being formed right now is not yet in the slots, so only sweep
    // while no connection is in progress.
    if (g_sweep_unrecorded && std::none_of(g_links.begin(), g_links.end(), [](const Link& l) { return l.dev != nullptr; })) {
        g_sweep_unrecorded = false;
        sweep_unrecorded_bonds();
    }
}

void update_led(uint32_t now_ms, bool window_open) {
    bool on;
    if (window_open) {
        on = (now_ms / 100) % 2 == 0;  // 5 Hz
    } else if (g_connected_sessions > 0) {
        on = true;
    } else {
        on = (now_ms / 500) % 2 == 0;  // 1 Hz
    }
    board::led(on);
}

// Writes `report` (report ID first) to the controller's HID output report
// characteristic. Bluepad32's own Xbox rumble path does the same for BLE
// firmware 5 controllers.
uint8_t write_output(const Link& link, const uint8_t* report, uint8_t len) {
    return hids_host_send_write_report(link.dev->hids_cid, report[0], HID_REPORT_TYPE_OUTPUT, report + 1,
                                       static_cast<uint8_t>(len - 1));
}

void retry_pending_outputs() {
    for (Link& l : g_links) {
        if (l.dev == nullptr || !l.ready || l.pending_out_len == 0) {
            continue;
        }
        const uint8_t status = write_output(l, l.pending_out.data(), l.pending_out_len);
        if (status != ERROR_CODE_COMMAND_DISALLOWED) {
            l.pending_out_len = 0;
        }
    }
}

void poll(btstack_timer_source_t* timer) {
    const uint32_t now = board::now_ms();
    const bool was_open = g_window.open(now);
    g_window.on_button(board::bootsel_pressed(), now);
    const bool open = g_window.open(now);
    if (open != was_open) {
        logi("platform: pairing window %s\n", open ? "opened" : "closed");
    }
    process_pending();
    update_led(now, g_window.open(now));
    retry_pending_outputs();
    btstack_run_loop_set_timer(timer, kPollMs);
    btstack_run_loop_add_timer(timer);
}

void on_init(int, const char**) {
    logi("platform: init\n");
    // Classic incoming connections would bypass the discovery gate and this
    // receiver only supports a BLE controller.
    uni_bt_allow_incoming_connections(false);
}

void on_init_complete() {
    g_init_complete = true;
    bd_addr_t addr;
    gap_local_bd_addr(addr);
    logi("platform: BTstack up, local address %s\n", bd_addr_to_str(addr));
    load_slots();
    uni_bt_start_scanning_and_autoconnect_unsafe();
    btstack_run_loop_set_timer_handler(&g_poll_timer, poll);
    btstack_run_loop_set_timer(&g_poll_timer, kPollMs);
    btstack_run_loop_add_timer(&g_poll_timer);
}

uni_error_t on_device_discovered(bd_addr_t addr, [[maybe_unused]] const char* name, [[maybe_unused]] uint16_t cod,
                                  [[maybe_unused]] uint8_t rssi) {
    ++g_discovered;
    const bool accept = bc250::admit_discovery(to_addr(addr), g_window.open(board::now_ms()), g_slots);
#if BC250_DEV_LOG
    // Per-advert lines are dev-only: release stdio blocks on the UART.
    // rssi is the raw Bluepad32 value; higher is stronger.
    logi("discovered %s name='%s' cod=0x%06x rssi=%u -> %s\n", bd_addr_to_str(addr), name != nullptr ? name : "",
         static_cast<unsigned>(cod), static_cast<unsigned>(rssi), accept ? "accepted" : "rejected");
    if (!accept && bc250::is_resolvable_private(to_addr(addr))) {
        // M1 matches bonds on the address the advert carries; a controller that
        // rotates a private address is not recognised and needs the window.
        logi("discovered: %s could be a resolvable private address, not matched to a bond\n",
             bd_addr_to_str(addr));
    }
#endif
    return accept ? UNI_ERROR_SUCCESS : UNI_ERROR_IGNORE_DEVICE;
}

void on_device_connected(uni_hid_device_t* d) {
    Link* slot = link_for(d);
    if (slot == nullptr) {
        slot = link_for(nullptr);
    }
    if (slot == nullptr) {
        loge("platform: no link slot for connected device\n");
        return;
    }
    *slot = Link{};
    slot->dev = d;
    slot->session = g_next_session++;
    logi("connected %s session %lu\n", bd_addr_to_str(d->conn.btaddr), static_cast<unsigned long>(slot->session));
    push_lifecycle(EventType::connected, slot->session);
}

void on_device_disconnected(uni_hid_device_t* d) {
    Link* link = link_for(d);
    if (link == nullptr) {
        return;
    }
    logi("disconnected %s session %lu\n", bd_addr_to_str(d->conn.btaddr), static_cast<unsigned long>(link->session));
    if (link->ready) {
        --g_connected_sessions;
    }
    push_lifecycle(EventType::disconnected, link->session);
    *link = Link{};
}

uni_error_t on_device_ready(uni_hid_device_t* d) {
    Link* link = link_for(d);
    const bc250::BtAddr addr = bc250::select_identity(resolved_identity(d), to_addr(d->conn.btaddr));
    logi("ready %s identity %02x:%02x:%02x:%02x:%02x:%02x vid=%04x pid=%04x\n", bd_addr_to_str(d->conn.btaddr),
         addr[0], addr[1], addr[2], addr[3], addr[4], addr[5], d->vendor_id, d->product_id);
    const bool bonded = g_slots.contains(addr);
    if (link == nullptr || !bc250::supported_device(d->vendor_id, d->product_id)) {
        logi("ready: unsupported device rejected\n");
        if (!bonded) {
            queue_pending(addr, false);
        }
        return UNI_ERROR_IGNORE_DEVICE;
    }
    if (!bonded && !g_window.open(board::now_ms())) {
        // Paired while the window was open but it closed first; drop the bond.
        logi("ready: stranger outside the pairing window rejected\n");
        queue_pending(addr, false);
        return UNI_ERROR_IGNORE_DEVICE;
    }
    if (!queue_pending(addr, true)) {
        // Cannot record the bond, so do not let the controller stay connected.
        return UNI_ERROR_IGNORE_DEVICE;
    }
    link->chained_parse = d->report_parser.parse_input_report;
    d->report_parser.parse_input_report = on_raw_report;
    link->ready = true;
    ++g_connected_sessions;
    push_lifecycle(EventType::ready, link->session);
    return UNI_ERROR_SUCCESS;
}

void on_controller_data(uni_hid_device_t*, uni_controller_t*) {}

const uni_property_t* get_property(uni_property_idx_t) { return nullptr; }

void on_oob_event(uni_platform_oob_event_t event, void*) { logi("oob event %d\n", static_cast<int>(event)); }

}  // namespace

bool pop_event(Event& out) {
    const uint32_t tail = g_tail.load(std::memory_order_relaxed);
    if (tail == g_head.load(std::memory_order_acquire)) {
        return false;
    }
    out = g_queue[tail % kQueueSize];
    g_tail.store(tail + 1, std::memory_order_release);
    return true;
}

bool send_output(uint32_t session, std::span<const uint8_t> report) {
    if (session == 0 || report.size() < 2 || report.size() > Link{}.pending_out.size()) {
        return false;
    }
    for (Link& l : g_links) {
        if (l.dev == nullptr || !l.ready || l.session != session) {
            continue;
        }
        const uint8_t status = write_output(l, report.data(), static_cast<uint8_t>(report.size()));
        if (status == ERROR_CODE_COMMAND_DISALLOWED) {
            std::copy(report.begin(), report.end(), l.pending_out.begin());
            l.pending_out_len = static_cast<uint8_t>(report.size());
            return true;
        }
        if (status != ERROR_CODE_SUCCESS) {
            loge("platform: output report failed, status %#x\n", status);
            return false;
        }
        l.pending_out_len = 0;
        return true;
    }
    return false;
}


std::span<const bc250::Slot> slots() { return g_slots.slots(); }

bc250::BtAddr local_address() {
    bc250::BtAddr out{};
    if (g_init_complete) {
        bd_addr_t a;
        gap_local_bd_addr(a);
        out = to_addr(a);
    }
    return out;
}

uint8_t battery_percent() {
    for (const Link& l : g_links) {
        if (l.dev == nullptr || !l.ready) {
            continue;
        }
        // bluepad32: 0 not available, 1 empty .. 255 full.
        const uint8_t b = l.dev->controller.battery;
        return b == 0 ? uint8_t{0xff} : static_cast<uint8_t>((static_cast<unsigned>(b) - 1) * 100 / 254);
    }
    return 0xff;
}

void platform_register() {
    static uni_platform platform = {};
    platform.name = "bc250 receiver";
    platform.init = on_init;
    platform.on_init_complete = on_init_complete;
    platform.on_device_discovered = on_device_discovered;
    platform.on_device_connected = on_device_connected;
    platform.on_device_disconnected = on_device_disconnected;
    platform.on_device_ready = on_device_ready;
    platform.on_controller_data = on_controller_data;
    platform.get_property = get_property;
    platform.on_oob_event = on_oob_event;
    uni_platform_set_custom(&platform);
}

void log_status() {
    if (!g_init_complete) {
        logi("status: BTstack not ready\n");
        return;
    }
    bd_addr_t addr;
    gap_local_bd_addr(addr);
    logi("status: local %s discovered=%u slots=%u window=%d sessions=%d dropped=%lu\n", bd_addr_to_str(addr),
         g_discovered, static_cast<unsigned>(g_slots.slots().size()), static_cast<int>(g_window.open(board::now_ms())),
         g_connected_sessions, static_cast<unsigned long>(g_dropped));
}

}  // namespace bt
