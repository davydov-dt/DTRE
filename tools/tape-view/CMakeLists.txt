# openrts-tape: a speed recorder tape opened without the game (docs/tape.md,
# "openrts-tape"): the paper, the analysis, the table and the rules of
# openrts_tape_ui on OpenGL, never WebGPU, so it runs with only the VC++
# runtime beside it (as openrts-arm).
add_executable(openrts_tape_view src/main.cpp)
openrts_configure_target(openrts_tape_view)
openrts_add_icon(openrts_tape_view)
set_target_properties(openrts_tape_view PROPERTIES OUTPUT_NAME openrts-tape)
target_link_libraries(openrts_tape_view PRIVATE openrts_tape_ui openrts_tape openrts_imgui_gl openrts_formats openrts_core openrts_text glfw)
if(WIN32)
    target_link_libraries(openrts_tape_view PRIVATE opengl32 comdlg32)
endif()
