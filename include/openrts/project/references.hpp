// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Which of a project's files use which (docs/editor.md, "Asset references"):
// the references are paths, so they are read out of the files: openRTS's own
// (scenes, materials, terrain, scattered instances, track pieces, .openrts,
// .rml and .rcss, project.json5) and the models' of other programs that are
// texts (glTF and GLB, OBJ and its MTL), which a move rewrites (move.hpp), and
// MSTS's carried in Content (.s, .w, .t, .trk, .env, .sms, .dat ...) and FBX,
// which are read only.
//
// A file that names others is a Source (project.hpp): the folder of the
// project it is in and its path there. What a reference leads to is always
// Content's, by its path in it ("SHAPES/box.s"), or the installation's.

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <openrts/core/virtual_path.hpp>
#include <openrts/project/project.hpp>
#include <openrts/project/walk.hpp>

namespace openrts::assets {
struct ScatterTile;
struct TerrainTile;
}
namespace openrts::scene {
class Scene;
}

namespace openrts::project {

// Where the game looks for a name, in this order.
enum class LookIn : std::uint8_t {
    content,              // the route's folder
    shapes,               // SHAPES, GLOBAL/SHAPES, then (a path with a folder) the route's folder
    textures,             // TEXTURES, GLOBAL/TEXTURES
    terrain_textures,     // TERRTEX
    environments,         // ENVFILES
    environment_textures, // ENVFILES/TEXTURES, GLOBAL/TEXTURES
    sounds,               // the file's folder, SOUND, GLOBAL/SOUND
    beside,               // the file's folder
    shape_images,         // a shape's image: TEXTURES, GLOBAL/TEXTURES, the shape's folder, its TEXTURES, the one beside it
    model_image,          // an image of the model a material is of, by its file name alone (a primitive's match)
    imported_images,      // a glTF's, an MTL's, an FBX's: as its importer looks (assets::find_model_image)
    imported_materials,   // an OBJ's .mtl: from its folder, else its name beside the .obj
};

// As a model's importer looks: about the model, in folders called after it
// too, so the file's whole name counts, not its folder alone.
[[nodiscard]] constexpr bool as_imported(const LookIn look) { return look == LookIn::imported_images || look == LookIn::imported_materials; }

// How the name stands in the file.
enum class Written : std::uint8_t {
    binary, // not in a text: read only
    json5,  // a JSON5 (JSON) string
    uri,    // the same, percent-encoded (glTF)
    msts,   // a word or a "quoted" one of an MSTS text
    markup, // the same in .rml and .rcss
    line,   // the rest of a line, blanks and all (OBJ, MTL)
};

struct Reference {
    std::string text; // the name as the file means it (its escapes read)
    LookIn look = LookIn::content;
    Written written = Written::binary;
    std::string what;          // the field: "Model", "TrackChainage.post_model", "base_color", "images[0]"
    std::uint32_t nth = 0;     // of its object's references of this field, from 0
    std::uint64_t object = 0;  // a scene's: the object's id (a .w's: its UiD)
    std::string object_name;
    int line = 0;              // 1 the first; 0 when not in a text
    std::uint32_t planted = 0; // a scatter tile's: its instances of this model
    std::uint32_t begin = 0, end = 0; // its bytes in the text, quotes with it
};

struct FileReferences {
    Source file;
    bool own = false; // a move rewrites it; MSTS's, FBX (and scripts): listed only
    std::vector<Reference> references;
    std::string error; // it did not read: no references known
    bool closed = false; // it is there and does not open: another program holds it, or it may not be read
};

// Whether a file is read for references, and whether a move rewrites it.
[[nodiscard]] bool holds_references(const Source& file);
[[nodiscard]] bool own_references(const Source& file);

// The fields of the scenes' components that name files, and where the game
// looks for them: the one list a scene is read by, rewritten by on the disk
// and in memory (a component of either registry with a new field of a file
// goes here; openrts.project_references tells when one is not).
struct NamingField {
    std::string_view component;
    std::string_view field; // "file"; in a list's items: "environments[].file"
    LookIn look = LookIn::content;
};
[[nodiscard]] std::span<const NamingField> naming_fields();
// Their MSTS blocks kept as they were: the files in them are listed, never
// changed. `as`: the MSTS file the blocks are of.
struct KeptBlocks {
    std::string_view component, field, as;
};
[[nodiscard]] std::span<const KeptBlocks> kept_blocks();
// Reference::what of a name in them.
inline constexpr std::string_view kept_block_name = "other";

// The model a material is of by its name ("house.gltf" of
// "house.gltf.material.json5"); nullopt: it is an image's.
[[nodiscard]] std::optional<Source> model_of_material(const Source& material);
// The references of `model` to its images that a material's match of the
// name `text` means: their file names alone count.
[[nodiscard]] std::vector<const Reference*> images_matched(const FileReferences& model, std::string_view text);

// The references of one file. A terrain tile .t reads its files from
// `folder` (the others nothing but `bytes`).
[[nodiscard]] FileReferences read_references(Source file, std::string_view bytes, const std::filesystem::path& folder = {});
// A scene as it is in memory, its references as its file would have them:
// their places in the text are not known.
[[nodiscard]] FileReferences scene_references(Source file, const scene::Scene& scene);

// The names in a scene in memory given anew: `name` is asked for each a
// move rewrites (as scene_references gives it), nullopt leaves it. Returns
// the ids of the objects changed.
std::vector<std::uint64_t> rename_in_scene(scene::Scene& scene, const std::function<std::optional<std::string>(const Reference&)>& name);
// The same of a ground tile in memory (the count of the names changed).
[[nodiscard]] FileReferences ground_references(Source file, const assets::TerrainTile& tile);
std::size_t rename_in_ground(assets::TerrainTile& tile, const std::function<std::optional<std::string>(const Reference&)>& name);
// The same of a tile's scattered instances. A model none of them is of (its
// file will not have it; the undo may bring one back) is
// unused_model_name's.
[[nodiscard]] FileReferences scatter_references(Source file, const assets::ScatterTile& tile);
std::size_t rename_in_scatter(assets::ScatterTile& tile, const std::function<std::optional<std::string>(const Reference&)>& name);
inline constexpr std::string_view unused_model_name = "models without instances";
// `texts`, one for each of `references`, for a renaming: each by its place.
[[nodiscard]] std::function<std::optional<std::string>(const Reference&)> names_by_place(const std::vector<Reference>& references,
                                                                                         const std::vector<std::optional<std::string>>& texts);

// The file's bytes with its references (as read_references gives them, in
// their order) saying `texts` instead, where one is given: the names alone
// change, every other byte stays. nullopt with `error` when that cannot be
// done (read only, not the text it was). `read`: what read_references gave
// of these very bytes, not to read them again.
[[nodiscard]] std::optional<std::string> rewrite_references(const Source& file, std::string_view bytes,
                                                            const std::vector<std::optional<std::string>>& texts, std::string& error,
                                                            const FileReferences* read = nullptr);

// What a reference leads to.
struct Found {
    enum class Where : std::uint8_t { missing, content, game } where = Where::missing;
    std::string path; // Content's: its path in it as the disk has it; the game's: "GLOBAL/SHAPES/x.s"; missing: as written
    bool operator==(const Found&) const = default;
};

// Content's files by their names in any case: what a reference is looked up
// in. A move asks the same of the files as they will be.
class ContentFiles {
public:
    // Whether the installation has a file ("GLOBAL/...", "ROUTES/<mount>/...").
    using InGame = std::function<bool(const core::VirtualPath&)>;

    ContentFiles() = default;
    ContentFiles(std::string route, std::vector<std::string> mounts, InGame in_game)
        : route_(std::move(route)), mounts_(std::move(mounts)), in_game_(std::move(in_game)) {}

    void add(const std::string& path);
    void remove(const std::string& path);
    // The file's name as the disk has it; nullopt: not there.
    [[nodiscard]] std::optional<std::string> spelled(std::string_view path) const;
    [[nodiscard]] bool has(const std::string_view path) const { return spelled(path).has_value(); }
    [[nodiscard]] std::size_t size() const noexcept { return files_.size(); }
    [[nodiscard]] const std::map<std::string, std::string>& all() const noexcept { return files_; } // by the folded name

    // Where a name of `file` leads.
    [[nodiscard]] Found find(const Source& file, LookIn look, std::string_view text) const;
    // The places it is looked for, in order: {the path in Content or the
    // game's, whether it is the game's}.
    [[nodiscard]] std::vector<std::pair<std::string, bool>> places(const Source& file, LookIn look, std::string_view text) const;
    // Whether the path as it is written leads to `found`: any program goes
    // that way, the search for a model's image by its name only openRTS.
    [[nodiscard]] bool as_written(const Source& file, LookIn look, std::string_view text, const Found& found) const;

    // The files that belong to `path` by its name alone (no reference says
    // so) and go where it goes: a shape's .sd, an OBJ's .mtl, a model's
    // .openrts and material, an image's material and its season's and night's
    // variants, the import settings.
    [[nodiscard]] std::vector<std::string> belongings(std::string_view path) const;
    // The other way round: whose belonging `path` is.
    [[nodiscard]] std::vector<std::string> owners(std::string_view path) const;

private:
    // Whether a file of this extension is in the folder itself.
    [[nodiscard]] bool beside_a(std::string_view folder, std::string_view extension) const;

    std::string route_;
    std::vector<std::string> mounts_;
    InGame in_game_;
    std::map<std::string, std::string> files_;
};

struct ScanOptions {
    ContentFiles::InGame in_game; // asked on the caller's thread
    // Files the editor holds changed and not saved, read by it: these
    // instead of the disk's.
    std::vector<FileReferences> unsaved;
    unsigned jobs = 4;
    const std::atomic<bool>* cancel = nullptr;
};

// Every file of a project with what it names, and who names each.
class References {
public:
    // One file's reference, with where it leads.
    struct Use {
        const FileReferences* file = nullptr;
        const Reference* reference = nullptr;
        const Found* found = nullptr;
    };

    // The project's files read; those of `before` whose size and time are
    // the same are taken from it. Null when cancelled.
    [[nodiscard]] static std::shared_ptr<const References> scan(const Project& project, const ScanOptions& options,
                                                                const References* before = nullptr);

    // «Что ему нужно»: the file's own references, as they stand in it (a
    // match of an image the model carries in itself is none).
    [[nodiscard]] std::vector<Use> needs(const Source& file) const;
    // «Где используется»: every reference that leads to it, by file. `game`:
    // the path is an installation's file ("GLOBAL/SHAPES/x.s").
    [[nodiscard]] std::vector<Use> used_by(std::string_view path, bool game = false) const;
    // Content's files, and the installation's ones referred to, of this file
    // name in any case.
    [[nodiscard]] std::vector<Found> named(std::string_view file_name) const;
    // The file's reading (its error); null when it holds none.
    [[nodiscard]] const FileReferences* file(const Source& file) const;
    [[nodiscard]] const ContentFiles& content() const noexcept { return content_; }
    // Every file with references, by its name.
    [[nodiscard]] std::vector<const FileReferences*> files() const;
    // The files that name a model's images: its own, and an OBJ's .mtl ones.
    [[nodiscard]] std::vector<const FileReferences*> image_lists(const Source& model) const;
    // References that lead nowhere.
    [[nodiscard]] std::size_t missing() const noexcept { return missing_; }
    // The project's folders that could not be read whole, by their names for
    // a person: what is in them is not known.
    [[nodiscard]] const std::vector<UnreadFolder>& unread() const noexcept { return unread_; }
    // Folders and files that are links to another place: such a folder is
    // not gone into.
    [[nodiscard]] const std::vector<Source>& links() const noexcept { return links_; }

private:
    struct Entry {
        std::shared_ptr<const FileReferences> read;
        std::uintmax_t size = 0;
        std::int64_t time = 0;
        bool unsaved = false;
        std::vector<std::uint32_t> found; // per reference, in found_
    };
    std::vector<Entry> entries_;
    std::unordered_map<std::string, std::uint32_t> by_name_; // by the folder and the folded path (name_key)
    std::vector<Found> found_;
    std::unordered_map<std::string, std::vector<std::pair<std::uint32_t, std::uint32_t>>> users_; // by the file led to (user_key): entry, reference
    ContentFiles content_;
    std::size_t missing_ = 0;
    std::vector<UnreadFolder> unread_;
    std::vector<Source> links_;
};

} // namespace openrts::project
