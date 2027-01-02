# SPDX-FileCopyrightText: 2026 Danius Kalvaitis
# SPDX-License-Identifier: GPL-3.0-or-later

find_package(nlohmann_json CONFIG REQUIRED)

add_library(kalve137_app STATIC
    agent/connection.cpp
    agent/connection.h
    agent/hints.cpp
    agent/hints.h
    agent/lines.cpp
    agent/lines.h
    agent/memo.cpp
    agent/memo.h
    agent/methods.cpp
    agent/methods.h
    agent/read_body.cpp
    agent/read_check.cpp
    agent/read_design.cpp
    agent/read_feature.cpp
    agent/read_measure.cpp
    agent/read_selection.cpp
    agent/refs.cpp
    agent/refs.h
    agent/server.cpp
    agent/server.h
    agent/talk.cpp
    agent/talk.h
    diagnostics/diagnostics.cpp
    diagnostics/diagnostics.h
    diagnostics/finding.cpp
    diagnostics/finding.h
    diagnostics/finding_box.cpp
    diagnostics/finding_box.h
    diagnostics/finding_capture.cpp
    diagnostics/finding_capture.h
    diagnostics/problem_report.cpp
    diagnostics/problem_report.h
    diagnostics/report_dialog.cpp
    diagnostics/report_dialog.h
    feature/distance_handle.cpp
    feature/distance_handle.h
    feature/feature_facts.cpp
    feature/feature_facts.h
    feature/feature_panel.cpp
    feature/feature_panel.h
    feature/feature_panel_body.cpp
    feature/feature_panel_construct.cpp
    feature/feature_panel_detail.h
    feature/feature_panel_form.cpp
    feature/feature_panel_selection.cpp
    feature/feature_panel_view.cpp
    feature/measure_panel.cpp
    feature/measure_panel.h
    feature/measure_panel_view.cpp
    feature/recent_values.cpp
    feature/recent_values.h
    feature/field_names.cpp
    feature/field_names.h
    feature/value_edit.cpp
    feature/value_edit.h
    panels/browser_panel.cpp
    panels/browser_panel.h
    panels/project_panel.cpp
    panels/project_panel.h
    panels/parameters_dialog.cpp
    panels/parameters_dialog.h
    panels/properties_dialog.cpp
    panels/properties_dialog.h
    panels/timeline_widget.cpp
    panels/timeline_widget.h
    session/autosave.cpp
    session/autosave.h
    session/design_load.cpp
    session/design_load.h
    session/design_loader.cpp
    session/design_loader.h
    session/design_session.cpp
    session/design_session.h
    session/paths.h
    session/preferences.cpp
    session/preferences.h
    session/preferences_dialog.cpp
    session/preferences_dialog.h
    session/step_import.cpp
    session/step_import.h
    shell/batch_import.cpp
    shell/batch_import.h
    shell/bench_drag.cpp
    shell/bench_orbit.cpp
    shell/bench_orbit.h
    shell/bench_orbit_runs.cpp
    shell/bench_orbit_sketch.cpp
    shell/command_search.cpp
    shell/command_search.h
    shell/file_prompts.cpp
    shell/file_prompts.h
    shell/main_window.cpp
    shell/main_window.h
    shell/main_window_widgets.cpp
    shell/main_window_commands.cpp
    shell/main_window_exchange.cpp
    shell/main_window_files.cpp
    shell/main_window_help.cpp
    shell/main_window_modes.cpp
    shell/marking_menu.cpp
    shell/marking_menu.h
    shell/modal_scrim.cpp
    shell/modal_scrim.h
    shell/notices_dialog.cpp
    shell/notices_dialog.h
    shell/smoke.cpp
    shell/smoke.h
    shell/shortcuts_dialog.cpp
    shell/shortcuts_dialog.h
    shell/startup_options.cpp
    shell/startup_options.h
    shell/toolbar_fit.cpp
    shell/toolbar_fit.h
    shell/version_dialog.cpp
    shell/version_dialog.h
    shell/view_cube_style.cpp
    shell/view_cube_style.h
    sketch/badge_placement.cpp
    sketch/badge_placement.h
    sketch/constraint_badge.cpp
    sketch/constraint_badge.h
    sketch/dimension_label.cpp
    sketch/dimension_label.h
    sketch/sketch_editor.cpp
    sketch/sketch_editor.h
    sketch/sketch_editor_detail.h
    sketch/sketch_editor_drag.cpp
    sketch/sketch_editor_draw.cpp
    sketch/sketch_editor_hit.cpp
    sketch/sketch_editor_move.cpp
    sketch/sketch_editor_project.cpp
    sketch/sketch_editor_shapes.cpp
    sketch/sketch_editor_tools.cpp
    sketch/sketch_editor_value.cpp
    sketch/sketch_editor_view.cpp
    sketch/sketch_inputs.cpp
    sketch/sketch_inputs.h
    sketch/sketch_palette.cpp
    sketch/sketch_palette.h
    sketch/sketch_view_items.cpp
    sketch/sketch_view_items.h
    theme/fonts.cpp
    theme/fonts.h
    theme/icons.cpp
    theme/icons.h
    theme/palette.cpp
    theme/theme.cpp
    theme/theme.h
    theme/theme_tokens.cpp
    theme/theme_tokens.h
    view/band_overlay.cpp
    view/band_overlay.h
    view/body_opacity.cpp
    view/body_opacity.h
    view/camera_commands.cpp
    view/camera_commands.h
    view/grid_settings.cpp
    view/grid_settings.h
    view/viewport_navigation.cpp
    view/viewport_navigation.h
    view/viewport_picker.cpp
    view/viewport_picker.h
    view/panel_picks.cpp
    view/panel_picks.h
    view/pick.h
    view/pick_source.h
    view/scene.cpp
    view/scene.h
    view/scene_construction.cpp
    view/scene_detail.h
    view/sketch_snapshots.cpp
    view/sketch_snapshots.h
    view/view_controls.cpp
    view/view_controls.h
    view/view_cube_arrows.cpp
    view/view_cube_arrows.h
    view/view_overlay.cpp
    view/view_overlay.h
    view/view_projection.cpp
    view/view_projection.h
)

find_package(Git QUIET)
set(kalve137_git_hash "unknown")
if(GIT_FOUND)
    execute_process(
        COMMAND ${GIT_EXECUTABLE} rev-parse --short HEAD
        WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
        OUTPUT_VARIABLE git_output
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE git_result
    )
    if(git_result EQUAL 0 AND git_output)
        set(kalve137_git_hash "${git_output}")
    endif()
endif()

set(KALVE137_VERSION_BASE "" CACHE STRING "Override base semver for nightly builds")
set(KALVE137_VERSION_SUFFIX "" CACHE STRING "Extra text appended for nightly builds")
if(NOT KALVE137_VERSION_BASE STREQUAL "")
    set(kalve137_version "${KALVE137_VERSION_BASE}${KALVE137_VERSION_SUFFIX}")
elseif(NOT KALVE137_VERSION_SUFFIX STREQUAL "")
    set(kalve137_version "${PROJECT_VERSION}${KALVE137_VERSION_SUFFIX}")
else()
    set(kalve137_version "${PROJECT_VERSION}")
endif()

target_compile_definitions(kalve137_app PUBLIC
    KALVE137_VERSION="${kalve137_version}"
    KALVE137_GIT_HASH="${kalve137_git_hash}"
    KALVE137_BUILD_TYPE="$<CONFIG>"
)
target_link_libraries(kalve137_app PUBLIC
    kalve137_platform
    kalve137_log
    kalve137_core
    kalve137_pick
    kalve137_render_rhi
    kalve137_viewer
    nlohmann_json::nlohmann_json
    occt_qt
    Qt6::Network
    Qt6::Svg
    Qt6::Widgets
    TKBRep
    TKG3d
    TKGeomBase
    TKMath
    TKService
    TKTopAlgo
    TKV3d
)
kalve137_set_warnings(kalve137_app)

qt_add_executable(kalve137 WIN32 main.cpp)
target_link_libraries(kalve137 PRIVATE kalve137_app)
kalve137_set_warnings(kalve137)
if(APPLE)
    set_target_properties(kalve137 PROPERTIES
        MACOSX_BUNDLE ON
        MACOSX_BUNDLE_BUNDLE_NAME "Kalve 137"
        MACOSX_BUNDLE_GUI_IDENTIFIER "137.kalve.kalve137"
        MACOSX_BUNDLE_ICON_FILE kalve137.icns
        MACOSX_BUNDLE_INFO_PLIST "${PROJECT_SOURCE_DIR}/assets/macos/Info.plist.in"
    )
endif()

set(asset_dir "${PROJECT_SOURCE_DIR}/assets")
set(branding_dir "${asset_dir}/branding")
if(WIN32)
    target_sources(kalve137 PRIVATE kalve137.rc)
    set_source_files_properties(kalve137.rc PROPERTIES OBJECT_DEPENDS "${branding_dir}/kalve137.ico")
elseif(APPLE)
    target_sources(kalve137 PRIVATE "${branding_dir}/kalve137.icns")
    set_source_files_properties("${branding_dir}/kalve137.icns" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
endif()

set(branding_files
    kalve137.svg
    kalve137-small.svg
    kalve137-tiny.svg
    kalve137-wordmark-small.svg
)
list(TRANSFORM branding_files PREPEND "${branding_dir}/" OUTPUT_VARIABLE branding_paths)
foreach(path IN LISTS branding_paths)
    get_filename_component(name "${path}" NAME)
    set_source_files_properties("${path}" PROPERTIES QT_RESOURCE_ALIAS "${name}")
endforeach()
set_source_files_properties("${asset_dir}/theme/theme.qss" PROPERTIES QT_RESOURCE_ALIAS "theme.qss")
set(notices_path "${PROJECT_SOURCE_DIR}/THIRD-PARTY-NOTICES.md")
set_source_files_properties("${notices_path}" PROPERTIES QT_RESOURCE_ALIAS "THIRD-PARTY-NOTICES.md")

qt_add_resources(kalve137_app kalve137_resources
    PREFIX /kalve137
    BASE "${asset_dir}"
    FILES
        ${asset_dir}/theme/theme.qss
        ${asset_dir}/icons/appearance.svg
        ${asset_dir}/icons/arc.svg
        ${asset_dir}/icons/arc_through.svg
        ${asset_dir}/icons/axis.svg
        ${asset_dir}/icons/body.svg
        ${asset_dir}/icons/camera.svg
        ${asset_dir}/icons/center_rectangle.svg
        ${asset_dir}/icons/center_slot.svg
        ${asset_dir}/icons/chamfer.svg
        ${asset_dir}/icons/circle.svg
        ${asset_dir}/icons/coincident.svg
        ${asset_dir}/icons/concentric.svg
        ${asset_dir}/icons/constrained_orbit.svg
        ${asset_dir}/icons/construct_point.svg
        ${asset_dir}/icons/combine.svg
        ${asset_dir}/icons/construction.svg
        ${asset_dir}/icons/create_sketch.svg
        ${asset_dir}/icons/dimension.svg
        ${asset_dir}/icons/equal.svg
        ${asset_dir}/icons/extrude.svg
        ${asset_dir}/icons/fillet.svg
        ${asset_dir}/icons/finish_sketch.svg
        ${asset_dir}/icons/fit_all.svg
        ${asset_dir}/icons/folder.svg
        ${asset_dir}/icons/hole.svg
        ${asset_dir}/icons/home.svg
        ${asset_dir}/icons/horizontal.svg
        ${asset_dir}/icons/import.svg
        ${asset_dir}/icons/line.svg
        ${asset_dir}/icons/lock.svg
        ${asset_dir}/icons/look_at.svg
        ${asset_dir}/icons/measure.svg
        ${asset_dir}/icons/midplane.svg
        ${asset_dir}/icons/midpoint.svg
        ${asset_dir}/icons/mirror.svg
        ${asset_dir}/icons/move.svg
        ${asset_dir}/icons/offset_plane.svg
        ${asset_dir}/icons/origin.svg
        ${asset_dir}/icons/overall_slot.svg
        ${asset_dir}/icons/parallel.svg
        ${asset_dir}/icons/pattern.svg
        ${asset_dir}/icons/perpendicular.svg
        ${asset_dir}/icons/plane_angle.svg
        ${asset_dir}/icons/point.svg
        ${asset_dir}/icons/polygon.svg
        ${asset_dir}/icons/press_pull.svg
        ${asset_dir}/icons/qss/dark/check.svg
        ${asset_dir}/icons/qss/dark/check_disabled.svg
        ${asset_dir}/icons/qss/dark/chevron_down.svg
        ${asset_dir}/icons/qss/dark/chevron_up.svg
        ${asset_dir}/icons/qss/dark/partial.svg
        ${asset_dir}/icons/qss/dark/partial_disabled.svg
        ${asset_dir}/icons/qss/light/check.svg
        ${asset_dir}/icons/qss/light/check_disabled.svg
        ${asset_dir}/icons/qss/light/chevron_down.svg
        ${asset_dir}/icons/qss/light/chevron_up.svg
        ${asset_dir}/icons/qss/light/partial.svg
        ${asset_dir}/icons/qss/light/partial_disabled.svg
        ${asset_dir}/icons/rectangle.svg
        ${asset_dir}/icons/redo.svg
        ${asset_dir}/icons/revolve.svg
        ${asset_dir}/icons/select.svg
        ${asset_dir}/icons/shell.svg
        ${asset_dir}/icons/show_grid.svg
        ${asset_dir}/icons/sketch_fillet.svg
        ${asset_dir}/icons/sketch_offset.svg
        ${asset_dir}/icons/sketch_project.svg
        ${asset_dir}/icons/slot.svg
        ${asset_dir}/icons/snap_grid.svg
        ${asset_dir}/icons/symmetric.svg
        ${asset_dir}/icons/tangent.svg
        ${asset_dir}/icons/trim.svg
        ${asset_dir}/icons/undo.svg
        ${asset_dir}/icons/vertical.svg
        ${asset_dir}/icons/visual_style.svg
        ${asset_dir}/samples/dodecahedron.k137
        ${branding_paths}
        ${notices_path}
)

set(font_dir "${PROJECT_SOURCE_DIR}/third_party/roboto")
kalve137_stage_runtime(kalve137 FONT_DIRS ${font_dir})
kalve137_install_app(kalve137 FONT_DIRS ${font_dir})
kalve137_install_notices(kalve137)
kalve137_resource_destination(kalve137 resource_dir)
install(FILES "${asset_dir}/samples/dodecahedron.k137" DESTINATION ${resource_dir}/samples)
if(UNIX AND NOT APPLE)
    set(icon_root ${CMAKE_INSTALL_DATADIR}/icons/hicolor)
    install(FILES "${asset_dir}/linux/kalve137.desktop" DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES "${asset_dir}/linux/kalve137.xml" DESTINATION ${CMAKE_INSTALL_DATADIR}/mime/packages)
    install(FILES "${branding_dir}/kalve137.svg" DESTINATION ${icon_root}/scalable/apps)
    foreach(size IN ITEMS 16 24 32 48 64 128 256 512)
        install(FILES "${branding_dir}/kalve137-${size}.png"
            DESTINATION ${icon_root}/${size}x${size}/apps RENAME kalve137.png
        )
    endforeach()
endif()
kalve137_archive_symbols(kalve137 "${kalve137_version}")
