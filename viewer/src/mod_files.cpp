// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "mod_files.hpp"

#include <cctype>

#include <openrts/core/mod_list.hpp>
#include <openrts/core/virtual_path.hpp>

#include "viewer_state.hpp"

namespace openrts::viewer {
namespace fs = std::filesystem;
namespace {

[[nodiscard]] std::string trim(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    return std::string(text);
}

[[nodiscard]] fs::path from_utf8(std::string_view text) { return fs::path(std::u8string(text.begin(), text.end())); }

} // namespace

std::string edits_mod() {
    auto mod = trim(remembered("inspector_mod").value_or(default_edits_mod));
    if (mod.empty() || mod.find_first_of("/\\:") != std::string::npos || mod == "." || mod == "..") mod = default_edits_mod;
    return mod;
}

fs::path mod_file(const fs::path& root, const std::string_view mod, const std::string_view virtual_file) {
    return root / "MODS_OPENRTS" / from_utf8(mod) / from_utf8(virtual_file);
}

std::string utf8_path(const fs::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

bool list_mod(const fs::path& root, const std::string& mod) {
    for (const auto& listed : core::listed_mods(root))
        if (core::fold_case(listed) == core::fold_case(mod)) return false;
    return core::set_mod_listed(root, mod, true) == core::ModListResult::done;
}

} // namespace openrts::viewer
