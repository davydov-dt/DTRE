# openrts_signalling_sim: the АРМ's simulator (openrts-arm --sim): the
# interlocking with a simple train engine, the faults of its menu, recordings
# and snapshots, and the session a console has with it in the same process.
# Its line is made of diagram layouts, hence openrts_diagram.
add_library(openrts_signalling_sim STATIC
    line.cpp
    simulator.cpp
    graph_watch.cpp
    recording.cpp
    local_session.cpp
    room.cpp
    remote.cpp
    timetable_line.cpp)
openrts_configure_target(openrts_signalling_sim)
# Its trains run by the timetables' train model (timetables/running.hpp), and a timetable's
# trains become its plans (timetable_line.cpp): the simulator is a consumer of that library.
target_link_libraries(openrts_signalling_sim PUBLIC openrts_signalling openrts_diagram openrts_timetables PRIVATE openrts_text)
