#include "core/admission_queue.hpp"

namespace bc250 {

AdmissionQueue::Queued AdmissionQueue::push(const Entry& e) {
    if (count_ >= kCapacity) {
        return Queued::full;
    }
    entries_[count_++] = e;
    return Queued::ok;
}

AdmissionQueue::Queued AdmissionQueue::touch(const BtAddr& addr) { return push(Entry{addr, Kind::touch, Family::none}); }

AdmissionQueue::Queued AdmissionQueue::admit(const BtAddr& addr, Family family) {
    for (size_t i = 0; i < count_; ++i) {
        if (entries_[i].kind == Kind::admit) {
            return entries_[i].addr == addr ? Queued::ok : Queued::window_taken;
        }
    }
    return push(Entry{addr, Kind::admit, family});
}

AdmissionQueue::Queued AdmissionQueue::forget(const BtAddr& addr) { return push(Entry{addr, Kind::forget, Family::none}); }

bool AdmissionQueue::reserved() const {
    for (size_t i = 0; i < count_; ++i) {
        if (entries_[i].kind == Kind::admit) {
            return true;
        }
    }
    return false;
}

}  // namespace bc250
