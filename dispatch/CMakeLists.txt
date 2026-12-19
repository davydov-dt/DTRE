# openrts_dispatch: the consoles' windows (docs/native-signalling-implementation.md,
# "Modules"): the АРМ ДСП's station window, command bar, object panel, route
# queue, journal, status line and legends, drawn from a Console. ImGui only,
# no renderer's backend: openrts-arm draws them with OpenGL, the game client
# later with WebGPU.
add_library(openrts_dispatch STATIC
    src/frame.cpp
    src/legend_window.cpp
    src/object_window.cpp
    src/queue_journal.cpp
    src/station_window.cpp)
openrts_configure_target(openrts_dispatch)
target_link_libraries(openrts_dispatch PUBLIC openrts_diagram_ui openrts_ui openrts_imgui)
