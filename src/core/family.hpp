// Controller family the receiver presents to the host.
#pragma once

#include <cstdint>

namespace bc250 {

enum class Family : uint8_t {
    none = 0,
    xbox_series = 1,
    dualsense = 2,
};

}  // namespace bc250
