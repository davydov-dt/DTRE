# openrts_ui: the interface's fonts (its text in its languages, tr: openrts_text),
# shared by the viewer, the game, Track map and the server's window.
add_library(openrts_ui STATIC
    src/collapsed_windows.cpp
    src/fonts.cpp
    src/game_view.cpp
    src/layout.cpp
    src/look.cpp
    src/look_icons.cpp
    src/weather_controls.cpp)
openrts_configure_target(openrts_ui)
target_link_libraries(openrts_ui PUBLIC openrts_text openrts_core openrts_imgui)
target_compile_definitions(openrts_ui PUBLIC OPENRTS_HAS_IMGUI=1)
