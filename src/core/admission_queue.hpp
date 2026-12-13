// Pairing results waiting for the next poll, where the slot table is written
// to flash. A controller is only recorded once that write succeeded: the new
// table is staged and saved first, and only then exposed and the bond of the
// controller it replaces deleted, so a failed write never leaves the stored
// table pointing at a deleted bond. A pairing window admits one new
// controller. Pure; the platform supplies the flash write and bond deletion.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "core/family.hpp"
#include "core/pairing_slots.hpp"

namespace bc250 {

class AdmissionQueue {
public:
    static constexpr size_t kCapacity = 4;

    enum class Queued {
        ok,
        full,          // no room: the caller drops the controller and sweeps later
        window_taken,  // another new controller already holds this window
    };

    // A stored controller connected again: refresh its slot.
    Queued touch(const BtAddr& addr);
    // A new controller finished pairing in an open window. A second, different
    // new controller is refused until the first has been processed.
    Queued admit(const BtAddr& addr, Family family);
    // A controller whose bond must not be kept.
    Queued forget(const BtAddr& addr);

    // A new controller is waiting to be recorded.
    bool reserved() const;

    struct Result {
        bool admitted = false;  // a new controller was recorded: close the window
        // New controllers whose slot could not be saved; their bond is already
        // deleted and the caller disconnects them.
        std::array<BtAddr, kCapacity> refused{};
        size_t refused_count = 0;
    };

    // save(const PairingSlots&) -> bool writes a table to flash; forget(const
    // BtAddr&) deletes a bond. `counter` is the persisted use counter.
    template <typename Save, typename Forget>
    Result process(PairingSlots& slots, uint32_t& counter, Save&& save, Forget&& forget);

private:
    enum class Kind { touch, admit, forget };
    struct Entry {
        BtAddr addr;
        Kind kind;
        Family family;
    };
    Queued push(const Entry& e);

    std::array<Entry, kCapacity> entries_{};
    size_t count_ = 0;
};

template <typename Save, typename Forget>
AdmissionQueue::Result AdmissionQueue::process(PairingSlots& slots, uint32_t& counter, Save&& save,
                                               Forget&& forget) {
    Result result;
    for (size_t i = 0; i < count_; ++i) {
        const Entry& e = entries_[i];
        if (e.kind == Kind::forget) {
            forget(e.addr);
            continue;
        }
        if (slots.contains(e.addr)) {
            // A reconnect (or a re-pair of a stored controller): refresh only.
            PairingSlots staged = slots;
            staged.touch(e.addr, counter++);
            if (save(staged)) {
                slots = staged;
            }
            continue;
        }
        if (e.kind == Kind::touch) {
            continue;  // removed from the table meanwhile
        }
        PairingSlots staged = slots;
        const auto evicted = staged.admit(e.addr, e.family, counter++);
        if (save(staged)) {
            slots = staged;
            if (evicted) {
                forget(*evicted);
            }
            result.admitted = true;
        } else {
            forget(e.addr);
            result.refused[result.refused_count++] = e.addr;
        }
    }
    count_ = 0;
    return result;
}

}  // namespace bc250
