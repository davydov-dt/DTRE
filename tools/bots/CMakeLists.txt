# openrts-bots: headless players over the real protocol, through a slow
# link if asked (docs/net.md, "Bots").
add_executable(openrts_bots src/main.cpp)
set_target_properties(openrts_bots PROPERTIES OUTPUT_NAME openrts-bots)
openrts_configure_target(openrts_bots)
# openrts_simulation: the route's track for the bots' cameras (--camera).
target_link_libraries(openrts_bots PRIVATE openrts_net openrts_simulation openrts_core)
