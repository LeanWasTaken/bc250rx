#include "core/supervisor.hpp"

#include <algorithm>

namespace bc250 {

void Supervisor::on_connected(uint32_t session, Family family) {
    if (active_ != 0) {
        // A motor the host left running would keep going until the link is
        // gone. Tell it to stop while family_ still names it, then drop it.
        if (active_ != session && family_ == Family::xbox_series) {
            const auto stop = xbox::ble_rumble_stop();
            io_.bt_send(active_, stop);
        } else if (active_ != session && family_ == Family::dualsense) {
            const auto stop = sony::bt_output_stop(ds_out_seq_++);
            io_.bt_send(active_, stop);
        }
        if (active_ != session) {
            io_.bt_disconnect(active_);
        }
        on_disconnected(active_);
    }
    active_ = session;
    family_ = family;
    neutralise_state();
    power_request_ = true;
}

void Supervisor::on_disconnected(uint32_t session) {
    if (session == 0 || session != active_) {
        return;
    }
    active_ = 0;
    family_ = Family::none;
    // Neutral goes first and replaces anything queued: a held button must not
    // outlive the controller.
    recover(false);
    neutralise_state();
    flush();
}

void Supervisor::on_bt_overflow(uint32_t session) {
    if (session == 0 || session != active_) {
        return;
    }
    recover(false);
    // current_ may have missed a release; the next report replaces it.
    current_ = xbox::gip_neutral_input(0);
    has_state_ = false;
    set_ds_state(sony::usb_neutral_input(ds_current_[sony::kUsbStatusOffset]));
    ds_ps_ = false;
    flush();
}

void Supervisor::on_bt_report(uint32_t session, std::span<const uint8_t> report) {
    if (session == 0 || session != active_) {
        return;
    }
    if (family_ == Family::dualsense) {
        const auto usb = sony::usb_input_from_bt(report);
        if (!usb) {
            return;  // malformed or another report: keep the last valid state
        }
        const bool ps = sony::ps_pressed(*usb);
        if (ps && !ds_ps_) {
            power_request_ = true;
        }
        ds_ps_ = ps;
        ds_report_seen_ = true;
        set_ds_state(*usb);
        flush();
        return;
    }
    if (family_ != Family::xbox_series) {
        return;
    }
    const auto input = xbox::gip_input_from_ble(report, 0);
    const auto guide = xbox::ble_guide(report);
    if (!input && !guide) {
        return;  // malformed: keep the last valid state
    }
    if (input) {
        current_ = *input;
        has_state_ = true;
        push_input(*input);
    }
    if (guide && *guide != guide_ble_) {
        guide_ble_ = *guide;
        push_guide(*guide);
        if (*guide) {
            power_request_ = true;
        }
    }
    flush();
}

void Supervisor::on_battery(uint32_t session, BatteryState state, uint32_t now_ms) {
    if (session == 0 || session != active_) {
        return;
    }
    battery_ = std::make_pair(state, now_ms);
}

void Supervisor::on_battery_failed(uint32_t session) {
    if (session == 0 || session != active_) {
        return;
    }
    battery_.reset();
}

void Supervisor::on_usb_out(std::span<const uint8_t> packet) {
    if (active_ == 0 || family_ != Family::xbox_series) {
        return;
    }
    if (const auto rumble = xbox::ble_rumble_from_gip(packet)) {
        io_.bt_send(active_, *rumble);
    }
}

void Supervisor::on_hid_out(std::span<const uint8_t> report) {
    if (active_ == 0 || family_ != Family::dualsense) {
        return;
    }
    if (const auto out = sony::bt_output_from_usb(report, ds_out_seq_)) {
        ++ds_out_seq_;
        io_.bt_send(active_, *out);
    }
}

void Supervisor::on_usb_mounted(bool mounted, Family identity) {
    count_ = 0;
    resync_ = false;
    mounted_ = mounted;
    usb_family_ = mounted ? identity : Family::none;
    ds_pending_ = false;
    if (!mounted) {
        host_guide_ = false;  // the host forgot its state with the interface
        return;
    }
    if (identity == Family::dualsense) {
        // The host starts from whatever state is current, neutral included.
        ds_pending_ = true;
        flush();
        return;
    }
    // The supervisor, not the USB link, owns the first packets after a mount
    // so a held button cannot be wiped by a late neutral.
    push_input(xbox::gip_neutral_input(0));
    if (host_guide_) {
        push_guide(false);
    }
    if (has_state_) {
        push_input(current_);
    }
    if (guide_ble_) {
        push_guide(true);
    }
    flush();
}

void Supervisor::tick(uint32_t now_ms) {
    if (ds_report_seen_) {
        // The status byte arrives with every report, so the reading is as old
        // as the newest report.
        ds_report_seen_ = false;
        if (const auto b = sony::battery_from_status(ds_current_[sony::kUsbStatusOffset])) {
            battery_ = std::make_pair(*b, now_ms);
        } else {
            battery_.reset();
        }
    }
    flush();
    if (resync_ && count_ == 0 && mounted_ && active_ != 0) {
        resync_ = false;
        if (has_state_) {
            push_input(current_);
            flush();
        }
    }
}

bool Supervisor::take_power_request() {
    const bool pending = power_request_;
    power_request_ = false;
    return pending;
}

void Supervisor::push_input(std::array<uint8_t, xbox::kGipInputLen> packet) {
    packet[2] = input_seq_++;
    push(Entry{packet, packet.size()});
}

void Supervisor::push_guide(bool pressed) {
    const auto packet = xbox::gip_guide_packet(pressed, guide_seq_++);
    Entry e;
    std::copy(packet.begin(), packet.end(), e.data.begin());
    e.len = packet.size();
    e.guide = pressed ? 1 : 0;
    push(e);
}

void Supervisor::push(const Entry& entry) {
    if (!gip_mounted()) {
        return;
    }
    if (count_ == kQueueDepth) {
        // The host is not draining. Anything queued is stale; what matters is
        // that the host ends up released, then sees the current state.
        recover(true);
        return;
    }
    queue_[(head_ + count_) % kQueueDepth] = entry;
    ++count_;
}

// Replaces the queue with neutral input and, when the host has accepted a
// Guide press it has not yet seen released, that release.
void Supervisor::recover(bool resync) {
    count_ = 0;
    if (!gip_mounted()) {
        return;
    }
    const bool release_guide = host_guide_;
    Entry neutral;
    neutral.data = xbox::gip_neutral_input(input_seq_++);
    neutral.len = neutral.data.size();
    queue_[head_ % kQueueDepth] = neutral;
    count_ = 1;
    if (release_guide) {
        const auto g = xbox::gip_guide_packet(false, guide_seq_++);
        Entry e;
        std::copy(g.begin(), g.end(), e.data.begin());
        e.len = g.size();
        e.guide = 0;
        queue_[(head_ + 1) % kQueueDepth] = e;
        count_ = 2;
    }
    resync_ = resync;
}

void Supervisor::neutralise_state() {
    current_ = xbox::gip_neutral_input(0);
    has_state_ = false;
    guide_ble_ = false;
    resync_ = false;
    battery_.reset();
    // No controller (or a new one that has not reported): no battery level.
    set_ds_state(sony::usb_neutral_input(sony::kStatusUnknown));
    ds_ps_ = false;
    ds_report_seen_ = false;
}

void Supervisor::set_ds_state(const std::array<uint8_t, sony::kUsbInputLen>& report) {
    ds_current_ = report;
    ds_pending_ = hid_mounted();
}

void Supervisor::flush() {
    while (count_ > 0) {
        const Entry& front = queue_[head_];
        if (!io_.usb_send(std::span<const uint8_t>(front.data.data(), front.len))) {
            return;
        }
        if (front.guide >= 0) {
            host_guide_ = front.guide == 1;
        }
        head_ = (head_ + 1) % kQueueDepth;
        --count_;
    }
    if (ds_pending_ && hid_mounted() && io_.hid_send && io_.hid_send(ds_current_)) {
        ds_pending_ = false;
    }
}

}  // namespace bc250
