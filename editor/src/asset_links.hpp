// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The open project's references for the editor (docs/editor.md, "Asset
// references"): read on a thread of its own when somebody asks for them and
// the files or the live world changed since (project/references.hpp), the
// scenes, the ground and the planting not saved yet as the editor holds them. The Assets
// window shows them, MCP's asset_used_by and asset_needs give them.

#include <openrts/core/vfs.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/project/references.hpp>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace openrts::editor {

class ProjectWork;
class ScatterField;
class TerrainTiles;

class AssetLinks {
public:
    using Links = std::shared_ptr<const project::References>;

    struct Frame {
        ProjectWork* work = nullptr;
        World* world = nullptr;
        TerrainTiles* ground = nullptr;
        ScatterField* scatter = nullptr;
        std::shared_ptr<const core::Vfs> vfs; // the installation's files
    };

    ~AssetLinks();

    // Once a frame: a reading that ended taken in, the next one started.
    void update(const Frame& frame);
    // Somebody shows them: kept up to date this frame.
    void want() noexcept { wanted_ = true; }
    // The last reading; null: none yet (or no project).
    [[nodiscard]] const Links& links() const noexcept { return links_; }
    [[nodiscard]] bool reading() const noexcept { return thread_.joinable(); }
    // `then` once with the references as they are now (null: no project).
    void when_ready(std::function<void(const Links&)> then);

    // What the editor holds changed and not saved: its scenes, ground and
    // planting.
    [[nodiscard]] static std::vector<project::FileReferences> unsaved(const Frame& frame);
    // Whether the installation has a file: by its VFS, else on the disk.
    [[nodiscard]] static project::ContentFiles::InGame in_game(std::shared_ptr<const core::Vfs> vfs, std::filesystem::path root);

    // The scene of a source (Scenes/tiles/<x>_<z>.scene.json5), and the
    // other way round (a prefab's: its file in Content); a ground tile's
    // source, a planting tile's.
    [[nodiscard]] static std::optional<SceneKey> scene_of(const project::Source& source);
    [[nodiscard]] static project::Source source_of(const World& world, const SceneKey& scene);
    [[nodiscard]] static project::Source source_of(std::int32_t tile_x, std::int32_t tile_z);
    [[nodiscard]] static project::Source scatter_source_of(std::int32_t tile_x, std::int32_t tile_z);

    // asset_used_by, asset_needs.
    void add_tools(mcp::Endpoint& endpoint);

private:
    void start(const Frame& frame, const std::string& state);
    [[nodiscard]] static std::string state_of(const Frame& frame);

    Links links_;
    std::string links_state_;   // what links_ was read from
    std::string started_state_; // what the thread reads
    std::jthread thread_;
    std::atomic<bool> done_{false}, cancel_{false};
    Links finished_;
    std::string failed_; // why there is none
    bool wanted_ = false;
    double settle_ = 0.0; // when a changed state was first seen
    std::string settling_;
    std::vector<std::function<void(const Links&)>> waiting_;
    std::string route_id_; // the project's
};

} // namespace openrts::editor
