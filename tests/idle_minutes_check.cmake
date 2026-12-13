# Driver for the idle-minutes validation: cmake -DNAME=X "-DVALUE=v" -P this
# file. Quoting ${VALUE} keeps an empty value an argument.
include(${CMAKE_CURRENT_LIST_DIR}/../cmake/idle_minutes.cmake)
bc250_check_idle_minutes("${NAME}" "${VALUE}")
