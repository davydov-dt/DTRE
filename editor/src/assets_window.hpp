#pragma once

// The editor's Assets window (stage 1.11): the game's files as the VFS
// sees them, a folder at a time, each file with the layer and the source
// it comes from (a folder of the installation, a pack, a mod).

#include <openrts/core/vfs.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <openrts/editor/host.hpp>

namespace openrts::editor {

class ProjectWork;

struct AssetsBrowser {
    core::VirtualPath folder; // shown; the root at first
    char filter[128]{};
    // The folder's listing as last read (again when the VFS changes).
    struct Row {
        core::VfsEntry entry;
        std::string source; // the layer and the source's name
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
    };
    std::vector<SourceRow> source_rows;
    std::string source_rows_key; // what they were made for
    // The chosen file's picture (3.1): the game's (Bridge::thumbnail).
    std::function<Thumbnail(const std::string& path)> thumbnail;
    bool previews = true;
    float preview_width = 180.0f; // the picture's pane, dragged by its splitter
    // A file to show in the game's files tab (MCP's asset_picture): its
    // folder opened, it chosen, the tab brought to the front.
    std::string reveal;
};

// With a project open: its sources (state, import again, Explorer) in a
// tab beside the installation's files.
void draw_assets_window(const char* title, bool* open, AssetsBrowser& browser, const core::Vfs* vfs, ProjectWork* work = nullptr);

} // namespace openrts::editor
