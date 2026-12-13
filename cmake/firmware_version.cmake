# Writes bc250/version.hpp with the firmware version for the side channel.
# Run at every build (see CMakeLists.txt); the header is only rewritten when
# the string changes, so unchanged builds recompile nothing.
# Inputs: SOURCE_DIR, TEMPLATE, OUTPUT; optionally RELEASE_VERSION, which a
# release build passes because its tag does not exist yet. It replaces the
# git lookup and the -dirty suffix.
if(RELEASE_VERSION)
    set(describe "${RELEASE_VERSION}")
    set(dirty "")
else()
    execute_process(COMMAND git describe --tags --always
        WORKING_DIRECTORY ${SOURCE_DIR}
        OUTPUT_VARIABLE describe OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE rc)
    if(NOT rc EQUAL 0 OR NOT describe)
        set(describe unknown)
        set(dirty "")
    else()
        # Changed files inside a submodule do not count: configuring applies
        # patches/ to the pinned BTstack. A different submodule commit still does.
        execute_process(COMMAND git status --porcelain --untracked-files=no --ignore-submodules=dirty
            WORKING_DIRECTORY ${SOURCE_DIR}
            OUTPUT_VARIABLE changes OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(changes)
            set(dirty "-dirty")
        else()
            set(dirty "")
        endif()
    endif()
endif()
# The side channel carries at most 32 bytes: cut the describe part, keep the suffix.
string(LENGTH "${dirty}" dirty_len)
math(EXPR keep "32 - ${dirty_len}")
string(SUBSTRING "${describe}" 0 ${keep} describe)
set(BC250_FIRMWARE_VERSION "${describe}${dirty}")
configure_file(${TEMPLATE} ${OUTPUT} @ONLY)
