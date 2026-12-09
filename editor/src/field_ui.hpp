#pragma once

// The inspector's fields (docs/editor.md, 3.1), from the reflection
// (reflect/reflect.hpp): a described type's members as rows, their labels
// and units translated (ui/src/text_fields.cpp), for several objects at
// once: a value that differs among them shows "—", an edit sets it on
// every one.

#include <functional>
#include <span>

#include <openrts/reflect/reflect.hpp>

namespace openrts::editor {

struct FieldOptions {
    bool read_only = false;
    // Called before a value is written (each time: World::touch keeps the
    // state before once a step).
    std::function<void()> before_change;
};

// True when a value changed this frame.
bool edit_members(const reflect::TypeInfo& type, std::span<void* const> objects, const FieldOptions& options);

} // namespace openrts::editor
