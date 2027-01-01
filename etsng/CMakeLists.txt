# openrts_etsng: the ЕТСНГ cargo classifier (docs/cargo.md, "The ЕТСНГ codes"):
# its codes, names and groups, a search among them, the codes of the game's
# cargo kinds. Its table (data/etsng.tsv, made by tools/etsng/make_etsng.py)
# is built into the programs: the consoles, the server and the game have it
# with no file beside them. It knows no RTS file, no network and no window.
add_library(openrts_etsng STATIC
    src/etsng.cpp)
openrts_configure_target(openrts_etsng)
target_link_libraries(openrts_etsng PUBLIC openrts_core)
set(OPENRTS_ETSNG_INC "${CMAKE_CURRENT_BINARY_DIR}/generated/etsng_data.inc")
add_custom_command(
    OUTPUT "${OPENRTS_ETSNG_INC}"
    COMMAND "${CMAKE_COMMAND}" "-DINPUT=${CMAKE_CURRENT_SOURCE_DIR}/data/etsng.tsv" "-DOUTPUT=${OPENRTS_ETSNG_INC}" "-DNAME=etsng_data"
            -P "${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/data/etsng.tsv" "${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake"
    COMMENT "Building the cargo classifier in"
    VERBATIM)
target_sources(openrts_etsng PRIVATE "${OPENRTS_ETSNG_INC}")
target_include_directories(openrts_etsng PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
