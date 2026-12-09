# An RTS route made an openRTS project (docs/editor.md, 2.5).
add_library(openrts_route_convert STATIC src/route_convert.cpp)
openrts_configure_target(openrts_route_convert)
target_link_libraries(openrts_route_convert PUBLIC openrts_project openrts_assets)

add_executable(openrts_route_convert_tool src/main.cpp)
set_target_properties(openrts_route_convert_tool PROPERTIES OUTPUT_NAME openrts-route-convert)
openrts_configure_target(openrts_route_convert_tool)
target_link_libraries(openrts_route_convert_tool PRIVATE openrts_route_convert)
if(WIN32)
    target_link_libraries(openrts_route_convert_tool PRIVATE shell32)
endif()
