// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Shared materials (docs/editor.md 3.1, "Materials of their own"): a
// material in a file of its own (`Materials/steel.material.json5`,
// "openrts-material/1"), laid on the parts of any model by that model's
// material file (`material: "../Materials/steel.material.json5"`). The game
// knows only a model's own file (formats/material.hpp), so the build writes
// the shared one's fields out into it.

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/assets/import_message.hpp>
#include <openrts/formats/material.hpp>

namespace openrts::project {

inline constexpr std::uint32_t material_rule_version = 1;
inline constexpr std::string_view material_file_suffix = ".material.json5";

[[nodiscard]] bool material_file(std::string_view source);
// The model whose file `source` is ("Models/wagon.glb" of
// "Models/wagon.glb.material.json5"); "" for a material of its own (a shared
// one, a texture's).
[[nodiscard]] std::string material_model(std::string_view source);

// `path`, written in a file of the folder `from`, as a file of the folder
// `to` names the same one ("../Materials/steel.png"). The folders under
// Content/ ("" itself, "Models/wagon/"), '/' or '\' in `path`.
[[nodiscard]] std::string rebased_path(std::string_view path, std::string_view from, std::string_view to);

// The picture the build makes of a shared material that has none
// (base_color: null): its colour alone, so that both the renderers show it.
// Its name beside the material's file, and the PNG.
[[nodiscard]] std::string colour_picture_name(std::string_view material);
[[nodiscard]] std::string colour_picture(const formats::MaterialPatch& material);

// A shared material's patch as a model of the folder `to` has it ("Blocks/"
// ...): whole, its maps' paths from there; one with no picture has its
// colour's. `file`: its name from the folder `from`.
[[nodiscard]] formats::MaterialPatch placed_material(formats::MaterialPatch shared, std::string_view file, std::string_view from, std::string_view to);

struct WrittenOut {
    std::string text;    // the model's file with the shared materials' fields in it
    bool shared = false; // an entry names one (else `text` is the file as it was)
    struct File {
        std::string name; // from the model's folder
        bool found = false;
    };
    std::vector<File> files; // the shared materials it names
    std::vector<assets::ImportMessage> notes;
    std::string error; // the file does not parse
};
// `source`'s (a model's material file, from Content/) text as the game reads
// it; `read`: a file by its name from the model's folder, nullopt when it is
// not there. An entry's own fields lie over its shared material's; one whose
// shared material is missing or does not parse keeps its own alone.
[[nodiscard]] WrittenOut write_out_materials(std::string_view text, std::string_view source,
                                             const std::function<std::optional<std::string>(std::string_view file)>& read);

// Of a model's material file only which of its parts have shared materials
// (their entries without fields of their own), as text; "" none. It is all
// the model's own build takes of the file: a number changed in it does not
// import the model again.
[[nodiscard]] std::string shared_parts(std::string_view text);

} // namespace openrts::project
