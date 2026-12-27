add_library(openrts_platform STATIC src/platform.cpp src/discord_presence.cpp src/http.cpp src/power_throttling.cpp src/event_pump.cpp)
openrts_configure_target(openrts_platform)
# openrts_text: the power throttling's line in the interface's language.
target_link_libraries(openrts_platform PUBLIC openrts_core openrts_text)
find_package(Threads REQUIRED)
target_link_libraries(openrts_platform PUBLIC Threads::Threads)
# The network's GET (src/http.cpp): WinHTTP.
if(WIN32)
    target_link_libraries(openrts_platform PRIVATE winhttp)
    # A window's messages on a fiber (src/event_pump.cpp): SetWindowSubclass.
    target_link_libraries(openrts_platform PRIVATE comctl32)
endif()
