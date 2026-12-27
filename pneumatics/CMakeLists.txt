# openRTS's pneumatics (docs/pneumatics.md): the component solver, the C++
# standard library only (no renderer, network, interface or trains).
add_library(openrts_pneumatics STATIC
    src/car.cpp
    src/distributor_292.cpp
    src/distributor_483.cpp
    src/driver_valve_395.cpp
    src/epk_150.cpp
    src/evr_305.cpp
    src/flow.cpp
    src/inspect.cpp
    src/network.cpp
    src/params.cpp)
openrts_configure_target(openrts_pneumatics)
