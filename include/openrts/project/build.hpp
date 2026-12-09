#pragma once

// Building a project into a route (docs/editor.md, 2.3). Every file of
// Content/ goes to its importer by its extension or is carried over as it
// is:
//   .s                     -> <file>.orc, a model (its .sd's data in it)
//   .ace .png .bmp .tga    -> <file>.orc, a texture
//   <file>.import.json5    -> read as <file>'s import settings, not carried
//   anything else          -> carried over as it is
// Scenes/**/*.scene.json5 and Terrain/<x>_<z>.terrain.json5 (its images
// beside it: assets/terrain_tile.hpp) are built under the same folders.
// A file's key is its bytes, its import settings, the rule and its version
// and the bytes of what it depends on (a .s: its .sd); a file whose key and
// outputs are as the last build left them (Library/build.db) is skipped.
// The files are built in parallel, each written atomically; the outputs of
// sources that are gone are deleted; the manifest (route.orc) is written
// last.

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <openrts/core/hash.hpp>
#include <openrts/project/project.hpp>

namespace openrts::project {

// The rules' versions (part of every key: a new one builds its outputs again).
inline constexpr std::uint32_t model_rule_version = 1;
inline constexpr std::uint32_t texture_rule_version = 1;
inline constexpr std::uint32_t copy_rule_version = 1;
// 2: the editor's own components (EditorState) left out.
inline constexpr std::uint32_t scene_rule_version = 2;
inline constexpr std::uint32_t terrain_rule_version = 1;
inline constexpr std::uint32_t manifest_version = 1;

// scene: Scenes/**/*.scene.json5, built into the route's Scenes/ (a tile's
// scene is what the game reads for its WORLD tile, assets/world_scene.hpp).
// terrain: Terrain/<x>_<z>.terrain.json5, built into the route's Terrain/
// (assets/terrain_tile.hpp); its images are part of its key.
enum class Rule : std::uint8_t { model, texture, copy, settings, scene, terrain };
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
    // Textures.
    std::uint32_t max_size = 0; // 0: as it is; else halved until no side is larger
    bool mipmaps = true;        // false: none kept (the renderer makes its own)
    std::string kind;           // "colour" / "data"; kept for the renderer's later use
    std::string compression;    // "auto", "bc7", "none"; likewise
    std::string text;           // the file's text, part of the key
};
// Nullopt with `error` (with its line) when the file is wrong.
[[nodiscard]] std::optional<ImportSettings> parse_import_settings(std::string_view text, std::string& error);

struct BuildOptions {
    std::filesystem::path installation; // for the default output folder
    std::filesystem::path output;       // overrides the project's
    unsigned jobs = 0;                  // 0: the processor's threads
    std::string version;                // openRTS's, in the manifest
    // Builds only these sources (relative to Content/, '/'; a folder: the
    // files in it), then the manifest; empty: every file (the hot
    // reload's partial build).
    std::vector<std::string> only;
    // Builds `only`'s sources even when nothing changed ("Import again").
    bool rebuild = false;
    // Added to every key (tests: a new importer version).
    std::uint64_t salt = 0;
    std::function<void(std::size_t done, std::size_t total)> progress;
    const std::atomic<bool>* cancel = nullptr;
};

// A source's state after a build.
struct SourceState {
    std::string source; // relative to Content/
    enum class State : std::uint8_t { built, skipped, failed, carried } state = State::built;
    std::string message; // a failure's
    std::vector<std::string> outputs;
};

struct BuildReport {
    std::filesystem::path output;
    std::vector<SourceState> sources;
    std::vector<std::string> deleted; // outputs whose source is gone
    std::size_t built = 0, skipped = 0, failed = 0;
    core::Hash128 hash{}; // of every source's key
    std::string error;    // the build could not run
    [[nodiscard]] bool ok() const noexcept { return error.empty() && failed == 0; }
};

[[nodiscard]] BuildReport build_project(const Project& project, const BuildOptions& options);

// The manifest of a built route (route.orc at its root).
struct RouteManifest {
    std::string id, name, version;
    std::uint32_t build = 0; // counts the builds
    core::Hash128 hash{};
    std::int32_t start_tile_x = 0, start_tile_z = 0;
    std::vector<std::pair<std::int32_t, std::int32_t>> tiles; // the world tiles (WORLD/w-*.w)
    std::string description;                                  // the route's .trk, as text
    std::vector<std::string> mounts;
    std::string converted_from;
};
[[nodiscard]] std::string manifest_bytes(const RouteManifest& manifest);
[[nodiscard]] std::optional<RouteManifest> read_manifest(std::string_view bytes, std::string& error);

// The built route as one pack: <output>.zip beside its folder, mounted as
// ROUTES/<id> as the folder is; false with `error`.
bool pack_built_route(const std::filesystem::path& built, std::string& error);

// Writes `bytes` to `file` through a temporary file and a rename.
bool write_file_atomically(const std::filesystem::path& file, std::string_view bytes);

} // namespace openrts::project
