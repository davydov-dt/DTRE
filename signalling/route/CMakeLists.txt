# openrts_signalling_route: a real route as a line for the interlocking
# (include/openrts/signalling/route_line.hpp): the track and the stations
# derived from the route's files, each station's diagram laid out, the
# interlocking's infrastructure built under the diagrams' names. Apart from
# openrts_signalling, which links neither the simulation nor the diagrams.
add_library(openrts_signalling_route STATIC
    author.cpp
    crossing_watch.cpp
    route_crossings.cpp
    route_line.cpp
    route_profile.cpp
    route_wire.cpp
    signal_trial.cpp)
openrts_configure_target(openrts_signalling_route)
target_link_libraries(openrts_signalling_route PUBLIC openrts_signalling openrts_signalling_derive openrts_diagram
    PRIVATE openrts_simulation openrts_formats openrts_text)
