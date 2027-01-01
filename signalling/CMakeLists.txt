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
    src/line_block.cpp
    src/road_crossings.cpp
    src/chain.cpp
    src/flanks.cpp
    src/group_signals.cpp
    src/reasons.cpp
    src/explain.cpp
    src/canonical.cpp
    src/lights.cpp
    src/history.cpp
    src/review.cpp
    src/case_file.cpp
    src/signal_test.cpp
    src/infra_text.cpp
    src/session.cpp
    src/train_papers.cpp
    src/graph_marks.cpp
    src/schedule.cpp
    src/profile.cpp
    src/signalling_file.cpp
    src/author_rules.cpp
    src/hump.cpp
    src/hump_braking.cpp
    src/hump_data.cpp
    src/hump_ground.cpp
    src/hump_run.cpp
    rules/aspect_table.cpp
    rules/situation.cpp
    coding/coding.cpp
    coding/coding_table.cpp)
openrts_configure_target(openrts_signalling)
target_link_libraries(openrts_signalling PUBLIC openrts_core PRIVATE openrts_text)
# What a signal shows: the table (data/cis/aspects.json5) is built into the programs. The server, the consoles, the
# tools and the tests have the same one, with no file beside them.
set(OPENRTS_ASPECTS_INC "${CMAKE_CURRENT_BINARY_DIR}/generated/aspects_cis.inc")
add_custom_command(
    OUTPUT "${OPENRTS_ASPECTS_INC}"
    COMMAND "${CMAKE_COMMAND}" "-DINPUT=${CMAKE_CURRENT_SOURCE_DIR}/data/cis/aspects.json5" "-DOUTPUT=${OPENRTS_ASPECTS_INC}" "-DNAME=aspects_cis"
            -P "${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/data/cis/aspects.json5" "${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake"
    COMMENT "Building the aspect table in"
    VERBATIM)
target_sources(openrts_signalling PRIVATE "${OPENRTS_ASPECTS_INC}")
# The codes in the rails: their table (data/cis/coding.json5), the same way.
set(OPENRTS_CODING_INC "${CMAKE_CURRENT_BINARY_DIR}/generated/coding_cis.inc")
add_custom_command(
    OUTPUT "${OPENRTS_CODING_INC}"
    COMMAND "${CMAKE_COMMAND}" "-DINPUT=${CMAKE_CURRENT_SOURCE_DIR}/data/cis/coding.json5" "-DOUTPUT=${OPENRTS_CODING_INC}" "-DNAME=coding_cis"
            -P "${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/data/cis/coding.json5" "${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake"
    COMMENT "Building the coding table in"
    VERBATIM)
target_sources(openrts_signalling PRIVATE "${OPENRTS_CODING_INC}")
target_include_directories(openrts_signalling PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")

# The derivation's step 4 (stage 1a): a route's track for the station
# diagrams and its stations, tracks and parks from the labels and the route
# database (include/openrts/signalling/derive_stations.hpp). Apart from
# openrts_signalling, which links no simulation.
add_library(openrts_signalling_derive STATIC
    src/derive_stations.cpp
    src/route_corrections.cpp)
openrts_configure_target(openrts_signalling_derive)
target_link_libraries(openrts_signalling_derive PUBLIC openrts_core PRIVATE openrts_simulation openrts_formats openrts_text)
