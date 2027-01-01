add_library(openrts_formats STATIC
    src/ace_file.cpp
    src/ace_writer.cpp
    src/block_compression.cpp
    src/ktx2_file.cpp
    src/png_file.cpp
    src/formats.cpp
    src/shape_animation.cpp
    src/shape_binary.cpp
    src/shape_file.cpp
    src/shape_override.cpp
    src/material.cpp
    src/shape_text.cpp
    src/sound.cpp
    src/shape_description.cpp
    src/sd_json5.cpp
    src/rolling_stock.cpp
    src/consist_writer.cpp
    src/consist_document.cpp
    src/car_companion.cpp
    src/cab_description.cpp
    src/electrification.cpp
    src/electrification_writer.cpp
    src/object_index.cpp
    src/signal_config.cpp
    src/signal_script.cpp
    src/train_path.cpp
    src/activity.cpp
    src/activity_writer.cpp
    src/route_database.cpp
    src/route_world.cpp
    src/route_file_writer.cpp
    src/world_binary.cpp
    src/simis_inflate.cpp
    src/environment.cpp
    src/route_grass.cpp
    src/terrain.cpp
    src/track_database.cpp
    src/track_sections.cpp
    src/car_spawn.cpp
    src/cargo_file.cpp
    src/cargo.cpp
    src/cassette.cpp
    src/zds_route.cpp
    src/zds_scenery.cpp
    src/bmp_tga.cpp
    src/jpeg_file.cpp
    src/msts_geo.cpp
    src/route_geo.cpp
    src/xml_reader.cpp
    src/geo_marks.cpp
    "${PROJECT_SOURCE_DIR}/third_party/basisu/basisu_transcoder.cpp")
openrts_configure_target(openrts_formats)
target_include_directories(openrts_formats PRIVATE "${PROJECT_SOURCE_DIR}/third_party/basisu")
target_compile_definitions(openrts_formats PRIVATE BASISD_SUPPORT_KTX2=1 BASISD_SUPPORT_KTX2_ZSTD=0)
if(NOT MSVC)
    set_source_files_properties("${PROJECT_SOURCE_DIR}/third_party/basisu/basisu_transcoder.cpp" PROPERTIES COMPILE_OPTIONS "-fno-strict-aliasing;-w")
endif()
target_link_libraries(openrts_formats PUBLIC openrts_core)
target_link_libraries(openrts_formats PRIVATE ZLIB::ZLIB openrts_stb)
