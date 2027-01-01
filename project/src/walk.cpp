// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/project/walk.hpp>

#include <chrono>
#include <exception>
#include <fstream>
#include <iterator>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <openrts/core/core.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::project {

namespace fs = std::filesystem;
using ui::tr;
using ui::trf;

namespace {

bool link_type(const fs::file_type type) {
#ifdef _MSC_VER
    if (type == fs::file_type::junction) return true;
#endif
    return type == fs::file_type::symlink;
}

std::string why_unread(const fs::path& folder, const std::error_code& error) {
#ifdef _WIN32
    // "The system cannot find the path" of a folder that is there: the
    // names in it pass MAX_PATH with it.
    if (folder.native().size() + 2 >= MAX_PATH) return trf("its path is longer than Windows opens: %zu characters", folder.native().size());
#endif
    return system_text(error);
}

// A name with half a letter in it (a lone surrogate), for a person to know
// the file by.
std::string broken_name(const fs::path& name) {
#ifdef _WIN32
    const auto& text = name.native();
    const auto wide = static_cast<int>(text.size());
    std::string out(static_cast<std::size_t>(WideCharToMultiByte(CP_UTF8, 0, text.data(), wide, nullptr, 0, nullptr, nullptr)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), wide, out.data(), static_cast<int>(out.size()), nullptr, nullptr);
    return out;
#else
    return name.string();
#endif
}

} // namespace

std::optional<std::string> read_whole(const fs::path& file, bool* there, const int attempts) {
    for (int attempt = 0; attempt < attempts; ++attempt) {
        if (attempt > 0) std::this_thread::sleep_for(std::chrono::milliseconds(30));
        std::ifstream in(file, std::ios::binary | std::ios::ate);
        if (in) {
            const auto size = static_cast<std::streamoff>(in.tellg());
            std::string bytes(static_cast<std::size_t>(size > 0 ? size : 0), '\0');
            in.seekg(0);
            in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            // Less than its size: a part of it is locked, or it is being written.
            if (size >= 0 && in.gcount() == size) return bytes;
        }
        std::error_code ec;
        if (fs::status(file, ec).type() == fs::file_type::not_found) {
            if (there) *there = false;
            return std::nullopt;
        }
    }
    if (there) *there = true;
    return std::nullopt;
}

std::string system_text(const std::error_code& error) {
#ifdef _WIN32
    if (error.category() == std::system_category()) {
        wchar_t text[512];
        auto length = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, static_cast<DWORD>(error.value()), 0, text,
                                     static_cast<DWORD>(std::size(text)), nullptr);
        while (length > 0 && (text[length - 1] <= L' ' || text[length - 1] == L'.')) --length;
        if (length > 0) return core::path_text(fs::path(std::wstring(text, length)));
    }
#endif
    return error.message();
}

bool is_link(const fs::path& path) {
    std::error_code ec;
    return link_type(fs::symlink_status(path, ec).type());
}

Walk walk_files(const fs::path& root, const std::atomic<bool>* cancel) {
    Walk out;
    std::error_code ec;
    if (fs::status(root, ec).type() == fs::file_type::not_found) return out;
    std::vector<std::string> folders{std::string()};
    while (!folders.empty()) {
        const auto folder = std::move(folders.back());
        folders.pop_back();
        const auto place = folder.empty() ? root : root / core::utf8_path(folder);
        fs::directory_iterator it(place, ec);
        for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
            if (cancel && cancel->load()) return out;
            const auto& entry = *it;
            std::string path;
            try {
                path = core::path_text(entry.path().filename());
            } catch (const std::exception&) {
                std::error_code error;
                const auto name = broken_name(entry.path().filename());
                out.unread.push_back({folder.empty() ? name : folder + "/" + name, tr("its name does not read: rename it"), !entry.is_regular_file(error)});
                continue;
            }
            if (path.find(".tmp-") != std::string::npos) continue;
            if (!folder.empty()) path = folder + "/" + path;
            std::error_code error;
            const auto type = entry.symlink_status(error).type();
            if (link_type(type)) {
                out.links.push_back(path);
                if (entry.is_regular_file(error)) out.files.push_back({std::move(path), entry});
            } else if (type == fs::file_type::directory) {
                folders.push_back(std::move(path));
            } else if (type == fs::file_type::regular) {
                out.files.push_back({std::move(path), entry});
            } else if (error) {
                out.unread.push_back({std::move(path), system_text(error)});
            }
        }
        if (ec) out.unread.push_back({folder, why_unread(place, ec)});
    }
    return out;
}

} // namespace openrts::project
