# openrts-menu-mockups: the menus' mockups drawn with the game's own ImGui
# look and fonts (the start menu's Graphics tab, the game's Esc menu in
# variants), for players to choose from before the real ones are written.
# A design tool: Russian only, not shipped.
if(TARGET openrts_viewer_core)
    add_executable(openrts_menu_mockups main.cpp)
    set_target_properties(openrts_menu_mockups PROPERTIES OUTPUT_NAME openrts-menu-mockups)
    openrts_configure_target(openrts_menu_mockups)
    target_link_libraries(openrts_menu_mockups PRIVATE openrts_viewer_core)
    openrts_copy_wgpu_runtime(openrts_menu_mockups)
    openrts_copy_wasmtime(openrts_menu_mockups)
endif()
