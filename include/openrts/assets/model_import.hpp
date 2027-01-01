// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The model files made in other programs that openRTS takes as its own model
// (docs/editor.md 3.1, "The importers"): glTF 2.0 (assets/gltf_import.hpp),
// OBJ with its MTL (openRTS's own reader) and FBX (ufbx, third_party/ufbx).
// Here is what they have in common: which file is which, how it is read,
// and what an import finds besides the model.
//
// Every importer gives the same scene the same way round: the program's
// north (Blender's +Y) is MSTS's +Z, up is +Y, a unit is a metre. A part
// without a texture gets a small image of its colour (openRTS's RTS path
// draws a part without one black, as RTS does).
//
// OBJ: v (with colours), vt, vn, f of any number of corners and with
// negative numbers, o and g (a name ending in _LOD<n>: distance level n),
// usemtl, mtllib, s; normals it does not have are made by its smoothing
// groups, else where its faces meet at less than 40 degrees. OBJ has no
// hierarchy and no pivots: the model is one node, MAIN. The MTL: Kd, map_Kd,
// d / Tr / map_d, Ns, Pr, Pm, Ke and their maps, norm, map_Bump.
//
// FBX: the nodes with their names and hierarchy, their turn and scale put
// into the vertices, so that every node stands along the model's axes with
// its origin where the program has it (a WHEELS1 turns about its axle
// whatever the program's axes); the materials of the program's shader as
// metallic-roughness; the images beside the file or in it; the first uv
// sets; the animations' moves and turns at 30 frames a second; the distance
// levels by the names or by its LOD groups. A skeleton's skin is drawn as it
// stands; shape keys and curved surfaces are left out.

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/assets/import_message.hpp>
#include <openrts/assets/model.hpp>

namespace openrts::assets {

inline constexpr std::uint32_t obj_importer_version = 1;
inline constexpr std::uint32_t fbx_importer_version = 1;

// What a model file is by its name's (or a bare) extension, any case:
// .s, .gltf and .glb, .obj, .fbx.
enum class ModelFile : std::uint8_t { none, msts, gltf, obj, fbx };
[[nodiscard]] ModelFile model_file(std::string_view name) noexcept;
// The importers' names and versions as a built model keeps them
// (ModelOrigin); whether a built one is of the importer this program has.
[[nodiscard]] const char* importer_name(ModelFile kind) noexcept;
[[nodiscard]] std::uint32_t importer_version(ModelFile kind) noexcept;
[[nodiscard]] bool current_importer(std::string_view importer, std::uint32_t version) noexcept;

// Which of the file's axes points up. automatic: as the file says (glTF: Y),
// an OBJ's by its shape: Z when it stands on Z's zero and lies about Y's.
enum class UpAxis : std::uint8_t { automatic, y, z };

struct ModelImportOptions {
    float scale = 1.0f;               // times the unit
    bool mirror_z = true;             // the file's right-handed axes to MSTS's (false: as they are)
    std::vector<float> lod_distances; // the levels' distances, m (nearest first); empty: the file's, else 100 m times 4 to the n
    float unit = 0.0f;                // metres to one of the file's units; 0: as the file says, an OBJ's by its size
    UpAxis up = UpAxis::automatic;
    bool two_sided = false;           // every face drawn from behind too
    bool on_ground = false;           // moved: its middle over the origin, its lowest point on it
    // Whether a file is there, by its name relative to the model's folder.
    // With it a texture is also looked for beside the model and in the
    // folders of textures near it, and one that is nowhere is said and drawn
    // as its material's colour; without, the names stay as written.
    std::function<bool(std::string_view name)> exists;
};

// An image the file carries itself (a .glb's, an FBX's, a data URI's) or one
// the import made (a colour's): the build writes it beside the model as
// `name` (Model::images names it so).
struct ImportedImage {
    std::string name;
    std::string bytes;
    std::string extension; // ".png", ".jpg", ".bmp", ".tga"
};

// A file beside the model that it is made of, or that was looked for.
struct ImportedFile {
    std::string name;    // relative to the model's folder, '/': where it is; one not found: as the model names it
    std::string written; // an image: its path as the model has it (find_model_image finds it again); "" one opened by `name` alone
    bool found = false;
    bool read = false;   // its bytes are in the model (a .bin, an .mtl, an image looked into), not only its name
};

struct ModelImport {
    Model model; // its `error`: failure's text in English
    std::vector<ImportedImage> embedded;
    std::vector<ImportMessage> warnings;
    std::optional<ImportMessage> failure;
    std::vector<ImportedFile> files;
    // What it was read with.
    float unit = 1.0f; // metres to one of the file's units
    bool unit_guessed = false;
    UpAxis up = UpAxis::y;
    bool up_guessed = false;

    [[nodiscard]] bool ok() const noexcept { return model.ok(); }
};

// Reads a file the model names (a .bin, an .mtl, an image), by its name
// relative to the model's folder; nullopt when it is not there.
using ModelFileReader = std::function<std::optional<std::string>(std::string_view name)>;

// `name`: the model's file name (the images it carries are named after it).
[[nodiscard]] ModelImport import_obj(std::string_view bytes, std::string_view name, const ModelFileReader& read, const ModelImportOptions& options = {});
[[nodiscard]] ModelImport import_fbx(std::string_view bytes, std::string_view name, const ModelFileReader& read, const ModelImportOptions& options = {});
// Any of the three by its kind; never throws (no memory for a broken
// file's counts is the file's failure).
[[nodiscard]] ModelImport import_model(ModelFile kind, std::string_view bytes, std::string_view name, const ModelFileReader& read,
                                       const ModelImportOptions& options = {});

// Where an image a model names is, relative to the model's folder: as it is
// written; its file name beside the model or in a folder of textures near
// it (a path of another machine's disk is never opened, only its last names
// looked for); the same name as another kind of image openRTS reads.
// nullopt: nowhere.
[[nodiscard]] std::optional<std::string> find_model_image(std::string_view model_name, std::string_view written,
                                                          const std::function<bool(std::string_view name)>& exists);
// A file a model names (a .bin, an .mtl) relative to its folder, '/' its
// slashes; nullopt for a path of a disk, one with characters no file has or
// one of Windows's devices ("con.mtl"): not opened.
[[nodiscard]] std::optional<std::string> model_file_name(std::string_view written);

// A file that an .obj, an .mtl or an .fbx names, as it stands there: for
// what a file needs, where one is used and its name changed
// (project/references.hpp).
struct NamedFile {
    std::string name;               // as the file means it, its slashes as written
    std::string what;               // "mtllib", "map_Kd", "images[0]"
    int line = 0;                   // 1 the first; 0: not in a text
    std::size_t begin = 0, end = 0; // its bytes in the text; the same: not there in one piece
};
// An OBJ's material files and an MTL's maps; the text is UTF-8 or cp1251.
[[nodiscard]] std::vector<NamedFile> files_named_in_obj(std::string_view text);
[[nodiscard]] std::vector<NamedFile> files_named_in_mtl(std::string_view text);
// An FBX's images but those it carries; nullopt: it does not read, `why`.
[[nodiscard]] std::optional<std::vector<NamedFile>> files_named_in_fbx(std::string_view bytes, ImportMessage& why);

// How big the model is, m: its bounds along x (across), y (up), z (along).
[[nodiscard]] std::array<float, 3> model_size(const Model& model) noexcept;
// Its nearest level's triangles.
[[nodiscard]] std::size_t triangle_count(const Model& model) noexcept;

} // namespace openrts::assets
