# openrts_diagram: a station's schematic diagram as data (its layout, read
# from a file until the stage 1a builder computes it);
# openrts_diagram_ui: drawing it with its live state into an ImGui draw list
# (docs/native-signalling-implementation.md, "The diagram").
# The builder (stage 1a, include/openrts/diagram/builder.hpp): a station cut
# out of the route's track laid out on the grid, its edits as constraints.
add_library(openrts_diagram STATIC
    src/layout.cpp
    src/slice.cpp
    src/rows.cpp
    src/main_lines.cpp
    src/near_rows.cpp
    src/streets.cpp
    src/columns.cpp
    src/crossings.cpp
    src/edits.cpp
    src/labels.cpp
    src/build.cpp
    src/spacing.cpp
    src/write.cpp)
openrts_configure_target(openrts_diagram)
target_link_libraries(openrts_diagram PUBLIC openrts_core PRIVATE openrts_text)

add_library(openrts_diagram_ui STATIC
    src/draw.cpp)
openrts_configure_target(openrts_diagram_ui)
target_link_libraries(openrts_diagram_ui PUBLIC openrts_diagram openrts_imgui PRIVATE openrts_text)
