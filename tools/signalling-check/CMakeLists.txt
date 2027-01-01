# openrts-signalling: a route's station diagrams for checking (stage 1a of
# docs/native-signalling-implementation.md): the stations, tracks and parks
# derived from the labels and the route database, a station laid out by the
# builder with its report, its picture drawn by the consoles' own drawing
# (rasterised in software: no window, no GPU) and its layout file.
add_executable(openrts_signalling_check src/main.cpp src/aspects.cpp src/hand_switches.cpp src/journal.cpp src/raster.cpp src/together.cpp src/flanks.cpp src/groups.cpp)
set_target_properties(openrts_signalling_check PROPERTIES OUTPUT_NAME openrts-signalling)
openrts_configure_target(openrts_signalling_check)
target_link_libraries(openrts_signalling_check PRIVATE openrts_diagram_ui openrts_signalling_route openrts_signalling_derive openrts_simulation openrts_assets openrts_formats
    openrts_core openrts_text)
