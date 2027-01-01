# Projects and building them into routes (docs/editor.md, 2.3).
add_library(openrts_project STATIC
    src/autosave.cpp
    src/block_models.cpp
    src/build.cpp
    src/file_lock.cpp
    src/files.cpp
    src/first_ground.cpp
    src/materials.cpp
    src/move.cpp
    src/project.cpp
    src/signal_units.cpp
    src/references.cpp
    src/train_paths.cpp
    src/catenary_power.cpp
    src/walk.cpp)
openrts_configure_target(openrts_project)
target_link_libraries(openrts_project PUBLIC openrts_assets openrts_formats openrts_simulation openrts_core PRIVATE openrts_signalling_derive openrts_text)
if(WIN32)
    target_link_libraries(openrts_project PRIVATE shell32 ole32)
endif()
