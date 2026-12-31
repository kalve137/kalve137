# SPDX-FileCopyrightText: 2026 Danius Kalvaitis
# SPDX-License-Identifier: GPL-3.0-or-later

function(kalve137_add_shaders target resource)
    cmake_parse_arguments(PARSE_ARGV 2 arg "" "PREFIX;BASE;GLSL;HLSL;MSL" "FILES")
    get_filename_component(base "${arg_BASE}" ABSOLUTE)
    set(outputs)
    foreach(file IN LISTS arg_FILES)
        get_filename_component(source "${file}" ABSOLUTE)
        file(RELATIVE_PATH alias "${base}" "${source}.qsb")
        set(output "${CMAKE_CURRENT_BINARY_DIR}/.qsb/${alias}")
        add_custom_command(
            OUTPUT "${output}"
            COMMAND Qt6::qsb --glsl "${arg_GLSL}" --hlsl "${arg_HLSL}" --msl "${arg_MSL}" -o "${output}" "${source}"
            DEPENDS "${source}" Qt6::qsb
            VERBATIM
        )
        set_source_files_properties("${output}" PROPERTIES QT_RESOURCE_ALIAS "${alias}")
        list(APPEND outputs "${output}")
    endforeach()
    qt_add_resources(${target} ${resource} PREFIX "${arg_PREFIX}" FILES ${outputs})
endfunction()
