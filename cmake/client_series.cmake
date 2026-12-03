# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Peter Csaszar (Császár Péter)
# Created: 2026-12-03
# The series of libemail-client: SONAME and package names carry it.

# EMAIL-328 (packaging-and-release-model.md, "A shared library's SONAME follows
# the interface it promises"): while the major is 0 the second number carries a
# break, so the series is major.minor; from major 1 on it is the major.
#
#   email_client_series(<version> <out variable>)
#
# Run as a script (cmake -DPROJECT_VERSION=V -P client_series.cmake) it prints
# the series, which is how the test checks it.
function(email_client_series version out_var)
    string(REGEX MATCH "^([0-9]+)\\.([0-9]+)" _m "${version}")
    if(NOT _m)
        message(FATAL_ERROR "email_client_series: bad version '${version}'")
    endif()
    if(CMAKE_MATCH_1 EQUAL 0)
        set(${out_var} "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}" PARENT_SCOPE)
    else()
        set(${out_var} "${CMAKE_MATCH_1}" PARENT_SCOPE)
    endif()
endfunction()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    email_client_series("${PROJECT_VERSION}" _out)
    execute_process(COMMAND ${CMAKE_COMMAND} -E echo "${_out}")
endif()
