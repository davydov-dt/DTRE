# Builds one data file into a program: run as
#   cmake -DINPUT=<file> -DOUTPUT=<file.inc> -DNAME=<array> -P embed_file.cmake
# Writes `NAME`, its bytes and a zero after them (unsigned: UTF-8; no string
# literal's length limit), carriage returns left out so that a checkout's line
# endings do not change it.

file(READ "${INPUT}" hex HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
string(REPLACE "0x0d," "" bytes "${bytes}")
get_filename_component(file_name "${INPUT}" NAME)
file(WRITE "${OUTPUT}" "// Made by cmake/embed_file.cmake from ${file_name}: do not edit.\nconstexpr unsigned char ${NAME}[] = {${bytes}0x00};\n")
