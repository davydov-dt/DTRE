# openrts_tape: a speed recorder tape read back (docs/tape.md): its brake
# journal, the track's profile from its positions, the automatic analysis
# and its rules, the table and its CSV, the tape and its journal as one zip,
# the report of what was found (what the server tells of a tape handed in).
# No ImGui.
add_library(openrts_tape STATIC
    src/journal.cpp
    src/profile.cpp
    src/analysis.cpp
    src/table.cpp
    src/files.cpp
    src/archive.cpp
    src/report.cpp)
openrts_configure_target(openrts_tape)
target_link_libraries(openrts_tape PUBLIC openrts_simulation openrts_core PRIVATE openrts_text)

# openrts_tape_ui: the tape drawn as a speed recorder's paper, with its
# analysis, table and rules, into an ImGui window: the game's Ctrl+F9 window
# (viewer/src/tape_view.cpp) and openrts-tape.exe (tools/tape-view); and the
# reports of the tapes handed in (report_view.cpp: the server's window, the
# game). ImGui only, no renderer: built where ImGui is (the root's viewer block).
if(OPENRTS_BUILD_VIEWER AND OPENRTS_ENABLE_GLFW AND OPENRTS_ENABLE_WGPU)
    add_library(openrts_tape_ui STATIC src/view.cpp src/report_view.cpp)
    openrts_configure_target(openrts_tape_ui)
    target_link_libraries(openrts_tape_ui PUBLIC openrts_tape openrts_ui openrts_imgui PRIVATE openrts_text)
endif()
