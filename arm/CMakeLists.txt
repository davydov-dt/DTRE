# openrts-arm: the dispatchers' workstation (АРМ ДСП/ДНЦ) on OpenGL, never
# WebGPU (docs/native-signalling-implementation.md, "Modules"). Today its
# --demo draws the plan's screens with the consoles' real windows from the
# scenes in arm/demo, copied next to the program as arm-demo.
add_executable(openrts_arm src/main.cpp src/demo.cpp src/server_link.cpp src/sound.cpp src/route_source.cpp)
openrts_configure_target(openrts_arm)
openrts_add_icon(openrts_arm)
set_target_properties(openrts_arm PROPERTIES OUTPUT_NAME openrts-arm)
# openrts_audio: the bells (miniaudio and Opus, nothing of the renderer).
target_link_libraries(openrts_arm PRIVATE openrts_dispatch openrts_signalling_sim openrts_net openrts_imgui_gl openrts_formats openrts_audio glfw)
# A real route as the trainer's line (src/route_source.cpp): the route's track database and the
# line built on it, as the server builds it. No renderer comes with these. openrts_assets: the
# world's tiles (the level crossings on the diagrams).
target_link_libraries(openrts_arm PRIVATE openrts_signalling_route openrts_simulation openrts_assets openrts_core openrts_text openrts_timetables_rts openrts_platform)
if(WIN32)
    target_link_libraries(openrts_arm PRIVATE opengl32)
endif()
add_custom_command(TARGET openrts_arm POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/demo" "$<TARGET_FILE_DIR:openrts_arm>/arm-demo"
    VERBATIM)
