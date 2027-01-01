// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/project/build.hpp>
#include <openrts/project/files.hpp>

#include <chrono>
#include <fstream>
#include <system_error>
#include <thread>
#include <utility>

namespace openrts::project {
namespace fs = std::filesystem;

namespace {

constexpr int tries = 11;
constexpr std::chrono::milliseconds between{20};

} // namespace

bool write_file_text(const fs::path& file, const std::string_view text) {
    for (int n = 0; n < tries; ++n) {
        if (n > 0) std::this_thread::sleep_for(between);
        if (write_file_atomically(file, text)) return true;
    }
    return false;
}

bool remove_file(const fs::path& file) {
    for (int n = 0; n < tries; ++n) {
        if (n > 0) std::this_thread::sleep_for(between);
        std::error_code ec;
        fs::remove(file, ec);
        if (!ec) return true;
    }
    return false;
}

FileText read_file_text(const fs::path& file) {
    FileText result;
    for (int n = 0; n < tries; ++n) {
        if (n > 0) std::this_thread::sleep_for(between);
        std::error_code ec;
        const auto type = fs::status(file, ec).type();
        if (type == fs::file_type::not_found) return {};
        result.there = true;
        if (type == fs::file_type::directory) return result;
        std::ifstream in(file, std::ios::binary | std::ios::ate);
        if (!in) continue;
        const auto size = static_cast<std::streamoff>(in.tellg());
        if (size < 0 || !in.seekg(0)) continue;
        std::string text(static_cast<std::size_t>(size), '\0');
        // Less than its size: a part of it is held, or it is being written.
        if (size > 0 && (!in.read(text.data(), size) || in.gcount() != size)) continue;
        result.text = std::move(text);
        return result;
    }
    return result;
}

} // namespace openrts::project
