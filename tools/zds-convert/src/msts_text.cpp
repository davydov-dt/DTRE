// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "msts_text.hpp"

#include <cstdint>
#include <fstream>
#include <mutex>
#include <utility>

#include <zlib.h>

namespace openrts::zds {
namespace {

std::mutex written_lock;
std::vector<std::filesystem::path> written_files;

} // namespace

void note_written(const std::filesystem::path& file) {
    const std::scoped_lock lock(written_lock);
    written_files.push_back(file);
}

std::vector<std::filesystem::path> take_written() {
    const std::scoped_lock lock(written_lock);
    return std::exchange(written_files, {});
}

void append_utf16(std::string& out, const std::string_view text) {
    const auto put = [&](const std::uint32_t unit) {
        out.push_back(static_cast<char>(unit & 0xFFu));
        out.push_back(static_cast<char>((unit >> 8) & 0xFFu));
    };
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        std::uint32_t code = c;
        std::size_t extra = 0;
        if (c >= 0xF0) {
            code = c & 0x07u;
            extra = 3;
        } else if (c >= 0xE0) {
            code = c & 0x0Fu;
            extra = 2;
        } else if (c >= 0xC0) {
            code = c & 0x1Fu;
            extra = 1;
        }
        for (std::size_t k = 1; k <= extra && i + k < text.size(); ++k) code = (code << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3Fu);
        i += 1 + extra;
        if (code >= 0x10000) {
            code -= 0x10000;
            put(0xD800 + (code >> 10));
            put(0xDC00 + (code & 0x3FFu));
        } else {
            put(code);
        }
    }
}

// MSTS's text files: UTF-16LE with a byte order mark.
bool write_unicode(const std::filesystem::path& file, const std::string& text) {
    std::string bytes = "\xFF\xFE";
    append_utf16(bytes, text);
    std::ofstream out(file, std::ios::binary);
    note_written(file);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(out);
}

bool write_packed(const std::filesystem::path& file, const std::string& text) {
    constexpr std::string_view envelope = "SIMISA@@@@@@@@@@";
    const std::string body = text.starts_with(envelope) ? text.substr(envelope.size()) : text;
    uLongf packed_size = compressBound(static_cast<uLong>(body.size()));
    std::string packed(packed_size, '\0');
    if (compress2(reinterpret_cast<Bytef*>(packed.data()), &packed_size, reinterpret_cast<const Bytef*>(body.data()), static_cast<uLong>(body.size()),
                  9) != Z_OK)
        return false;
    packed.resize(packed_size);
    std::string bytes = "SIMISA@F";
    const auto size = static_cast<std::uint32_t>(body.size());
    for (int k = 0; k < 4; ++k) bytes.push_back(static_cast<char>((size >> (8 * k)) & 0xFFu));
    bytes += "@@@@";
    bytes += packed;
    std::ofstream out(file, std::ios::binary);
    note_written(file);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(out);
}

} // namespace openrts::zds
