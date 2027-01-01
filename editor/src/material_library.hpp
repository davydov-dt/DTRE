// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The project's shared materials (docs/editor.md 3.1, "Materials of their
// own") without their window: what there is, on which models' parts each
// lies, and the changes to their files, every one a step back and forth.
// The window and the MCP tools (material_window.hpp) are over it.

#include <openrts/assets/material_preview.hpp>
#include <openrts/editor/undo.hpp>
#include <openrts/formats/ace_file.hpp>
#include <openrts/formats/material.hpp>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::editor {

// ImGui's payload of a shared material dragged from a window: its path in
// Content/.
inline constexpr const char* material_payload = "OPENRTS_MATERIAL";

// A part of a model of the project a material lies on.
struct MaterialUse {
    std::string model; // in Content/
    formats::PrimitiveSelector part;
};

struct MaterialItem {
    std::string source; // in Content/: "Materials/steel.material.json5"
    std::string name;   // "steel"
    std::string text;
    formats::MaterialPatch patch;
    std::string error;   // it does not read
    std::string picture; // a texture's own material: that texture, beside it
    std::vector<MaterialUse> uses;
    std::uint64_t key = 0; // of its text and its maps' files: another one, another look
};

struct ImageItem {
    std::string source; // in Content/
    std::uint64_t time = 0;
};

struct MaterialListing {
    std::vector<MaterialItem> items; // Materials/ first, then by name
    std::vector<ImageItem> images;   // Content/'s: Materials/ and Textures/ first, then by name
};
// Content/ read (a worker's: a big route takes a while).
[[nodiscard]] MaterialListing read_materials(const std::filesystem::path& content, const std::atomic<bool>* cancel = nullptr);

// "Materials/" of "Materials/steel.png", "steel.png".
[[nodiscard]] std::string source_folder(std::string_view source);
[[nodiscard]] std::string source_file(std::string_view source);
// "": `source` is no path (not UTF-8).
[[nodiscard]] std::filesystem::path content_path(const std::filesystem::path& content, std::string_view source);

// An image's file for the previews (at most 512 px a side), and an image.
[[nodiscard]] assets::PreviewMap read_map(const std::filesystem::path& file);
[[nodiscard]] assets::PreviewMap read_map(std::string_view bytes, std::string_view extension);
[[nodiscard]] assets::PreviewMap preview_of(const formats::AceRgbaImage& image);
// The maps read lately kept, so that a slider's ball does not wait for them
// (any thread).
class MapCache {
public:
    [[nodiscard]] assets::PreviewMap get(const std::filesystem::path& file);

private:
    static constexpr std::size_t kept = 48; // 48 MB at most
    struct Kept {
        std::filesystem::file_time_type time;
        assets::PreviewMap map;
        std::uint64_t used = 0;
    };
    std::mutex mutex_;
    std::map<std::filesystem::path, Kept> maps_;
    std::uint64_t clock_ = 0;
};
// A material's own maps read from Content/ (`source` its file).
[[nodiscard]] assets::PreviewMaterial read_preview(const std::filesystem::path& content, std::string_view source, const formats::MaterialPatch& patch,
                                                   MapCache& maps);

// A picture's kin by their names, in its folder: "Rust004_2K_Color.png" with
// "Rust004_2K_NormalGL.png", "Rust004_2K_Roughness.png" ..., as the material
// sites pack them; paths in Content/. Empty: no other of the set is there.
struct MapSet {
    std::string base_color, orm, ao, roughness, metallic, normal, height, emissive;
    formats::NormalY normal_y = formats::NormalY::up;
    [[nodiscard]] std::size_t size() const noexcept;
};
[[nodiscard]] MapSet map_set(std::string_view picture, const std::vector<ImageItem>& images);
// The set's maps in the material's empty places (its picture the set's);
// how many.
std::size_t take_map_set(formats::MaterialPatch& patch, const MapSet& set, std::string_view material);

// A file's text before and after; nullopt: no file.
struct FileChange {
    std::filesystem::path file;
    std::optional<std::string> before, after;
};
[[nodiscard]] std::optional<std::string> read_text(const std::filesystem::path& file);
// All of them made (`back`: undone), or none, with `error`: one is not as it
// was left (changed in another program meanwhile) or cannot be written.
bool apply_changes(const std::vector<FileChange>& changes, bool back, std::string& error);
// The step for the undo of changes made; `done` after each way, "" or why not.
[[nodiscard]] UndoStack::Step change_step(std::string name, std::vector<FileChange> changes, std::function<void(const std::string& error)> done);

// The changes, not made yet; none with `error` when it cannot be, or without
// one when there is nothing to do.

// A new material's file in Materials/ (its name "steel", "steel 2" ... the
// first free one); `source` gets it.
[[nodiscard]] std::optional<FileChange> new_material(const std::filesystem::path& content, std::string_view name, const formats::MaterialPatch& patch,
                                                     std::string& source);
// The file's fields made `patch`'s, in their places.
[[nodiscard]] std::optional<FileChange> edit_change(const std::filesystem::path& content, const MaterialItem& item, const formats::MaterialPatch& patch,
                                                    std::string& error);
// Another name in the same folder, the models' files with it.
[[nodiscard]] std::vector<FileChange> rename_change(const std::filesystem::path& content, const MaterialItem& item, std::string_view name,
                                                    std::string& source, std::string& error);
// The file gone, taken off the models' parts.
[[nodiscard]] std::vector<FileChange> delete_change(const std::filesystem::path& content, const MaterialItem& item, std::string& error);
// `material` (in Content/; "" none) laid on a model's part.
[[nodiscard]] std::optional<FileChange> assign_change(const std::filesystem::path& content, std::string_view model, const formats::PrimitiveSelector& part,
                                                      std::string_view material, std::string& error);

// What a new material begins as.
struct MaterialPreset {
    const char* name; // English, for tr()
    formats::MaterialPatch patch;
};
[[nodiscard]] const std::vector<MaterialPreset>& material_presets();

// A part in a line: its name, else its picture and node, else its number.
[[nodiscard]] std::string part_label(const formats::PrimitiveSelector& part);

} // namespace openrts::editor
