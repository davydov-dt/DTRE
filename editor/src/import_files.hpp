// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Models brought into the project from the disk (docs/editor.md 2.3,
// "Models from the disk") without their window (asset_import.hpp): what a
// model's file is made of and how big it comes out, its unit and which way
// is up guessed when the file does not say; what is copied where; the files
// put into the project and taken out again, a step of the undo.

#include <openrts/assets/model_import.hpp>
#include <openrts/project/build.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace openrts::editor {

// A worker's: how far it is, and the window's word to stop.
struct ImportProgress {
    std::atomic<std::uint64_t> done{0}, total{0}; // models read, then bytes copied
    std::atomic<bool> cancel{false};
};

// A model as its file has it.
struct ModelOnDisk {
    std::filesystem::path file;
    project::ImportSettings settings; // its .import.json5's, else what was guessed
    bool own_settings = false;        // it has an .import.json5
    float unit = 1.0f;                // metres to one of the file's units
    bool unit_guessed = false;        // by its size: the file does not say
    assets::UpAxis up = assets::UpAxis::y;
    std::array<float, 3> size{};      // m: across, up, along
    std::size_t triangles = 0, images = 0;
    std::optional<assets::ImportMessage> failure; // why it is not taken
    std::vector<assets::ImportMessage> notes;     // what was left out or is missing
    std::vector<std::string> files;               // what it is made of besides itself, relative to its folder
    std::vector<std::uint8_t> picture;            // model_picture_size a side, RGBA8: a person beside it, for its size
};
inline constexpr std::uint32_t model_picture_size = 288;
// Never throws. `picture`: drawn too (its textures read: slower);
// `settings`: instead of its .import.json5's and of guessing.
[[nodiscard]] ModelOnDisk read_model(const std::filesystem::path& file, bool picture, const std::optional<project::ImportSettings>& settings = std::nullopt);
// A model of another program that openRTS reads: a .gltf, .glb, .obj, .fbx
// (an MSTS .s goes in as before, with its .sd: project_work.hpp).
[[nodiscard]] bool foreign_model(const std::filesystem::path& file);
// The importer's words in the interface's language.
[[nodiscard]] std::string import_words(const assets::ImportMessage& message);
// The same by itself, not after a file's name: with a capital letter.
[[nodiscard]] std::string import_sentence(const assets::ImportMessage& message);

struct FileToCopy {
    std::filesystem::path from;
    std::string to;                  // relative to the group's folder, '/'
    std::optional<std::string> text; // written instead of a copy, unless there is one already
};
// Files that come together: a model with what it needs, or a folder whole.
struct ImportGroup {
    std::string folder;           // its own one among the models; "" a file alone
    std::filesystem::path source; // where it is from
    std::vector<FileToCopy> files;
    struct Named {
        std::string to; // one of `files`
        ModelOnDisk model;
        std::vector<assets::ImportMessage> left; // what is not copied with it
    };
    std::vector<Named> models;
};
struct ImportPlan {
    std::vector<ImportGroup> groups;
    // What has no model of another program in it, by the project's drop
    // folder it goes to (project_work.hpp's drop_kind).
    std::map<std::string, std::vector<std::filesystem::path>> rest;
};
[[nodiscard]] ImportPlan plan_import(const std::vector<std::filesystem::path>& dropped, ImportProgress* progress = nullptr);

// The group's files whose names others have in `folder` (one with the same
// bytes is there already: not taken).
[[nodiscard]] std::vector<std::string> taken_names(const ImportGroup& group, const std::filesystem::path& folder);
// The group under the first free name ("wagon (2)").
void renumber(ImportGroup& group, const std::filesystem::path& folder);

// Files put into the project, a step back and forth: taken out they lie in
// `keep` (Library/Undo/...), as do those they replaced; nothing is deleted.
struct PlacedFiles {
    std::vector<std::filesystem::path> files;
    std::vector<std::filesystem::path> folders; // made for them, the deepest first: taken away with them
    std::filesystem::path keep;
    bool in = false; // they are in their places
};
// All of them, or none with `error` ("" stopped by `progress`).
[[nodiscard]] std::optional<PlacedFiles> put_files(const std::vector<FileToCopy>& files, const std::filesystem::path& folder, const std::filesystem::path& keep,
                                                   std::string& error, ImportProgress* progress = nullptr);
// All of them or none; done already: nothing to do.
bool take_out(PlacedFiles& placed, std::string& error);
bool put_back(PlacedFiles& placed, std::string& error);

// "4,2 м", "35 см": a length to read, in the interface's language.
[[nodiscard]] std::string length_text(float metres);
// "12 400".
[[nodiscard]] std::string count_text(std::size_t count);

} // namespace openrts::editor
