add_library(openrts_platform STATIC src/platform.cpp src/discord_presence.cpp src/http.cpp)
openrts_configure_target(openrts_platform)
target_link_libraries(openrts_platform PUBLIC openrts_core)
find_package(Threads REQUIRED)
target_link_libraries(openrts_platform PUBLIC Threads::Threads)
# The network's GET (src/http.cpp): WinHTTP.
if(WIN32)
    target_link_libraries(openrts_platform PRIVATE winhttp)
endif()
