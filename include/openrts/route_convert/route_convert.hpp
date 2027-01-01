// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// An RTS (MSTS) route made an openRTS project (docs/editor.md, 2.5), one
// way only. Each WORLD/w-*.w becomes Scenes/tiles/<x>_<z>.scene.json5
// (assets/world_scene.hpp: every value kept, built back bit for bit); every
// other file of the route goes into Content/ as it is: SHAPES, TEXTURES,
// TERRTEX, ENVFILES, SOUND and MATERIALS as sources, the terrain, the TDB,
// tsection.dat, sigcfg/sigscr, PATHS, ACTIVITIES, the .trk and the other
// .dat files carried until their stages. The track besides becomes the
// track scene, Scenes/track.scene.json5 (docs/editor.md stage 4,
// track/convert.hpp); the TDB still drives the game till the track is
// built from it. The original is only read.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace openrts::route_convert {

struct Options {
    std::filesystem::path root;    // the RTS installation
    std::string route;             // ROUTES/<route>
    std::filesystem::path project; // the project's folder (new, or empty)
    std::string id;                // the built route's id (default: <route>_openrts)
    // The route as the game sees it with the installation's mods (their
    // files over the route's); without, the route's own folder.
    bool with_mods = false;
    // The terrain made openRTS's own too (docs/editor.md 3.5): each MSTS
    // tile Terrain/<x>_<z>.terrain.json5 with its 2 m heights (as MSTS
    // draws the ground), its patches and its water; the MSTS tiles carried
    // all the same (the game draws the own ones).
    bool native_terrain = false;
    // Called with the files done and their number.
    std::function<void(std::size_t, std::size_t)> progress;
};

struct Report {
    std::size_t tiles = 0, objects = 0, copied = 0;
    std::size_t terrain_tiles = 0; // made openRTS's own (native_terrain)
    std::vector<std::string> terrain_failed;
    // The .trk made the route's scene (Scenes/route.scene.json5); false:
    // carried as it is (none, or it did not parse).
    bool route_made = false;
    // .w files that did not parse: carried as they are (the game reads them).
    std::vector<std::string> carried_tiles;
    // The track scene (Scenes/track.scene.json5): made, or why not ("" no TDB).
    bool track_made = false;
    std::string track_error;
    std::size_t track_pieces = 0, track_alignments = 0, track_joints = 0, track_free_ends = 0;
    // TDB sections not on their objects (missing, unknown shape, off them:
    // made alignments) and TDB links not joined.
    std::size_t track_missing_objects = 0, track_unknown_shapes = 0, track_off_objects = 0, track_links_left = 0;
    // The signals put on the track scene's objects (docs/editor.md stage
    // 5), their heads there and those kept as the TDB has them.
    std::size_t track_signals = 0, track_signal_heads = 0, track_signal_heads_kept = 0, track_signal_ways = 0, track_signal_links_not_ahead = 0;
    // The route database's SignalUnits: those on a signal, the named ones,
    // and the signals (each way its own) given theirs; why it did not read.
    std::size_t track_units = 0, track_units_matched = 0, track_units_named = 0, track_units_named_matched = 0, track_signal_units = 0;
    std::string track_units_error;
    std::size_t track_speed_posts = 0, track_speed_post_items = 0, track_speed_post_items_kept = 0;
    // The platforms, sidings (those kept as the TDB has them) and level
    // crossings (their items there, kept) of the track scene.
    std::size_t track_platforms = 0, track_sidings = 0, track_spans_kept = 0;
    std::size_t track_crossings = 0, track_crossing_items = 0, track_crossing_items_kept = 0;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};

[[nodiscard]] Report convert_route(const Options& options);

} // namespace openrts::route_convert
