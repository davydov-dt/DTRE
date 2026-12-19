# openrts_diagram: a station's schematic diagram as data (its layout, read
# from a file until the stage 1a builder computes it);
# openrts_diagram_ui: drawing it with its live state into an ImGui draw list
# (docs/native-signalling-implementation.md, "The diagram").
add_library(openrts_diagram STATIC
    src/layout.cpp)
openrts_configure_target(openrts_diagram)
target_link_libraries(openrts_diagram PUBLIC openrts_core)

add_library(openrts_diagram_ui STATIC
    src/draw.cpp)
openrts_configure_target(openrts_diagram_ui)
target_link_libraries(openrts_diagram_ui PUBLIC openrts_diagram openrts_imgui PRIVATE openrts_text)
