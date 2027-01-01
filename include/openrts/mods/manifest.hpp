// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A script mod's manifest, mod.json5 (docs/mods-api.md §1.2): its id, name,
// version, the API version it was written for, its dependencies, the
// permissions it asks for and its settings.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openrts/core/json5.hpp>

namespace openrts::mods {

// The mods' API this openRTS runs (docs/mods-api.md §9.2): MAJOR.MINOR.
inline constexpr int api_major = 1;
inline constexpr int api_minor = 0;
inline constexpr std::string_view api_version = "1.0";

// What a mod may do beyond reading the world (§1.2). Shown to the player
// and the server's admin before it runs; a call without it is an error.
// `native`: its native modules (DLLs, "Native modules"): programs of its own
// with the whole computer's rights, loaded only where the other rules let them.
// `cardata`: the cars' own data (car:SetData, a train's draft in
// trains.Spawning): the world's rule for a car, with no control of trains.
enum class Permission : std::uint8_t { trains, cardata, track, world, time, players, files, native };

[[nodiscard]] const char* to_string(Permission permission) noexcept;
[[nodiscard]] std::optional<Permission> parse_permission(std::string_view name) noexcept;
// As the player and the admin are shown it, in the interface language.
[[nodiscard]] const char* permission_label(Permission permission) noexcept;

struct Setting {
    std::string name;  // snake_case, as written (MOD.Settings has it in PascalCase)
    core::json5::Value value; // as set now: its default, else the admin's or the player's choice
    core::json5::Value initial; // its default in mod.json5
    std::string label;
    std::optional<double> min, max;

    // A value it takes: of its default's kind (a number, a text, yes/no),
    // a number within its min and max.
    [[nodiscard]] bool fits(const core::json5::Value& candidate) const noexcept;
    // A value typed by a person (the console): JSON5 (`5`, `true`,
    // `"text"`), or for a text setting the text as typed. Nullopt: it does not fit.
    [[nodiscard]] std::optional<core::json5::Value> parse(std::string_view typed) const;
};

// Two settings' values the same (numbers, texts, yes/no, null).
[[nodiscard]] bool same_value(const core::json5::Value& a, const core::json5::Value& b) noexcept;
// A setting's value as the console and the windows show it.
[[nodiscard]] std::string value_text(const core::json5::Value& value);

struct Manifest {
    std::string id;      // a-z, 0-9, _
    std::string name;
    std::string version; // "1.0.0"
    std::string api;     // as written, "1.0" (a bare 1 is "1.0")
    int api_major = 0;
    int api_minor = 0;
    std::string description;
    std::string license;
    // A mod's id and the lowest version of it this one works with.
    std::vector<std::pair<std::string, std::string>> dependencies;
    std::vector<Permission> permissions;
    // Its native modules' names (a-z, 0-9, _): require("@native/<name>")
    // loads native/<server|client>/<name>.<platform>.dll of the mod.
    std::vector<std::string> native;
    std::vector<Setting> settings;

    [[nodiscard]] bool has(Permission permission) const noexcept;
    [[nodiscard]] bool has_native(std::string_view module) const noexcept;
    [[nodiscard]] bool depends_on(std::string_view id) const noexcept;
};

// Reads mod.json5; nullopt and why (in the interface language) when it is
// not a manifest openRTS can run.
[[nodiscard]] std::optional<Manifest> parse_manifest(std::string_view text, std::string& error);

// Empty when this openRTS runs a mod written for its API version; else why
// not (§9.2): a newer MINOR or MAJOR asks for an update of openRTS, an
// older MAJOR has no compatibility layer yet (API 1 is the first).
[[nodiscard]] std::string api_mismatch(const Manifest& manifest);

// A-z, 0-9 and _, not empty.
[[nodiscard]] bool valid_mod_id(std::string_view id) noexcept;

// Dotted versions compared number by number ("1.10.0" > "1.9.2"); a missing
// part is 0. Negative, zero, positive as a < b, a == b, a > b.
[[nodiscard]] int compare_versions(std::string_view a, std::string_view b) noexcept;

// The reflection's rule between the files and Luau (docs/mods-api.md §4.1):
// each word capitalised, underscores dropped (half_angle <-> HalfAngle,
// tc_max <-> TcMax).
[[nodiscard]] std::string pascal_case(std::string_view snake);
[[nodiscard]] std::string snake_case(std::string_view name);

} // namespace openrts::mods
