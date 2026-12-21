# Locomotive logic plugins: the legacy RTS DLL bridge (through the x86
# openrts-dllhost32.exe), native openRTS plugins (train_plugin.h)
# (docs/train-dll.md) and Luau ones behind the same table.
add_library(openrts_trainplugin STATIC
    src/legacy_host.cpp
    src/brakes_parameters.cpp
    src/klub_parameters.cpp
    src/legacy_consist.cpp
    src/legacy_driver.cpp
    src/dll_world.cpp
    src/native_plugin.cpp
    src/script_plugin.cpp)
openrts_configure_target(openrts_trainplugin)
target_link_libraries(openrts_trainplugin PUBLIC openrts_simulation openrts_formats openrts_core)
# Luau train plugins (docs/mods-api.md §7): a VM of their own each.
target_link_libraries(openrts_trainplugin PRIVATE ${CMAKE_DL_LIBS} openrts_text openrts_script)
# MiniDumpWriteDump: a hung DLL host's dump (LegacyHost::describe_hang).
if(WIN32)
    target_link_libraries(openrts_trainplugin PRIVATE dbghelp)
endif()
