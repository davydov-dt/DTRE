add_library(openrts_assets STATIC
    src/assets.cpp
    src/block_export.cpp
    src/block_model.cpp
    src/car_model.cpp
    src/carried_images.cpp
    src/container.cpp
    src/content_resolver.cpp
    src/fbx_import.cpp
    src/gltf_import.cpp
    src/height_field.cpp
    src/material_preview.cpp
    src/mirror_faces.cpp
    src/thumbnail.cpp
    src/side_picture.cpp
    src/model.cpp
    src/model_builder.cpp
    src/model_import.cpp
    src/model_loader.cpp
    src/msts_shape_import.cpp
    src/obj_import.cpp
    src/rigged_model.cpp
    src/route_content.cpp
    src/route_pickups.cpp
    src/store_heap.cpp
    src/scatter.cpp
    src/tail_disc.cpp
    src/terrain_holes.cpp
    src/terrain_tile.cpp
    src/world_scene.cpp
    src/texture.cpp)
openrts_configure_target(openrts_assets)
target_link_libraries(openrts_assets PUBLIC openrts_anim openrts_core openrts_formats openrts_scene openrts_track)
target_link_libraries(openrts_assets PRIVATE openrts_cgltf openrts_ufbx)
