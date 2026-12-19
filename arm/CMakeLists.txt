# openrts-arm: the dispatchers' workstation (АРМ ДСП/ДНЦ) on OpenGL, never
# WebGPU (docs/native-signalling-implementation.md, "Modules"). Today its
# --demo draws the plan's screens with the consoles' real windows from the
# scenes in arm/demo, copied next to the program as arm-demo.
add_executable(openrts_arm src/main.cpp src/demo.cpp)
openrts_configure_target(openrts_arm)
openrts_add_icon(openrts_arm)
set_target_properties(openrts_arm PROPERTIES OUTPUT_NAME openrts-arm)
target_link_libraries(openrts_arm PRIVATE openrts_dispatch openrts_imgui_gl openrts_formats glfw)
if(WIN32)
    target_link_libraries(openrts_arm PRIVATE opengl32)
endif()
add_custom_command(TARGET openrts_arm POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/demo" "$<TARGET_FILE_DIR:openrts_arm>/arm-demo"
    VERBATIM)
