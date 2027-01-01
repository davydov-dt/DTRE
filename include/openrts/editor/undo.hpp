// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The editor's undo (docs/editor.md, 3.1): one stack of steps for
// everything edited, the scenes' objects (World) and the lamps of the F12
// inspector alike. A step is its two ways back and forth; its size counts
// against the limit (256 MB): the oldest steps go first.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>

namespace openrts::editor {

class UndoStack {
public:
    struct Step {
        std::string name; // shown: "Undo: <name>", translated
        std::function<void()> undo;
        std::function<void()> redo;
        std::size_t bytes = 0;
        // One that can fail (files moved), instead of undo and redo: false,
        // and the step stays where it is.
        std::function<bool()> try_undo;
        std::function<bool()> try_redo;
    };

    static constexpr std::size_t default_limit = std::size_t{256} << 20;

    explicit UndoStack(std::size_t limit = default_limit) : limit_(limit) {}

    // A step done: on top, the steps undone before it gone.
    void push(Step step);
    // False: nothing to undo (redo), or the step could not be.
    bool undo();
    bool redo();
    [[nodiscard]] bool can_undo() const noexcept { return !done_.empty(); }
    [[nodiscard]] bool can_redo() const noexcept { return !undone_.empty(); }
    [[nodiscard]] const std::string& undo_name() const;
    [[nodiscard]] const std::string& redo_name() const;
    [[nodiscard]] std::size_t size() const noexcept { return done_.size(); }
    [[nodiscard]] std::size_t bytes() const noexcept { return bytes_; }
    // Grows with every push, undo and redo.
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }
    void clear();

private:
    void trim();

    std::deque<Step> done_;
    std::deque<Step> undone_;
    std::size_t bytes_ = 0;
    std::size_t limit_;
    std::uint64_t revision_ = 0;
};

} // namespace openrts::editor
