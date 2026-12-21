add_library(openrts_assets STATIC
    src/assets.cpp
    src/container.cpp
    src/content_resolver.cpp
    src/gltf_import.cpp
    src/height_field.cpp
    src/thumbnail.cpp
    src/model.cpp
    src/model_loader.cpp
    src/msts_shape_import.cpp
    src/route_content.cpp
    src/terrain_holes.cpp
    src/terrain_tile.cpp
    src/world_scene.cpp
    src/texture.cpp)
openrts_configure_target(openrts_assets)
target_link_libraries(openrts_assets PUBLIC openrts_core openrts_formats openrts_scene openrts_track)
target_link_libraries(openrts_assets PRIVATE openrts_cgltf)
