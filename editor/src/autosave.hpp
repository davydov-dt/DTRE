// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The editor's autosave (docs/editor.md, "Autosave"): what is not saved is
// copied beside the project's files (project/autosave.hpp) two minutes after
// it changed at the latest; a copy another run of the editor left is offered
// when its project is opened. A frame gives it a millisecond (a slow one a
// thirtieth of itself): the texts are made piece by piece, the disk is
// another thread's.

#include <openrts/editor/unsaved.hpp>
#include <openrts/project/autosave.hpp>
#include <openrts/project/project.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace openrts::editor {

struct AutosaveFrame {
    const project::Project* project = nullptr;
    // The project's objects are edited here: a copy can be put back.
    bool live = false;
    // A gesture is under way: what it changes is not whole yet.
    bool busy = false;
};

class Autosave {
public:
    struct Work {
        // What is not saved now; a part's files (null: not whole yet, ask again).
        std::function<void(std::vector<UnsavedPart>&)> parts;
        std::function<project::AutosaveStore::Make(const UnsavedPart&, Until)> files;
        std::function<std::vector<std::vector<project::AutosaveUnit>>()> ties;
        // A copy put back, not saved; `whole`: all of it was. "" done, else why nothing was.
        std::function<std::string(const project::AutosaveCopy&, bool& whole)> restore;
        std::function<void(const std::string&)> say; // a line of the log
    };
    // `every`: seconds a change waits for its copy at most.
    Autosave(Work work, std::string version, double every);

    // Once a frame.
    void update(const AutosaveFrame& frame);
    // The question about the copy found; `may_ask`: nothing else is asked now.
    void draw(bool may_ask);
    // The files the copy was made for are others now (assets moved): a new one at once.
    void hurry() noexcept { hurry_ = true; }
    // "Do not save": what is not saved is let go, its copy with it.
    void let_go();
    // The editor ends. With something not saved nobody let go (the video card
    // lost) its copy stays, made anew as it is now.
    void finish(bool busy);

    // The copy that waits for an answer (null: none), and the answer: put
    // back, or the project as it was saved (the copy stays till the next
    // one). "" done, else why it is not put back.
    [[nodiscard]] const project::AutosaveCopy* waiting() const noexcept { return waiting_ && live_ ? &*waiting_ : nullptr; }
    std::string answer(bool put_back);
    // The last copy, for MCP: when (seconds since 1970; 0: none now), of how many parts.
    struct Last {
        std::int64_t time = 0;
        std::size_t parts = 0, files = 0, bytes = 0; // `files`, `bytes`: written anew for it
        double slowest_ms = 0.0;                     // the longest a frame waited for it
        std::uint64_t copies = 0;                    // so far
        std::string error;                           // why the last try was none ("" it was one)
    };
    [[nodiscard]] const Last& last() const noexcept { return last_; }
    // All that is not saved is in the copy, and nothing is under way.
    [[nodiscard]] bool settled() const { return !store_ || (in_copy_ && store_->idle()); }
    // Another project's work on the disk done (the tests).
    void wait();

private:
    using Clock = std::chrono::steady_clock;
    void follow(const project::Project* project);
    void take_results();
    // As much of the copy as fits before `until`; true: it is asked for whole.
    bool copy(const std::vector<UnsavedPart>& parts, std::uint64_t signature, Until until, bool patient);
    void forget();

    Work work_;
    std::string version_;
    Clock::duration every_;
    std::filesystem::path root_;
    std::unique_ptr<project::AutosaveStore> store_;
    bool live_ = false, hurry_ = false, copying_ = false, kept_ = false, told_ = false;
    Clock::time_point next_look_{}, last_update_{};
    std::optional<Clock::time_point> since_; // when what is not in the copy yet was first seen
    bool in_copy_ = false;                   // so it was at the last look
    std::uint64_t copied_ = 0;               // what the copy asked for last is of (signature); 0: none
    std::map<project::AutosaveUnit, std::uint64_t> put_; // the versions the store has
    std::optional<project::AutosaveCopy> waiting_;
    // Other runs' copies: this run's own comes in the place of the one put
    // back; those with nothing to give go with the next copy.
    std::vector<std::filesystem::path> put_back_, old_;
    std::shared_ptr<project::FileLock> put_back_lock_;
    std::string error_;
    double slowest_ms_ = 0.0;
    Last last_;
};

} // namespace openrts::editor
