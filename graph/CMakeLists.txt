# A graph as a document (docs/graphs.md): nodes, links, typed properties,
# places on a canvas; its JSON5 and its checks by a schema. It runs nothing:
# the animation graphs (anim/) are the first to be described with it. What an
# editor does with one, without a window: its canvas, its commands
# (docs/graph-editor.md; the window is editor/src/graph_window.cpp).
add_library(openrts_graph STATIC
    src/document.cpp
    src/schema.cpp
    src/condition.cpp
    src/canvas.cpp
    src/arrange.cpp
    src/editing.cpp)
openrts_configure_target(openrts_graph)
target_link_libraries(openrts_graph PUBLIC openrts_core)
target_link_libraries(openrts_graph PRIVATE openrts_text)
