cmake_minimum_required(VERSION 3.21)
project(bc250_receiver_host_tests CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

enable_testing()

# Test sources are listed explicitly. Each module has its own executable and
# ctest name (e.g. `ctest -R pairing_slots`); host_tests is the harness selftest.
add_executable(host_tests
    harness_selftest.cpp
)
target_include_directories(host_tests PRIVATE ${CMAKE_CURRENT_LIST_DIR})
target_compile_options(host_tests PRIVATE -Wall -Wextra -Werror)

add_test(NAME host_tests COMMAND host_tests)

add_executable(gip_translate_test
    gip_translate_test.cpp
    ../src/xbox/gip_translate.cpp
)
target_include_directories(gip_translate_test PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/../src)
target_compile_options(gip_translate_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME gip_translate COMMAND gip_translate_test)

add_executable(identity_test
    identity_test.cpp
    ../src/usb/identity.cpp
)
target_include_directories(identity_test PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/../src)
target_compile_options(identity_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME identity COMMAND identity_test)

add_executable(gip_link_test
    gip_link_test.cpp
    ../src/usb/gip_link.cpp
    ../src/xbox/gip_translate.cpp
)
target_include_directories(gip_link_test PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/../src)
target_compile_options(gip_link_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME gip_link COMMAND gip_link_test)

add_executable(pairing_slots_test
    pairing_slots_test.cpp
    ../src/core/pairing_slots.cpp
)
target_include_directories(pairing_slots_test PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/../src)
target_compile_options(pairing_slots_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME pairing_slots COMMAND pairing_slots_test)

add_executable(admission_queue_test
    admission_queue_test.cpp
    ../src/core/admission_queue.cpp
    ../src/core/pairing_slots.cpp
)
target_include_directories(admission_queue_test PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/../src)
target_compile_options(admission_queue_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME admission_queue COMMAND admission_queue_test)

add_executable(pairing_window_test
    pairing_window_test.cpp
    ../src/core/pairing_window.cpp
)
target_include_directories(pairing_window_test PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/../src)
target_compile_options(pairing_window_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME pairing_window COMMAND pairing_window_test)

add_executable(supervisor_test
    supervisor_test.cpp
    ../src/core/supervisor.cpp
    ../src/core/idle_activity.cpp
    ../src/core/idle_policy.cpp
    ../src/sony/ds5_translate.cpp
    ../src/xbox/gip_translate.cpp
)
target_include_directories(supervisor_test PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/../src)
target_compile_options(supervisor_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME supervisor COMMAND supervisor_test)

add_executable(power_policy_test
    power_policy_test.cpp
    ../src/core/power_policy.cpp
)
target_include_directories(power_policy_test PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/../src)
target_compile_options(power_policy_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME power_policy COMMAND power_policy_test)

add_executable(side_protocol_test
    side_protocol_test.cpp
    ../src/core/side_protocol.cpp
)
target_include_directories(side_protocol_test PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/../src)
target_compile_options(side_protocol_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME side_protocol COMMAND side_protocol_test)

# Frozen bytes of what released firmware stores and what released tools send;
# a failure means an update would break existing data or tools.
add_executable(compat_test
    compat_test.cpp
    ../src/core/pairing_slots.cpp
    ../src/core/identity_record.cpp
    ../src/sony/ds5_features.cpp
    ../src/core/idle_config.cpp
    ../src/core/side_protocol.cpp
)
target_include_directories(compat_test PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/../src)
target_compile_options(compat_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME compat COMMAND compat_test)

add_executable(battery_test
    battery_test.cpp
    ../src/core/battery.cpp
)
target_include_directories(battery_test PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/../src)
target_compile_options(battery_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME battery COMMAND battery_test)

add_executable(battery_poll_test
    battery_poll_test.cpp
    ../src/core/battery_poll.cpp
)
target_include_directories(battery_poll_test PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/../src)
target_compile_options(battery_poll_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME battery_poll COMMAND battery_poll_test)

add_executable(info_reader_guard_test
    info_reader_guard_test.cpp
    ../src/core/info_reader_guard.cpp
)
target_include_directories(info_reader_guard_test PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/../src)
target_compile_options(info_reader_guard_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME info_reader_guard COMMAND info_reader_guard_test)

add_executable(bootsel_timer_test
    bootsel_timer_test.cpp
)
target_include_directories(bootsel_timer_test PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/../src)
target_compile_options(bootsel_timer_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME bootsel_timer COMMAND bootsel_timer_test)

add_executable(ds5_translate_test
    ds5_translate_test.cpp
    ../src/sony/ds5_translate.cpp
)
target_include_directories(ds5_translate_test PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/../src)
target_compile_options(ds5_translate_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME ds5_translate COMMAND ds5_translate_test)

add_executable(identity_record_test
    identity_record_test.cpp
    ../src/core/identity_record.cpp
    ../src/sony/ds5_features.cpp
)
target_include_directories(identity_record_test PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/../src)
target_compile_options(identity_record_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME identity_record COMMAND identity_record_test)

add_executable(identity_switch_test
    identity_switch_test.cpp
    ../src/usb/identity_switch.cpp
)
target_include_directories(identity_switch_test PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/../src)
target_compile_options(identity_switch_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME identity_switch COMMAND identity_switch_test)

add_executable(supervisor_ds5_test
    supervisor_ds5_test.cpp
    ../src/core/supervisor.cpp
    ../src/core/idle_activity.cpp
    ../src/core/idle_policy.cpp
    ../src/sony/ds5_translate.cpp
    ../src/xbox/gip_translate.cpp
)
target_include_directories(supervisor_ds5_test PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/../src)
target_compile_options(supervisor_ds5_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME supervisor_ds5 COMMAND supervisor_ds5_test)

add_executable(idle_activity_test
    idle_activity_test.cpp
    ../src/core/idle_activity.cpp
    ../src/sony/ds5_translate.cpp
    ../src/xbox/gip_translate.cpp
)
target_include_directories(idle_activity_test PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/../src)
target_compile_options(idle_activity_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME idle_activity COMMAND idle_activity_test)

add_executable(idle_policy_test
    idle_policy_test.cpp
    ../src/core/idle_policy.cpp
)
target_include_directories(idle_policy_test PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/../src)
target_compile_options(idle_policy_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME idle_policy COMMAND idle_policy_test)

add_executable(idle_config_test
    idle_config_test.cpp
    ../src/core/idle_config.cpp
)
target_include_directories(idle_config_test PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/../src)
target_compile_options(idle_config_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME idle_config COMMAND idle_config_test)

# Build-default validation (no SDK needed): good values pass, bad ones fail
# with the message the root configure prints.
foreach(good 0 2 15 720)
    add_test(NAME idle_minutes_ok_${good}
        COMMAND ${CMAKE_COMMAND} -DNAME=BC250_IDLE_DS_MIN "-DVALUE=${good}"
                -P ${CMAKE_CURRENT_LIST_DIR}/idle_minutes_check.cmake)
endforeach()
foreach(bad 1 721 abc 015 -3)
    add_test(NAME idle_minutes_rejects_${bad}
        COMMAND ${CMAKE_COMMAND} -DNAME=BC250_IDLE_DS_MIN "-DVALUE=${bad}"
                -P ${CMAKE_CURRENT_LIST_DIR}/idle_minutes_check.cmake)
    set_tests_properties(idle_minutes_rejects_${bad} PROPERTIES
        PASS_REGULAR_EXPRESSION "must be 0 or 2")
endforeach()
add_test(NAME idle_minutes_rejects_empty
    COMMAND ${CMAKE_COMMAND} -DNAME=BC250_IDLE_DS_MIN "-DVALUE=" -P ${CMAKE_CURRENT_LIST_DIR}/idle_minutes_check.cmake)
set_tests_properties(idle_minutes_rejects_empty PROPERTIES PASS_REGULAR_EXPRESSION "must be 0 or 2")

# A release build is given its version by the workflow, because the tag does
# not exist yet when the firmware is built; it replaces `git describe`.
add_test(NAME firmware_version_release_override
    COMMAND ${CMAKE_COMMAND} -DROOT=${CMAKE_CURRENT_LIST_DIR}/.. -DOUT=${CMAKE_CURRENT_BINARY_DIR}/version_override.hpp
            -DRELEASE_VERSION=v9.9.9 -DEXPECT=v9.9.9 -P ${CMAKE_CURRENT_LIST_DIR}/firmware_version_check.cmake)
add_test(NAME firmware_version_override_is_cut_to_32_bytes
    COMMAND ${CMAKE_COMMAND} -DROOT=${CMAKE_CURRENT_LIST_DIR}/.. -DOUT=${CMAKE_CURRENT_BINARY_DIR}/version_long.hpp
            -DRELEASE_VERSION=v1.2.3-rc.4-0123456789abcdefghijklmnop -DEXPECT=v1.2.3-rc.4-0123456789abcdefghij
            -P ${CMAKE_CURRENT_LIST_DIR}/firmware_version_check.cmake)

add_test(NAME idle_defaults
    COMMAND ${CMAKE_COMMAND} -DROOT=${CMAKE_CURRENT_LIST_DIR}/.. -P ${CMAKE_CURRENT_LIST_DIR}/idle_defaults_check.cmake)

add_executable(idle_store_test
    idle_store_test.cpp
    ../src/core/idle_store.cpp
)
target_include_directories(idle_store_test PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/../src)
target_compile_options(idle_store_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME idle_store COMMAND idle_store_test)

# Host tool test: the pure parsing and argument handling of side_status.py.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME side_status_py
    COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_LIST_DIR}/../tools/test_side_status.py)

# Host tool test: release tag checks and release notes (tools/release.py).
add_test(NAME release_py
    COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_LIST_DIR}/../tools/test_release.py)
