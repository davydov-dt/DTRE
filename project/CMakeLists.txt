# Projects and building them into routes (docs/editor.md, 2.3).
add_library(openrts_project STATIC
    src/build.cpp
    src/project.cpp)
openrts_configure_target(openrts_project)
target_link_libraries(openrts_project PUBLIC openrts_assets openrts_formats openrts_core)
if(WIN32)
    target_link_libraries(openrts_project PRIVATE shell32 ole32)
endif()
