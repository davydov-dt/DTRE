// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The players' part of a server's mod (docs/mods-api.md §1.4): what a
// player's openRTS downloads from the server to run the mod's client side,
// a ZIP of the mod's files but server/ (and the content folders ROUTES,
// TRAINS, GLOBAL, which come as content does; and native/ and every file
// that is a program: a server never sends programs). The same files make the same
// bytes (sorted, no times), so its hash names it: a player keeps it in
// <user data>/server_mods/<hash>.zip and asks the server only for what he
// has not. Protocol v2 revision 3's mod_list, mod_ask, mod_part
// (net/v2/messages.hpp) carry it.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

#include <openrts/mods/catalog.hpp>

namespace openrts::mods {

// The most a bundle may be: its bytes and its files.
inline constexpr std::uint64_t bundle_most_bytes = 64ull << 20;
inline constexpr std::size_t bundle_most_files = 8192;

struct ModBundle {
    std::string id, version, name;
    std::string hash;  // xxh3-128 of the bytes, 32 hex digits
    std::string bytes; // the ZIP
};

// The mod's bundle, written as `folder`/<id>.zip and read back; nullopt
// and `error` when it is over the most or not written. A mod with nothing
// for the players (no client/, no shared/) has a bundle of its mod.json5.
[[nodiscard]] std::optional<ModBundle> make_bundle(const ModSource& mod, const std::filesystem::path& folder, std::string& error);

// A file's bytes begin as a program does: a Windows DLL or EXE ("MZ"), an
// ELF, a Mach-O.
[[nodiscard]] bool program_bytes(std::string_view bytes) noexcept;

// What a player's game checks in a part it downloaded before running it:
// the first file that lies in native/ or is a program ("": none). Such a
// part is refused whole: native modules come only from the player's own
// MODS_OPENRTS ("Native modules").
[[nodiscard]] std::string executable_in(const ModSource& mod);

// The hash of a bundle's bytes as its name: 32 hex digits.
[[nodiscard]] std::string bundle_hash(std::string_view bytes);

// A hash as a bundle's name: 32 hex digits (no path in it).
[[nodiscard]] bool good_bundle_hash(std::string_view hash) noexcept;

} // namespace openrts::mods
