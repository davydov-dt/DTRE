# A Trainz route made an openRTS project (independent Trainz importer).
add_library(openrts_trainz_convert STATIC src/trainz_convert.cpp)
openrts_configure_target(openrts_trainz_convert)
target_link_libraries(openrts_trainz_convert PUBLIC openrts_trainz openrts_project openrts_assets openrts_scene openrts_formats openrts_track)

add_executable(openrts_trainz_convert_tool src/main.cpp)
set_target_properties(openrts_trainz_convert_tool PROPERTIES OUTPUT_NAME openrts-trainz-convert)
openrts_configure_target(openrts_trainz_convert_tool)
target_link_libraries(openrts_trainz_convert_tool PRIVATE openrts_trainz_convert)
if(WIN32)
    target_link_libraries(openrts_trainz_convert_tool PRIVATE shell32)
endif()
