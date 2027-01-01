// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// An openRTS project (docs/editor.md, 2.3): a folder of sources built into
// a route.
//
//   <folder>/
//     project.json5   name, route id, first tile, mounts, where to build,
//                     what it was converted from, folders for dropped files
//     Scenes/         route.scene.json5, tiles/<x>_<z>.scene.json5
//     Content/        what ROUTES/<id>/ holds (SHAPES, TEXTURES, ...)
//     Terrain/ Overlays/
//     Scatter/        <x>_<z>.scatter.json5: what the scatter brush planted
//     Trains/         its trains, laid out as the game's TRAINS: CONSISTS/ the
//                     project's consists (.con), TRAINSET/<folder>/ its cars'
//                     data (<car>.wag.openrts, .eng.openrts) and cars
//     Library/        the build's cache: build.db (may be deleted)
//     Trash/          removed tiles' files, to be put back (not built)

#include <openrts/formats/route_world.hpp>

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace openrts::project {

inline constexpr const char* project_file_name = "project.json5";

// The track's limits the editor's checks hold it to (docs/editor.md stage
// 4, part 5; track/check.hpp); under them a warning. The main tracks'
// radius from a railwayman (300 m in the mountains up to 2000 m on a
// high-speed line); the rest our assumptions: station tracks' radius,
// their grade 1.5 per mille (2.5 in hard conditions), cant's run-out
// 1 mm a metre usually and 3 at most (told past 3). project.json5 has
// them only when changed. The Problems list hides what is past them till
// its kind is ticked (`listed`, kept in the project): railwaymen found
// the radius hints needless.
struct TrackLimits {
    double min_radius_main = 300.0;    // m: main tracks
    double min_radius_station = 200.0; // m: station tracks (an assumption)
    double max_grade_main = 30.0;      // per mille
    double max_grade_station = 1.5;    // per mille (2.5 in hard conditions)
    double max_cant = 150.0;           // mm
    double max_cant_ramp = 3.0;        // mm per metre
    double transition_radius = 3000.0; // m: a sharper curve meets a straight through a transition curve
    bool listed = false;               // the Problems list shows the issues past them
    bool operator==(const TrackLimits&) const = default;
};

// What the Ground window's "Add ground" gives a new tile (docs/editor.md,
// "Adding ground"); project.json5 has it only when set. `height`: the new
// ground's height where no ground is beside it (unset: the view's ground
// when the tool is first used). The ground it is covered with when no tile
// beside it has any: a .material.json5 of the route (`material`, its
// textures repeating every `tiling` m), or an MSTS terrain texture of the
// route's TERRTEX (`texture` and its `microtexture`: a converted route's
// ground); neither: the ground the project's tiles have most.
struct NewGround {
    std::optional<double> height;
    std::string material;
    double tiling = 4.0;
    std::string texture;
    std::string microtexture;
    [[nodiscard]] bool empty() const noexcept { return !height && material.empty() && texture.empty(); }
    bool operator==(const NewGround&) const = default;
};

struct Project {
    std::filesystem::path root; // the project's folder
    std::string name;
    std::string id; // the route's folder name: ROUTES/<id>
    std::int32_t start_tile_x = 0, start_tile_z = 0;
    std::vector<std::string> mounts; // other routes it uses (ORTSAddMountRoutePath)
    std::filesystem::path output;    // where it is built; empty: <installation>/ROUTES_OPENRTS/<id>
    std::string converted_from;      // "ROUTES/Kuban_RTS" for a converted route
    // Where files dropped in go, by kind: models, textures, sounds, scripts,
    // other (relative to the project).
    std::map<std::string, std::string> drop_folders;
    TrackLimits track_limits;
    NewGround new_ground;

    [[nodiscard]] std::filesystem::path content() const { return root / "Content"; }
    [[nodiscard]] std::filesystem::path scenes() const { return root / "Scenes"; }
    // Its own terrain tiles' sources (assets/terrain_tile.hpp).
    [[nodiscard]] std::filesystem::path terrain() const { return root / "Terrain"; }
    // Its tiles' scattered instances' sources (assets/scatter.hpp).
    [[nodiscard]] std::filesystem::path scatter() const { return root / "Scatter"; }
    // The ground's covers: a picture put there is one at once (docs/editor.md
    // 3.3). Content/Ground, or where drop_folders has it ("ground").
    [[nodiscard]] std::filesystem::path ground() const;
    // Its consists and its cars' data, as TRAINS has them (build.hpp).
    [[nodiscard]] std::filesystem::path trains() const { return root / "Trains"; }
    [[nodiscard]] std::filesystem::path library() const { return root / "Library"; }
    // Tiles the Ground window's "Remove a tile" took away, their files kept
    // till deleted for good there (docs/editor.md, "The trash"); neither
    // built nor watched.
    [[nodiscard]] std::filesystem::path trash() const { return root / "Trash"; }
    // Where it is built for an installation at `installation`.
    [[nodiscard]] std::filesystem::path output_for(const std::filesystem::path& installation) const;
};

// The project's folder a source is in. Told apart from the source's path:
// Content may have a folder Scenes or a file project.json5 of its own, and
// they are not the project's.
enum class Root : std::uint8_t { content, scenes, terrain, scatter, trains, project };

// A source file of the project (or a folder of them).
struct Source {
    Root root = Root::content;
    std::string path; // from that folder, '/' ("SHAPES/box.s"); the project's own file: "project.json5"
    auto operator<=>(const Source&) const = default;
};
// Where it is on the disk.
[[nodiscard]] std::filesystem::path source_file(const Project& project, const Source& source);
// As it is told to a person: Content's by its path in it, "Scenes/...",
// "Terrain/...", "Scatter/...", "Trains/...", "project.json5"; Content's own that would read
// as one of those with "Content/" before it.
[[nodiscard]] std::string shown_name(const Source& source);
// The other way round. A name no source has is Content's.
[[nodiscard]] Source source_named(std::string_view shown);

// A route id: letters, digits, '_', '-' and '.', not starting with a dot.
[[nodiscard]] bool valid_route_id(std::string_view id);
// The id a route's name gives: Cyrillic letters in Latin ones, the blanks
// '_', what an id may not hold left out ("Новый путь 2": "Novyy_put_2").
[[nodiscard]] std::string route_id_of(std::string_view name);

// The folder's project.json5; nullopt with `error` (with its line) when it
// is missing or wrong.
[[nodiscard]] std::optional<Project> load_project(const std::filesystem::path& folder, std::string& error);
// project.json5's text for `project`.
[[nodiscard]] std::string project_text(const Project& project);
// Writes project.json5 (atomically); false with `error`.
bool save_project(const Project& project, std::string& error);
// The drop folders of these kinds under other names, in project.json5 alone
// where they are written: the rest of the file stays to the letter, with its
// comments and what was changed by hand. False with `error`: nothing written.
bool rename_drop_folders(const std::filesystem::path& root, const std::map<std::string, std::string>& folders, std::string& error);
// A new project in `folder` (made when missing, it must hold no
// project.json5): its folders and project.json5.
[[nodiscard]] std::optional<Project> create_project(const std::filesystem::path& folder, const std::string& name, const std::string& id,
                                                    std::string& error);

// A new project's first ground: its start tile flat at 0 m under a grid of
// metres, a cover of the project's own in ground() (drawn here: squares of
// 10 m, a line a metre), which "Add ground" gives the next tiles too
// (new_ground). `project` and its project.json5 are changed. False with
// `error`.
inline constexpr const char* ground_grid_material = "grid.material.json5";
inline constexpr const char* ground_grid_picture = "grid.png";
inline constexpr double ground_grid_repeat = 20.0; // m
bool write_first_ground(Project& project, std::string& error);

// The route a project describes by itself: RouteID its id, Name its name,
// RouteStart at its first tile's centre. A new project's route scene, and
// the build's .trk for a project with none.
[[nodiscard]] formats::RouteDefinition project_route_definition(const Project& project);
// Scenes/route.scene.json5 with a Route of project_route_definition (its
// .trk <id>.trk): what the editor's "New project" makes, so that the
// route built from it opens and its description is edited as the
// converted routes' is. False with `error`; one already there is kept.
bool write_route_scene(const Project& project, std::string& error);

// The default folder for projects: <Documents>/openRTS/Projects.
[[nodiscard]] std::filesystem::path default_projects_folder();

} // namespace openrts::project
