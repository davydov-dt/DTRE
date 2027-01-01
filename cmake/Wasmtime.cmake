# Wasmtime C API (Apache-2.0 with LLVM exception) for WebAssembly train
# plugins (docs/wasm-plugins.md).
#
# OPENRTS_WASMTIME_ROOT can point to an extracted wasmtime-*-c-api archive
# (include/ and lib/). When empty the matching release archive is fetched into
# the build's _deps folder. The runtime is one shared library beside the
# programs that link openrts_trainplugin (openrts_copy_wasmtime).

set(OPENRTS_WASMTIME_ROOT "" CACHE PATH "Root of an extracted Wasmtime C API (include/, lib/)")
set(OPENRTS_WASMTIME_VERSION "52.0.0" CACHE STRING "Wasmtime release to fetch")

if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(_wasmtime_asset "wasmtime-v${OPENRTS_WASMTIME_VERSION}-x86_64-windows-c-api.zip")
    set(_wasmtime_hash "3a23e93b09616a6279ca1ccbc5c1b9b5938d6d08b082a3724aeda12d9cb2b8fb")
elseif(APPLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
    set(_wasmtime_asset "wasmtime-v${OPENRTS_WASMTIME_VERSION}-aarch64-macos-c-api.tar.xz")
    set(_wasmtime_hash "")
elseif(APPLE)
    set(_wasmtime_asset "wasmtime-v${OPENRTS_WASMTIME_VERSION}-x86_64-macos-c-api.tar.xz")
    set(_wasmtime_hash "")
elseif(CMAKE_SIZEOF_VOID_P EQUAL 8 AND CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    set(_wasmtime_asset "wasmtime-v${OPENRTS_WASMTIME_VERSION}-aarch64-linux-c-api.tar.xz")
    set(_wasmtime_hash "")
else()
    set(_wasmtime_asset "wasmtime-v${OPENRTS_WASMTIME_VERSION}-x86_64-linux-c-api.tar.xz")
    set(_wasmtime_hash "")
endif()

set(_wasmtime_root "${OPENRTS_WASMTIME_ROOT}")
if(NOT _wasmtime_root)
    include(FetchContent)
    set(_wasmtime_url
        "https://github.com/bytecodealliance/wasmtime/releases/download/v${OPENRTS_WASMTIME_VERSION}/${_wasmtime_asset}")
    if(_wasmtime_hash)
        FetchContent_Declare(openrts_wasmtime_c_api
            URL "${_wasmtime_url}"
            URL_HASH SHA256=${_wasmtime_hash}
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    else()
        FetchContent_Declare(openrts_wasmtime_c_api
            URL "${_wasmtime_url}"
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    endif()
    FetchContent_MakeAvailable(openrts_wasmtime_c_api)
    file(GLOB_RECURSE _wasmtime_headers "${openrts_wasmtime_c_api_SOURCE_DIR}/*/include/wasmtime.h"
         "${openrts_wasmtime_c_api_SOURCE_DIR}/include/wasmtime.h")
    list(LENGTH _wasmtime_headers _wasmtime_header_count)
    if(_wasmtime_header_count GREATER 0)
        list(GET _wasmtime_headers 0 _wasmtime_header)
        get_filename_component(_wasmtime_include "${_wasmtime_header}" DIRECTORY)
        get_filename_component(_wasmtime_root "${_wasmtime_include}" DIRECTORY)
    endif()
endif()

if(NOT EXISTS "${_wasmtime_root}/include/wasmtime.h")
    message(FATAL_ERROR "Wasmtime C API not found (OPENRTS_WASMTIME_ROOT='${OPENRTS_WASMTIME_ROOT}'); "
                        "set OPENRTS_WASMTIME_ROOT to an extracted wasmtime-*-c-api archive")
endif()

add_library(Wasmtime::wasmtime INTERFACE IMPORTED GLOBAL)
set_target_properties(Wasmtime::wasmtime PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${_wasmtime_root}/include")

if(WIN32)
    set(_wasmtime_dll "${_wasmtime_root}/lib/wasmtime.dll")
    if(MSVC)
        set(_wasmtime_implib "${_wasmtime_root}/lib/wasmtime.dll.lib")
    else()
        # MinGW links Microsoft's import library name as a plain object; use it
        # when present, else the DLL itself.
        set(_wasmtime_implib "${_wasmtime_root}/lib/wasmtime.dll.lib")
        if(NOT EXISTS "${_wasmtime_implib}")
            set(_wasmtime_implib "${_wasmtime_dll}")
        endif()
    endif()
    if(MSVC AND EXISTS "${_wasmtime_implib}")
        openrts_import_lib_in_build_tree(_wasmtime_implib_local "${_wasmtime_implib}")
        set(_wasmtime_implib "${_wasmtime_implib_local}")
    endif()
    add_library(openrts_wasmtime_runtime SHARED IMPORTED GLOBAL)
    set_target_properties(openrts_wasmtime_runtime PROPERTIES
        IMPORTED_LOCATION "${_wasmtime_dll}"
        IMPORTED_IMPLIB "${_wasmtime_implib}"
        INTERFACE_INCLUDE_DIRECTORIES "${_wasmtime_root}/include")
    set(OPENRTS_WASMTIME_DLL "${_wasmtime_dll}" CACHE INTERNAL "Wasmtime runtime DLL")
    set_property(TARGET Wasmtime::wasmtime PROPERTY INTERFACE_LINK_LIBRARIES openrts_wasmtime_runtime)
else()
    find_library(_wasmtime_library NAMES wasmtime PATHS "${_wasmtime_root}/lib" NO_DEFAULT_PATH REQUIRED)
    set_target_properties(Wasmtime::wasmtime PROPERTIES
        INTERFACE_LINK_LIBRARIES "${_wasmtime_library}")
endif()

# The Wasmtime runtime DLL beside a program that links openrts_trainplugin.
function(openrts_copy_wasmtime target)
    if(WIN32 AND OPENRTS_WASMTIME_DLL)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${OPENRTS_WASMTIME_DLL}" "$<TARGET_FILE_DIR:${target}>"
            COMMENT "Copying wasmtime.dll beside ${target}")
    endif()
endfunction()
