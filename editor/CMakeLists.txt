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
    src/objects.cpp)
openrts_configure_target(openrts_editor)
target_link_libraries(openrts_editor PUBLIC openrts_ui openrts_mcp openrts_project openrts_route_convert openrts_assets openrts_scene openrts_core)
if(WIN32)
    target_link_libraries(openrts_editor PRIVATE shell32)
endif()
