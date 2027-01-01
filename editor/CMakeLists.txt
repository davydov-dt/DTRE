# openrts_editor: the map editor's shell (docs/editor.md, stage 1): the
# dock space round the game, its Edit and Play panels, the menu, the
# toolbar and the status bar, the Assets window and the MCP server. The
# viewer runs it with --editor (editor::Host).
#
# terrain_edit.cpp: MSVC 14.44 crashes on it (C1001, msc1.cpp); clang-cl from
# the same Visual Studio toolchain builds an ABI-compatible object for it.
set(openrts_editor_terrain_edit "${CMAKE_CURRENT_SOURCE_DIR}/src/terrain_edit.cpp")
set(openrts_editor_terrain_edit_clang_cl "")
if(MSVC AND MSVC_VERSION EQUAL 1944)
    if(NOT DEFINED OPENRTS_CLANG_CL)
        get_filename_component(_openrts_msvc_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
        get_filename_component(_openrts_vc_tools "${_openrts_msvc_bin}/../../../../.." ABSOLUTE)
        find_program(OPENRTS_CLANG_CL NAMES clang-cl
            HINTS "${_openrts_vc_tools}/Llvm/x64/bin" "${_openrts_vc_tools}/Llvm/bin")
        unset(_openrts_msvc_bin)
        unset(_openrts_vc_tools)
    endif()
    if(OPENRTS_CLANG_CL)
        set(openrts_editor_terrain_edit_clang_cl "${OPENRTS_CLANG_CL}")
    endif()
endif()

add_library(openrts_editor STATIC
    src/host.cpp
    src/autosave.cpp
    src/asset_links.cpp
    src/asset_move.cpp
    src/asset_tiles.cpp
    src/assets_window.cpp
    src/project_work.cpp
    src/play_start.cpp
    src/start_screen.cpp
    src/import_files.cpp
    src/asset_import.cpp
    src/undo.cpp
    src/consist.cpp
    src/consist_scene.cpp
    src/consist_catalog.cpp
    src/consist_catalog_view.cpp
    src/consist_views.cpp
    src/consist_window.cpp
    src/consist_settings.cpp
    src/graph_kind.cpp
    src/graph_canvas.cpp
    src/graph_form.cpp
    src/graph_window.cpp
    src/graph_mcp.cpp
    src/anim_graph.cpp
    src/picture_maker.cpp
    src/material_library.cpp
    src/material_window.cpp
    src/car_data.cpp
    src/car_checks.cpp
    src/car_panel.cpp
    src/car_editor.cpp
    src/car_tree.cpp
    src/car_view.cpp
    src/world.cpp
    src/field_ui.cpp
    src/objects.cpp
    src/prefab_ui.cpp
    src/terrain_tools.cpp
    src/ground_covers.cpp
    src/terrain_geodata.cpp
    src/dem.cpp
    src/track_tools.cpp
    src/fence_tools.cpp
    src/block_edit.cpp
    src/block_tools.cpp
    src/platform_lay.cpp
    src/platform_tools.cpp
    src/road_lay.cpp
    src/road_tools.cpp
    src/track_ground.cpp
    src/track_ground_tools.cpp
    src/track_object_tools.cpp
    src/train_path_tools.cpp
    src/catenary_masts.cpp
    src/catenary_tools.cpp
    src/track_signal_values.cpp
    src/track_speed_posts.cpp
    src/track_spans.cpp
    src/track_turnouts.cpp
    src/track_issues.cpp
    src/track_built.cpp
    src/signalling_data.cpp
    src/signalling_build.cpp
    src/signalling_check.cpp
    src/signalling_layers.cpp
    src/signalling_details.cpp
    src/signalling_tools.cpp
    src/track_map_window.cpp
    src/overlays.cpp
    src/overlay_tools.cpp
    src/overlay_marks.cpp
    src/map_marks.cpp
    src/mark_layers.cpp
    src/scatter.cpp
    src/fill_row.cpp
    src/track_aids.cpp
    src/track_move.cpp
    src/track_outline.cpp
    src/track_parts.cpp
    src/fill_tools.cpp)
openrts_configure_target(openrts_editor)
target_link_libraries(openrts_editor PUBLIC openrts_ui openrts_mcp openrts_project openrts_route_convert openrts_track openrts_trackmap openrts_simulation openrts_assets openrts_scene openrts_platform openrts_core)
if(openrts_editor_terrain_edit_clang_cl)
    set(openrts_editor_terrain_edit_obj "${CMAKE_CURRENT_BINARY_DIR}/terrain_edit_clang.obj")
    add_custom_command(
        OUTPUT "${openrts_editor_terrain_edit_obj}"
        COMMAND "${openrts_editor_terrain_edit_clang_cl}" /nologo /TP /c
            -DOPENRTS_HAS_IMGUI=1
            "-I${PROJECT_SOURCE_DIR}/include"
            "-I${glm_SOURCE_DIR}"
            /DWIN32 /D_WINDOWS /EHsc
            "$<$<CONFIG:Debug>:/Od>" "$<$<CONFIG:Debug>:/Zi>" "$<$<CONFIG:Debug>:/D_DEBUG>" "$<$<CONFIG:Debug>:-MDd>"
            "$<$<NOT:$<CONFIG:Debug>>:/O2>" "$<$<NOT:$<CONFIG:Debug>>:/Ob2>" "$<$<NOT:$<CONFIG:Debug>>:/DNDEBUG>" "$<$<NOT:$<CONFIG:Debug>>:-MD>"
            -std:c++20 /W4 /permissive- /utf-8
            "${openrts_editor_terrain_edit}"
            "/Fo:${openrts_editor_terrain_edit_obj}"
        DEPENDS "${openrts_editor_terrain_edit}"
        COMMENT "Building terrain_edit.cpp with clang-cl (MSVC 14.44 C1001 workaround)"
        VERBATIM)
    set_source_files_properties("${openrts_editor_terrain_edit_obj}" PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    target_sources(openrts_editor PRIVATE "${openrts_editor_terrain_edit_obj}")
else()
    target_sources(openrts_editor PRIVATE "${openrts_editor_terrain_edit}")
endif()
# The signalling window (src/signalling_tools.cpp): the interlocking's line of the map, a station's diagram, the
# interlocking's aspects on the masts' lamps.
target_link_libraries(openrts_editor PUBLIC openrts_signalling_lights openrts_signalling_route openrts_signalling openrts_diagram_ui)
# The graph window (src/graph_window.cpp) and its first kind, the animation's.
target_link_libraries(openrts_editor PUBLIC openrts_graph openrts_anim)
# Relief from geodata (src/dem.cpp): gzipped HGT and Deflate GeoTIFF.
target_link_libraries(openrts_editor PRIVATE ZLIB::ZLIB)
if(WIN32)
    target_link_libraries(openrts_editor PRIVATE shell32)
endif()
