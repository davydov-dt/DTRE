// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Where Play puts the train (docs/editor.md stage 5, part 6): on the train
// path chosen in the editor, on the rails the Edit camera looks at ("Play
// from here"), else the trains as they stand (none: on the route's first
// path, or by its start). The consist editor's "Try it": its consist, where
// it stands on the track, else on the rails looked at. The game runs on the
// track the route was loaded with: where the track changed since and Play is
// about it, the route is saved, built and opened again first, and Play goes
// on by itself from there (its start as a text: the editor started again
// with --editor-play).

#include <chrono>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <utility>

#include <openrts/editor/host.hpp>
#include <openrts/editor/world.hpp>

namespace openrts::editor {

class TrackObjectTools;

// The consist editor's "Try it": Play with the open consist.
struct PlayTry {
    std::filesystem::path consist;   // the .con written as the consist is now, saved or not
    std::optional<PlayStart> stands; // where it stands on the track; none: not shown there
    std::string opened;              // its file, or its path in the game: opened again where the route opens again first ("": not saved)
};

// What the starter works with, given by the host.
struct PlayFrame {
    const FrameState* frame = nullptr;
    const Bridge* bridge = nullptr;
    World* world = nullptr;
    TrackObjectTools* track_objects = nullptr;
    // The scenes saved, the project built and its route opened again after
    // it; false with the error.
    std::function<bool(std::string&)> save_build_open;
    const PlayTry* trying = nullptr; // Play is the consist editor's
    // This consist (PlayTry::opened) opened in the consist editor and tried;
    // false: it could not be.
    std::function<bool(const std::string& opened)> try_consist;
};

class PlayStarter {
public:
    // --editor-play's text: Play once the route is loaded.
    void want(std::string text) { wanted_ = std::move(text); }
    // Each frame, before the commands are taken: the Play wanted.
    void update(const PlayFrame& frame, Commands& commands);
    // Commands::play asked for (with play_here): play_start filled, or the
    // play taken back while the route is built first or there is no way to
    // it (message() says which).
    void prepare(const PlayFrame& frame, Commands& commands);
    // The route opens again: what its Play starts with ("" no Play).
    [[nodiscard]] std::string take_restart() { return std::exchange(restart_, {}); }
    void build_failed();
    // Why Play waits (waits()), or did not start ("" nothing to say); said()
    // grows with every such line, the same one too.
    [[nodiscard]] const std::string& message() const noexcept { return message_; }
    [[nodiscard]] bool waits() const noexcept { return !restart_.empty(); }
    [[nodiscard]] int said() const noexcept { return said_; }

private:
    std::string wanted_, restart_, message_;
    std::optional<PlayStart> given_; // the wanted place, taken by prepare
    bool opened_again_ = false;      // the wanted Play's: built just now, not built again
    int said_ = 0;
    int waited_ = 0;                 // frames, for the project's scenes
    std::chrono::steady_clock::time_point said_at_;

    [[nodiscard]] static std::optional<PlayStart> by_the_view(const PlayFrame& frame);
    void say(std::string text);
};

// A place's start as --editor-play's text and back (none: not one); its
// consist, if any, at the end.
[[nodiscard]] std::string play_place_text(const PlayStart& start);
[[nodiscard]] std::optional<PlayStart> play_place(const std::string& text);

} // namespace openrts::editor
