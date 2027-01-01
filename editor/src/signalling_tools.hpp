// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's Signalling window (docs/editor.md, "Signalling"): «Build the signalling» finds the stations, the
// routes and the blocks by the track as the server will (signalling_build.hpp); what openRTS cannot tell is asked, a line
// each, with an answer ready; the answers are edits of the project's signalling.json5 (signalling_data.hpp) or of the map
// itself (a letter, a track's number). Once built it follows the track by itself. «Check the lights» in the same window:
// signalling_check.hpp. A signal's purpose and its stretch's block in the Inspector: signal_ui().

#include "signalling_build.hpp"
#include "signalling_check.hpp"
#include "signalling_data.hpp"
#include "signalling_details.hpp"
#include "track_tools.hpp"

#include <openrts/mcp/endpoint.hpp>

#include <imgui.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace openrts::editor {

namespace json5 = core::json5;
class TrackObjectTools;

class SignallingTools {
public:
    static constexpr const char* window = "###editor_signalling";

    SignallingTools(TrackTools& track, TrackObjectTools& objects);

    // Each frame, before the windows.
    void update(const TrackFrame& frame);
    void draw_window();
    void open_window() { open_ = true; }
    [[nodiscard]] bool window_open() const noexcept { return open_; }
    // In the Edit panel after the picture (a station's lights checked: its clicks are not the objects').
    void draw_in_picture(ImVec2 pos, ImVec2 size, bool hovered);
    [[nodiscard]] bool checking() const noexcept { return check_.on(); } // a click in the picture is a signal's or a track's
    [[nodiscard]] bool has_mouse() const noexcept { return check_.has_mouse(); }
    // Esc: the check left (true: it took the key).
    bool escape();
    // The chosen signal's rows: its purpose and its stretch's block (the Track objects window); in the Inspector, over its
    // component's fields, its letter before them.
    void signal_ui(const ObjectKey& signal);
    void inspector_ui(const ObjectKey& signal);
    void add_tools(mcp::Endpoint& endpoint);

    // The host's: another tool taken.
    std::function<void(Tool)> choose_tool;

    [[nodiscard]] SignallingData& data() noexcept { return data_; }
    [[nodiscard]] const SignallingBuild& built() const noexcept { return build_; }
    [[nodiscard]] SignallingCheck& check() noexcept { return check_; }
    [[nodiscard]] SignallingDetails& details() noexcept { return details_; }

    // The work itself (the window, MCP, the tests). "" done, else why not.
    std::string build();
    void cancel();
    // The result is of the track and of the edits as they are now, a checked station's lights in it.
    [[nodiscard]] bool fresh() const;
    std::string answer(const signalling::Question& question, const signalling::Answer& answer);
    // The hidden questions asked again.
    std::string ask_again();
    // The camera taken to it, its signal chosen.
    std::string show(const signalling::Question& question);
    std::string set_function(const ObjectKey& signal, const std::optional<std::vector<signalling::SignalKind>>& functions);
    std::string set_group(const ObjectKey& signal, const std::optional<signalling::AuthorEdits::Group>& group);
    std::string set_block(signalling::StretchId stretch, std::optional<signalling::BlockType> block);
    std::string set_one_way(signalling::StretchId stretch, std::optional<bool> one_way);
    // A station's lights to try out: "" the check ends.
    std::string check_station(const std::string& name);
    // A station in detail: "" back to the questions.
    std::string open_details(const std::string& name);
    // All the author has set by hand, in the window.
    void show_hand_edits(const bool on) { by_hand_ = on; }
    std::string drop_edit(const signalling::HandEdit& edit);

private:
    using Seen = std::tuple<std::uint64_t, std::uint64_t, std::string>; // the track, the edits, the station checked
    [[nodiscard]] Seen now() const;
    void header();
    void nothing_built(const SignallingResult& result);
    void list();
    void hand_rows();
    [[nodiscard]] std::string key_named(const std::string& station) const;
    void question_rows(const std::vector<const signalling::Question*>& questions, bool with_place);
    [[nodiscard]] std::optional<glm::dvec3> place_of(std::uint32_t node, double offset) const;
    [[nodiscard]] std::string key_of(signalling::StationId station) const;
    [[nodiscard]] json5::Value json_of(const signalling::Question& question, const SignallingResult& result) const;

    TrackTools& track_;
    TrackObjectTools& objects_;
    TrackFrame frame_;
    SignallingData data_;
    SignallingBuild build_;
    SignallingCheck check_;
    SignallingDetails details_{data_};
    bool by_hand_ = false;       // the list of the edits is shown
    std::pair<std::uint64_t, std::uint64_t> hand_of_{~0ull, ~0ull}; // the edits, the result
    std::vector<signalling::HandEdit> hand_;
    std::filesystem::path root_; // the project it is of
    bool open_ = false;
    bool on_ = false;            // built once: it follows the track
    std::string error_;
    Seen asked_, waiting_;
    std::chrono::steady_clock::time_point since_{}, began_{};
    std::set<std::string> answered_; // questions answered since the result
    std::string chosen_;             // the list's row: "" all, a place's name
    std::string last_;               // why the last thing asked was not done
    std::function<void()> later_;    // what the Inspector's rows asked: done between the frames
    struct Letter { // being typed in the Inspector
        ObjectKey signal;
        bool back = false;
        std::string text;
    };
    std::optional<Letter> letter_;
    // MCP's answers that wait for the build: true once given.
    std::vector<std::function<bool()>> replies_;
    std::vector<std::function<void()>> replies_after_; // what those ask for next
};

} // namespace openrts::editor
