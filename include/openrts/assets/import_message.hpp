// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What an importer says of a model file (docs/editor.md 3.1): one of the
// texts below with its names and numbers apart, so that the editor says it
// in the interface's language (tr() of the text, the values put in its "%s"
// in order) and the build and its log in English. Every text is here, once:
// the translation's test goes over them (tests/ui_text_test.cpp).

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openrts::assets {

enum class ImportText : std::uint8_t {
    // The file is not taken.
    not_gltf,
    not_obj,
    not_fbx,
    old_fbx,
    cut_short,
    damaged,
    needs_extension,
    needs_unpacked,
    file_missing,
    no_faces,
    too_detailed,
    too_big,
    // Brought in from the disk (the editor's): it is not one of these.
    unreadable,
    other_program,
    archive,
    too_many_files,
    // Taken, with a word about it.
    files_left,
    left_behind,
    texture_missing,
    texture_unread,
    texture_kind,
    texture_uv_transform,
    texture_layers,
    material_missing,
    no_materials,
    lines_left_out,
    curves_left_out,
    skeleton_left_out,
    shape_keys_left_out,
    scale_keys_left_out,
    bump_left_out,
    breaks_rules,
    broken_vertices,
    broken_faces,
    detailed,
    unit_metres,
    unit_centimetres,
    unit_millimetres,
    up_is_z,
    // A model's shared materials (project/materials.hpp).
    shared_missing,
    shared_unread,
    count
};

[[nodiscard]] constexpr const char* import_text(const ImportText text) noexcept {
    switch (text) {
    case ImportText::not_gltf: return "not a glTF file, or a damaged one";
    case ImportText::not_obj: return "not an OBJ file, or a damaged one";
    case ImportText::not_fbx: return "not an FBX file, or a damaged one";
    case ImportText::old_fbx: return "an FBX of too old a version: save it again as FBX 2014 or later";
    case ImportText::cut_short: return "the file is cut short: copy or export it again";
    case ImportText::damaged: return "the file is damaged: export it again";
    case ImportText::needs_extension: return "it needs the glTF extension %s, which openRTS does not read: export it without";
    case ImportText::needs_unpacked: return "its geometry is compressed (%s): export it without the compression";
    case ImportText::file_missing: return "%s is not beside the model";
    case ImportText::no_faces: return "nothing to draw in it: no faces";
    case ImportText::too_detailed: return "too detailed: %s triangles, openRTS takes up to %s";
    case ImportText::too_big: return "the file takes too much memory";
    case ImportText::unreadable: return "the file cannot be read";
    case ImportText::other_program: return "%s files are not read: export the model as glTF (.glb), FBX or OBJ";
    case ImportText::archive: return "an archive: unpack it and bring in the folder";
    case ImportText::too_many_files: return "more than %s files in the folder: bring in the model's own one";
    case ImportText::files_left: return "not copied with it: %s";
    case ImportText::left_behind: return "%s is not copied: it lies too far from the model";
    case ImportText::texture_missing: return "no texture %s beside the model: its colour is drawn instead";
    case ImportText::texture_unread: return "the texture %s is damaged: its colour is drawn instead";
    case ImportText::texture_kind: return "the texture %s is of a kind openRTS does not read: save it as PNG";
    case ImportText::texture_uv_transform: return "%s: its maps are shifted or tiled differently, all drawn as the first";
    case ImportText::texture_layers: return "%s: of its layered textures one is drawn";
    case ImportText::material_missing: return "the material %s is not in the .mtl file";
    case ImportText::no_materials: return "no materials in the file %s";
    case ImportText::lines_left_out: return "points and lines are left out";
    case ImportText::curves_left_out: return "curved surfaces are left out: export them as polygons";
    case ImportText::skeleton_left_out: return "the skeleton is left out: drawn as it stands";
    case ImportText::shape_keys_left_out: return "shape keys (morph targets) are left out";
    case ImportText::scale_keys_left_out: return "scale animations are left out";
    case ImportText::bump_left_out: return "the bump map %s is left out: a normal map is what openRTS draws";
    case ImportText::breaks_rules: return "the file breaks its format's rules: read as far as it goes";
    case ImportText::broken_vertices: return "%s vertices with broken numbers: their faces are left out";
    case ImportText::broken_faces: return "%s faces with wrong vertex numbers are left out";
    case ImportText::detailed: return "very detailed: %s triangles";
    case ImportText::unit_metres: return "its unit is not in the file: metres taken by its size";
    case ImportText::unit_centimetres: return "its unit is not in the file: centimetres taken by its size";
    case ImportText::unit_millimetres: return "its unit is not in the file: millimetres taken by its size";
    case ImportText::up_is_z: return "which way is up is not in the file: Z taken by its shape";
    case ImportText::shared_missing: return "the material %s is not in the project: the part's own is drawn";
    case ImportText::shared_unread: return "the material does not read: %s";
    case ImportText::count: break;
    }
    return "";
}

// `text` with its "%s" replaced by the values in order.
[[nodiscard]] inline std::string fill_import_text(const std::string_view text, const std::vector<std::string>& values) {
    std::string out;
    std::size_t next = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 1 < text.size() && text[i + 1] == 's') {
            if (next < values.size()) out += values[next++];
            ++i;
        } else {
            out += text[i];
        }
    }
    return out;
}

struct ImportMessage {
    ImportText text = ImportText::damaged;
    std::vector<std::string> values;

    [[nodiscard]] std::string english() const { return fill_import_text(import_text(text), values); }
    bool operator==(const ImportMessage&) const = default;
};

// Said once, however many times it is met; at most 50 of a file.
inline void say(std::vector<ImportMessage>& messages, const ImportText text, std::vector<std::string> values = {}) {
    if (messages.size() >= 50) return;
    ImportMessage message{text, std::move(values)};
    for (const auto& said : messages)
        if (said == message) return;
    messages.push_back(std::move(message));
}

} // namespace openrts::assets
