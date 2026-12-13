# Pins the shipped build defaults (Xbox 0, DualSense 15) by finding their
# `set(... CACHE` lines in the root CMakeLists.txt.
# Run as: cmake -DROOT=<repo root> -P idle_defaults_check.cmake
file(READ "${ROOT}/CMakeLists.txt" root_cmake)
foreach(line "set(BC250_IDLE_XBOX_MIN 0 CACHE" "set(BC250_IDLE_DS_MIN 15 CACHE")
    string(FIND "${root_cmake}" "${line}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "default pin missing in CMakeLists.txt: ${line}")
    endif()
endforeach()
