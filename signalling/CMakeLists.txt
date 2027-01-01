# openrts_signalling: the interlocking (docs/native-signalling-implementation.md,
# stages 1 and 3): the infrastructure built from station plans, the run-time
# state, the commands with their refusals, the tick, the canonical form with
# its hash. No ImGui, no diagram, no clock of the machine: the server and the
# АРМ's simulator run the same code.
add_library(openrts_signalling STATIC
    src/plan.cpp
    src/routes.cpp
    src/variants.cpp
    src/route_infrastructure.cpp
    src/occupancy.cpp
    src/way.cpp
    src/world.cpp
    src/commands.cpp
    src/road_crossings.cpp
    src/chain.cpp
    src/reasons.cpp
    src/canonical.cpp
    src/infra_text.cpp
    src/session.cpp
    src/train_papers.cpp
    src/graph_marks.cpp
    src/schedule.cpp
    src/profile.cpp)
openrts_configure_target(openrts_signalling)
target_link_libraries(openrts_signalling PUBLIC openrts_core PRIVATE openrts_text)

# The derivation's step 4 (stage 1a): a route's track for the station
# diagrams and its stations, tracks and parks from the labels and the route
# database (include/openrts/signalling/derive_stations.hpp). Apart from
# openrts_signalling, which links no simulation.
add_library(openrts_signalling_derive STATIC
    src/derive_stations.cpp
    src/route_corrections.cpp)
openrts_configure_target(openrts_signalling_derive)
target_link_libraries(openrts_signalling_derive PUBLIC openrts_core PRIVATE openrts_simulation openrts_formats openrts_text)
