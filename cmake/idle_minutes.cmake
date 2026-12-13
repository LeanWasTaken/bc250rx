# Validates an idle-shutoff build default. Kept free of SDK state so a host
# `cmake -P` test can run it (tests/idle_minutes_check.cmake).
#
# The value must be 0 (off) or 2..720 minutes, in plain decimal: a leading
# zero such as 015 would become an octal literal in config.hpp.
function(bc250_check_idle_minutes NAME VALUE)
    if(NOT "${VALUE}" MATCHES "^(0|[2-9]|[1-9][0-9]+)$" OR "${VALUE}" GREATER 720)
        message(FATAL_ERROR "${NAME} must be 0 or 2..720 (minutes), got '${VALUE}'")
    endif()
endfunction()
