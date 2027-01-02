# SPDX-FileCopyrightText: 2026 Danius Kalvaitis
# SPDX-License-Identifier: GPL-3.0-or-later

find_package(miniz CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(Threads REQUIRED)
find_package(zstd CONFIG REQUIRED)

add_library(kalve137_core STATIC
    body_names.cpp
    body_names.h
    design_file.cpp
    design_file.h
    document.cpp
    document.h
    expression.cpp
    expression.h
    feature.cpp
    feature.h
    files.cpp
    files.h
    history.cpp
    history.h
    naming.cpp
    naming.h
    parameter_table.cpp
    parameter_table.h
    parameters.cpp
    parameters_expression.cpp
    parameters.h
    pick_list.h
    project.cpp
    project.h
    projection.cpp
    projection.h
    recompute.cpp
    recompute.h
    references.cpp
    references.h
    serialization.cpp
    serialization.h
    shape_store.cpp
    shape_store.h
    snapshot_cache.cpp
    snapshot_cache.h
    stored_picks.cpp
    stored_picks.h
    undo_stack.cpp
    undo_stack.h
)
target_include_directories(kalve137_core PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(kalve137_core
    PUBLIC kalve137_geometry kalve137_sketch
    PRIVATE kalve137_log miniz::miniz nlohmann_json::nlohmann_json zstd::libzstd TKTopAlgo TKBRep Threads::Threads
)
kalve137_set_warnings(kalve137_core)
