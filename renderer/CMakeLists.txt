add_library(openrts_renderer STATIC
    src/renderer.cpp
    src/gpu_pass_timer.cpp
    src/debug_lines.cpp
    src/occlusion_probe.cpp
    src/wide_lines.cpp
    src/glow_sprites.cpp
    src/weather_particles.cpp
    src/snow_air.cpp
    src/screen_quads.cpp
    src/side_mirrors.cpp
    src/side_mirror_view.cpp
    src/tone_map.cpp
    src/hdr_output.cpp
    src/fsr_upscaler.cpp
    src/frame_generator.cpp
    src/temporal_aa.cpp
    src/motion_vectors.cpp
    src/auto_exposure.cpp
    src/bc7.cpp
    src/bloom.cpp
    src/light_shafts.cpp
    src/lamp_air.cpp
    src/mist.cpp
    src/ground_mist.cpp
    src/wet_places.cpp
    src/lightning.cpp
    src/depth_export.cpp
    src/frustum.cpp
    src/sphere_cull.cpp
    src/model_assets.cpp
    src/model_materials.cpp
    src/night_glow.cpp
    src/transfer_shape.cpp
    src/car_box_shape.cpp
    src/cargo_shape.cpp
    src/dynamic_track_shape.cpp
    src/catenary_shape.cpp
    src/structure_shape.cpp
    src/structure_surfaces.cpp
    src/forest_shape.cpp
    src/person_shape.cpp
    src/forest_clearance.cpp
    src/grass_blockers.cpp
    src/scene_effects.cpp
    src/ray_scene.cpp
    src/renderer_capabilities.cpp
    src/opacity_micromap.cpp
    src/video_memory.cpp
    src/task_pool.cpp
    src/model_library.cpp
    src/model_lighting.cpp
    src/model_renderer.cpp
    src/rts_material.cpp
    src/rts_sky.cpp
    src/route_space.cpp
    src/route_streamer.cpp
    src/sky_renderer.cpp
    src/sky_light.cpp
    src/native_sky.cpp
    src/terrain_cdlod.cpp
    src/terrain_renderer.cpp
    src/terrain_grass.cpp
    src/thin_wires.cpp
    src/lamp_panes.cpp
    src/shader_code.cpp
    src/shader_loops.cpp)
openrts_configure_target(openrts_renderer)

# The WGSL under shaders/ built into the program (src/shader_code.hpp):
# remade when a file there changes, or one comes or goes (CONFIGURE_DEPENDS).
file(GLOB_RECURSE OPENRTS_SHADER_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.wgsl")
set(OPENRTS_SHADER_INC "${CMAKE_CURRENT_BINARY_DIR}/generated/shader_sources.inc")
add_custom_command(
    OUTPUT "${OPENRTS_SHADER_INC}"
    COMMAND "${CMAKE_COMMAND}" "-DSHADER_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/shaders" "-DOUTPUT=${OPENRTS_SHADER_INC}"
            -P "${PROJECT_SOURCE_DIR}/cmake/embed_shaders.cmake"
    DEPENDS ${OPENRTS_SHADER_FILES} "${PROJECT_SOURCE_DIR}/cmake/embed_shaders.cmake"
    COMMENT "Building the renderer's shaders in"
    VERBATIM)
target_sources(openrts_renderer PRIVATE "${OPENRTS_SHADER_INC}")
target_include_directories(openrts_renderer PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
# Public renderer headers expose formats types (ShapeModel, RoutePosition).
target_link_libraries(openrts_renderer PUBLIC openrts_core openrts_formats glm::glm)
target_link_libraries(openrts_renderer PUBLIC openrts_assets)
target_link_libraries(openrts_renderer PRIVATE openrts_mikktspace openrts_text)

if(OPENRTS_ENABLE_WGPU)
    if(NOT OPENRTS_WGPU_ROOT)
        message(FATAL_ERROR "OPENRTS_ENABLE_WGPU requires OPENRTS_WGPU_ROOT to name an extracted wgpu-native SDK.")
    endif()

    find_path(OPENRTS_WGPU_INCLUDE_DIR webgpu/webgpu.h
        PATHS "${OPENRTS_WGPU_ROOT}/include" NO_DEFAULT_PATH REQUIRED)
    if(WIN32)
        find_library(OPENRTS_WGPU_IMPLIB wgpu_native.dll.lib
            PATHS "${OPENRTS_WGPU_ROOT}/lib" NO_DEFAULT_PATH REQUIRED)
        find_file(OPENRTS_WGPU_RUNTIME wgpu_native.dll
            PATHS "${OPENRTS_WGPU_ROOT}/lib" NO_DEFAULT_PATH REQUIRED)
        set(openrts_wgpu_implib "${OPENRTS_WGPU_IMPLIB}")
        if(MSVC)
            openrts_import_lib_in_build_tree(openrts_wgpu_implib "${OPENRTS_WGPU_IMPLIB}")
        endif()
        add_library(openrts_wgpu_native SHARED IMPORTED GLOBAL)
        set_target_properties(openrts_wgpu_native PROPERTIES
            IMPORTED_IMPLIB "${openrts_wgpu_implib}"
            IMPORTED_LOCATION "${OPENRTS_WGPU_RUNTIME}")
    else()
        find_library(OPENRTS_WGPU_LIBRARY wgpu_native
            PATHS "${OPENRTS_WGPU_ROOT}/lib" NO_DEFAULT_PATH REQUIRED)
        add_library(openrts_wgpu_native SHARED IMPORTED GLOBAL)
        set_target_properties(openrts_wgpu_native PROPERTIES IMPORTED_LOCATION "${OPENRTS_WGPU_LIBRARY}")
    endif()

    target_sources(openrts_renderer PRIVATE src/wgpu_context.cpp src/wgpu_texture.cpp src/gpu_ledger.cpp src/gpu_work.cpp)
    target_include_directories(openrts_renderer PUBLIC "${OPENRTS_WGPU_INCLUDE_DIR}")
    # Who holds the video memory (gpu_ledger.hpp): every C++ source of the
    # renderer and of what is built on it makes and lets go of buffers and
    # textures through the ledger's wrappers.
    set(openrts_ledger_hooks "${PROJECT_SOURCE_DIR}/include/openrts/renderer/gpu_ledger_hooks.hpp")
    if(MSVC)
        target_compile_options(openrts_renderer PUBLIC "$<$<COMPILE_LANGUAGE:CXX>:/FI${openrts_ledger_hooks}>")
    else()
        target_compile_options(openrts_renderer PUBLIC "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${openrts_ledger_hooks}>")
    endif()
    target_compile_definitions(openrts_renderer PUBLIC OPENRTS_HAS_WGPU=1)
    target_link_libraries(openrts_renderer PUBLIC openrts_wgpu_native)
    # VR (docs/vr.md): with openRTS's wgpu-native (third_party/wgpu-native).
    # Not in the win81 program: no OpenXR loader import and no D3D11/DXGI
    # VR dependency on Windows 7/8.1.
    if(WIN32 AND NOT OPENRTS_WIN81)
        include("${PROJECT_SOURCE_DIR}/cmake/openxr.cmake")
        if(OPENRTS_HAS_XR)
            target_compile_definitions(openrts_renderer PUBLIC OPENRTS_HAS_XR=1)
        endif()
    else()
        set(OPENRTS_HAS_XR OFF CACHE INTERNAL "")
    endif()
    # Ray queries (ray-traced shadows): openRTS's wgpu-native from openrts.5 on.
    if(EXISTS "${OPENRTS_WGPU_INCLUDE_DIR}/webgpu/wgpu.h")
        file(STRINGS "${OPENRTS_WGPU_INCLUDE_DIR}/webgpu/wgpu.h" rq_api REGEX "wgpuDeviceCreateTlas")
        if(rq_api)
            target_compile_definitions(openrts_renderer PUBLIC OPENRTS_HAS_RAY_QUERY=1)
        endif()
        message(STATUS "openRTS ray queries: ${rq_api}")
    endif()
endif()

# Places the wgpu-native runtime next to an executable so it starts without a
# PATH setup; no-op unless the WebGPU backend is enabled on Windows.
function(openrts_copy_wgpu_runtime target)
    if(OPENRTS_ENABLE_WGPU AND WIN32)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:openrts_wgpu_native>" "$<TARGET_FILE_DIR:${target}>")
        # The OpenXR loader beside it, with VR.
        if(OPENRTS_HAS_XR)
            add_custom_command(TARGET ${target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${OPENRTS_OPENXR_LOADER_DLL}" "$<TARGET_FILE_DIR:${target}>")
        endif()
        # DXC beside it when given (renderer/src/wgpu_context.cpp takes it).
        if(OPENRTS_DXC_ROOT AND EXISTS "${OPENRTS_DXC_ROOT}/bin/x64/dxcompiler.dll")
            add_custom_command(TARGET ${target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${OPENRTS_DXC_ROOT}/bin/x64/dxcompiler.dll" "${OPENRTS_DXC_ROOT}/bin/x64/dxil.dll" "$<TARGET_FILE_DIR:${target}>")
        endif()
    endif()
endfunction()

# The video card's memory budget and use (video_memory.cpp: DXGI).
if(WIN32)
    target_link_libraries(openrts_renderer PRIVATE dxgi)
endif()
