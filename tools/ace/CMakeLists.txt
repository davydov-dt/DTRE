# openrts-ace: ACE textures to PNG and back (DXT1, RGB, RGB + mask, RGBA),
# a file, a folder, or a double click on an .ace once registered.
add_executable(openrts_ace src/main.cpp)
set_target_properties(openrts_ace PROPERTIES OUTPUT_NAME openrts-ace)
openrts_configure_target(openrts_ace)
target_link_libraries(openrts_ace PRIVATE openrts_formats openrts_core)
if(WIN32)
    target_link_libraries(openrts_ace PRIVATE shell32 user32 advapi32)
endif()

# openrts-sd-convert: old .sd files to their JSON5 sidecars.
add_executable(openrts_sd_convert src/sd_convert.cpp)
set_target_properties(openrts_sd_convert PROPERTIES OUTPUT_NAME openrts-sd-convert)
openrts_configure_target(openrts_sd_convert)
target_link_libraries(openrts_sd_convert PRIVATE openrts_formats openrts_core)

# openrts-content-verify: a converted staging tree against the original.
add_executable(openrts_content_verify src/content_verify.cpp)
set_target_properties(openrts_content_verify PROPERTIES OUTPUT_NAME openrts-content-verify)
openrts_configure_target(openrts_content_verify)
target_link_libraries(openrts_content_verify PRIVATE openrts_assets)
