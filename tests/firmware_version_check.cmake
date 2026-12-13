# Driver for the firmware version header: cmake -DROOT=<repo> -DOUT=<header>
# "-DRELEASE_VERSION=<v>" -DEXPECT=<string> -P this file. Generates the header
# the way the firmware build does and checks the version string inside it.
file(REMOVE "${OUT}")
execute_process(
    COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${ROOT} -DTEMPLATE=${ROOT}/src/version.hpp.in
            -DOUTPUT=${OUT} "-DRELEASE_VERSION=${RELEASE_VERSION}"
            -P ${ROOT}/cmake/firmware_version.cmake
    RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "firmware_version.cmake failed (${rc})")
endif()
file(READ "${OUT}" text)
string(FIND "${text}" "kFirmwareVersion[] = \"${EXPECT}\";" pos)
if(pos EQUAL -1)
    message(FATAL_ERROR "expected version \"${EXPECT}\" in the header, got:\n${text}")
endif()
