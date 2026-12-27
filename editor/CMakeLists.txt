# openrts_editor: the map editor's shell (docs/editor.md, stage 1): the
# dock space round the game, its Edit and Play panels, the menu, the
# toolbar and the status bar, the Assets window and the MCP server. The
# viewer runs it with --editor (editor::Host).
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
    src/terrain_edit.cpp
    src/terrain_tools.cpp
    src/terrain_geodata.cpp
    src/dem.cpp
    src/track_tools.cpp
    src/fence_tools.cpp
    src/platform_lay.cpp
    src/platform_tools.cpp
    src/road_lay.cpp
    src/road_tools.cpp
    src/track_ground.cpp
    src/track_ground_tools.cpp
    src/track_object_tools.cpp
    src/train_path_tools.cpp
    src/catenary_tools.cpp
    src/track_speed_posts.cpp
    src/track_spans.cpp
    src/track_turnouts.cpp
    src/track_issues.cpp
    src/track_built.cpp
    src/track_map_window.cpp
    src/overlays.cpp
    src/overlay_tools.cpp
    src/scatter.cpp
    src/fill_row.cpp
    src/track_aids.cpp
    src/fill_tools.cpp)
openrts_configure_target(openrts_editor)
target_link_libraries(openrts_editor PUBLIC openrts_ui openrts_mcp openrts_project openrts_route_convert openrts_track openrts_trackmap openrts_simulation openrts_assets openrts_scene openrts_platform openrts_core)
# Relief from geodata (src/dem.cpp): gzipped HGT and Deflate GeoTIFF.
target_link_libraries(openrts_editor PRIVATE ZLIB::ZLIB)
if(WIN32)
    target_link_libraries(openrts_editor PRIVATE shell32)
endif()
