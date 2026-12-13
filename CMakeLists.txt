cmake_minimum_required(VERSION 3.21)

# Idle shutoff defaults in minutes (0 = off). Validated first so a bad value
# fails before the submodule and patch steps.
set(BC250_IDLE_XBOX_MIN 0 CACHE STRING "Xbox idle shutoff in minutes (0 = leave it to the controller, else 2..720)")
set(BC250_IDLE_DS_MIN 15 CACHE STRING "DualSense idle shutoff in minutes (0 = off, else 2..720)")
include(${CMAKE_CURRENT_LIST_DIR}/cmake/idle_minutes.cmake)
bc250_check_idle_minutes(BC250_IDLE_XBOX_MIN "${BC250_IDLE_XBOX_MIN}")
bc250_check_idle_minutes(BC250_IDLE_DS_MIN "${BC250_IDLE_DS_MIN}")

# Pinned SDK; the environment's PICO_SDK_PATH is deliberately ignored.
set(PICO_SDK_PATH ${CMAKE_CURRENT_LIST_DIR}/third_party/pico-sdk)
if(NOT DEFINED PICO_BOARD)
    set(PICO_BOARD pico_w)
endif()
set(BLUEPAD32_ROOT ${CMAKE_CURRENT_LIST_DIR}/third_party/bluepad32)

# Fixes to the BTstack the pinned SDK carries; each patch's header gives the
# evidence. Applied to the submodule's working tree (skipped when a reverse
# check shows it is already there); a patch that fits neither way stops the
# configure rather than building an unpatched stack. The patched files are
# configure dependencies, so resetting one re-runs configure, which applies
# the patch again before anything is compiled.
find_package(Git REQUIRED)
set(BC250_BTSTACK_DIR ${PICO_SDK_PATH}/lib/btstack)
if(NOT EXISTS ${BC250_BTSTACK_DIR}/src/hci.c)
    message(FATAL_ERROR "${BC250_BTSTACK_DIR} is missing; run: git submodule update --init --recursive")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${BC250_BTSTACK_DIR}/src/hci.c)
foreach(patch ${CMAKE_CURRENT_LIST_DIR}/patches/btstack-hncp-one-handle.patch)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${patch})
    execute_process(COMMAND ${GIT_EXECUTABLE} -C ${BC250_BTSTACK_DIR} apply --reverse --check ${patch}
                    RESULT_VARIABLE already_applied OUTPUT_QUIET ERROR_QUIET)
    if(NOT already_applied EQUAL 0)
        execute_process(COMMAND ${GIT_EXECUTABLE} -C ${BC250_BTSTACK_DIR} apply ${patch}
                        RESULT_VARIABLE apply_result)
        if(NOT apply_result EQUAL 0)
            message(FATAL_ERROR "Cannot apply ${patch} to ${BC250_BTSTACK_DIR}")
        endif()
        message(STATUS "Applied ${patch}")
    endif()
endforeach()

include(pico_sdk_import.cmake)

project(bc250_receiver C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(BC250_DEV_LOG "Dev build: CDC-ACM log interface and 1200-baud BOOTSEL reset" OFF)
option(BC250_POWER_CONTROL "Drive the power pulse output; only enable when sense and pulse are wired" OFF)
set(BC250_POWER_PULSE_PIN 16 CACHE STRING "GPIO driving the power-button optocoupler (active high)")
set(BC250_POWER_SENSE_PIN 17 CACHE STRING "GPIO sensing BC250 running (active high, pulled down)")
set(BC250_POWER_PULSE_MS 200 CACHE STRING "Power pulse width in ms")
set(BC250_SENSE_DEBOUNCE_MS 50 CACHE STRING "Sense debounce in ms")
set(BC250_POWER_ON_CONFIRM_MS 10000 CACHE STRING "Time to wait for sense to confirm power-on, in ms")
set(BC250_PAIR_HOLD_MS 3000 CACHE STRING "BOOTSEL hold time that opens the pairing window, in ms")
set(BC250_PAIR_WINDOW_MS 30000 CACHE STRING "Pairing window length in ms")

if(BC250_DEV_LOG)
    set(BC250_DEV_LOG_VALUE 1)
else()
    set(BC250_DEV_LOG_VALUE 0)
endif()
if(BC250_POWER_CONTROL)
    set(BC250_POWER_CONTROL_VALUE true)
else()
    set(BC250_POWER_CONTROL_VALUE false)
endif()

# Visible to the TinyUSB and BTstack C sources as well as to project code.
add_compile_definitions(BC250_DEV_LOG=${BC250_DEV_LOG_VALUE})

pico_sdk_init()

# Set by the release workflow to the version it is about to tag; empty otherwise,
# and the version then comes from `git describe`.
set(BC250_RELEASE_VERSION "" CACHE STRING "Version to report instead of git describe")

# The version is re-evaluated on every build, not just at configure time.
add_custom_target(bc250_version ALL
    COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${CMAKE_CURRENT_LIST_DIR}
        "-DRELEASE_VERSION=${BC250_RELEASE_VERSION}"
        -DTEMPLATE=${CMAKE_CURRENT_LIST_DIR}/src/version.hpp.in
        -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/generated/bc250/version.hpp
        -P ${CMAKE_CURRENT_LIST_DIR}/cmake/firmware_version.cmake
    BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/generated/bc250/version.hpp
    COMMENT "Generating firmware version")

configure_file(src/config.hpp.in ${CMAKE_CURRENT_BINARY_DIR}/generated/bc250/config.hpp @ONLY)

# Bluepad32 5.0.0-beta1 built against the Pico SDK's own BTstack.
add_subdirectory(${BLUEPAD32_ROOT}/src/components/bluepad32 libbluepad32)
# sdkconfig.h and btstack_config.h are supplied from src/.
target_include_directories(bluepad32 PUBLIC ${CMAKE_CURRENT_LIST_DIR}/src)

add_executable(bc250_receiver
    src/main.cpp
    src/bt/platform.cpp
    src/board/board.cpp
    src/core/battery.cpp
    src/core/battery_poll.cpp
    src/core/identity_record.cpp
    src/core/idle_activity.cpp
    src/core/idle_config.cpp
    src/core/idle_store.cpp
    src/core/idle_policy.cpp
    src/core/info_reader_guard.cpp
    src/core/admission_queue.cpp
    src/core/pairing_slots.cpp
    src/core/pairing_window.cpp
    src/core/power_policy.cpp
    src/core/side_protocol.cpp
    src/core/supervisor.cpp
    src/usb/gip_driver.cpp
    src/usb/gip_link.cpp
    src/usb/hid_ds5.cpp
    src/usb/identity.cpp
    src/usb/identity_switch.cpp
    src/usb/side_channel_usb.cpp
    src/usb/usb_descriptors.cpp
    src/sony/ds5_features.cpp
    src/sony/ds5_translate.cpp
    src/xbox/gip_translate.cpp
)

add_dependencies(bc250_receiver bc250_version)
target_include_directories(bc250_receiver PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/src
    ${CMAKE_CURRENT_BINARY_DIR}/generated
)
# Vendor headers are not warning-clean; keep -Werror for project code only.
target_include_directories(bc250_receiver SYSTEM PRIVATE
    ${BLUEPAD32_ROOT}/src/components/bluepad32/include
)
target_compile_options(bc250_receiver PRIVATE -Wall -Wextra -Werror)
# Bluepad32's Device Information query goes through platform.cpp, which frees
# BTstack's single reader when a lost connection left it held.
target_link_options(bc250_receiver PRIVATE -Wl,--wrap=device_information_service_client_query)
# Bluepad32's DualSense setup hands each feature report it reads through
# platform.cpp, which keeps them for the USB DualSense identity.
target_link_options(bc250_receiver PRIVATE -Wl,--wrap=uni_hid_parser_ds5_parse_feature_report)

target_link_libraries(bc250_receiver PRIVATE
    pico_stdlib
    pico_unique_id
    pico_cyw43_arch_none
    pico_btstack_classic
    pico_btstack_ble
    pico_btstack_cyw43
    tinyusb_device
    bluepad32
)

# Dev builds log over the CDC interface that usb_descriptors.cpp declares;
# release builds log to UART0 (GP0, 115200).
pico_enable_stdio_usb(bc250_receiver 0)
if(BC250_DEV_LOG)
    pico_enable_stdio_uart(bc250_receiver 0)
else()
    pico_enable_stdio_uart(bc250_receiver 1)
endif()

pico_add_extra_outputs(bc250_receiver)
