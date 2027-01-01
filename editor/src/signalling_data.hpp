// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The project's signalling.json5 (docs/signalling-file.md) as the map editor keeps it: what its author said of the
// signals and the stretches over what openRTS finds, the questions he needs no more. Written into Content with the
// project's other changes, the rest of the file as it was; its steps on the objects' undo.
//
// An edit of a signal holds to its object of the track scene, not to its place: a signal dragged away or into another tile
// keeps it, one deleted and brought back by the undo has it again. The file names it by its tile and UiD.

#include <openrts/editor/unsaved.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/signalling/signalling_file.hpp>

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace openrts::editor {

class SignallingData {
public:
    static constexpr const char* file_name = "signalling.json5";
    static constexpr const char* unit_kind = "signalling";

    // Each frame: the project it is of (null: none), the live world. The file read when the project is another or the file
    // was changed by another program and nothing here waits to be saved.
    void update(const project::Project* project, World* world);

    // Why the file cannot be edited ("" it can, or there is none yet): a line for each thing wrong in it.
    [[nodiscard]] const std::string& problem() const noexcept { return problem_; }
    [[nodiscard]] bool active() const noexcept { return world_ != nullptr && !root_.empty(); }

    // The file's own, not edited here: `coding.side_tracks` (what a track is coded by without an edit), `aspects`.
    [[nodiscard]] bool side_tracks() const noexcept { return side_tracks_; }
    [[nodiscard]] const std::string& aspects() const noexcept { return aspects_; }
    // What is said of that table (signalling_file.hpp, aspect_notes); empty: the file names none.
    [[nodiscard]] const std::vector<std::string>& aspect_notes() const noexcept { return aspect_notes_; }
    // As the file has them, the signals by where they stand now.
    [[nodiscard]] signalling::AuthorEdits edits();
    // One step of the undo ("": done, else why not); nothing when nothing changes.
    std::string set(const signalling::AuthorEdits& edits, const std::string& name);

    // Of a signal of the track scene (none: the game does not have it yet).
    [[nodiscard]] std::optional<signalling::SignalKey> key_of(scene::ObjectId signal);
    [[nodiscard]] std::optional<scene::ObjectId> signal_at(const signalling::SignalKey& key);

    // Grows with every change of the edits, an undo's too.
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }

    [[nodiscard]] bool unsaved();
    bool save(std::string& error);
    void unsaved_parts(std::vector<UnsavedPart>& out);
    [[nodiscard]] project::AutosaveStore::Make unsaved_files();
    // A copy put back, not saved: "" done, else why not.
    [[nodiscard]] std::string restore(const project::AutosaveCopy& copy);

private:
    struct Edits {
        struct Signal {
            signalling::SignalKey at; // where it stood last
            std::optional<signalling::AuthorEdits::Functions> functions;
            std::optional<signalling::AuthorEdits::Group> group;
        };
        std::map<scene::ObjectId, Signal> signals;
        std::map<signalling::SignalKey, Signal> gone; // no object of the scene stands there
        signalling::AuthorEdits rest; // the others hold to names: no signals here
    };
    void read();
    [[nodiscard]] Edits held(const signalling::AuthorEdits& edits);
    [[nodiscard]] std::filesystem::path file() const;
    [[nodiscard]] std::optional<std::string> text(); // of the whole file as it would be saved; none: it cannot be

    World* world_ = nullptr;
    std::filesystem::path root_; // the project's Content
    std::filesystem::file_time_type stamp_{};
    std::string saved_; // the file's text ("" none)
    signalling::AuthorEdits saved_edits_;
    std::string problem_;
    bool side_tracks_ = false;
    std::string aspects_;
    std::vector<std::string> aspect_notes_;
    Edits edits_;
    std::uint64_t revision_ = 0;
    // unsaved()'s answer, for these revisions.
    struct Answer {
        std::uint64_t edits = ~0ull, track = ~0ull;
        bool unsaved = false;
    } answer_;
};

} // namespace openrts::editor
