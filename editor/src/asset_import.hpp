// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Models brought into the project from the disk (docs/editor.md 2.3,
// "Models from the disk"): File > Import..., files let go on the window, the
// MCP tools. Each is read on a worker, copied into Content with what it is
// made of (import_files.hpp) and built; its card shows its picture beside a
// person, its size, what it lacks, and the unit to put right. One step of
// the undo, one question at most: what to do with names taken. The host
// (host.cpp) runs it.

#include <openrts/editor/host.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>

#include "import_files.hpp"
#include "project_work.hpp"

#include <imgui.h>

#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openrts::editor {

struct ImportFrame {
    const FrameState* frame = nullptr;
    const Bridge* bridge = nullptr;
    ProjectWork* work = nullptr;
    World* world = nullptr;
    std::string assets_folder; // the one of Content/ open in "Assets"
    // A window (by its name) that takes files let go on it itself: true, taken.
    std::function<bool(std::string_view window, const std::vector<std::filesystem::path>& files)> take;
    // The contact line's points of a model (its place in Content/) under its settings.
    std::function<void(const std::string& source)> mast_points;
};

class AssetImport {
public:
    AssetImport() = default;
    ~AssetImport();
    AssetImport(const AssetImport&) = delete;
    AssetImport& operator=(const AssetImport&) = delete;

    // Once a frame, after NewFrame, before the windows.
    void update(const ImportFrame& frame);
    void draw();
    // Esc with the keys in its window: closed as by its cross; false: Esc is somebody else's.
    bool escape();

    // Files let go on the window: over the Edit picture a model is put on
    // the map there, over "Assets" they go into the folder open in it.
    void drop(std::vector<std::filesystem::path> files);
    // File > Import...: the system's dialog.
    void choose_files();
    // A model of the project (its path in Content/): its card.
    void open_model(const std::string& source);
    void add_tools(mcp::Endpoint& endpoint);

    // What came in last (its path in Content/), once: "Assets" shows it.
    [[nodiscard]] std::string take_imported() { return std::exchange(imported_, {}); }
    [[nodiscard]] bool working() const noexcept { return !batches_.empty() || !dropped_.empty(); }
    [[nodiscard]] bool window_open() const noexcept { return open_; }

private:
    // Files that came together, from their reading to their places.
    struct Batch {
        std::vector<std::filesystem::path> files;
        std::filesystem::path folder;   // of the project ("" by kind)
        std::optional<RoutePose> place; // the one model put there
        std::optional<Clash> answer;    // for the names taken
        mcp::Reply reply;
        std::string names; // shown while it is worked on; "" no model in it
        std::shared_ptr<ImportProgress> progress = std::make_shared<ImportProgress>();
        struct Read {
            ImportPlan plan;
            std::vector<std::vector<std::string>> taken; // by group
        };
        std::future<Read> reading;
        std::optional<Read> read;
        struct Copied {
            std::vector<ImportGroup> groups;
            std::optional<PlacedFiles> placed;
            std::string error; // "" and nothing placed: stopped
        };
        std::future<Copied> copying;
    };
    struct Card {
        std::string source; // in Content/; "" not taken
        ModelOnDisk model;
        std::vector<assets::ImportMessage> left; // what was not copied with it
        bool unit_guessed = false;               // till it is chosen
        std::string key;                         // its picture's; "" none yet
        // Read again at its place, its picture made: `wanted` is counted up
        // when it should be, `asked` is what the reading began with.
        std::uint32_t wanted = 1, had = 0, asked = 0;
        std::future<ModelOnDisk> reading;
        std::filesystem::file_time_type settings_time{}, model_time{};
        bool shown = false; // in this frame
        bool all_notes = false;
    };
    // A model waiting for its build to stand on the map.
    struct Placing {
        std::string source;
        RoutePose at;
        std::chrono::steady_clock::time_point until;
    };
    struct Member {
        const char* key;
        std::string value; // JSON5; "" taken out
    };

    void bring(Batch batch);
    void step();
    void begin_copying(Batch& batch);
    void finish(Batch& batch);
    void stop_all(const char* why);
    void drop_cards();
    void sweep();
    void ask(Batch& batch);
    void put_on_map();
    void read_cards();
    void draw_card(Card& card, float width);
    void draw_list(float width);
    [[nodiscard]] ImTextureID picture_of(const Card& card) const;
    void change(Card& card, const project::ImportSettings& settings, const std::vector<Member>& members);
    [[nodiscard]] Card& add_card(std::string source, ModelOnDisk model, std::vector<assets::ImportMessage> left);
    [[nodiscard]] std::filesystem::path models_folder() const;
    [[nodiscard]] std::filesystem::path target(const Batch& batch) const { return batch.folder.empty() ? models_folder() : batch.folder; }
    [[nodiscard]] std::optional<RoutePose> under(float x, float y) const;
    [[nodiscard]] mcp::json5::Value describe(const Card& card) const;
    void settings_tool(const mcp::json5::Value& args, const mcp::Reply& reply);

    ImportFrame frame_;
    std::string project_;
    std::deque<Batch> batches_;                  // the first is worked on
    std::deque<Batch> stopped_;                  // their workers end by themselves; what they put in is taken out
    std::vector<std::future<ModelOnDisk>> left_; // readings nobody waits for any more
    std::vector<std::filesystem::path> dropped_; // since the last frame: over what they were let go is known in the next
    std::deque<Card> cards_;
    std::size_t chosen_ = 0;
    std::vector<Placing> placing_;
    std::string error_, imported_;
    bool open_ = false, appear_ = false;
    std::uint64_t serial_ = 0;
    std::chrono::steady_clock::time_point watched_at_{};
};

} // namespace openrts::editor
