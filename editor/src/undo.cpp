// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/editor/undo.hpp>

namespace openrts::editor {

void UndoStack::push(Step step) {
    for (const auto& gone : undone_) bytes_ -= gone.bytes;
    undone_.clear();
    bytes_ += step.bytes;
    done_.push_back(std::move(step));
    ++revision_;
    trim();
}

bool UndoStack::undo() {
    if (done_.empty()) return false;
    if (done_.back().try_undo && !done_.back().try_undo()) return false;
    auto step = std::move(done_.back());
    done_.pop_back();
    if (step.undo) step.undo();
    undone_.push_back(std::move(step));
    ++revision_;
    return true;
}

bool UndoStack::redo() {
    if (undone_.empty()) return false;
    if (undone_.back().try_redo && !undone_.back().try_redo()) return false;
    auto step = std::move(undone_.back());
    undone_.pop_back();
    if (step.redo) step.redo();
    done_.push_back(std::move(step));
    ++revision_;
    return true;
}

const std::string& UndoStack::undo_name() const {
    static const std::string none;
    return done_.empty() ? none : done_.back().name;
}

const std::string& UndoStack::redo_name() const {
    static const std::string none;
    return undone_.empty() ? none : undone_.back().name;
}

void UndoStack::clear() {
    done_.clear();
    undone_.clear();
    bytes_ = 0;
    ++revision_;
}

// The oldest steps go while the stack is past its limit (the latest stays,
// however big).
void UndoStack::trim() {
    while (bytes_ > limit_ && done_.size() > 1) {
        bytes_ -= done_.front().bytes;
        done_.pop_front();
    }
}

} // namespace openrts::editor
