// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// MSTS's text files as the converter writes them: UTF-16LE with a byte
// order mark, CR LF, numbers printed with snprintf.

#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::zds {

// The files the converter has written since the last take_written() (each
// of its writes notes its file, from any thread): a conversion keeps the
// list of its route's files in the route's folder, and made again removes
// only its own old files, the player's stay (convert.cpp).
void note_written(const std::filesystem::path& file);
[[nodiscard]] std::vector<std::filesystem::path> take_written();

void append_utf16(std::string& out, std::string_view text);
// The text (UTF-8) as an MSTS file; false when it could not be written.
bool write_unicode(const std::filesystem::path& file, const std::string& text);
// An ASCII text file packed as RTS packs its files: "SIMISA@F", the body's
// size, "@@@@", the body zlib-packed (the body: the text after its
// "SIMISA@@@@@@@@@@"). openRTS reads a packed text shape (shape_file.cpp).
bool write_packed(const std::filesystem::path& file, const std::string& text);

template <typename... Values>
[[nodiscard]] std::string format(const char* pattern, Values... values) {
    char line[512];
    std::snprintf(line, sizeof line, pattern, values...);
    return line;
}

} // namespace openrts::zds
