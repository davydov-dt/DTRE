// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Building a project into a route (docs/editor.md, 2.3). Every file of
// Content/ goes to its importer by its extension or is carried over as it
// is:
//   .s                     -> <file>.orc, a model (its .sd's data in it)
//   .gltf .glb .obj .fbx   -> <file>.orc, a model, the images it carries
//                             beside it (assets/model_import.hpp)
//   .ace .png .bmp .tga    -> <file>.orc, a texture
//   <model>.material.json5 -> itself, the shared materials it names written
//                             out in it (project/materials.hpp); a shared
//                             one: itself, and its colour's picture
//   <file>.import.json5    -> read as <file>'s import settings, not carried
//   anything else          -> carried over as it is
// Scenes/**/*.scene.json5, Terrain/<x>_<z>.terrain.json5 (its images
// beside it: assets/terrain_tile.hpp) and Scatter/<x>_<z>.scatter.json5 (a
// tile's scattered instances: assets/scatter.hpp) are built under the same
// folders.
// A prefab (Content's *.prefab.json5, scene/prefab.hpp) has no output of
// its own: each scene using it is built with its objects in place of its
// copies; the prefab's file is part of those scenes' keys.
// Trains/ (the project's consists and its cars' data) is carried over as it
// is into the route's Trains/, its CONSISTS into CONSISTS_RTS, where the
// game looks for a consist first; the manifest says it is there, and the
// game on this route has it over TRAINS (assets::mount_route_trains). A
// consist with cars that are nowhere is carried too, and told
// (BuildReport::trains).
// A file's key is its bytes, its import settings, the rule and its version
// and the bytes of what it depends on (a .s: its .sd; a glTF, an OBJ, an
// FBX: every file its importer looked for, where it is, and the bytes of
// those it read, as it read them); a file whose key and outputs are as the
// last build left them (Library/build.db) is skipped.
// The files are built in parallel, each written atomically; the outputs of
// sources that are gone are deleted; the manifest (route.orc) is written
// last. A folder that could not be read whole is a source that failed: what
// was built of its files stays, and none of them counts as gone.
//
// The track (docs/editor.md stage 4, part 6): with a track scene
// (Scenes/track.scene.json5) the route's <route>.tdb and tsection.dat are
// built of it (track/build.hpp) instead of carried over: Content's .tdb (a
// converted route's) gives the numbers and the items, Content's
// tsection.dat goes first in the built one, Scenes/track_ids.json5 keeps
// the numbers (the build writes it). The tiles' copies of the TrackObj and
// Dyntrack the converted TDB lies on are left out of the built tile scenes:
// the track scene stands for them. The scene's train paths are written as
// PATHS/<file>.pat (project/train_paths.hpp) beside Content's own, which
// are carried over as they are. Content's .rtsdb goes in with its signals'
// units as the scene has them (project/signal_units.hpp); one another
// program changed in the built route since (rts_server's console) is kept
// in Library before it is written over.

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <openrts/assets/model_import.hpp>
#include <openrts/core/hash.hpp>
#include <openrts/formats/track_database.hpp>
#include <openrts/formats/track_sections.hpp>
#include <openrts/project/project.hpp>
#include <openrts/project/signal_units.hpp>
#include <openrts/scene/prefab.hpp>
#include <openrts/track/build.hpp>
#include <openrts/track/library.hpp>

namespace openrts::core {
class Vfs;
}

namespace openrts::project {

// The rules' versions (part of every key: a new one builds its outputs again).
// 2: what an importer looked at in the key; 3: a part's shared material
// instead of the model's own.
inline constexpr std::uint32_t model_rule_version = 3;
inline constexpr std::uint32_t texture_rule_version = 1;
inline constexpr std::uint32_t copy_rule_version = 1;
// 2: the editor's own components (EditorState) left out.
inline constexpr std::uint32_t scene_rule_version = 2;
inline constexpr std::uint32_t terrain_rule_version = 1;
inline constexpr std::uint32_t scatter_rule_version = 1;
// Of the scenes with prefabs' copies in them.
inline constexpr std::uint32_t prefab_rule_version = 1;
// The track built of the track scene (stage 4, part 6).
inline constexpr std::uint32_t track_rule_version = 1;
inline constexpr std::uint32_t manifest_version = 1;

// scene: Scenes/**/*.scene.json5, built into the route's Scenes/ (a tile's
// scene is what the game reads for its WORLD tile, assets/world_scene.hpp).
// terrain: Terrain/<x>_<z>.terrain.json5, built into the route's Terrain/
// (assets/terrain_tile.hpp); its images are part of its key.
// scatter: Scatter/<x>_<z>.scatter.json5, built into the route's Scatter/
// (assets/scatter.hpp).
// prefab: Content's *.prefab.json5: read through, nothing written.
// material: *.material.json5 (project/materials.hpp).
enum class Rule : std::uint8_t { model, texture, copy, settings, scene, terrain, scatter, prefab, material };
// The images a terrain tile's source reads beside it, by their suffix after
// "<x>_<z>".
inline constexpr const char* terrain_image_suffixes[] = {".height.png", ".splat0.png", ".splat1.png", ".holes.png", ".water.png"};
[[nodiscard]] Rule rule_for(const std::filesystem::path& file);

// A file's import settings (<file>.import.json5), only what differs from
// the default.
struct ImportSettings {
    // Models.
    float scale = 1.0f;
    std::vector<float> lod_distances; // empty: the file's
    bool mirror_z = true;             // glTF: its right-handed axes made MSTS's (false: as they are)
    // Of a glTF, an OBJ, an FBX (assets::ModelImportOptions).
    float unit = 0.0f; // metres to its unit ("m", "cm", "mm", "in", "ft" or a number); 0: told or guessed
    assets::UpAxis up = assets::UpAxis::automatic; // "y", "z"
    bool two_sided = false;
    bool on_ground = false;
    // A contact line's mast: where the messenger and the contact wire are
    // fixed on it, m from its axis towards the track and over the rail heads
    // (mast: { messenger: [3.4, 8.05], contact: [3.1, 6.25] }; none: 0).
    std::array<double, 2> mast_messenger{}, mast_contact{};
    // Textures.
    std::uint32_t max_size = 0; // 0: as it is; else halved until no side is larger
    bool mipmaps = true;        // false: none kept (the renderer makes its own)
    std::string kind;           // "colour" / "data"; kept for the renderer's later use
    std::string compression;    // "auto", "bc7", "none"; likewise
    std::string text;           // the file's text, part of the key
};
// Nullopt with `error` (with its line) when the file is wrong.
[[nodiscard]] std::optional<ImportSettings> parse_import_settings(std::string_view text, std::string& error);
// The file's text for `settings` (its `text` aside): only what differs from
// the default; "" when nothing does.
[[nodiscard]] std::string import_settings_text(const ImportSettings& settings);
// Its "mast" member's value.
[[nodiscard]] std::string import_mast_text(const std::array<double, 2>& messenger, const std::array<double, 2>& contact);
// What of them an importer takes.
[[nodiscard]] assets::ModelImportOptions model_import_options(const ImportSettings& settings);

struct BuildOptions {
    std::filesystem::path installation; // for the default output folder
    std::filesystem::path output;       // overrides the project's
    unsigned jobs = 0;                  // 0: the processor's threads
    std::string version;                // openRTS's, in the manifest
    // Builds only these sources (a folder: the files in it), then the
    // manifest; empty: every file (the hot reload's partial build).
    std::vector<Source> only;
    // Builds `only`'s sources even when nothing changed ("Import again").
    bool rebuild = false;
    // The installation's files as the game sees them (its packs and mods
    // too), to look for the cars of the project's consists; none: mounted
    // from `installation` when a consist needs it.
    std::shared_ptr<const core::Vfs> game;
    // Added to every key (tests: a new importer version).
    std::uint64_t salt = 0;
    // Told of each file beside a model its importer has just read (tests: a
    // file that changes while the model is built).
    std::function<void(const std::filesystem::path& file)> model_read;
    std::function<void(std::size_t done, std::size_t total)> progress;
    const std::atomic<bool>* cancel = nullptr;
};

// A source's state after a build.
struct SourceState {
    Source source; // a folder: it could not be read whole
    enum class State : std::uint8_t { built, skipped, failed, carried } state = State::built;
    std::string message; // a failure's, or what the build has to say of it
    // The same of a model, for the interface's language (empty: only
    // `message` says it).
    std::vector<assets::ImportMessage> notes;
    // The same of a prefab, or of a scene with a copy of one.
    std::optional<scene::PrefabProblem> prefab;
    std::vector<std::string> outputs;
};

// A source of Content that is gone, and the files with the same bytes that
// appeared since: it was moved or renamed outside the editor (to one of
// them). Known by the fingerprints in Library/build.db.
struct MovedOutside {
    std::string from; // both in Content
    std::vector<std::string> to; // several: nobody knows which
    bool operator==(const MovedOutside&) const = default;
};

// What is wrong with a file of Trains/, carried over all the same.
struct TrainProblem {
    // no_cars: a consist's cars that are neither in the project nor in the
    // game (`cars`); unreadable: a consist that does not read (`detail`);
    // no_car: a car's data whose car is not there.
    enum class Kind : std::uint8_t { no_cars, unreadable, no_car } kind = Kind::no_cars;
    Source source;
    std::string name;              // the consist's, the car's file as TRAINSET has it
    std::vector<std::string> cars; // "<folder>/<car>.wag", each once, in the train's order
    std::string detail;
    bool operator==(const TrainProblem&) const = default;
};
// For a person, in the interface's language.
[[nodiscard]] std::string train_problem_text(const TrainProblem& problem);

// What the built route has of Trains/.
struct BuiltTrains {
    std::size_t files = 0;             // all of them
    std::vector<std::string> consists; // their names
    std::vector<std::string> cars;     // the cars with data of the project's: "<folder>/<car>.wag"
    std::vector<TrainProblem> problems;
    bool cars_known = true; // false: no installation to look for the cars in
};

struct BuildReport {
    std::filesystem::path output;
    std::vector<SourceState> sources;
    std::vector<std::string> deleted; // outputs whose source is gone
    std::vector<MovedOutside> moved;  // every one known, till it is forgotten or back
    BuiltTrains trains;               // of all of Trains/, whatever this build made of it
    std::size_t built = 0, skipped = 0, failed = 0;
    core::Hash128 hash{}; // of every source's key
    std::string error;    // the build could not run
    [[nodiscard]] bool ok() const noexcept { return error.empty() && failed == 0; }
};

[[nodiscard]] BuildReport build_project(const Project& project, const BuildOptions& options);

// The sources gone that are no longer to be looked for (BuildReport::moved).
// Not while a build runs. False: build.db cannot be written.
bool forget_gone(const Project& project, const std::vector<std::string>& sources);

// What a project's track is built with (above): GLOBAL's tsection.dat (the
// installation's, else the one two folders above `output`) with Content's
// over it, Content's .tdb, its own pieces (.trackpiece.json5 anywhere in
// Content, track/library.hpp), the numbers kept. `error` when GLOBAL's is
// not found or a file does not read.
struct TrackInputs {
    std::shared_ptr<const formats::TrackSectionLibrary> sections;
    std::shared_ptr<const track::OwnPieces> pieces;
    std::string route_sections;                            // Content/tsection.dat's bytes (may be empty)
    std::shared_ptr<const formats::TrackDatabase> original; // Content's .tdb (none: a route of the editor's own)
    std::string database_name;                             // the built .tdb's: the original's, else <id>.tdb
    std::set<track::WorldKey> stood_for;                   // the original's world objects (track_database_objects)
    track::TrackIds ids;
    SignalDatabaseFile signal_database; // Content's .rtsdb (not in the key: the track does not follow from it)
    core::Hash128 key{}; // of the files' bytes (not the numbers': they follow from the scene)
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};
[[nodiscard]] TrackInputs read_track_inputs(const Project& project, const std::filesystem::path& installation,
                                            const std::filesystem::path& output = {});
// The project's track scene built with them (the numbers kept in `inputs`).
[[nodiscard]] track::BuiltTrack build_project_track(const scene::Scene& track_scene, const TrackInputs& inputs);

// The manifest of a built route (route.orc at its root).
struct RouteManifest {
    std::string id, name, version;
    std::uint32_t build = 0; // counts the builds (its last one that changed anything)
    core::Hash128 hash{};
    std::int32_t start_tile_x = 0, start_tile_z = 0;
    std::vector<std::pair<std::int32_t, std::int32_t>> tiles; // the world tiles (WORLD/w-*.w)
    std::string description;                                  // the route's .trk, as text
    std::vector<std::string> mounts;
    std::string converted_from;
    bool trains = false; // the project's Trains/ is in it: the game has it over TRAINS on this route
};
[[nodiscard]] std::string manifest_bytes(const RouteManifest& manifest);
[[nodiscard]] std::optional<RouteManifest> read_manifest(std::string_view bytes, std::string& error);

// The built route as one pack: <output>.zip beside its folder, mounted as
// ROUTES/<id> as the folder is; false with `error`.
bool pack_built_route(const std::filesystem::path& built, std::string& error);

// Writes `bytes` to `file` through a temporary file and a rename. `still`
// is asked right before the rename: false leaves the file as it is.
bool write_file_atomically(const std::filesystem::path& file, std::string_view bytes, const std::function<bool()>& still = {});

} // namespace openrts::project
