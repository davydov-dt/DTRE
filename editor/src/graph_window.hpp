// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The editor's Graph window (docs/graph-editor.md): graphs of any kind
// there is (graph_kind.hpp), each file a tab with its canvas
// (graph_canvas.hpp), its forms (graph_form.hpp), what is wrong with it and
// an undo of its own; new, saved, read again when the file is changed
// outside. The MCP tools do the same (graph_mcp.cpp). The host (host.cpp)
// runs it.

#include "graph_canvas.hpp"
#include "graph_form.hpp"
#include "graph_kind.hpp"

#include <openrts/editor/undo.hpp>
#include <openrts/editor/unsaved.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/project/autosave.hpp>

#include <imgui.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace openrts::project {
struct Project;
}

namespace openrts::editor {

struct GraphWindowFrame {
    const Bridge* bridge = nullptr;
    std::shared_ptr<const core::Vfs> vfs;
    const project::Project* project = nullptr; // the open one, or none
    std::filesystem::path settings;            // where the editor keeps its own files
    float seconds = 0.0f;                      // since the last frame
    // A graph of the open project saved: it is to be built.
    std::function<void()> saved;
};

// A graph that is open.
struct GraphFile {
    const GraphKind* kind = nullptr;
    GraphPlace place;
    std::unique_ptr<graph::Editing> editing;
    std::unique_ptr<GraphCompanion> companion;
    UndoStack undo;
    GraphCanvas canvas;
    GraphForm form;

    std::string saved; // the document's text as the file has it
    std::string text;  // as it is now
    std::uint64_t text_of = 0;
    bool read_only = false; // of an archive, of the game's own files
    bool comments = false;  // the file's, which a save does not keep; said once
    std::filesystem::file_time_type file_time{};
    std::uintmax_t file_size = 0;
    double looked = 0.0;                // at the file, last
    std::optional<std::string> outside; // it was changed there while there is unsaved work here

    std::vector<graph::Message> messages;
    std::uint64_t messages_version = 0, checked = 0, checked_names = 0;
    bool checked_once = false;
    int id = 0;
    char search[96]{};
    std::vector<graph::Found> found;
    std::string found_key;

    [[nodiscard]] bool unsaved() const noexcept { return text != saved; }
    [[nodiscard]] std::size_t errors() const noexcept;
    [[nodiscard]] std::string title() const; // without the extension
};

class GraphWindow {
public:
    static constexpr const char* window = "###editor_graph";
    static constexpr const char* full_window = "##editor_graph_full";
    static constexpr const char* unit_kind = "graph"; // the autosave's

    GraphWindow() = default;
    ~GraphWindow();
    GraphWindow(const GraphWindow&) = delete;
    GraphWindow& operator=(const GraphWindow&) = delete;

    // Once a frame, before the window.
    void update(const GraphWindowFrame& frame);
    void draw_window();
    void add_tools(mcp::Endpoint& endpoint);

    void open_window() noexcept { open_ = true; }
    [[nodiscard]] bool window_open() const noexcept { return open_; }
    // It has the keys: the editor's own wait.
    [[nodiscard]] bool has_keys() const noexcept;
    // Over the whole editor: its other windows are not drawn meanwhile.
    [[nodiscard]] bool full() const noexcept { return open_ && full_; }
    void set_full(bool full) noexcept { show_ = show_ || full != full_, full_ = full; }
    // The ImGui window it is in now.
    [[nodiscard]] const char* front() const noexcept { return full() ? full_window : window; }
    [[nodiscard]] bool take_shown() noexcept { return std::exchange(show_, false); }

    // A graph opened (or its tab shown): of the project's Content, of the
    // game's files, of the disk. "" done, else why not.
    std::string open_source(const std::string& source);
    std::string open_game(const std::string& path);
    std::string open_file(const std::filesystem::path& file);
    // "Create": asks for a name; into this folder of Content.
    void ask_new(const GraphKind& kind, const std::string& folder, const std::string& name);

    // The one shown; null: none is open.
    [[nodiscard]] GraphFile* shown() noexcept;
    [[nodiscard]] const std::vector<std::unique_ptr<GraphFile>>& files() const noexcept { return files_; }
    // Its undo, while the window is the one worked in (the Edit menu's too).
    [[nodiscard]] UndoStack* undo() noexcept;

    // --- saving
    [[nodiscard]] std::size_t unsaved() const noexcept;
    [[nodiscard]] std::vector<std::string> unsaved_names() const;
    // Those with a file of their own. False with `error`.
    bool save_all(std::string& error);
    void unsaved_parts(std::vector<UnsavedPart>& out);
    [[nodiscard]] project::AutosaveStore::Make unsaved_files(const UnsavedPart& part) const;
    // A copy's graph put back as changes not saved. "" done.
    std::string restore(const project::AutosavePart& part);

private:
    [[nodiscard]] std::filesystem::path content() const;
    std::string open_text(const GraphKind& kind, GraphPlace place, const std::string& bytes, bool read_only);
    [[nodiscard]] GraphFile* find(const std::string& key) noexcept;
    void show(GraphFile& file);
    void close(int id);
    bool save(GraphFile& file, std::string& error);
    void check(GraphFile& file);
    void look_at_file(GraphFile& file);
    void take_outside(GraphFile& file);
    void after_change(GraphFile& file);
    [[nodiscard]] GraphFrame companion_frame() const;
    [[nodiscard]] GraphCanvasFrame canvas_frame(GraphFile& file) const;
    [[nodiscard]] GraphFormFrame form_frame(GraphFile& file) const;

    void tabs();
    void body(GraphFile& file);
    void toolbar(GraphFile& file);
    void path_row(GraphFile& file);
    void notes(GraphFile& file);
    void problems(GraphFile& file, float height);
    void keys(GraphFile& file);
    void dialogs();
    void begin_copy(const GraphFile& file);
    // The folder and the name of a file to be made; "" it may be.
    [[nodiscard]] std::string new_file(std::filesystem::path& file, std::string& source) const;

    // --- MCP
    [[nodiscard]] mcp::json5::Value describe(GraphFile& file, const std::string& inside, bool whole);
    [[nodiscard]] std::string run(GraphFile& file, const mcp::json5::Value& command, std::string& said);

    GraphWindowFrame frame_;
    std::filesystem::path root_; // the open project's
    std::vector<std::unique_ptr<GraphFile>> files_;
    int shown_ = 0; // its id
    int next_id_ = 1;
    int ask_tab_ = 0; // brought to the front of the tabs
    bool open_ = false, show_ = false, focused_ = false, drawn_ = false;
    int drawn_at_ = -2;     // the frame
    bool worked_in_ = false; // no window but it had the keys since it had them (a menu is none)
    bool full_ = false;
    int fit_ = 0; // opened: these frames it looks whether it has room enough
    std::string message_;

    // The panels' sizes, at 100 %.
    float left_ = 270.0f, right_ = 310.0f, preview_ = 340.0f, side_ = 300.0f;
    int side_tab_ = 0; // of the one panel of a narrow window
    std::optional<int> ask_side_;
    bool problems_open_ = false;

    struct New { // the dialog of a new file
        bool ask = false, copy = false;
        const GraphKind* kind = nullptr;
        int of = 0;         // the file it is a copy of
        std::string folder; // in Content
        char name[160]{};
        std::string error;
    } new_;
    int closing_ = 0; // asked about: its id
    bool ask_closing_ = false;
    std::string closing_error_;
    std::string clipboard_; // the tools' own: the system's is the person's
};

} // namespace openrts::editor
