cmake_minimum_required(VERSION 3.24)

project(openRTS
    VERSION 1.0.6
    DESCRIPTION "Modular RTS/MSTS-compatible train simulator"
    LANGUAGES C CXX)

if(WIN32)
    # The programs' icon (resources/openrts.rc).
    enable_language(RC)

    # Two Windows programs: modern (Windows 10/11, the current toolset and
    # runtime) and win81 (Windows 7/8/8.1: MSVC 14.44, no D3D12, no VR/DLSS,
    # VC runtime and UCRT next to the program). docs/ru/players/problems.md.
    set(OPENRTS_WIN_FLAVOR "modern" CACHE STRING "Windows build flavor: modern (Windows 10+) or win81 (Windows 7/8.1)")
    set_property(CACHE OPENRTS_WIN_FLAVOR PROPERTY STRINGS modern win81)
    if(NOT OPENRTS_WIN_FLAVOR MATCHES "^(modern|win81)$")
        message(FATAL_ERROR "OPENRTS_WIN_FLAVOR must be modern or win81.")
    endif()
    set(OPENRTS_WIN81 OFF)
    if(OPENRTS_WIN_FLAVOR STREQUAL "win81")
        set(OPENRTS_WIN81 ON)
        if(MSVC AND MSVC_VERSION GREATER 1944)
            message(FATAL_ERROR "OPENRTS_WIN_FLAVOR=win81 needs MSVC 14.44 (Visual Studio 2022 17.14) or older; "
                "${CMAKE_CXX_COMPILER_VERSION} targets Windows 10+.")
        endif()
        # The oldest Windows the programs target. Newer APIs are reached only
        # through GetProcAddress (SetThreadDescription, GetDpiForWindow, ...).
        add_compile_definitions(OPENRTS_WIN81=1 _WIN32_WINNT=0x0603 WINVER=0x0603 NTDDI_VERSION=0x06030000)
        message(STATUS "openRTS Windows flavor: win81 (Windows 7/8/8.1)")
    else()
        message(STATUS "openRTS Windows flavor: modern (Windows 10+)")
    endif()
endif()

include(CTest)
include(FetchContent)

option(OPENRTS_BUILD_VIEWER "Build the asset viewer" ON)
option(OPENRTS_BUILD_GAME "Build the game host skeleton" ON)
option(OPENRTS_BUILD_TOOLS "Build command-line tools" ON)
option(OPENRTS_ENABLE_GLFW "Build the GLFW-based viewer window" ON)
option(OPENRTS_ENABLE_WGPU "Enable the wgpu-native WebGPU backend" OFF)
set(OPENRTS_WGPU_ROOT "" CACHE PATH "Root of an extracted wgpu-native SDK")
# Microsoft's DirectX Shader Compiler, a release from its GitHub (bin/x64:
# dxcompiler.dll, dxil.dll): beside the programs, Direct3D 12 compiles the
# shaders with it (seconds) instead of FXC (tens of seconds to minutes).
# Optional; docs/shaders.md.
set(OPENRTS_DXC_ROOT "" CACHE PATH "Root of an extracted DirectX Shader Compiler release (optional)")
option(OPENRTS_FETCH_ZLIB "Fetch zlib when a system package is unavailable" ON)
option(OPENRTS_FETCH_ZSTD "Fetch Zstandard when a system package is unavailable" ON)
option(OPENRTS_ENABLE_TRACY "Build the Tracy profiler client in (docs/profiling.md)" OFF)
option(OPENRTS_ENABLE_RMLUI "Trains' displays drawn by RmlUi (docs/train-displays.md)" ON)

find_package(ZLIB QUIET)
if(NOT ZLIB_FOUND)
    if(NOT OPENRTS_FETCH_ZLIB)
        message(FATAL_ERROR "ZLIB is required for compressed MSTS/RTS assets. Install it or enable OPENRTS_FETCH_ZLIB.")
    endif()

    FetchContent_Declare(zlib
        GIT_REPOSITORY https://github.com/madler/zlib.git
        GIT_TAG v1.3.1
        GIT_SHALLOW TRUE)
    set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "Disable zlib example targets in openRTS builds" FORCE)
    FetchContent_MakeAvailable(zlib)
    add_library(ZLIB::ZLIB ALIAS zlibstatic)
endif()

# Zstandard: ZIP method 93 in content packs (docs/vfs.md).
find_package(zstd CONFIG QUIET)
if(TARGET zstd::libzstd_static)
    set(OPENRTS_ZSTD_TARGET zstd::libzstd_static)
elseif(TARGET zstd::libzstd_shared)
    set(OPENRTS_ZSTD_TARGET zstd::libzstd_shared)
else()
    if(NOT OPENRTS_FETCH_ZSTD)
        message(FATAL_ERROR "Zstandard is required for content packs. Install it or enable OPENRTS_FETCH_ZSTD.")
    endif()
    FetchContent_Declare(zstd
        GIT_REPOSITORY https://github.com/facebook/zstd.git
        GIT_TAG v1.5.6
        GIT_SHALLOW TRUE
        SOURCE_SUBDIR build/cmake)
    set(ZSTD_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
    set(ZSTD_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(ZSTD_BUILD_CONTRIB OFF CACHE BOOL "" FORCE)
    set(ZSTD_BUILD_SHARED OFF CACHE BOOL "" FORCE)
    set(ZSTD_BUILD_STATIC ON CACHE BOOL "" FORCE)
    set(ZSTD_LEGACY_SUPPORT OFF CACHE BOOL "" FORCE)
    set(ZSTD_MULTITHREAD_SUPPORT OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(zstd)
    set(OPENRTS_ZSTD_TARGET libzstd_static)
    set(OPENRTS_ZSTD_INCLUDE_DIR "${zstd_SOURCE_DIR}/lib")
endif()

FetchContent_Declare(glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG 1.0.1
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(glm)

# miniaudio (public domain / MIT-0): sound output and decoding. Only its
# sources are used; SOURCE_SUBDIR keeps its own CMake project out.
FetchContent_Declare(miniaudio
    URL https://github.com/mackron/miniaudio/archive/refs/tags/0.11.22.tar.gz
    URL_HASH SHA256=bcb07bfb27e6fa94d34da73ba2d5642d4940b208ec2a660dbf4e52e6b7cd492f
    SOURCE_SUBDIR openrts-sources-only)
FetchContent_MakeAvailable(miniaudio)

# Opus (BSD 3-clause, Xiph.Org): the voice chat's codec (docs/net.md, "Chat
# and voice"). Its own tests stay out of openRTS's (it turns them on with
# BUILD_TESTING), as do its install files.
FetchContent_Declare(opus
    URL https://github.com/xiph/opus/releases/download/v1.5.2/opus-1.5.2.tar.gz
    URL_HASH SHA256=65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1)
set(OPUS_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(OPUS_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(OPUS_INSTALL_PKG_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
set(OPUS_INSTALL_CMAKE_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
set(openrts_build_testing ${BUILD_TESTING})
set(BUILD_TESTING OFF)
FetchContent_MakeAvailable(opus)
set(BUILD_TESTING ${openrts_build_testing})

# MikkTSpace (zlib): the tangents normal maps are baked with (Blender,
# Substance Painter, glTF), for the models with an openRTS normal map
# (PBR stage 4, docs/pbr-materials.md).
FetchContent_Declare(mikktspace
    URL https://github.com/mmikk/MikkTSpace/archive/3e895b49d05ea07e4c2133156cfa94369e19e409.tar.gz
    URL_HASH SHA256=aeba65ddee85a679133d510d71d00b108f603752f90b15b9ecf7777033f6e351
    SOURCE_SUBDIR openrts-sources-only)
FetchContent_MakeAvailable(mikktspace)
add_library(openrts_mikktspace STATIC "${mikktspace_SOURCE_DIR}/mikktspace.c")
target_include_directories(openrts_mikktspace SYSTEM PUBLIC "${mikktspace_SOURCE_DIR}")
if(MSVC)
    target_compile_options(openrts_mikktspace PRIVATE /W0)
else()
    target_compile_options(openrts_mikktspace PRIVATE -w)
endif()

# cgltf (MIT): the glTF 2.0 importer's reader (docs/editor.md 3.1,
# assets/gltf_import.hpp). Header only.
FetchContent_Declare(cgltf
    GIT_REPOSITORY https://github.com/jkuhlmann/cgltf.git
    GIT_TAG v1.15
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR openrts-sources-only)
FetchContent_MakeAvailable(cgltf)
add_library(openrts_cgltf INTERFACE)
target_include_directories(openrts_cgltf SYSTEM INTERFACE "${cgltf_SOURCE_DIR}")

# ufbx (MIT, third_party/ufbx/LICENSE): the FBX importer's reader
# (assets/model_import.hpp). Its two files as they are in the tag v0.25.0 of
# https://github.com/ufbx/ufbx (the archive's SHA256:
# 1520332d3d01cdcaf1b2a6856d619084ac23cc9bde2dfbc9871e1665d9622775); what
# openRTS does not use of it left out by its own switches.
add_library(openrts_ufbx STATIC third_party/ufbx/ufbx.c)
target_include_directories(openrts_ufbx SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ufbx")
target_compile_definitions(openrts_ufbx PRIVATE UFBX_NO_STDIO UFBX_NO_FORMAT_OBJ UFBX_NO_GEOMETRY_CACHE
    UFBX_NO_SUBDIVISION UFBX_NO_TESSELLATION UFBX_NO_INDEX_GENERATION)
if(MSVC)
    target_compile_options(openrts_ufbx PRIVATE /W0)
else()
    target_compile_options(openrts_ufbx PRIVATE -w)
endif()

# stb_image (public domain / MIT): JPEG images (glTF's textures and any
# .jpg texture); PNG, BMP and TGA keep openRTS's own readers. Header only.
FetchContent_Declare(stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG 6b5799bae8a1fe3792691ef4b72ae26434c3e799
    SOURCE_SUBDIR openrts-sources-only)
FetchContent_MakeAvailable(stb)
add_library(openrts_stb INTERFACE)
target_include_directories(openrts_stb SYSTEM INTERFACE "${stb_SOURCE_DIR}")

# xxHash (BSD 2-clause): the keys of built and cached assets (xxh3-128) and
# the .orc containers' section checksums (xxh64), core/hash.hpp. Header only.
FetchContent_Declare(xxhash
    GIT_REPOSITORY https://github.com/Cyan4973/xxHash.git
    GIT_TAG v0.8.3
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR openrts-sources-only)
FetchContent_MakeAvailable(xxhash)
set(OPENRTS_XXHASH_INCLUDE_DIR "${xxhash_SOURCE_DIR}")

# Luau (MIT): the scripting language of openRTS's own modules (a brake
# distributor now; train plugins later, docs/scripting.md). Its VM and
# compiler only.
set(LUAU_BUILD_CLI OFF CACHE BOOL "" FORCE)
set(LUAU_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(LUAU_BUILD_WEB OFF CACHE BOOL "" FORCE)
FetchContent_Declare(luau
    GIT_REPOSITORY https://github.com/luau-lang/luau.git
    GIT_TAG 0.740
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(luau)
# Only what openrts_script links is built.
foreach(unused Luau.Analysis Luau.Config Luau.Require Luau.CLI.lib Luau.Inliner isocline osthreads)
    if(TARGET ${unused})
        set_target_properties(${unused} PROPERTIES EXCLUDE_FROM_ALL TRUE)
    endif()
endforeach()

function(openrts_configure_target target)
    target_compile_features(${target} PUBLIC cxx_std_20)
    target_include_directories(${target} PUBLIC "${PROJECT_SOURCE_DIR}/include")

    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

# The openRTS icon in a program (resources/openrts.ico): Explorer's, and its
# windows' through GLFW.
function(openrts_add_icon target)
    if(WIN32)
        target_sources(${target} PRIVATE "${PROJECT_SOURCE_DIR}/resources/openrts.rc")
        if(MSVC)
            # resources/openrts.rc carries the manifest as resource 1 itself
            # (Common Controls 6); a link-generated one would duplicate it
            # (CVTRES CVT1100).
            target_link_options(${target} PRIVATE /MANIFEST:NO)
        endif()
    endif()
endfunction()

# An import library linked from the build tree: CMake writes paths inside
# the build directory relative to it in link commands and response files.
# link.exe reads response files in the system code page, so an absolute
# path through a non-ASCII folder (a Cyrillic user name) mangles long links
# (LNK1181). `out` receives the copy's path.
function(openrts_import_lib_in_build_tree out source)
    get_filename_component(file_name "${source}" NAME)
    set(local "${CMAKE_BINARY_DIR}/import_libs/${file_name}")
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/import_libs")
    configure_file("${source}" "${local}" COPYONLY)
    set(${out} "${local}" PARENT_SCOPE)
endfunction()

# The win81 flavor carries its runtime: VC 14.44 and the UCRT go beside every
# program, so a clean Windows 7/8.1 needs neither a redistributable installer
# nor KB2999226. The DLLs come from the toolchain and the Windows SDK.
set(OPENRTS_WIN81_RUNTIME_DIRS "")
if(OPENRTS_WIN81 AND MSVC)
    set(_crt_dirs "")
    if(DEFINED ENV{VCToolsRedistDir})
        file(GLOB _crt_dirs "$ENV{VCToolsRedistDir}/x64/Microsoft.VC*.CRT")
    endif()
    if(NOT _crt_dirs AND DEFINED ENV{VCToolsInstallDir})
        get_filename_component(_vc_root "$ENV{VCToolsInstallDir}/../../.." ABSOLUTE)
        file(GLOB _crt_dirs "${_vc_root}/Redist/MSVC/*/x64/Microsoft.VC*.CRT")
    endif()
    if(NOT _crt_dirs AND CMAKE_CXX_COMPILER)
        # cl.exe: VC/Tools/MSVC/<ver>/bin/Hostx64/x64/cl.exe
        get_filename_component(_cl_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
        get_filename_component(_vc_root "${_cl_dir}/../../../../../.." ABSOLUTE)
        file(GLOB _crt_dirs "${_vc_root}/Redist/MSVC/*/x64/Microsoft.VC*.CRT")
    endif()
    if(_crt_dirs AND MSVC_VERSION)
        math(EXPR _msvc_minor "${MSVC_VERSION} - 1900")
        set(_matching "")
        foreach(_dir IN LISTS _crt_dirs)
            if(_dir MATCHES "14\\.${_msvc_minor}\\.")
                list(APPEND _matching "${_dir}")
            endif()
        endforeach()
        if(_matching)
            set(_crt_dirs "${_matching}")
        endif()
    endif()
    if(_crt_dirs)
        list(SORT _crt_dirs)
        list(GET _crt_dirs -1 _crt_dir)
        list(APPEND OPENRTS_WIN81_RUNTIME_DIRS "${_crt_dir}")
    else()
        message(WARNING "win81: VC 14.44 redistributable DLLs not found (configure from a vcvars environment); "
            "the programs will need vcruntime140.dll/msvcp140.dll beside them.")
    endif()

    set(_ucrt_dir "")
    if(DEFINED ENV{UniversalCRTSdkDir})
        set(_ucrt_dir "$ENV{UniversalCRTSdkDir}/Redist/ucrt/DLLs/x64")
    endif()
    if(NOT EXISTS "${_ucrt_dir}" AND DEFINED ENV{WindowsSdkDir})
        set(_ucrt_dir "$ENV{WindowsSdkDir}/Redist/ucrt/DLLs/x64")
    endif()
    if(NOT EXISTS "${_ucrt_dir}")
        set(_ucrt_dir "C:/Program Files (x86)/Windows Kits/10/Redist/ucrt/DLLs/x64")
    endif()
    if(EXISTS "${_ucrt_dir}")
        list(APPEND OPENRTS_WIN81_RUNTIME_DIRS "${_ucrt_dir}")
    else()
        message(WARNING "win81: UCRT redistributable DLLs not found; Windows 7/8.1 will need KB2999226.")
    endif()
endif()
function(openrts_copy_win81_runtime target)
    if(NOT OPENRTS_WIN81 OR NOT MSVC)
        return()
    endif()
    foreach(runtime_dir IN LISTS OPENRTS_WIN81_RUNTIME_DIRS)
        file(GLOB runtime_dlls "${runtime_dir}/*.dll")
        if(runtime_dlls)
            add_custom_command(TARGET ${target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${runtime_dlls} "$<TARGET_FILE_DIR:${target}>"
                COMMENT "Copying the win81 runtime beside ${target}")
        endif()
    endforeach()
endfunction()

# openrts-dllhost32.exe: legacy RTS locomotive DLLs are 32-bit, so they run
# in a separate Win32 process (docs/train-dll.md); openrts-dllhost64.exe
# runs 64-bit builds of them. Built as an external
# project for the Win32 platform and copied next to the programs that use it.
# With a Visual Studio generator it is the same one; with another (Ninja, as
# CI builds for its compiler cache) the newest Visual Studio's, or
# OPENRTS_DLLHOST_GENERATOR. Its output keeps the configuration's folder
# (<bin32>/<config>/) either way.
set(OPENRTS_DLLHOST_GENERATOR "" CACHE STRING "Visual Studio generator for openrts-dllhost32 when the build's is not one (empty: the newest installed)")
set(openrts_dllhost_generator "")
if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    if(CMAKE_GENERATOR MATCHES "Visual Studio")
        set(openrts_dllhost_generator "${CMAKE_GENERATOR}")
    elseif(OPENRTS_DLLHOST_GENERATOR)
        set(openrts_dllhost_generator "${OPENRTS_DLLHOST_GENERATOR}")
    else()
        set(vswhere "$ENV{ProgramFiles\(x86\)}/Microsoft Visual Studio/Installer/vswhere.exe")
        if(EXISTS "${vswhere}")
            execute_process(COMMAND "${vswhere}" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64
                                    -property installationVersion
                            OUTPUT_VARIABLE vs_version OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
            if(vs_version MATCHES "^18\\.")
                set(openrts_dllhost_generator "Visual Studio 18 2026")
            elseif(vs_version MATCHES "^17\\.")
                set(openrts_dllhost_generator "Visual Studio 17 2022")
            endif()
        endif()
        if(NOT openrts_dllhost_generator)
            message(WARNING "openrts-dllhost32: no Visual Studio generator found (OPENRTS_DLLHOST_GENERATOR); the 32-bit DLL host is not built")
        endif()
    endif()
endif()
if(openrts_dllhost_generator)
    include(ExternalProject)
    set(OPENRTS_DLLHOST_DIR "${CMAKE_BINARY_DIR}/bin32")
    ExternalProject_Add(openrts_dllhost32
        SOURCE_DIR "${PROJECT_SOURCE_DIR}/dllhost"
        BINARY_DIR "${CMAKE_BINARY_DIR}/dllhost32"
        CMAKE_GENERATOR "${openrts_dllhost_generator}"
        CMAKE_GENERATOR_PLATFORM Win32
        CMAKE_ARGS "-DOPENRTS_DLLHOST_OUTPUT=${OPENRTS_DLLHOST_DIR}" "-DOPENRTS_SOURCE_ROOT=${PROJECT_SOURCE_DIR}"
        BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --config $<CONFIG>
        INSTALL_COMMAND ""
        BUILD_ALWAYS TRUE)
    # openrts-dllhost64.exe: the same host for 64-bit builds of those DLLs
    # (name_64.dll), with the same generator for the x64 platform.
    set(OPENRTS_DLLHOST64_DIR "${CMAKE_BINARY_DIR}/bin64")
    ExternalProject_Add(openrts_dllhost64
        SOURCE_DIR "${PROJECT_SOURCE_DIR}/dllhost"
        BINARY_DIR "${CMAKE_BINARY_DIR}/dllhost64"
        CMAKE_GENERATOR "${openrts_dllhost_generator}"
        CMAKE_GENERATOR_PLATFORM x64
        CMAKE_ARGS "-DOPENRTS_DLLHOST_OUTPUT=${OPENRTS_DLLHOST64_DIR}" "-DOPENRTS_SOURCE_ROOT=${PROJECT_SOURCE_DIR}"
        BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --config $<CONFIG>
        INSTALL_COMMAND ""
        BUILD_ALWAYS TRUE)
    function(openrts_copy_dllhost target)
        add_dependencies(${target} openrts_dllhost32 openrts_dllhost64)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${OPENRTS_DLLHOST_DIR}/$<CONFIG>/openrts-dllhost32.exe" "$<TARGET_FILE_DIR:${target}>"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${OPENRTS_DLLHOST64_DIR}/$<CONFIG>/openrts-dllhost64.exe" "$<TARGET_FILE_DIR:${target}>")
    endfunction()
else()
    function(openrts_copy_dllhost target)
    endfunction()
endif()

# The 32-bit DLL host inside the 64-bit program too: one file to ship, the
# host extracted from resource 101 on the first train with legacy DLLs.
function(openrts_embed_dllhost target)
    if(WIN32 AND TARGET openrts_dllhost32)
        set(dllhost_rc "${CMAKE_BINARY_DIR}/${target}_dllhost.rc")
        # Relative to the build tree: rc.exe does not take the Cyrillic (or
        # otherwise non-ASCII) characters a user profile path may hold.
        file(RELATIVE_PATH dllhost_rc_path "${CMAKE_BINARY_DIR}" "${OPENRTS_DLLHOST_DIR}")
        file(GENERATE OUTPUT "${dllhost_rc}"
             CONTENT "101 RCDATA \"${dllhost_rc_path}/$<CONFIG>/openrts-dllhost32.exe\"\n")
        target_sources(${target} PRIVATE "${dllhost_rc}")
        add_dependencies(${target} openrts_dllhost32)
        # The resource's bytes come from the host built above: a change of the
        # host's layout or code rebuilds the program's resource too, not just
        # its CMake graph.
        set_source_files_properties("${dllhost_rc}" PROPERTIES OBJECT_DEPENDS
            "${PROJECT_SOURCE_DIR}/include/openrts/dllhost/protocol.hpp;${PROJECT_SOURCE_DIR}/dllhost/src/host.cpp;${PROJECT_SOURCE_DIR}/dllhost/src/main.cpp")
    endif()
endfunction()

# The Tracy profiler's client, optional (docs/profiling.md): the zones of
# include/openrts/core/profile.hpp. Off, they compile to nothing. On demand
# (nothing kept until the Tracy program connects) and on localhost only.
add_library(openrts_profile INTERFACE)
if(OPENRTS_ENABLE_TRACY)
    FetchContent_Declare(tracy
        GIT_REPOSITORY https://github.com/wolfpld/tracy.git
        GIT_TAG v0.14.1
        GIT_SHALLOW TRUE)
    set(TRACY_ENABLE ON CACHE BOOL "" FORCE)
    set(TRACY_ON_DEMAND ON CACHE BOOL "" FORCE)
    set(TRACY_ONLY_LOCALHOST ON CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(tracy)
    # Its headers as system ones: our warnings are not theirs.
    get_target_property(OPENRTS_TRACY_INCLUDES TracyClient INTERFACE_INCLUDE_DIRECTORIES)
    set_target_properties(TracyClient PROPERTIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${OPENRTS_TRACY_INCLUDES}")
    target_link_libraries(openrts_profile INTERFACE TracyClient)
    target_compile_definitions(openrts_profile INTERFACE OPENRTS_TRACY=1)
    message(STATUS "openRTS: Tracy profiler client v0.14.1 built in (connect Tracy 0.14.1)")
endif()

add_subdirectory(core)
add_subdirectory(reflect)
add_subdirectory(scene)
# The editor's MCP server (docs/editor.md): JSON-RPC over HTTP, no ImGui.
add_subdirectory(mcp)
# The interface's text in its languages (tr, trf: ui/src/text*.cpp) without
# ImGui: the server's messages and log use it too, with or without its window.
add_library(openrts_text STATIC ui/src/text.cpp ui/src/text_editor.cpp ui/src/text_consist.cpp ui/src/text_fill.cpp ui/src/text_server.cpp ui/src/text_console.cpp ui/src/text_log_train.cpp
    ui/src/text_log_net.cpp ui/src/text_log_window.cpp ui/src/text_log_scene.cpp ui/src/text_fields.cpp ui/src/text_air.cpp
    ui/src/text_dispatch.cpp ui/src/text_dispatch_dsp.cpp ui/src/text_dispatch_queue.cpp ui/src/text_dispatch_auto.cpp ui/src/text_hump.cpp
    ui/src/text_dispatch_author.cpp ui/src/text_dispatch_line.cpp ui/src/text_dispatch_graph.cpp ui/src/text_benchmark.cpp
    ui/src/text_menu.cpp ui/src/text_mods.cpp ui/src/text_signalling.cpp ui/src/text_diagram.cpp ui/src/text_tape.cpp ui/src/text_desk.cpp ui/src/text_timetables.cpp
    ui/src/text_sky.cpp ui/src/text_look.cpp ui/src/text_import.cpp ui/src/text_cargo.cpp ui/src/text_spawn.cpp ui/src/cargo_text.cpp ui/src/text_train_paths.cpp ui/src/text_catenary.cpp ui/src/text_roads.cpp ui/src/text_platforms.cpp ui/src/text_fences.cpp ui/src/text_signal_values.cpp ui/src/text_signal_cases.cpp ui/src/text_signalling_file.cpp ui/src/text_signalling_editor.cpp ui/src/text_anim.cpp ui/src/text_graph.cpp)
openrts_configure_target(openrts_text)
target_link_libraries(openrts_text PUBLIC openrts_core)
add_subdirectory(script)
add_subdirectory(graph)
add_subdirectory(anim)
# Script mods and their Luau API (docs/mods-api.md).
add_subdirectory(mods)
add_subdirectory(formats)
# The track's model (docs/editor.md, stage 4).
add_subdirectory(track)
add_subdirectory(assets)
add_subdirectory(project)
# Trainz CDP/content import (CDP readers, IM and GND).
add_subdirectory(trainz)
add_subdirectory(renderer)
add_subdirectory(platform)
# The component pneumatics (docs/pneumatics.md): no other openRTS library.
add_subdirectory(pneumatics)
add_subdirectory(simulation)
# The speed recorder's tapes read back (docs/tape.md): their brake journal,
# profile, analysis and table (openrts_tape); their paper drawn with ImGui
# (openrts_tape_ui: the game's Ctrl+F9 window and openrts-tape.exe).
add_subdirectory(tape)
add_subdirectory(trainplugin)
add_subdirectory(sdk)
add_subdirectory(audio)
add_subdirectory(compat)
add_subdirectory(net)
# Train timetables (docs/timetables.md): no interlocking, no simulation, no ImGui.
add_subdirectory(timetables)
# The ЕТСНГ cargo classifier (docs/cargo.md): no RTS file, no network, no ImGui.
add_subdirectory(etsng)
# The interlocking (docs/native-signalling-implementation.md): no ImGui.
add_subdirectory(signalling)
# The route's industries and the cars' destinations (docs/cargo.md): no ImGui, no network.
add_subdirectory(industry)
add_subdirectory(server)

if(OPENRTS_BUILD_VIEWER)
    if(OPENRTS_ENABLE_GLFW)
        FetchContent_Declare(glfw
            GIT_REPOSITORY https://github.com/glfw/glfw.git
            GIT_TAG 3.4
            GIT_SHALLOW TRUE)
        set(GLFW_BUILD_DOCS OFF CACHE BOOL "Disable GLFW docs" FORCE)
        set(GLFW_BUILD_TESTS OFF CACHE BOOL "Disable GLFW tests" FORCE)
        set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "Disable GLFW examples" FORCE)
        set(GLFW_INSTALL OFF CACHE BOOL "Disable GLFW install rules" FORCE)
        FetchContent_MakeAvailable(glfw)
    endif()
    if(OPENRTS_ENABLE_GLFW AND OPENRTS_ENABLE_WGPU)
        FetchContent_Declare(imgui
            GIT_REPOSITORY https://github.com/ocornut/imgui.git
            GIT_TAG v1.91.9b-docking
            GIT_SHALLOW TRUE)
        FetchContent_MakeAvailable(imgui)
        # ImGui split by what draws it (docs/native-signalling-implementation.md,
        # "A program of its own"): openrts_imgui is ImGui and its GLFW side,
        # no renderer (ui/, trackmap/, diagram/, dispatch/ link only it);
        # openrts_imgui_wgpu draws it with WebGPU (the game, the server's
        # window, the editor); openrts_imgui_gl with OpenGL (openrts-arm,
        # which never loads wgpu_native.dll).
        add_library(openrts_imgui STATIC
            "${imgui_SOURCE_DIR}/imgui.cpp"
            "${imgui_SOURCE_DIR}/imgui_draw.cpp"
            "${imgui_SOURCE_DIR}/imgui_tables.cpp"
            "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
            "${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp")
        # Its GLFW side sets the window's mouse passthrough every frame
        # (ui/src/imgui_glfw_calls.hpp).
        set(openrts_imgui_glfw_calls "${CMAKE_CURRENT_SOURCE_DIR}/ui/src/imgui_glfw_calls.hpp")
        if(MSVC)
            set(openrts_imgui_glfw_calls "/FI${openrts_imgui_glfw_calls}")
        else()
            set(openrts_imgui_glfw_calls "-include;${openrts_imgui_glfw_calls}")
        endif()
        set_source_files_properties("${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp"
            PROPERTIES COMPILE_OPTIONS "${openrts_imgui_glfw_calls}")
        target_compile_features(openrts_imgui PUBLIC cxx_std_20)
        target_include_directories(openrts_imgui SYSTEM PUBLIC
            "${imgui_SOURCE_DIR}"
            "${imgui_SOURCE_DIR}/backends")
        target_link_libraries(openrts_imgui PUBLIC glfw)
        add_library(openrts_imgui_wgpu STATIC "${imgui_SOURCE_DIR}/backends/imgui_impl_wgpu.cpp")
        target_include_directories(openrts_imgui_wgpu SYSTEM PUBLIC "${OPENRTS_WGPU_INCLUDE_DIR}")
        target_compile_definitions(openrts_imgui_wgpu PRIVATE IMGUI_IMPL_WEBGPU_BACKEND_WGPU=1)
        target_link_libraries(openrts_imgui_wgpu PUBLIC openrts_imgui openrts_wgpu_native)
        add_library(openrts_imgui_gl STATIC "${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp")
        target_link_libraries(openrts_imgui_gl PUBLIC openrts_imgui)
        if(WIN32)
            target_link_libraries(openrts_imgui_gl PUBLIC opengl32)
        else()
            find_package(OpenGL REQUIRED)
            target_link_libraries(openrts_imgui_gl PUBLIC OpenGL::GL)
        endif()
        # ImGuizmo (MIT): the inspector's lamp gizmo, rings to turn and
        # arrows to move (viewer/src/inspector_lamps.cpp).
        FetchContent_Declare(imguizmo
            GIT_REPOSITORY https://github.com/CedricGuillemet/ImGuizmo.git
            GIT_TAG 5b473bc30438dc128520b90b688745bca85c4a91
            SOURCE_SUBDIR openrts-no-cmake)
        FetchContent_MakeAvailable(imguizmo)
        target_sources(openrts_imgui PRIVATE "${imguizmo_SOURCE_DIR}/src/ImGuizmo.cpp")
        target_include_directories(openrts_imgui SYSTEM PUBLIC "${imguizmo_SOURCE_DIR}/src")
        # RmlUi (MIT) with FreeType (FTL, GPL v3 compatible): trains' displays
        # in their cabs and on their bodies, documents in RML and RCSS drawn
        # into textures (docs/train-displays.md).
        if(OPENRTS_ENABLE_RMLUI)
            set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
            set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
            set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
            set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
            set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
            set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)
            FetchContent_Declare(freetype
                GIT_REPOSITORY https://github.com/freetype/freetype.git
                GIT_TAG VER-2-14-3
                GIT_SHALLOW TRUE)
            FetchContent_MakeAvailable(freetype)
            if(NOT TARGET Freetype::Freetype)
                add_library(Freetype::Freetype ALIAS freetype)
            endif()
            set(FREETYPE_FOUND TRUE)
            set(FREETYPE_LIBRARIES freetype)
            set(FREETYPE_INCLUDE_DIRS "${freetype_SOURCE_DIR}/include")
            set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
            set(RMLUI_SAMPLES OFF CACHE BOOL "" FORCE)
            set(RMLUI_LUA_BINDINGS OFF CACHE BOOL "" FORCE)
            set(RMLUI_FONT_ENGINE "freetype" CACHE STRING "" FORCE)
            set(RMLUI_INSTALL_TARGETS_DIR "" CACHE STRING "" FORCE)
            FetchContent_Declare(rmlui
                GIT_REPOSITORY https://github.com/mikke89/RmlUi.git
                GIT_TAG 6.3
                GIT_SHALLOW TRUE)
            FetchContent_MakeAvailable(rmlui)
        endif()
        add_subdirectory(ui)
        # The script mods' panel (ImGui, include/openrts/mods/panel.hpp):
        # the game's "Scripts (mods)" window and the server window's «Моды» tab.
        add_library(openrts_mods_ui STATIC "${CMAKE_CURRENT_SOURCE_DIR}/mods/src/panel.cpp")
        openrts_configure_target(openrts_mods_ui)
        target_link_libraries(openrts_mods_ui PUBLIC openrts_mods openrts_ui)
        add_subdirectory(trackmap)
        # The station diagram (layout and its drawing) and the consoles'
        # windows (docs/native-signalling-implementation.md, "Modules"), with
        # the АРМ program hosting them; for now its mock-ups (--demo), screens
        # of the plan drawn by the real windows.
        add_subdirectory(diagram)
        # The АРМ's simulator: the interlocking on a line of diagram layouts.
        add_subdirectory(signalling/sim)
        # A real route as such a line: its stations' diagrams and the interlocking's
        # infrastructure built from the route's track.
        add_subdirectory(signalling/route)
        # The server keeps such a line for the dispatchers' consoles
        # (server/src/signalling_host.cpp, --signalling-line); a build
        # without the diagrams has none.
        target_sources(openrts_server PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/server/src/signalling_host.cpp")
        target_link_libraries(openrts_server PRIVATE openrts_signalling_sim)
        # And the interlocking on its own route (--signalling-route,
        # server/src/signalling_route_host.cpp).
        target_sources(openrts_server PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/server/src/signalling_route_host.cpp"
                                              "${CMAKE_CURRENT_SOURCE_DIR}/server/src/signalling_compare.cpp"
                                              "${CMAKE_CURRENT_SOURCE_DIR}/server/src/signalling_history.cpp"
                                              "${CMAKE_CURRENT_SOURCE_DIR}/server/src/signalling_cases.cpp"
                                              "${CMAKE_CURRENT_SOURCE_DIR}/server/src/train_sheets.cpp")
        # What a signal shows as the lamps of the map's own masts: the server's zones, and the map editor's signals
        # tried out (editor/src/signalling_check.cpp).
        add_library(openrts_signalling_lights STATIC "${CMAKE_CURRENT_SOURCE_DIR}/server/src/signalling_masts.cpp"
                                                     "${CMAKE_CURRENT_SOURCE_DIR}/server/src/signalling_lights.cpp")
        openrts_configure_target(openrts_signalling_lights)
        target_include_directories(openrts_signalling_lights PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/server/src")
        target_link_libraries(openrts_signalling_lights PUBLIC openrts_signalling_route openrts_signalling openrts_simulation openrts_formats openrts_core
                                                        PRIVATE openrts_text)
        target_link_libraries(openrts_server PRIVATE openrts_signalling_lights openrts_signalling_route openrts_etsng)
        target_compile_definitions(openrts_server PRIVATE OPENRTS_SERVER_SIGNALLING=1)
        add_subdirectory(dispatch)
        add_subdirectory(arm)
        # The map editor's shell (docs/editor.md, stage 1).
        add_subdirectory(editor)
        # The server's window (server/src/server_window.cpp: its start form and
        # its map console); without it the server runs at the console. The
        # WebGPU DLL is loaded only when the window opens (--no-window runs
        # without it).
        if(TARGET openrts_server_app)
            target_sources(openrts_server_app PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/server/src/server_window.cpp")
            target_link_libraries(openrts_server_app PRIVATE openrts_imgui_wgpu openrts_ui openrts_trackmap openrts_renderer openrts_mods_ui openrts_tape_ui)
            target_compile_definitions(openrts_server_app PRIVATE OPENRTS_SERVER_WINDOW=1)
            if(MSVC)
                target_link_options(openrts_server_app PRIVATE /DELAYLOAD:wgpu_native.dll)
                target_link_libraries(openrts_server_app PRIVATE delayimp)
            endif()
        endif()
    endif()
    add_subdirectory(viewer)
endif()

if(OPENRTS_BUILD_GAME)
    add_subdirectory(game)
endif()

if(OPENRTS_BUILD_TOOLS)
    add_subdirectory(tools)
endif()

if(BUILD_TESTING AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
    # The tests are local work and are not tracked in the repository.
    add_subdirectory(tests)
endif()

# openRTS's own packs (docs/vfs.md, "openRTS's own packs"): packs/thunder,
# packs/stock (the stock rules in Luau, docs/scripting.md), packs/snow (the
# bodies' snow masks in MATERIALS, docs/pbr-materials.md), packs/rails (the
# track's PBR materials in MATERIALS), packs/cargo (openRTS's own cargo
# kinds and their textures, docs/cargo.md), packs/people (openRTS's own
# figures of people, docs/passengers.md), packs/ek (routes' ЭК
# corrections in GLOBAL/OPENRTS/EK, docs/brakes-dll-replacement.md) and
# packs/signalling (the interlocking's corrections of routes in
# GLOBAL/OPENRTS/SIGNALLING, docs/native-signalling-implementation.md)
# packed by openrts-pack into PACKS beside the game, the viewer and the
# server (the launcher starts build/server/<config>/openrts-server.exe, which
# runs the trains: without the stock rules a multiple unit's compressor was a
# locomotive's), on every build (a second).
if(OPENRTS_BUILD_TOOLS AND TARGET openrts_pack)
    set(openrts_pack_targets "")
    foreach(program openrts_game openrts_viewer openrts_server_app)
        if(TARGET ${program})
            list(APPEND openrts_pack_targets ${program})
        endif()
    endforeach()
    set(openrts_pack_commands "")
    foreach(program ${openrts_pack_targets})
        list(APPEND openrts_pack_commands
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${program}>/PACKS"
            COMMAND $<TARGET_FILE:openrts_pack> pack "${CMAKE_SOURCE_DIR}/packs/thunder" --as SOUND/OPENRTS/THUNDER
                    -o "$<TARGET_FILE_DIR:${program}>/PACKS/openrts-thunder.zip" --method deflate --name openrts-thunder
                    --kind global
            COMMAND $<TARGET_FILE:openrts_pack> pack "${CMAKE_SOURCE_DIR}/packs/stock" --as TRAINS/OPENRTS/STOCK
                    -o "$<TARGET_FILE_DIR:${program}>/PACKS/openrts-stock.zip" --method deflate --name openrts-stock
                    --kind trains
            COMMAND $<TARGET_FILE:openrts_pack> pack "${CMAKE_SOURCE_DIR}/packs/snow" --as MATERIALS
                    -o "$<TARGET_FILE_DIR:${program}>/PACKS/openrts-snow.zip" --method deflate --name openrts-snow
                    --kind trains
            COMMAND $<TARGET_FILE:openrts_pack> pack "${CMAKE_SOURCE_DIR}/packs/rails" --as MATERIALS
                    -o "$<TARGET_FILE_DIR:${program}>/PACKS/openrts-rails.zip" --method deflate --name openrts-rails
                    --kind global
            COMMAND $<TARGET_FILE:openrts_pack> pack "${CMAKE_SOURCE_DIR}/packs/cargo"
                    -o "$<TARGET_FILE_DIR:${program}>/PACKS/openrts-cargo.zip" --method deflate --name openrts-cargo
                    --kind global
            COMMAND $<TARGET_FILE:openrts_pack> pack "${CMAKE_SOURCE_DIR}/packs/people" --as GLOBAL/OPENRTS/PEOPLE
                    -o "$<TARGET_FILE_DIR:${program}>/PACKS/openrts-people.zip" --method deflate --name openrts-people
                    --kind global
            COMMAND $<TARGET_FILE:openrts_pack> pack "${CMAKE_SOURCE_DIR}/packs/ek" --as GLOBAL/OPENRTS/EK
                    -o "$<TARGET_FILE_DIR:${program}>/PACKS/openrts-ek.zip" --method deflate --name openrts-ek
                    --kind global)
    endforeach()
    # The consoles' trainer lays out a route itself: beside the АРМ only that one.
    if(TARGET openrts_arm)
        list(APPEND openrts_pack_targets openrts_arm)
    endif()
    foreach(program ${openrts_pack_targets})
        list(APPEND openrts_pack_commands
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${program}>/PACKS"
            COMMAND $<TARGET_FILE:openrts_pack> pack "${CMAKE_SOURCE_DIR}/packs/signalling" --as GLOBAL/OPENRTS/SIGNALLING
                    -o "$<TARGET_FILE_DIR:${program}>/PACKS/openrts-signalling.zip" --method deflate --name openrts-signalling
                    --kind global)
    endforeach()
    if(openrts_pack_commands)
        add_custom_target(openrts_own_packs ALL ${openrts_pack_commands} VERBATIM)
        add_dependencies(openrts_own_packs openrts_pack ${openrts_pack_targets})
    endif()
endif()
