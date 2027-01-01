# The track's model (docs/editor.md, stage 4): plan curves, alignments,
# library pieces, the track scene's components, an MSTS route's track as
# that scene; the network's connectors and joints, the magnet, drawing, the
# checks; the section generator (formulas in Luau: the script module's
# sandbox, the parser for their columns); MSTS sections and the arcs
# fitting a curve (the ZDS converter's too); the building of the scene
# into a track database (track.orc).
add_library(openrts_track STATIC
    src/alignment.cpp
    src/attach.cpp
    src/build.cpp
    src/catenary.cpp
    src/catenary_lay.cpp
    src/chainage.cpp
    src/check.cpp
    src/components.cpp
    src/convert.cpp
    src/bundle.cpp
    src/drawing.cpp
    src/ground_profile.cpp
    src/formula.cpp
    src/geometry.cpp
    src/items.cpp
    src/library.cpp
    src/magnet.cpp
    src/model.cpp
    src/network.cpp
    src/parts.cpp
    src/piece.cpp
    src/placements.cpp
    src/fence.cpp
    src/fence_check.cpp
    src/fence_shape.cpp
    src/platform_body.cpp
    src/platform_check.cpp
    src/platform_shape.cpp
    src/road.cpp
    src/road_check.cpp
    src/road_shape.cpp
    src/sections.cpp
    src/train_paths.cpp
    src/way.cpp
    src/turnout.cpp)
openrts_configure_target(openrts_track)
target_link_libraries(openrts_track PUBLIC openrts_scene openrts_formats PRIVATE openrts_script Luau.Ast)
