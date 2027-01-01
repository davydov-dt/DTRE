# Skeletal animation (docs/animation.md): skeletons, clips, poses, the
# animation graphs' programs and those who play them. It knows no models,
# no renderer and no window: matrices go out of it.
add_library(openrts_anim STATIC
    src/skeleton.cpp
    src/clip.cpp
    src/pose.cpp
    src/schema.cpp
    src/program.cpp
    src/animator.cpp
    src/crowd.cpp)
openrts_configure_target(openrts_anim)
target_link_libraries(openrts_anim PUBLIC openrts_graph glm::glm)
target_link_libraries(openrts_anim PRIVATE openrts_text)
