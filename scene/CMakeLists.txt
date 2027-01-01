# Editor scenes (docs/scene.md; the editor's 2.1): objects, components, the
# registry, the scene's file (JSON5 and built).
add_library(openrts_scene STATIC
    src/scene.cpp
    src/scene_file.cpp
    src/prefab.cpp
    src/block.cpp)
openrts_configure_target(openrts_scene)
target_link_libraries(openrts_scene PUBLIC openrts_reflect)
