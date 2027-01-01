# Script mods (docs/mods-api.md): their manifests, where they are found, the
# Luau host of each side (stage 1, "the base"). No ImGui, no window: the
# server, the game and the tests share it.
add_library(openrts_mods STATIC
    src/manifest.cpp
    src/catalog.cpp
    src/host.cpp
    src/library.cpp
    src/values.cpp
    src/handles.cpp
    src/world_modules.cpp
    src/net_storage.cpp
    src/view_modules.cpp
    src/anim_module.cpp
    src/shaders.cpp
    src/object_modules.cpp
    src/debugger.cpp
    src/bundle.cpp
    src/native_modules.cpp)
openrts_configure_target(openrts_mods)
# The native modules' C header is the SDK's (sdk/native/openrts_luau.h).
target_include_directories(openrts_mods PRIVATE "${PROJECT_SOURCE_DIR}/sdk/native")
target_link_libraries(openrts_mods
    PUBLIC openrts_core openrts_reflect Luau.VM
    PRIVATE openrts_scene openrts_script openrts_text Luau.Compiler)
# What the server and the game read of the engine's track for the mods
# (stage 2): simulation's TrackNetwork, signals and station routes in the
# mods' WorldData. Apart, so the host itself never links the engine.
add_library(openrts_mods_engine STATIC src/engine_world.cpp src/train_spawn.cpp)
openrts_configure_target(openrts_mods_engine)
target_link_libraries(openrts_mods_engine PUBLIC openrts_mods openrts_simulation openrts_formats)
# Its panel (src/panel.cpp, ImGui) is openrts_mods_ui, made in the top
# CMakeLists once openrts_ui is there.
