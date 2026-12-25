# openrts-dllhost32 / openrts-dllhost64: the process that runs legacy RTS
# locomotive DLLs (docs/train-dll.md). A separate project because the 32-bit
# one must be built for Win32 while openRTS is x64; the top-level
# CMakeLists builds it as an external project for each platform (Win32:
# the DLLs RTS has; x64: 64-bit builds of them) and copies both next to the
# game.
cmake_minimum_required(VERSION 3.24)
project(openrts_dllhost LANGUAGES CXX)

if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    set(host openrts-dllhost32)
    set(fake_loco openrts_fake_loco)
elseif(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(host openrts-dllhost64)
    set(fake_loco openrts_fake_loco64)
else()
    message(FATAL_ERROR "openrts-dllhost: configure for Win32 (-A Win32) or x64 (-A x64)")
endif()

set(OPENRTS_SOURCE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." CACHE PATH "openRTS source root")
set(OPENRTS_DLLHOST_OUTPUT "" CACHE PATH "Where the executable goes")

# power_throttling.cpp: Windows' power throttling off (needs nothing of
# openRTS but its header).
add_executable(${host}
    src/main.cpp
    src/host.cpp
    src/host_keys.cpp
    src/exports.cpp
    "${OPENRTS_SOURCE_ROOT}/platform/src/power_throttling.cpp")
target_compile_features(${host} PRIVATE cxx_std_20)
target_include_directories(${host} PRIVATE "${OPENRTS_SOURCE_ROOT}/include")
target_compile_definitions(${host} PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
# Static runtime: no x86 Visual C++ Redistributable needed next to the x64
# one (and the x64 host as the 32-bit one).
set_property(TARGET ${host} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(MSVC)
    # /EHa: structured exceptions from DLL code unwind through the host.
    target_compile_options(${host} PRIVATE /W4 /permissive- /utf-8 /EHa)
    # An executable exporting functions: CMake passes .def files only for
    # libraries, so give it to the linker directly.
    target_link_options(${host} PRIVATE "/DEF:${CMAKE_CURRENT_SOURCE_DIR}/src/exports.def")
    set_property(TARGET ${host} APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/exports.def")
endif()
if(OPENRTS_DLLHOST_OUTPUT)
    set_target_properties(${host} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${OPENRTS_DLLHOST_OUTPUT}"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${OPENRTS_DLLHOST_OUTPUT}/Debug"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${OPENRTS_DLLHOST_OUTPUT}/Release"
        RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${OPENRTS_DLLHOST_OUTPUT}/RelWithDebInfo"
        RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${OPENRTS_DLLHOST_OUTPUT}/MinSizeRel")
endif()

# A locomotive DLL with the RTS ABI for testing the host without RTS content
# (tests/dllhost_test.cpp).
add_library(${fake_loco} SHARED test/fake_loco.cpp test/fake_loco.def)
target_compile_features(${fake_loco} PRIVATE cxx_std_20)
target_link_libraries(${fake_loco} PRIVATE shell32)
target_compile_definitions(${fake_loco} PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
set_property(TARGET ${fake_loco} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(MSVC)
    target_compile_options(${fake_loco} PRIVATE /W4 /permissive- /utf-8)
endif()
if(OPENRTS_DLLHOST_OUTPUT)
    set_target_properties(${fake_loco} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${OPENRTS_DLLHOST_OUTPUT}/Debug"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${OPENRTS_DLLHOST_OUTPUT}/Release"
        RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${OPENRTS_DLLHOST_OUTPUT}/RelWithDebInfo"
        RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${OPENRTS_DLLHOST_OUTPUT}/MinSizeRel")
endif()
