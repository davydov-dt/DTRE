# openrts_editor: the map editor's shell (docs/editor.md, stage 1): the
# dock space round the game, its Edit and Play panels, the menu, the
# toolbar and the status bar, the Assets window and the MCP server. The
# viewer runs it with --editor (editor::Host).
add_library(openrts_editor STATIC
    src/host.cpp
    src/assets_window.cpp
    src/project_work.cpp
    src/undo.cpp
    src/world.cpp
    src/field_ui.cpp
    src/objects.cpp
    src/terrain_edit.cpp
    src/terrain_tools.cpp
    src/terrain_geodata.cpp
    src/dem.cpp
    src/track_tools.cpp
    src/track_object_tools.cpp
    src/track_speed_posts.cpp
    src/track_spans.cpp
    src/track_turnouts.cpp
    src/track_issues.cpp
    src/track_built.cpp
    src/track_map_window.cpp
    src/overlays.cpp
    src/overlay_tools.cpp)
openrts_configure_target(openrts_editor)
target_link_libraries(openrts_editor PUBLIC openrts_ui openrts_mcp openrts_project openrts_route_convert openrts_track openrts_trackmap openrts_simulation openrts_assets openrts_scene openrts_platform openrts_core)
# Relief from geodata (src/dem.cpp): gzipped HGT and Deflate GeoTIFF.
target_link_libraries(openrts_editor PRIVATE ZLIB::ZLIB)
if(WIN32)
    target_link_libraries(openrts_editor PRIVATE shell32)
endif()
