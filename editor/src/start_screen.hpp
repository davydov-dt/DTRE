// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The start screen (docs/editor.md, "The editor's look"): over the Edit
// picture while no project is open, until it is put away: large cards (New
// project, Open project, Convert an RTS route) and the recent projects,
// each with its picture, its name and when it was last opened. A project's
// picture is the Edit picture made small, kept in the user's folder
// (editor_thumbs) while the project is worked on; nothing is written into
// the project. The host (host.cpp) runs it.

#include <openrts/core/json5.hpp>
#include <openrts/editor/host.hpp>

#include <imgui.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace openrts::editor {

class StartScreen {
public:
    StartScreen() = default;
    ~StartScreen();
    StartScreen(const StartScreen&) = delete;
    StartScreen& operator=(const StartScreen&) = delete;

    // What a frame's clicks asked for.
    struct Asked {
        bool new_project = false;
        bool open_project = false;
        bool convert = false;
        bool close = false; // the route looked at: the screen put away
        std::string recent; // a recent project's folder: opened
    };
    struct Frame {
        ImVec2 pos{}, size{};                             // the Edit picture
        bool picture_hovered = false;                     // the mouse over the picture, nothing over it
        const std::vector<std::string>* recent = nullptr; // the projects' folders, the latest first
        const Bridge* bridge = nullptr;
        std::string why;   // what the route shown is, why it is only looked at
        std::string busy;  // a conversion under way: its line ("" none)
        std::string error; // why the last project did not open ("" it did)
        bool can_convert = true;
    };

    // Where the pictures are kept: the user's folder (the settings').
    void set_user_data(std::filesystem::path folder) { user_data_ = std::move(folder); }
    // The screen over the picture, in the window being drawn (after the
    // picture and what is drawn over it).
    Asked draw(const Frame& frame);

    // A project opened now: its time kept.
    void opened(const std::string& folder);
    // The times as editor.json5 keeps them (recent_times: {folder: seconds since 1970}).
    void load(const core::json5::Value& value);
    // Those of `recent`, as a JSON5 object.
    [[nodiscard]] std::string settings_text(const std::vector<std::string>& recent) const;

    // Whether the project has its picture.
    [[nodiscard]] bool has_picture(const std::string& folder) const;
    // The Edit picture (a PNG in base64, as a snapshot answers) made small
    // and kept as the project's, in the background; one at a time (false:
    // the last one is still being kept).
    bool keep_picture(const std::string& folder, std::string png_base64);
    [[nodiscard]] bool keeping() const noexcept { return keeping_.load(); }

private:
    enum class Problem { none, no_folder, no_project };
    struct Card {
        std::string folder;
        std::string name; // project.json5's, the folder's until it is read
        std::string id;
        Problem problem = Problem::none;
        std::int64_t opened = 0;          // seconds since 1970 (0: not known)
        std::vector<std::uint8_t> pixels; // its picture, RGBA8 (empty: none)
        std::uint32_t width = 0, height = 0;
        std::string texture; // the picture's key at the bridge
    };
    [[nodiscard]] std::filesystem::path picture_file(const std::string& folder) const;
    void read_cards(const std::vector<std::string>& recent);

    std::filesystem::path user_data_;
    std::map<std::string, std::int64_t> times_; // folder: when it was opened
    std::vector<std::string> cards_of_;         // the recent list the cards were made of
    bool cards_read_ = false;
    std::vector<Card> cards_;
    // The cards' projects and pictures are read in the background (a folder
    // on a drive that does not answer must not hold the window).
    std::jthread reader_;
    std::atomic<bool> reading_{false};
    std::mutex read_mutex_;
    std::vector<Card> read_;
    std::atomic<bool> read_ready_{false};
    // A new picture kept: the cards read again.
    std::uint64_t pictures_seen_ = 0;
    std::atomic<std::uint64_t> pictures_kept_{0};
    std::jthread keeper_;
    std::atomic<bool> keeping_{false};
    float height_ = 0.0f; // the panel's, as it was drawn last
};

} // namespace openrts::editor
