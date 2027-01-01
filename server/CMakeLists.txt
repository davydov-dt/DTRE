# openrts_server: the openRTS server (docs/server.md), Legacy on: the RTS
# protocol for rts1.exe and openRTS clients, the server's own copy of the
# route (junctions, signals running their scripts, trains), the dispatcher's
# console. openrts-server is the program.
add_library(openrts_server STATIC
    src/car_destinations.cpp
    src/console.cpp
    src/forms.cpp
    src/freight_maker.cpp
    src/game_server.cpp
    src/industry_stats.cpp
    src/packet_dump.cpp
    src/relay_bridge.cpp
    src/proxy_protocol.cpp
    src/session.cpp
    src/session_mods.cpp
    src/spawn_points.cpp
    src/exit_points.cpp
    src/server_log.cpp
    src/server_route.cpp
    src/tape_desk.cpp
    src/tcp_server.cpp
    src/voice_recorder.cpp)
openrts_configure_target(openrts_server)
target_link_libraries(openrts_server PUBLIC openrts_platform openrts_net_world openrts_trainplugin openrts_industry openrts_tape openrts_simulation openrts_assets openrts_formats openrts_text openrts_core openrts_mods
                                     PRIVATE openrts_mods_engine)
# The cabs of the trains it runs go to their helpers zlib-packed (as the viewer's).
target_link_libraries(openrts_server PRIVATE ZLIB::ZLIB)
if(WIN32)
    target_link_libraries(openrts_server PUBLIC ws2_32)
endif()

add_executable(openrts_server_app src/main.cpp)
openrts_configure_target(openrts_server_app)
if(MSVC)
    # A .pdb beside the exe in every configuration: the crash report in the
    # server's journal names the functions from it (core/src/crash_report.cpp).
    target_link_options(openrts_server_app PRIVATE /DEBUG /OPT:REF /OPT:ICF)
endif()
openrts_add_icon(openrts_server_app)
set_target_properties(openrts_server_app PROPERTIES OUTPUT_NAME openrts-server)
target_link_libraries(openrts_server_app PRIVATE openrts_server)
# The trains the server runs itself run their locomotive DLLs in the 32-bit
# host beside it (docs/car-architecture.md, step 5 part 6).
openrts_copy_dllhost(openrts_server_app)
openrts_copy_wasmtime(openrts_server_app)
if(WIN32)
    target_link_libraries(openrts_server_app PRIVATE shell32)
endif()

# The window (added from the top CMakeLists once ImGui is there) needs the
# WebGPU runtime next to the program.
if(OPENRTS_BUILD_VIEWER AND OPENRTS_ENABLE_GLFW AND OPENRTS_ENABLE_WGPU)
    openrts_copy_wgpu_runtime(openrts_server_app)
    openrts_copy_win81_runtime(openrts_server_app)
endif()
