# Trainz CDP/content readers (independent importer subsystem).
add_library(openrts_trainz STATIC src/kuid.cpp src/lzss.cpp src/chump.cpp src/im.cpp src/gltf.cpp src/trainzmesh.cpp src/srt.cpp src/tzarc.cpp src/texture.cpp src/obs.cpp src/gnd.cpp src/trackfile.cpp src/mapfiles.cpp)
openrts_configure_target(openrts_trainz)
target_link_libraries(openrts_trainz PUBLIC openrts_core)
