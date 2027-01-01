# The start menu's updates (the latest release on GitHub, laid over the
# program's folder): a library of its own, so the tests reach it.
add_library(openrts_update STATIC src/update.cpp)
openrts_configure_target(openrts_update)
target_include_directories(openrts_update PUBLIC src)
# openrts_text: a file not written or a disk short of room told in the
# interface's language (tr).
target_link_libraries(openrts_update PUBLIC openrts_core PRIVATE openrts_platform openrts_text)
if(WIN32)
    target_link_libraries(openrts_update PRIVATE bcrypt)
endif()

# openrts-updater: the update without the menu or the game (a dedicated
# server's computer): check, download, lay over its folder. A plain Windows
# window (no GPU needed); --check / --yes without one.
add_executable(openrts-updater WIN32 src/updater_main.cpp)
openrts_configure_target(openrts-updater)
openrts_add_icon(openrts-updater)
target_link_libraries(openrts-updater PRIVATE openrts_update openrts_core openrts_text)
if(WIN32)
    target_link_libraries(openrts-updater PRIVATE shell32 comctl32)
endif()
openrts_copy_win81_runtime(openrts-updater)

if(TARGET openrts_viewer_core)
    # The one game window: the menu, the route setup and the simulation live
    # in this process. src/shell.cpp switches between them.
    add_executable(openrts_game
        src/main.cpp
        src/launcher.cpp
        src/account.cpp
        src/mp_schedule.cpp
        src/mp_rooms.cpp
        src/shell.cpp
        src/consist_editor.cpp
        src/scenario_editor.cpp
        src/menu/ui_image.cpp
        src/menu/ui_sound.cpp
        src/update.cpp
        src/consist_editor.cpp)
    openrts_configure_target(openrts_game)
    openrts_add_icon(openrts_game)
    openrts_embed_dllhost(openrts_game)
    # openrts-dllhost64.exe beside the game for the trains' 64-bit DLLs; the
    # 32-bit one is embedded above and lands there too (same build).
    openrts_copy_dllhost(openrts_game)
    target_link_libraries(openrts_game PRIVATE openrts_viewer_core winmm)
    if(WIN32)
        # WIC decodes the menu's pictures; ShellExecute opens its links;
        # WinHTTP signs in on the site, BCrypt hashes the hardware id.
        target_link_libraries(openrts_game PRIVATE windowscodecs ole32 shell32 winhttp bcrypt iphlpapi)
    endif()
    openrts_copy_wgpu_runtime(openrts_game)
    openrts_copy_streamline(openrts_game)
    openrts_copy_wasmtime(openrts_game)
    openrts_copy_win81_runtime(openrts_game)
    # The 32-bit host is embedded (openrts_embed_dllhost): no separate file.    # The menu's faces and pictures beside the program, so a build folder
    # starts as is.
    add_custom_command(TARGET openrts_game POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/menu"
            "$<TARGET_FILE_DIR:openrts_game>/menu"
        COMMENT "Copying the menu assets")
    # The game next to the menu, so that a build folder starts as is.
    add_dependencies(openrts_game openrts_viewer)
    add_custom_command(TARGET openrts_game POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:openrts_viewer>" "$<TARGET_FILE_DIR:openrts_game>/openrts_viewer.exe"
        COMMENT "Copying the viewer next to the menu")
    # The shipped name: openrts_game.exe stays for the updater and the CI
    # archives, DTRE.exe is the same program beside it.
    add_custom_command(TARGET openrts_game POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:openrts_game>" "$<TARGET_FILE_DIR:openrts_game>/DTRE.exe"
        COMMENT "Copying the game as DTRE.exe")
    if(OPENRTS_WIN81)
        # The Windows 7/8.1 flavor's own name beside the modern DTRE.exe.
        add_custom_command(TARGET openrts_game POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:openrts_game>" "$<TARGET_FILE_DIR:openrts_game>/DTRE_legacy.exe"
            COMMENT "Copying the game as DTRE_legacy.exe")
    endif()
else()
    add_executable(openrts_game src/main.cpp)
    openrts_configure_target(openrts_game)
    openrts_add_icon(openrts_game)
    openrts_embed_dllhost(openrts_game)
    target_link_libraries(openrts_game PRIVATE openrts_assets openrts_renderer openrts_platform openrts_simulation)
endif()

# The embedded server inside the game too: openrts-server.exe as resource 103,
# extracted beside the game (or into the user data folder when the game's
# folder is read-only) on the first user-hosted room.
if(WIN32 AND TARGET openrts_game AND TARGET openrts_server_app)
    set(openrts_game_server_rc "${CMAKE_BINARY_DIR}/openrts_game_server.rc")
    set(openrts_game_server_rc_script "${CMAKE_BINARY_DIR}/openrts_game_server_rc.cmake")
    # Relative to the build tree: rc.exe does not take the Cyrillic (or
    # otherwise non-ASCII) characters a user profile path may hold.
    file(GENERATE OUTPUT "${openrts_game_server_rc_script}"
         CONTENT "file(RELATIVE_PATH openrts_server_exe \"${CMAKE_BINARY_DIR}\" \"$<TARGET_FILE:openrts_server_app>\")\nfile(WRITE \"${openrts_game_server_rc}\" \"103 RCDATA \\\"\${openrts_server_exe}\\\"\\n\")\n")
    add_custom_command(
        OUTPUT "${openrts_game_server_rc}"
        COMMAND ${CMAKE_COMMAND} -P "${openrts_game_server_rc_script}"
        DEPENDS openrts_server_app "${openrts_game_server_rc_script}"
        VERBATIM)
    target_sources(openrts_game PRIVATE "${openrts_game_server_rc}")
endif()

if(WIN32 AND TARGET openrts_game)
    # The game is a GUI program: no console window appears when it starts.
    set_target_properties(openrts_game PROPERTIES WIN32_EXECUTABLE TRUE)
    if(MSVC)
        # main() is the entry point (the CRT startup calls it): MSVC's
        # /SUBSYSTEM:WINDOWS otherwise looks for WinMain.
        target_link_options(openrts_game PRIVATE /ENTRY:mainCRTStartup)
    endif()
endif()
