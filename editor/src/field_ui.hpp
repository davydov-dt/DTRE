// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The inspector's fields (docs/editor.md, 3.1), from the reflection
// (reflect/reflect.hpp): a described type's members as rows, their labels
// and units translated (ui/src/text_fields.cpp), for several objects at
// once: a value that differs among them shows "—", an edit sets it on
// every one.

#include <cstddef>
#include <functional>
#include <span>
#include <string>

#include <imgui.h>

#include <openrts/reflect/reflect.hpp>
#include <openrts/ui/look.hpp>

namespace openrts::editor {

struct Bridge;

// A file's path as wide as the window, and the system's dialog behind
// "Browse..." beside it where the viewer has one (Bridge::open_files:
// `files` says what they are, `pattern` as "*.png;*.raw"). True as
// ImGui::InputText with `flags`, and when a file is taken there.
bool file_field(const Bridge* bridge, const char* id, char* text, std::size_t size, const char* files, const char* pattern, ImGuiInputTextFlags flags = 0);

// What comes of a prefab, and what a copy has otherwise.
inline constexpr ImVec4 prefab_colour = ui::look::colour::accent_text;

struct FieldOptions {
    bool read_only = false;
    // Called before a value is written (each time: World::touch keeps the
    // state before once a step).
    std::function<void()> before_change;
    // The members otherwise than where the object comes from (a prefab's
    // part): marked, each with a button that tells `take_back`.
    std::function<bool(const reflect::Member& member)> changed;
    std::function<void(const reflect::Member& member)> take_back;
    const reflect::Member* marked = nullptr; // edit_members' own: the row's
};

// The button of such a value: beside the last item, a row lower with no
// room there (`beside` false: where the cursor is); and how wide it is.
[[nodiscard]] float take_back_width();
bool take_back_button(bool beside = true);

// True when a value changed this frame.
bool edit_members(const reflect::TypeInfo& type, std::span<void* const> objects, const FieldOptions& options);

// The same table row by row, for a form that is made of something else than
// described types (the graph window's, by a graph's schema): between
// begin_fields() and end_fields(), when it is true, field_row() is a row's
// label with the cursor in the value's column, the next item as wide as it;
// edit_field() a whole row with the value's own widget. `options.marked`
// of theirs is the row's (its take_back called).
[[nodiscard]] bool begin_fields(const char* id = "##fields");
void end_fields();
void field_row(const std::string& label, const std::string& unit, const FieldOptions& options);
bool edit_field(const reflect::Member& member, std::span<void* const> addresses, const FieldOptions& options);

} // namespace openrts::editor
