// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The players' part of a server's mod (bundle.hpp).

#include <openrts/mods/bundle.hpp>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iterator>
#include <vector>

#include <openrts/core/core.hpp>
#include <openrts/core/hash.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/core/zip_archive.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::mods {

using ui::tr;
using ui::trf;

bool program_bytes(const std::string_view bytes) noexcept {
    const auto begins = [&](const std::string_view magic) { return bytes.size() >= magic.size() && bytes.substr(0, magic.size()) == magic; };
    using namespace std::string_view_literals;
    if (begins("MZ"sv) && bytes.size() >= 64) return true; // PE, and DOS's
    if (begins("\x7f" "ELF"sv)) return true;
    for (const auto magic : {"\xfe\xed\xfa\xce"sv, "\xfe\xed\xfa\xcf"sv, "\xce\xfa\xed\xfe"sv, "\xcf\xfa\xed\xfe"sv, "\xca\xfe\xba\xbe"sv}) {
        if (begins(magic)) return true; // Mach-O, its fat form
    }
    return false;
}

std::string executable_in(const ModSource& mod) {
    std::string found;
    std::function<void(const core::VirtualPath&, bool)> walk = [&](const core::VirtualPath& at, const bool top) {
        for (const auto& entry : mod.files->list(at)) {
            if (!found.empty()) return;
            if (entry.directory) {
                if (top && core::fold_case(entry.path.str()) == "native") {
                    found = entry.path.str() + "/";
                    return;
                }
                walk(entry.path, false);
                continue;
            }
            const auto data = mod.files->read(entry.path);
            if (data && program_bytes(*data)) found = entry.path.str();
        }
    };
    walk(core::VirtualPath{}, true);
    return found;
}

std::string bundle_hash(const std::string_view bytes) {
    const auto h = core::hash128(bytes);
    char text[33];
    std::snprintf(text, sizeof text, "%016llx%016llx", static_cast<unsigned long long>(h[1]), static_cast<unsigned long long>(h[0]));
    return text;
}

bool good_bundle_hash(const std::string_view hash) noexcept {
    return hash.size() == 32 && std::all_of(hash.begin(), hash.end(), [](const char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

std::optional<ModBundle> make_bundle(const ModSource& mod, const std::filesystem::path& folder, std::string& error) {
    const auto& id = mod.manifest.id;
    // Its files but server/, native/ and the content folders, in one order.
    std::vector<core::VirtualPath> files;
    std::uint64_t total = 0;
    std::function<bool(const core::VirtualPath&, bool)> walk = [&](const core::VirtualPath& at, const bool root) {
        for (const auto& entry : mod.files->list(at)) {
            if (root) {
                const auto name = core::fold_case(entry.path.str());
                if (entry.directory && (name == "server" || name == "native" || name == "routes" || name == "trains" || name == "global")) continue;
            }
            if (entry.directory) {
                if (!walk(entry.path, false)) return false;
                continue;
            }
            files.push_back(entry.path);
            total += entry.size;
            if (files.size() > bundle_most_files || total > bundle_most_bytes) return false;
        }
        return true;
    };
    if (!walk(core::VirtualPath{}, true)) {
        error = trf("mod %s: its players' part is over %zu files or %llu MB: not offered to the players", id.c_str(), bundle_most_files,
                    static_cast<unsigned long long>(bundle_most_bytes >> 20));
        return std::nullopt;
    }
    std::sort(files.begin(), files.end(), [](const core::VirtualPath& a, const core::VirtualPath& b) { return a.str() < b.str(); });
    std::error_code ignored;
    std::filesystem::create_directories(folder, ignored);
    const auto path = folder / (id + ".zip");
    {
        core::ZipWriter zip(path);
        for (const auto& file : files) {
            const auto data = mod.files->read(file, &error);
            // A program is never sent to the players, wherever it lies.
            if (data && program_bytes(*data)) continue;
            if (!data || !zip.add(file.str(), *data, {}, 0)) {
                if (error.empty()) error = zip.error();
                error = trf("mod %s: its players' part not made: %s", id.c_str(), error.c_str());
                return std::nullopt;
            }
        }
        if (!zip.finish()) {
            error = trf("mod %s: its players' part not made: %s", id.c_str(), zip.error().c_str());
            return std::nullopt;
        }
    }
    std::ifstream in(path, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!in.good() && !in.eof()) {
        error = trf("mod %s: its players' part not read back: %s", id.c_str(), core::path_text(path).c_str());
        return std::nullopt;
    }
    ModBundle bundle{.id = id, .version = mod.manifest.version, .name = mod.manifest.name};
    bundle.hash = bundle_hash(bytes);
    bundle.bytes = std::move(bytes);
    return bundle;
}

} // namespace openrts::mods
