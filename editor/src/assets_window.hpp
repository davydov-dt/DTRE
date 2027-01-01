// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The editor's Assets window (stage 1.11): the game's files as the VFS
// sees them, a folder at a time, each file with the layer and the source
// it comes from (a folder of the installation, a pack, a mod).

#include <openrts/core/vfs.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "asset_tiles.hpp"
#include "graph_kind.hpp"

#include <openrts/editor/host.hpp>
#include <openrts/project/references.hpp>

namespace openrts::editor {

class ProjectWork;

struct AssetsBrowser {
    core::VirtualPath folder; // shown; the root at first
    char filter[128]{};
    // The folder's listing as last read (again when the VFS changes).
    struct Row {
        core::VfsEntry entry;
        std::string source; // the layer and the source's name
        bool behind = false; // a model's .sd: its tile stands for both
    };
    std::vector<Row> rows;
    core::VirtualPath listed;
    std::uint64_t listed_generation = ~std::uint64_t{0};
    const core::Vfs* listed_vfs = nullptr;
    int chosen = -1;
    // The project's sources (docs/editor.md, 2.3), listed again after a
    // build or a change.
    std::vector<std::string> sources;
    std::uint64_t sources_listed_at = 0;
    bool sources_building = false; // a build ran at the last listing
    char source_filter[128]{};
    std::string chosen_source; // relative to Content/
    // The project tab: a folder of Content/ at a time ("" Content itself),
    // or (a search, "only these") the matching files of the whole project.
    std::string source_folder;
    bool only_problems = false;
    std::vector<std::uint8_t> source_status; // per sources[i] (assets_window.cpp's SourceStatus)
    std::size_t source_failed = 0, source_waiting = 0;
    std::uint64_t sources_version = 0; // a new listing
    struct SourceRow {
        std::string name;
        bool folder = false;
        int index = -1;                      // a file's, in `sources`
        std::size_t failed = 0, waiting = 0; // a folder's files with problems
        std::string error;                   // a folder's: it could not be read whole
        bool behind = false;                 // a model's .sd with nothing wrong: its tile stands for both
    };
    std::vector<project::UnreadFolder> unread_folders; // of Content: not all their files are in `sources`
    std::vector<SourceRow> source_rows;
    std::string source_rows_key; // what they were made for
    // A prefab of the project opened (a double click, its menu).
    std::function<void(const std::string& file)> open_prefab;
    // The chosen file's picture (3.1): the game's (Bridge::thumbnail).
    std::function<Thumbnail(const std::string& path)> thumbnail;
    // A .con of the game's files double-clicked: into the consist editor.
    std::function<void(const std::string& path)> open_consist;
    // A car's file double-clicked (and in its menu): into the car editor;
    // false: the file is no car's.
    std::function<bool(const std::string& path)> open_car;
    TileView tiles; // tiles instead of the table, in both tabs
    std::string table_place; // whose files the table shows: another one starts at its top
    bool previews = true;
    float preview_width = 260.0f; // the picture's pane, dragged by its splitter
    // The project tab's: who uses the chosen file and what it needs
    // (asset_links.hpp's reading; null: none yet), asked for while they show.
    std::shared_ptr<const project::References> links;
    bool links_wanted = false;
    // To a scene's object ("Scenes/tiles/...", or a prefab's file; its id);
    // an MSTS world file's objects are not led to.
    std::function<void(const project::Source& scene, std::uint64_t object)> show_object;
    struct LinkRow {
        std::string text;            // the file (a needed one that is missing: as written)
        std::string note;            // dimmed after it
        std::string source;          // Content's file to go to ("" none)
        std::string game;            // the game's file to go to ("" none)
        bool missing = false;
        std::optional<project::Source> scene; // the one its objects are in
        std::vector<std::pair<std::uint64_t, std::string>> objects; // id, name
    };
    std::vector<LinkRow> used_rows, needs_rows;
    std::size_t used_count = 0, needs_count = 0;
    std::string rows_source;         // what the rows were made for
    const void* rows_links = nullptr;
    std::string reveal_source;       // a source to show in the project tab
    bool show_sources = false;       // the project tab to the front
    bool show_game = false;          // the game's files tab
    // "Rename or move": a file or a folder of Content (asset_move.hpp).
    std::function<void(const std::string& path, bool folder)> move;
    std::size_t moved_outside = 0;   // files moved in Explorer, their references to fix
    std::function<void()> show_moved;
    // A file to show in the game's files tab (MCP's asset_picture): its
    // folder opened, it chosen, the tab brought to the front.
    std::string reveal;
    // A shared material of the project (its path in Content/) opened in the
    // Materials window: a double click, its menu.
    std::function<void(const std::string& source)> open_material;
    // A graph (graph_kind.hpp) opened in the graph window: a double click,
    // its menu; its path in Content/, or in the game's files (`game`).
    std::function<void(const std::string& path, bool game)> open_graph;
    // "Create": a new one of a kind in a folder of Content/, `name` to begin with.
    std::function<void(const GraphKind& kind, const std::string& folder, const std::string& name)> make_graph;
    // The card of a model of another program (asset_import.hpp): its unit,
    // which way is up.
    std::function<void(const std::string& source)> open_import;
};

// With a project open: its sources (state, import again, Explorer) in a
// tab beside the installation's files.
void draw_assets_window(const char* title, bool* open, AssetsBrowser& browser, const core::Vfs* vfs, ProjectWork* work = nullptr);

} // namespace openrts::editor
