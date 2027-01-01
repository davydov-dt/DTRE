// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The ground's covers (docs/editor.md 3.3): what the "Paint a layer" brush
// and "Fill the tile" lay. A picture put into the project's folder for them
// (project::Project::ground) is one at once: its material is written beside
// it. Listed with the materials of TERRTEX and those the ground has already,
// as tiles with their pictures. The Ground window (terrain_tools.hpp) has it.

#include <openrts/editor/host.hpp>
#include <openrts/editor/world.hpp>

#include "asset_tiles.hpp"
#include "material_library.hpp"
#include "picture_maker.hpp"

#include <imgui.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::project {
struct Project;
struct Source;
}

namespace openrts::editor {

struct GroundCoverItem {
    std::string source; // its material in Content/: "Ground/moss.material.json5"
    std::string name;   // "moss"
    std::string error;  // it does not read
    std::filesystem::path picture;                // its texture ("" none: the colour)
    std::array<float, 3> colour{0.5f, 0.5f, 0.5f}; // sRGB
    std::uint64_t key = 0;                        // another one, another look
    bool own = false;                             // of the covers' folder
    bool grid = false;                            // a new project's grid of metres
};

class GroundCovers {
public:
    struct Frame {
        const project::Project* project = nullptr;
        const Bridge* bridge = nullptr;
        World* world = nullptr;
        std::uint64_t files_version = 0; // another one: Content/ changed
        // Those files built into the route.
        std::function<void(std::vector<project::Source>)> build;
        // Materials the ground has, wherever they lie.
        std::vector<std::string> used;
    };

    GroundCovers() = default;
    ~GroundCovers();
    GroundCovers(const GroundCovers&) = delete;
    GroundCovers& operator=(const GroundCovers&) = delete;

    // Once a frame: the folder read again when its files changed, the
    // pictures with no material given one.
    void update(Frame frame);
    // The covers: the folder's own first, the grid after them, TERRTEX's.
    [[nodiscard]] const std::vector<GroundCoverItem>& items() const noexcept { return items_; }
    [[nodiscard]] const GroundCoverItem* find(std::string_view source) const;
    // Read once at least (for this project).
    [[nodiscard]] bool listed() const noexcept { return listed_; }
    // Every shared material of the project, not only the ground's.
    [[nodiscard]] bool all() const noexcept { return all_; }
    void set_all(bool all);
    // What is written in the window: "Grid" for the grid, else its name.
    [[nodiscard]] static std::string shown_name(const GroundCoverItem& item);

    // A cover's picture, `side` across at the cursor (an item of ImGui).
    void draw_picture(const GroundCoverItem* item, float side);
    // The covers as tiles, `rows` high at most; true when another was chosen.
    bool draw_tiles(const char* id, std::string& chosen, float rows);

    // Pictures (and materials) copied into the folder, each picture a cover:
    // one step of the undo. The first one's material; "" with `error`.
    std::string bring(const std::vector<std::filesystem::path>& files, bool by_tool, std::string& error);
    [[nodiscard]] static bool picture_file(const std::filesystem::path& file);
    // Read now (a tool's), whatever is being read forgotten.
    void read_now();
    // What it did by itself, once ("" nothing): "New cover: moss".
    [[nodiscard]] std::string take_news() { return std::exchange(news_, {}); }

private:
    struct Read {
        std::vector<GroundCoverItem> items;
        std::vector<FileChange> make; // the folder's pictures with no material
        std::vector<std::string> made; // their names
    };
    [[nodiscard]] static Read read(const std::filesystem::path& content, const std::string& folder, bool all, const std::vector<std::string>& used,
                                   const std::atomic<bool>* stop);
    void take(Read read);
    [[nodiscard]] ImTextureID texture(const GroundCoverItem& item, float side);

    Frame frame_;
    std::string project_, folder_; // its root; the covers' folder in Content/
    std::uint64_t seen_ = 0;       // the files' version read last
    std::vector<std::string> used_;
    bool listed_ = false, all_ = false, again_ = false;
    std::atomic<bool> stop_{false};
    std::future<Read> reading_;
    std::vector<GroundCoverItem> items_;
    std::string list_key_; // of the list as it is: the tiles laid out again
    PictureMaker pictures_;
    TileView view_;
    std::string scroll_to_;
    std::string news_;
    std::uint64_t serial_ = 0;
};

} // namespace openrts::editor
