// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A ZDS route's scenery as RTS's: route1.map's objects placed (Static), each
// object type of objects.ref a shape of the route's SHAPES (one a model,
// image and smoothing, however many types share it), the images used in its
// TEXTURES (textures.hpp), their _night variants in TEXTURES/NIGHT.
//
// The game's own library (data/global, data/traffic: signals, cabinets,
// trees, standing stock) goes once into ZDS_General, a folder of ROUTES
// beside the routes (convert_general_content); a route made for openRTS
// mounts it (ORTSAddMountRoutePath in its .trk) and places its shapes
// instead of converting the library's models and images into its own.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "route_writer.hpp"
#include "textures.hpp"

namespace openrts::zds {

// What is being done and how far along it is (0..1), from the working thread.
using Progress = std::function<void(const std::string& stage, double fraction)>;

// The game's library converted (convert_general_content), as its list says.
inline constexpr const char* general_route_id = "ZDS_General";
inline constexpr const char* general_list = "zds-general.txt";

struct GeneralContent {
    std::filesystem::path folder; // <ROUTES>/ZDS_General
    std::string steam_build;      // the ZDS build it was made from
    TextureTarget target = TextureTarget::openrts;
    bool winter = false;          // made with the winter images (TEXTURES/SNOW)
    struct Shape {
        std::string name; // its file name without .s
        std::size_t lamps{};
    };
    std::map<std::string, Shape> types; // a library type's name in lower case -> its shape
    // Its files' names (lower case, no extension): a route's own must not
    // take them (the route's folders come first, they would hide these).
    std::set<std::string> shape_names, texture_names;
    std::string error; // none there, or its list unreadable
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};

[[nodiscard]] GeneralContent load_general_content(const std::filesystem::path& routes_folder);

struct SceneryRequest {
    std::filesystem::path zds_folder;   // the ZDS route
    std::filesystem::path game_folder;  // ZDSimulator's (its data/global, data/traffic); empty: none
    std::filesystem::path route_folder; // the RTS route being written
    TextureTarget target = TextureTarget::openrts;
    double bc1_psnr = default_bc1_psnr;
    // ZDS's winter images (<name>_snow beside the day one) into
    // TEXTURES/SNOW, the shapes naming them (ESD_Alternative_Texture).
    bool winter = true;
    // The game's library converted: its types placed from it, not converted
    // again (the route then mounts it). Null: the route takes what it uses.
    const GeneralContent* general = nullptr;
    // Types (objects.ref records) wanted though the map places none: the
    // signals' models the game sets up itself (svetofor*.dat). Their shapes
    // and their lens configs come back in type_shapes / type_configs.
    std::vector<std::string> extra_types;
    Progress progress;
};

struct SceneryResult {
    std::vector<SceneryPlacement> placements;
    std::size_t objects{}, shapes{}, textures{}, night_textures{}, winter_textures{};
    std::size_t lamps{};           // lamps placed (ESD_LightSources of the lamps' shapes, lamps.hpp)
    std::size_t general_objects{}; // objects placed from ZDS_General
    std::size_t unknown_types{};   // map objects of no type in objects.ref
    std::size_t missing_models{};  // types whose model is not there (their objects left out)
    std::size_t failed_models{};   // models that could not be read or written
    std::size_t missing_textures{}, failed_textures{};
    std::map<std::string, std::size_t> texture_formats; // "DXT1", "BC7", ...
    std::uintmax_t source_bytes{}, ace_bytes{};
    std::vector<std::string> notes;
    std::vector<std::string> texture_report; // a line a texture: its size, alpha, BC1's PSNR, the format taken
    // The extra types' (lower case): their shape (x.s, the route's own or
    // ZDS_General's) and their signal config, ZDS's way: <record>.ini beside
    // the model, else data/global/signals/<record>.ini (none: not there).
    std::map<std::string, std::string> type_shapes;
    std::map<std::string, std::filesystem::path> type_configs;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};

[[nodiscard]] SceneryResult convert_scenery(const SceneryRequest& request);

struct GeneralRequest {
    std::filesystem::path game_folder;   // ZDSimulator's
    std::filesystem::path routes_folder; // ZDS_General goes in it (one it made before is replaced)
    std::string steam_build;
    TextureTarget target = TextureTarget::openrts;
    double bc1_psnr = default_bc1_psnr;
    bool winter = true; // as SceneryRequest's
    Progress progress;
};

// Every type of the game's library (data/global/objects.ref, then
// data/traffic/traffic.ref) into <routes>/ZDS_General: SHAPES, TEXTURES,
// TEXTURES/NIGHT, TEXTURES/SNOW and its list. `objects` counts the types
// converted.
[[nodiscard]] SceneryResult convert_general_content(const GeneralRequest& request);

} // namespace openrts::zds
