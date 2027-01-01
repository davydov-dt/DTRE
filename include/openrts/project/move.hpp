// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Moving and renaming a project's files with the references to them
// (docs/editor.md, "Moving assets"). First everything is worked out and
// nothing written (plan_move): the files that go, with what belongs to them
// by its name, every openRTS file whose references change with its bytes
// before and after, the MSTS files whose references will no longer lead
// there (listed, never changed). Then it is done whole or not at all
// (apply_move): written beside, noted in Library/, replaced; a failure puts
// back what was replaced, a program killed midway is put back when the
// project is opened (recover_move). Nothing is written outside the project,
// through a link in it neither. One program at a time moves the files of a
// project (Library/move.lock, held by the system while it does).
//
// Taken back (plan_back) is what the move changed and nothing else: the
// files that went, the references it rewrote at their places. A reference
// that had the new name before the move keeps it.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openrts/project/project.hpp>
#include <openrts/project/references.hpp>

namespace openrts::project {

// A file's name in Content before and after.
struct FileMove {
    std::string from, to;
    bool operator==(const FileMove&) const = default;
};

// A reference by its place in a file, and its names before the move and
// after it. The same name twice: it had one of the new names already, and
// is not the move's.
struct NamePlace {
    std::uint64_t object = 0; // a scene's: the object's id
    std::string what;         // the field, which of them (Reference)
    std::uint32_t nth = 0;
    LookIn look = LookIn::content;
    std::string was, now;
    bool operator==(const NamePlace&) const = default;
};
// The places of a file's references called anew: `texts` one for each of
// them, nullopt: it stays.
[[nodiscard]] std::vector<NamePlace> name_places(const std::vector<Reference>& references, const std::vector<std::optional<std::string>>& texts);
// The other way: the names these references of the same file get when the
// move is taken back.
struct NamesBack {
    std::vector<std::optional<std::string>> texts; // one for each reference; nullopt: it stays
    std::size_t count = 0;                         // of those that change
    std::vector<std::size_t> left;                 // references of a new name, nobody knows whether they are the move's
};
[[nodiscard]] NamesBack names_back(const std::vector<Reference>& references, const std::vector<NamePlace>& places);

struct FileChange {
    Source file;               // after the move
    std::string before, after; // its bytes; the same: nothing is written
    std::size_t references = 0;
    std::vector<std::pair<std::string, std::string>> names; // as written, as they will be (each pair once)
    std::vector<NamePlace> places;
    // The same as the editor held the file in memory then, when it did: the
    // file has these once it is saved. The editor notes them.
    std::optional<std::vector<NamePlace>> held;
    bool exact = true; // taken back, `after` becomes `before` to the letter
};

// A reference that is not rewritten and will lead elsewhere.
struct LeftReference {
    Source file;
    std::string text;
    int line = 0;
    std::uint64_t object = 0;
    std::string leads_now;   // the file it leads to before the move
    std::string leads_after; // and after ("": nowhere)
};

// How names are rewritten: the files before and after, and where each goes.
class NameChange {
public:
    NameChange() = default;
    NameChange(ContentFiles before, std::vector<FileMove> moves);
    // The name a reference of `file` (its name before) must have after the
    // move; nullopt: it may stay as it is.
    [[nodiscard]] std::optional<std::string> operator()(const Source& file, LookIn look, const std::string& text) const;
    // The name of a file of Content after the move (itself when it does not
    // go); another source never goes.
    [[nodiscard]] std::string moved(const std::string& file) const;
    [[nodiscard]] Source moved(Source file) const;
    [[nodiscard]] const ContentFiles& before() const noexcept { return before_; }
    [[nodiscard]] const ContentFiles& after() const noexcept { return after_; }
    // A name leading to `target` from `file` (its name after the move), as
    // near to how `text` was written as can be; nullopt: none does.
    [[nodiscard]] std::optional<std::string> name_for(const Source& file, LookIn look, const std::string& text, const Found& target) const;

private:
    ContentFiles before_, after_;
    std::map<std::string, std::string> moves_; // folded: the new name
};

struct MovePlan {
    std::vector<FileMove> files;       // those asked for first, then what goes with them
    std::size_t asked = 0;             // how many of them were asked for
    std::vector<FileChange> changes;   // openRTS's files, rewritten
    std::vector<LeftReference> left;   // MSTS's and others, not rewritten
    std::vector<std::string> warnings; // translated
    std::vector<std::string> unread;   // files whose references are not known, with why
    std::string error;                 // translated; not empty: nothing can be done
    NameChange names;                  // for what the editor holds in memory
    bool files_there = false;          // the files are at their new names already
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};

struct MoveOptions {
    ContentFiles::InGame in_game;
    const References* known = nullptr; // an earlier reading: the files not changed since are taken from it
    // The files were moved already, by hand: only the references.
    bool files_there = false;
};

// What moving `moves` (files or whole folders of Content, each a new name)
// changes. Nothing is written.
[[nodiscard]] MovePlan plan_move(const Project& project, std::vector<FileMove> moves, const MoveOptions& options = {});

// Why a new name of a file of Content may not be so ("" it may):
// translated.
[[nodiscard]] std::string why_not_name(std::string_view path);

// Files gone from Content that references still name: how many a move can
// lead elsewhere, how many it cannot (MSTS's). `gone`: their names; one
// that is back is not lost.
struct Lost {
    std::string file;
    std::size_t references = 0, left = 0;
};
[[nodiscard]] std::vector<Lost> lost_files(const References& references, const std::vector<std::string>& gone);

// Does it. False with `error` (translated): nothing is changed. A file
// changed since the plan, a new name taken meanwhile: refused before
// anything is written. A file is read once more right before it is
// replaced: another program's change is never written over.
bool apply_move(const Project& project, const MovePlan& plan, std::string& error);

// The texts of a move that is done, kept on the disk: the undo's step holds
// a list alone, however big the files. One file in Library/; the system
// deletes it with this object or with the program, however that ends.
class MoveTexts {
public:
    MoveTexts() = default;
    ~MoveTexts();
    MoveTexts(const MoveTexts&) = delete;
    MoveTexts& operator=(const MoveTexts&) = delete;
    // Takes every change's `before` and `after` out of `done`. False: the
    // disk refused; they are let go all the same, and the move is taken
    // back by its places alone (FileChange::exact).
    bool take(const Project& project, MovePlan& done);
    // Puts them back into the same plan.
    void give(MovePlan& done) const;

private:
    void close();
    std::intptr_t file_ = -1;                              // the system's; -1: none
    std::vector<std::pair<std::size_t, std::size_t>> sizes_; // by change: before, after
};

// The plan of taking `done` back, and that plan's own is of doing it again:
// every file not changed since gets its bytes of before; one changed since
// (saved again) has the names at the move's places alone given back.
// `left`: those that could not be told from others, `unread`: files changed
// so that they do not read.
[[nodiscard]] MovePlan plan_back(const Project& project, const MovePlan& done);

// A move a killed program left half done: put back as it was before it. One
// that another program is doing now is left to it. What was done,
// translated ("" nothing to do).
[[nodiscard]] std::string recover_move(const Project& project);

// For the tests: called after each write, rename and removal of the two
// above; one that throws stands for a program killed there.
void on_move_step(std::function<void()> hook);

} // namespace openrts::project
