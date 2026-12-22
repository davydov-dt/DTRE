add_executable(openrts_zds_convert src/main.cpp src/steam.cpp src/layout.cpp src/route_writer.cpp src/location.cpp src/convert.cpp
    src/msts_text.cpp src/textures.cpp src/shape_writer.cpp src/scenery.cpp src/lamps.cpp src/signal_set.cpp
    src/electrification.cpp)
set_target_properties(openrts_zds_convert PROPERTIES OUTPUT_NAME openrts-zds-convert)
openrts_configure_target(openrts_zds_convert)
target_link_libraries(openrts_zds_convert PRIVATE openrts_formats openrts_core openrts_track glm::glm ZLIB::ZLIB)
if(WIN32)
    target_link_libraries(openrts_zds_convert PRIVATE advapi32 shell32)
endif()
# The window (no arguments): the start menu's look, so the viewer's window
# and ImGui; the WebGPU runtime beside the program.
if(TARGET openrts_viewer_core)
    target_sources(openrts_zds_convert PRIVATE src/gui.cpp)
    target_compile_definitions(openrts_zds_convert PRIVATE OPENRTS_ZDS_WINDOW)
    target_link_libraries(openrts_zds_convert PRIVATE openrts_viewer_core)
    openrts_copy_wgpu_runtime(openrts_zds_convert)
    openrts_copy_wasmtime(openrts_zds_convert)
endif()
