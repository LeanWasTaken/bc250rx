#include "bt/platform.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <vector>

#include "bc250/config.hpp"
#include "board/board.hpp"
#include "core/admission_queue.hpp"
#include "core/battery.hpp"
#include "core/battery_poll.hpp"
#include "core/info_reader_guard.hpp"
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
constexpr uint32_t kBatteryIntervalMs = bc250::BatteryPoll::kIntervalMs;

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

void push_lifecycle(EventType type, uint32_t session, bc250::Family family = bc250::Family::none,
                    const bc250::BtAddr& addr = {}) {
    Event* e = queue_claim(true);
    if (e == nullptr) {
        loge("platform: event queue full, lifecycle event %d lost\n", static_cast<int>(type));
        return;
    }
    e->type = type;
    e->session = session;
    e->len = 0;
    e->family = family;
    e->addr = addr;
    queue_commit();
}

void push_battery(uint32_t session, const bc250::BatteryState* state) {
    Event* e = queue_claim(true);
    if (e == nullptr) {
        loge("platform: event queue full, battery event lost\n");
        return;
    }
    e->type = EventType::battery;
    e->session = session;
    e->len = 0;
    e->battery_failed = state == nullptr;
    e->battery = state != nullptr ? *state : bc250::BatteryState{};
    queue_commit();
}

// One entry per Bluepad32 device slot that currently has a live session.
struct Link {
    uni_hid_device_t* dev = nullptr;
    uint32_t session = 0;
    bool ready = false;
    bool overflowed = false;  // an overflow event is outstanding for this session
    void (*chained_parse)(uni_hid_device_t*, const uint8_t*, uint16_t) = nullptr;
    static constexpr size_t kOutMax = 80;  // DualSense output with header: 79
    // Newest output report that hit a busy link; report ID first. Only a
    // holding place for the retry: BTstack is never given a pointer into it.
    std::array<uint8_t, kOutMax> pending_out{};
    uint8_t pending_out_len = 0;
    bool classic = false;  // BR/EDR link (DualSense); BLE otherwise
    bc250::Family family = bc250::Family::none;
    bc250::BtAddr addr{};  // identity address, set when ready
    bc250::sony::Ds5Features features;  // filled while Bluepad32 sets up a DualSense
    // Buffers BTstack reads output reports from (see write_output).
    std::array<std::array<uint8_t, kOutMax>, 2> stage{};
    uint8_t stage_next = 0;
    // Battery Service client. Connected once after `ready`, with BTstack's own
    // polling off: `battery` schedules every read.
    enum class Bas : uint8_t { idle, connecting, connected, absent } bas = Bas::idle;
    uint16_t bas_cid = 0;
    bc250::BatteryPoll battery{kBatteryIntervalMs};
};
std::array<Link, CONFIG_BLUEPAD32_MAX_DEVICES> g_links;
// Every ready link runs its own GATT, HIDS and Battery Service client. A pool
// smaller than the link count starves the newest (active) controller of a
// battery reading while an older idle one holds the client.
static_assert(MAX_NR_BATTERY_SERVICE_CLIENTS >= CONFIG_BLUEPAD32_MAX_DEVICES, "one battery client per link");
static_assert(MAX_NR_GATT_CLIENTS >= CONFIG_BLUEPAD32_MAX_DEVICES, "one GATT client per link");
static_assert(MAX_NR_HIDS_HOSTS >= CONFIG_BLUEPAD32_MAX_DEVICES, "one HIDS host per link");
static_assert(MAX_NR_HCI_CONNECTIONS >= CONFIG_BLUEPAD32_MAX_DEVICES, "one HCI connection per link");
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

Link* link_for_bas(uint16_t cid) {
    for (Link& l : g_links) {
        if (l.dev != nullptr && l.bas_cid == cid && cid != 0) {
            return &l;
        }
    }
    return nullptr;
}

// Reports a reading BatteryPoll gave up on, once.
void flush_battery_invalidation(Link& link) {
    if (link.battery.take_invalidated()) {
        logi("battery: reading lost, session %lu\n", static_cast<unsigned long>(link.session));
        push_battery(link.session, nullptr);
    }
}

// A connect or read that failed for a reason other than "busy" counts like an
// unanswered read: the next attempt waits the regular interval and three in a
// row drop the reading.
void attempt_failed(Link& link, uint32_t now) {
    link.battery.on_sent(now);
    link.battery.on_result(false);
    flush_battery_invalidation(link);
}

// Statuses that mean "another GATT procedure is outstanding, ask again".
bool is_busy(uint8_t status) {
    return status == GATT_CLIENT_BUSY || status == GATT_CLIENT_IN_WRONG_STATE || status == ERROR_CODE_COMMAND_DISALLOWED;
}

// BTstack GATT service events for the Battery Service client. Copies and
// enqueues only; reads are issued from poll().
void on_bas_event(uint8_t packet_type, uint16_t, uint8_t* packet, uint16_t) {
    if (packet_type != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_GATTSERVICE_META) {
        return;
    }
    switch (hci_event_gattservice_meta_get_subevent_code(packet)) {
        case GATTSERVICE_SUBEVENT_BATTERY_SERVICE_CONNECTED: {
            Link* link = link_for_bas(gattservice_subevent_battery_service_connected_get_bas_cid(packet));
            if (link == nullptr) {
                return;
            }
            const uint8_t status = gattservice_subevent_battery_service_connected_get_status(packet);
            if (status == ERROR_CODE_SUCCESS) {
                link->bas = Link::Bas::connected;
            } else if (status == ERROR_CODE_UNSUPPORTED_FEATURE_OR_PARAMETER_VALUE) {
                // BTstack's "service not found" (no instance, battery_service_client.c): final.
                logi("battery: no battery service\n");
                link->bas = Link::Bas::absent;
            } else {
                // Transient (ATT error, link trouble). BTstack has already freed
                // its client; try again after the regular interval.
                logi("battery: connect failed, status %#x\n", status);
                link->bas = Link::Bas::idle;
                link->bas_cid = 0;
                attempt_failed(*link, board::now_ms());
            }
            break;
        }
        case GATTSERVICE_SUBEVENT_BATTERY_SERVICE_LEVEL: {
            Link* link = link_for_bas(gattservice_subevent_battery_service_level_get_bas_cid(packet));
            if (link == nullptr) {
                return;
            }
            // A non-zero ATT status is a failed read, never a level of 0 %.
            const uint8_t att = gattservice_subevent_battery_service_level_get_att_status(packet);
            if (att == ATT_ERROR_SUCCESS) {
                const bc250::BatteryState state = bc250::battery_from_bas_level(
                    gattservice_subevent_battery_service_level_get_level(packet));
                link->battery.on_result(true);
                push_battery(link->session, &state);
            } else {
                logi("battery: read failed, att status %#x\n", att);
                link->battery.on_result(false);
                flush_battery_invalidation(*link);
            }
            break;
        }
        default:
            break;
    }
}

// Pairing state. Callbacks read slots/window; only poll() (main loop) mutates
// them, and BTstack runs both on one thread.
bc250::PairingSlots g_slots;
bc250::PairingWindow g_window(config::kPairHoldMs, config::kPairWindowMs);
uint32_t g_counter = 1;

bc250::AdmissionQueue g_admissions;
// Set when an entry could not be queued. The next quiet moment deletes every
// LE bond that is not in the slots, so a dropped admit or forget never leaves a
// usable but unrecorded bond.
bool g_sweep_unrecorded = false;

// Queues deleting a bond that must not be kept.
void queue_forget(const bc250::BtAddr& addr) {
    if (g_admissions.forget(addr) == bc250::AdmissionQueue::Queued::full) {
        loge("platform: pending admission queue full, will sweep unrecorded bonds\n");
        g_sweep_unrecorded = true;
    }
}

// Bluepad32 queries the Device Information Service after encryption and
// starts HID setup only when that query is done. See InfoReaderGuard for how
// BTstack's single DIS client gets stuck on a lost connection.
bc250::InfoReaderGuard g_info_reader;
btstack_packet_handler_t g_info_handler = nullptr;  // Bluepad32's DIS handler
btstack_packet_callback_registration_t g_hci_registration;

void on_info_event(uint8_t packet_type, uint16_t channel, uint8_t* packet, uint16_t size) {
    if (packet_type == HCI_EVENT_PACKET && hci_event_packet_get_type(packet) == HCI_EVENT_GATTSERVICE_META &&
        hci_event_gattservice_meta_get_subevent_code(packet) == GATTSERVICE_SUBEVENT_DEVICE_INFORMATION_DONE) {
        g_info_reader.on_done(gattservice_subevent_device_information_done_get_con_handle(packet));
    }
    if (g_info_handler != nullptr) {
        g_info_handler(packet_type, channel, packet, size);
    }
}

// Sees every disconnect, including links that drop before Bluepad32 reports
// the device as connected to the platform.
void on_hci_event(uint8_t packet_type, uint16_t, uint8_t* packet, uint16_t) {
    if (packet_type == HCI_EVENT_PACKET && hci_event_packet_get_type(packet) == HCI_EVENT_DISCONNECTION_COMPLETE &&
        hci_event_disconnection_complete_get_status(packet) == ERROR_CODE_SUCCESS) {
        g_info_reader.on_disconnect(hci_event_disconnection_complete_get_connection_handle(packet));
    }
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

// True when the table is stored. Without a TLV instance nothing persists at
// all (logged at boot), and the table is kept in RAM as before.
bool save_slots(const bc250::PairingSlots& slots) {
    const btstack_tlv_t* impl = nullptr;
    void* ctx = nullptr;
    if (!tlv(&impl, &ctx)) {
        return true;
    }
    const std::vector<uint8_t> bytes = slots.serialize();
    if (impl->store_tag(ctx, kSlotsTag, bytes.data(), static_cast<uint32_t>(bytes.size())) != 0) {
        loge("platform: storing pairing slots failed\n");
        return false;
    }
    return true;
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
    const auto result = g_admissions.process(g_slots, g_counter, save_slots, forget_bond);
    if (result.admitted) {
        g_window.close();
        logi("platform: slot admitted, %u in use, pairing window closed\n",
             static_cast<unsigned>(g_slots.slots().size()));
    }
    for (size_t i = 0; i < result.refused_count; ++i) {
        // Its slot could not be stored and its bond is gone; do not keep it
        // connected. The window stays open, so pairing can be retried.
        loge("platform: new controller not recorded, disconnecting it\n");
        for (Link& l : g_links) {
            if (l.dev != nullptr && l.addr == result.refused[i]) {
                uni_hid_device_disconnect(l.dev);
            }
        }
    }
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

// Writes `report` to the controller. Classic links get it on the HID
// interrupt channel, header byte first; Bluepad32 copies it.
//
// BLE links: `report` (report ID first) goes to the controller's HID output
// report characteristic. Bluepad32's own Xbox rumble path does the same for BLE
// firmware 5 controllers.
//
// hids_host_send_write_report keeps the pointer it is given and builds the ATT
// PDU from it later, once the GATT client is idle (hids_host.c stores it, and
// the write completes on the ATT response). So the bytes must outlive this
// call. It refuses with COMMAND_DISALLOWED unless the previous write has
// completed, and stores nothing on any refusal; therefore a successful call
// proves the other stage buffer is free and a failed one proves this buffer
// was not taken. Alternating buffers, flipped only on success, keeps the
// in-flight one untouched. `len` must not exceed Link::kOutMax.
uint8_t write_output(Link& link, const uint8_t* report, uint8_t len) {
    if (len < 2 || len > Link::kOutMax) {
        return ERROR_CODE_PARAMETER_OUT_OF_MANDATORY_RANGE;
    }
    if (link.classic) {
        // Bluepad32 drops the report (with only a log line) without a channel.
        if (link.dev->conn.interrupt_cid == 0) {
            return ERROR_CODE_COMMAND_DISALLOWED;
        }
        uni_hid_device_send_intr_report(link.dev, report, len);
        return ERROR_CODE_SUCCESS;
    }
    auto& buf = link.stage[link.stage_next];
    std::copy(report, report + len, buf.begin());
    const uint8_t status = hids_host_send_write_report(link.dev->hids_cid, buf[0], HID_REPORT_TYPE_OUTPUT,
                                                       buf.data() + 1, static_cast<uint8_t>(len - 1));
    if (status == ERROR_CODE_SUCCESS) {
        link.stage_next ^= 1;
    }
    return status;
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

// Battery Service over GATT, BLE links only. A DualSense reports its battery
// in every input report instead.
void drive_battery(uint32_t now) {
    for (Link& l : g_links) {
        if (l.dev == nullptr || !l.ready || l.classic) {
            continue;
        }
        switch (l.bas) {
            case Link::Bas::idle: {
                if (!l.battery.poll(now, l.pending_out_len != 0)) {
                    break;
                }
                uint16_t cid = 0;
                const uint8_t status = battery_service_client_connect(l.dev->conn.handle, on_bas_event, 0, &cid);
                if (status == ERROR_CODE_SUCCESS) {
                    l.bas_cid = cid;
                    l.bas = Link::Bas::connecting;
                    break;
                }
                if (cid != 0) {
                    // BTstack kept a half-made client; drop it.
                    battery_service_client_disconnect(cid);
                }
                if (!is_busy(status)) {
                    logi("battery: connect call failed, status %#x\n", status);
                    attempt_failed(l, now);
                }
                break;
            }
            case Link::Bas::connected:
                // Busy (another GATT procedure outstanding): nothing is
                // recorded, so the read is offered again on the next poll.
                if (l.battery.poll(now, l.pending_out_len != 0)) {
                    const uint8_t status = battery_service_client_read_battery_level(l.bas_cid, 0);
                    if (status == ERROR_CODE_SUCCESS) {
                        l.battery.on_sent(now);
                    } else if (!is_busy(status)) {
                        logi("battery: read call failed, status %#x\n", status);
                        attempt_failed(l, now);
                    }
                }
                flush_battery_invalidation(l);
                break;
            case Link::Bas::connecting:
            case Link::Bas::absent:
                break;
        }
    }
}

// LE scan timing in 0.625 ms units. Full is Bluepad32's own setting
// (uni_bt_le.c setup: 30 ms window every 30 ms). Background keeps the 30 ms
// window, so one window still spans an advertising interval, but repeats it
// only every 640 ms (BTstack's maximum interval, hci.c gap_set_scan_params):
// about 5 % of the radio.
constexpr uint16_t kScanWindow = 48;
constexpr uint16_t kFullScanInterval = 48;
constexpr uint16_t kBackgroundScanInterval = 0x400;

// Applies scan_mode(). Bluepad32 starts the LE scan once at init and keeps it
// running (it resumes it after each LE connection attempt and sets the scan
// parameters only at setup), so a mode only changes the LE timing (BTstack
// restarts the scan to apply it) and starts or stops the classic inquiry.
bc250::ScanSwitch g_scan;

// Controllers a takeover dropped; refused at discovery and at the classic
// connection request while held.
bc250::ReconnectHold g_hold;

void update_scanning(bool window_open) {
    const uint32_t now = board::now_ms();
    const auto mode = g_scan.poll(now, bc250::scan_mode(window_open, g_connected_sessions));
    if (!mode) {
        return;
    }
    bool ok = true;
    if (*mode == bc250::ScanMode::full) {
        gap_set_scan_parameters(0 /* passive */, kFullScanInterval, kScanWindow);
        ok = gap_inquiry_periodic_start(static_cast<uint8_t>(uni_bt_get_gap_inquiry_length()),
                                        static_cast<uint16_t>(uni_bt_get_gap_max_periodic_length()),
                                        static_cast<uint16_t>(uni_bt_get_gap_min_periodic_length())) == 0;
    } else {
        gap_set_scan_parameters(0 /* passive */, kBackgroundScanInterval, kScanWindow);
        // The result is not used. BTstack refuses the stop when no inquiry runs
        // (nothing to do) or while the start command is in flight, and accepts
        // it without cancelling while a start is still queued (hci.c
        // gap_inquiry_stop); in those two cases the inquiry keeps running.
        // ScanSwitch's spacing keeps a mode change away from the start it
        // follows, which makes them unlikely, not impossible.
        gap_inquiry_stop();
    }
    g_scan.done(*mode, now, ok);
    logi("platform: scan %s%s\n", *mode == bc250::ScanMode::full ? "full" : "background", ok ? "" : " refused");
}

void poll(btstack_timer_source_t* timer) {
    const uint32_t now = board::now_ms();
    const bool was_open = g_window.open(now);
    g_window.on_button(board::bootsel_pressed(), now);
    const bool open = g_window.open(now);
    if (open != was_open) {
        logi("platform: pairing window %s\n", open ? "opened" : "closed");
    }
    g_hold.prune(now);
    process_pending();
    update_scanning(open);
    update_led(now, g_window.open(now));
    retry_pending_outputs();
    drive_battery(now);
    btstack_run_loop_set_timer(timer, kPollMs);
    btstack_run_loop_add_timer(timer);
}

// A bonded DualSense reconnects by paging the receiver, so classic incoming
// connections are allowed, but only from a remembered controller or while
// the pairing window is open. BTstack rejects the rest at the connection
// request, before any L2CAP channel exists.
int accept_classic_connection(bd_addr_t addr, hci_link_type_t) {
    const uint32_t now = board::now_ms();
    const bool accept =
        bc250::admit_discovery(to_addr(addr), g_window.open(now), g_slots) && !g_hold.held(to_addr(addr), now);
    if (!accept) {
        logi("platform: classic connection from %s refused\n", bd_addr_to_str(addr));
    }
    return accept ? 1 : 0;
}

void on_init(int, const char**) {
    logi("platform: init\n");
    uni_bt_allow_incoming_connections(true);
}

void on_init_complete() {
    g_init_complete = true;
    bd_addr_t addr;
    gap_local_bd_addr(addr);
    logi("platform: BTstack up, local address %s\n", bd_addr_to_str(addr));
    battery_service_client_init();
    g_hci_registration.callback = on_hci_event;
    hci_add_event_handler(&g_hci_registration);
    gap_register_classic_connection_filter(accept_classic_connection);
    load_slots();
    // Starts Bluepad32's LE scan and periodic inquiry (the full mode).
    uni_bt_start_scanning_and_autoconnect_unsafe();
    g_scan.done(bc250::ScanMode::full, board::now_ms(), true);
    update_scanning(g_window.open(board::now_ms()));
    btstack_run_loop_set_timer_handler(&g_poll_timer, poll);
    btstack_run_loop_set_timer(&g_poll_timer, kPollMs);
    btstack_run_loop_add_timer(&g_poll_timer);
}

uni_error_t on_device_discovered(bd_addr_t addr, [[maybe_unused]] const char* name, [[maybe_unused]] uint16_t cod,
                                  [[maybe_unused]] uint8_t rssi) {
    ++g_discovered;
    const uint32_t now = board::now_ms();
    const bool accept =
        bc250::admit_discovery(to_addr(addr), g_window.open(now), g_slots) && !g_hold.held(to_addr(addr), now);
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
    // Bluepad32 marks BLE devices when it creates them (uni_bt_le.c, the
    // Switch 2 parser) but never sets UNI_BT_CONN_PROTOCOL_BR_EDR: classic
    // links stay at NONE.
    slot->classic = d->conn.protocol != UNI_BT_CONN_PROTOCOL_BLE;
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
    // BTstack's BAS client frees itself on HCI disconnect (its handler runs
    // after the GATT client's, which reports any pending query first). An
    // explicit disconnect here could free it before that report arrives.
    push_lifecycle(EventType::disconnected, link->session);
    *link = Link{};
}

uni_error_t on_device_ready(uni_hid_device_t* d) {
    Link* link = link_for(d);
    // Classic addresses are identity addresses; only BLE may need resolving.
    const bool classic = link != nullptr && link->classic;
    const bc250::BtAddr addr =
        classic ? to_addr(d->conn.btaddr) : bc250::select_identity(resolved_identity(d), to_addr(d->conn.btaddr));
    const bc250::Family family = bc250::family_for(d->vendor_id, d->product_id);
    logi("ready %s identity %02x:%02x:%02x:%02x:%02x:%02x vid=%04x pid=%04x\n", bd_addr_to_str(d->conn.btaddr),
         addr[0], addr[1], addr[2], addr[3], addr[4], addr[5], d->vendor_id, d->product_id);
    const bool bonded = g_slots.contains(addr);
    if (link == nullptr || family == bc250::Family::none) {
        logi("ready: unsupported device rejected\n");
        if (!bonded) {
            queue_forget(addr);
        }
        return UNI_ERROR_IGNORE_DEVICE;
    }
    if (!bonded && !g_window.open(board::now_ms())) {
        // Paired while the window was open but it closed first; drop the bond.
        logi("ready: stranger outside the pairing window rejected\n");
        queue_forget(addr);
        return UNI_ERROR_IGNORE_DEVICE;
    }
    if (family == bc250::Family::dualsense && !link->features.complete()) {
        // hid-playstation cannot probe a USB DualSense without them.
        loge("ready: DualSense feature reports missing, rejected\n");
        if (!bonded) {
            queue_forget(addr);
        }
        return UNI_ERROR_IGNORE_DEVICE;
    }
    const auto queued = bonded ? g_admissions.touch(addr) : g_admissions.admit(addr, family);
    if (queued == bc250::AdmissionQueue::Queued::window_taken) {
        // One new controller per pairing window; another one paired first.
        logi("ready: another controller already paired in this window, rejected\n");
        queue_forget(addr);
        return UNI_ERROR_IGNORE_DEVICE;
    }
    if (queued == bc250::AdmissionQueue::Queued::full) {
        // Cannot record the bond, so do not let the controller stay connected.
        loge("platform: pending admission queue full, will sweep unrecorded bonds\n");
        g_sweep_unrecorded = true;
        return UNI_ERROR_IGNORE_DEVICE;
    }
    link->family = family;
    link->addr = addr;
    if (classic) {
        link->bas = Link::Bas::absent;
    }
    link->chained_parse = d->report_parser.parse_input_report;
    d->report_parser.parse_input_report = on_raw_report;
    link->ready = true;
    ++g_connected_sessions;
    push_lifecycle(EventType::ready, link->session, family, addr);
    return UNI_ERROR_SUCCESS;
}

void on_controller_data(uni_hid_device_t*, uni_controller_t*) {}

const uni_property_t* get_property(uni_property_idx_t) { return nullptr; }

void on_oob_event(uni_platform_oob_event_t event, void*) { logi("oob event %d\n", static_cast<int>(event)); }

}  // namespace

}  // namespace bt

// Linked with -Wl,--wrap=device_information_service_client_query, so
// Bluepad32's call lands here. A reader still held by a disconnected link is
// freed first; device_information_service_client_init() only resets the
// client's own fields, and the GATT context that queued it was freed with the
// link (gatt_client.c, disconnection complete), so nothing still points at it.
extern "C" uint8_t __real_device_information_service_client_query(hci_con_handle_t con_handle,
                                                                  btstack_packet_handler_t handler);

extern "C" uint8_t __wrap_device_information_service_client_query(hci_con_handle_t con_handle,
                                                                  btstack_packet_handler_t handler) {
    using bt::g_info_reader;
    if (g_info_reader.needs_reset()) {
        logi("platform: freeing device information reader held by a lost connection\n");
        device_information_service_client_init();
        g_info_reader.on_reset();
    }
    bt::g_info_handler = handler;
    const uint8_t status = __real_device_information_service_client_query(con_handle, bt::on_info_event);
    g_info_reader.on_query(con_handle, status == ERROR_CODE_SUCCESS);
    if (status != ERROR_CODE_SUCCESS) {
        loge("platform: device information query refused, status %#x\n", status);
    }
    return status;
}

// Linked with -Wl,--wrap=uni_hid_parser_ds5_parse_feature_report: Bluepad32
// reads the DualSense's feature reports 0x09, 0x20 and 0x05 during setup,
// before the device is ready. A copy is kept for the USB identity.
extern "C" void __real_uni_hid_parser_ds5_parse_feature_report(uni_hid_device_t* d, const uint8_t* report,
                                                                uint16_t len);

extern "C" void __wrap_uni_hid_parser_ds5_parse_feature_report(uni_hid_device_t* d, const uint8_t* report,
                                                                uint16_t len) {
    if (bt::Link* link = bt::link_for(d); link != nullptr && report != nullptr) {
        link->features.store(std::span<const uint8_t>(report, len));
    }
    __real_uni_hid_parser_ds5_parse_feature_report(d, report, len);
}

namespace bt {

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
    if (session == 0 || report.size() < 2 || report.size() > Link::kOutMax) {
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
        // Any other outcome also drops a held older report: retrying a stale
        // rumble start after a newer stop failed would leave the motor running.
        l.pending_out_len = 0;
        if (status != ERROR_CODE_SUCCESS) {
            loge("platform: output report failed, status %#x\n", status);
            return false;
        }
        return true;
    }
    return false;
}


bool disconnect(uint32_t session, uint32_t hold_ms) {
    for (Link& l : g_links) {
        if (l.dev == nullptr || l.session != session || session == 0) {
            continue;
        }
        if (l.ready) {
            g_hold.hold(l.addr, board::now_ms(), hold_ms);
        }
        logi("platform: dropping session %lu\n", static_cast<unsigned long>(session));
        // Runs on the BTstack run loop; Bluepad32 reports the disconnect
        // through on_device_disconnected, which frees the link.
        uni_hid_device_disconnect(l.dev);
        return true;
    }
    return false;
}

const bc250::sony::Ds5Features* ds5_features(uint32_t session) {
    for (const Link& l : g_links) {
        if (l.dev != nullptr && l.session == session && session != 0) {
            return &l.features;
        }
    }
    return nullptr;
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

InfoReaderCounters info_reader_counters() { return {g_info_reader.resets(), g_info_reader.refused()}; }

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
