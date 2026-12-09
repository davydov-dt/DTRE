#pragma once

// An RTS (MSTS) route made an openRTS project (docs/editor.md, 2.5), one
// way only. Each WORLD/w-*.w becomes Scenes/tiles/<x>_<z>.scene.json5
// (assets/world_scene.hpp: every value kept, built back bit for bit); every
// other file of the route goes into Content/ as it is: SHAPES, TEXTURES,
// TERRTEX, ENVFILES, SOUND and MATERIALS as sources, the terrain, the TDB,
// tsection.dat, sigcfg/sigscr, PATHS, ACTIVITIES, the .trk and the other
// .dat files carried until their stages. The original is only read.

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
    // Called with the files done and their number.
    std::function<void(std::size_t, std::size_t)> progress;
};

struct Report {
    std::size_t tiles = 0, objects = 0, copied = 0;
    // The .trk made the route's scene (Scenes/route.scene.json5); false:
    // carried as it is (none, or it did not parse).
    bool route_made = false;
    // .w files that did not parse: carried as they are (the game reads them).
    std::vector<std::string> carried_tiles;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};

[[nodiscard]] Report convert_route(const Options& options);

} // namespace openrts::route_convert
