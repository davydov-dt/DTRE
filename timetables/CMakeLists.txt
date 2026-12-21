# openrts_timetables: train timetables (docs/timetables.md): the trains, their
# categories and makes, their calls at the stations, the file (JSON5), the
# running times of a simple train model, the conflicts of the planned threads,
# a late train's forecast, a timetable made from the running times. It knows
# no interlocking, no track database, no simulation and no window: the
# dispatchers' trainer, the server, the passengers and the mods are its
# consumers, it depends on none of them.
add_library(openrts_timetables STATIC
    src/timetable.cpp
    src/running.cpp
    src/analysis.cpp)
openrts_configure_target(openrts_timetables)
target_link_libraries(openrts_timetables PUBLIC openrts_core PRIVATE openrts_text)

# openrts_timetables_rts: a timetable read from a route's RTS scenarios (the
# trains that have a TrainSchedule). Apart from openrts_timetables, which links
# no formats.
add_library(openrts_timetables_rts STATIC
    src/rts_import.cpp)
openrts_configure_target(openrts_timetables_rts)
target_link_libraries(openrts_timetables_rts PUBLIC openrts_timetables openrts_core PRIVATE openrts_formats openrts_text)
