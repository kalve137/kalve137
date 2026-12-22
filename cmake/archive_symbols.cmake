# SPDX-FileCopyrightText: 2026 Danius Kalvaitis
# SPDX-License-Identifier: GPL-3.0-or-later

cmake_policy(VERSION 3.25)

if(NOT CONFIG STREQUAL "RelWithDebInfo")
    return()
endif()

set(hash "unknown")
if(GIT)
    execute_process(
        COMMAND "${GIT}" rev-parse --short HEAD
        WORKING_DIRECTORY "${SOURCE}"
        OUTPUT_VARIABLE head
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE result
    )
    if(result EQUAL 0 AND head)
        set(hash "${head}")
        execute_process(
            COMMAND "${GIT}" --no-optional-locks status --porcelain --untracked-files=no
            WORKING_DIRECTORY "${SOURCE}"
            OUTPUT_VARIABLE changes
            ERROR_QUIET
        )
        if(changes)
            string(APPEND hash "-dirty")
        endif()
    endif()
endif()

string(TIMESTAMP stamp "%Y%m%d-%H%M%S")
set(folder "${ROOT}/${VERSION}-${hash}-${stamp}")
file(MAKE_DIRECTORY "${folder}")
file(COPY "${EXE}" "${PDB}" DESTINATION "${folder}")
message(STATUS "Symbols in ${folder}")

string(REPEAT "[0-9]" 8 date)
string(REPEAT "[0-9]" 6 time)
file(GLOB entries LIST_DIRECTORIES true "${ROOT}/*")
set(archives)
foreach(entry IN LISTS entries)
    get_filename_component(name "${entry}" NAME)
    if(IS_DIRECTORY "${entry}" AND NOT EXISTS "${entry}/keep"
        AND name MATCHES "^.+-([0-9a-f]+|unknown)(-dirty)?-(${date}-${time})$")
        list(APPEND archives "${CMAKE_MATCH_3}|${entry}")
    endif()
endforeach()
list(SORT archives ORDER DESCENDING)
list(LENGTH archives count)
if(count GREATER KEEP)
    list(SUBLIST archives ${KEEP} -1 stale)
    foreach(archive IN LISTS stale)
        string(REGEX REPLACE "^[^|]*\\|" "" path "${archive}")
        file(REMOVE_RECURSE "${path}")
        message(STATUS "Removed old symbols ${path}")
    endforeach()
endif()
