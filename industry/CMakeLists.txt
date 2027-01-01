# openrts_industry: the route's industries (docs/cargo.md, "Destinations"):
# its pickups by the tracks they serve, what each loads and unloads, and
# where a car goes to be worked next. The game and the server run the same
# code; no ImGui, no network.
add_library(openrts_industry STATIC
    src/labels.cpp
    src/industries.cpp
    src/destination.cpp
    src/destinations.cpp
    src/load.cpp
    src/stores.cpp
    src/works.cpp)
openrts_configure_target(openrts_industry)
target_link_libraries(openrts_industry PUBLIC openrts_simulation openrts_assets openrts_formats openrts_core
                                       PRIVATE openrts_signalling_derive openrts_text)
