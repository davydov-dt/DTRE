// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The mods' WGSL shaders (docs/mods-api.md §1.17, the plan the user took
// 2026-12-18): a mod writes only the body of
// `fn mod_shade(in: ModInput) -> vec4<f32>`; the game writes the rest
// (its bindings, inputs, entry points). Before the GPU sees it the text is
// checked here (no GPU needed): its loops end, its texture reads and its
// expressions a pixel are few. ShaderGuard keeps the player's GPU safe over
// sessions: a shader new to this session is marked while it proves itself,
// so a crash or a lost GPU puts it on a blocklist for the next start; a pass
// over its time 30 frames in a row is switched off for the session; a
// server's shader is pinned by its hash.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openrts::mods {

enum class ShaderKind : std::uint8_t {
    post,     // a pass over the picture after the tone curve
    material, // a model's colour (planned)
};

inline constexpr std::size_t shader_most_bytes = 64u << 10;
inline constexpr std::size_t shader_most_samples = 16;        // a pixel, loops counted
inline constexpr std::size_t shader_most_expressions = 4096;  // a pixel, loops counted
inline constexpr std::uint32_t shader_most_loop = 64;         // a loop's times
inline constexpr std::size_t shader_most_files = 16;          // a mod's shaders in a session

struct ShaderCheck {
    bool ok = false;
    std::string error;           // the first reason, the player's language ("line 3: ...")
    std::size_t samples = 0;     // texture reads a pixel, loops counted
    std::size_t expressions = 0; // a pixel, loops counted
};

// A mod's body of mod_shade checked as text: only `for` loops with a counter
// and whole-number bounds (at most 64 times, the counter not changed in
// them); no `loop`, `while`, functions, attributes, pointers, atomics,
// storage or workgroup memory, textureStore; at most 16 texture reads and
// 4096 expressions a pixel with the loops counted; at most 64 KB.
[[nodiscard]] ShaderCheck check_shader(std::string_view body, ShaderKind kind);

class ShaderGuard {
public:
    static constexpr int proven_frames = 300; // a new shader drawn so long: no more marked
    static constexpr int slow_frames = 30;    // over its time so many frames in a row: off

    // `folder`: the player's data for mods (<user data>/mods). A marker left
    // there by the last run (it crashed or lost the GPU while a shader was
    // new) puts that shader's hash on the blocklist now.
    explicit ShaderGuard(std::filesystem::path folder);

    // The mods whose shaders the last run's marker blocked, once.
    [[nodiscard]] std::vector<std::string> take_crashed();
    [[nodiscard]] bool blocked(std::uint64_t hash) const;
    [[nodiscard]] const std::filesystem::path& blocklist_file() const noexcept { return blocklist_; }

    // A shader about to be drawn this frame (before its commands go to the
    // GPU): new to the session, it is marked on disk at once; after
    // proven_frames frames it is unmarked.
    void drawn(std::uint64_t hash, const std::string& mod);
    // The session ends: the marker goes, unless the GPU was lost (then it
    // stays for the next start to read).
    void ended(bool gpu_lost);

    // A server's shader (mod, path) pinned to the hash it first had this
    // session; false: another hash, refused.
    bool pin(const std::string& mod, const std::string& path, std::uint64_t hash);

    // A shader's pass took `ms` of the GPU this frame: true when this makes
    // slow_frames in a row over `limit_ms` (switched off for the session now).
    bool timed(std::uint64_t hash, double ms, double limit_ms = 2.0);
    [[nodiscard]] bool switched_off(std::uint64_t hash) const { return off_.contains(hash); }

private:
    void write_marker() const;

    std::filesystem::path marker_, blocklist_;
    std::map<std::uint64_t, std::string> blocked_;          // hash → its mod
    std::map<std::uint64_t, std::pair<std::string, int>> new_; // hash → mod, frames drawn
    std::set<std::uint64_t> proven_;
    std::map<std::pair<std::string, std::string>, std::uint64_t> pins_;
    std::map<std::uint64_t, int> slow_;
    std::set<std::uint64_t> off_;
    std::vector<std::string> crashed_;
};

} // namespace openrts::mods
