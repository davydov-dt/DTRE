// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What native_plugin.cpp calls of script_plugin.cpp (a Luau train plugin
// behind the native plugins' table).

#include <memory>
#include <string>
#include <string_view>

#include <openrts/core/vfs.hpp>
#include <openrts/plugin/train_plugin.h>

namespace openrts::trainplugin {

class NativeLocomotive;

namespace detail {

// The table NativeLocomotive calls a Luau plugin through (its context the
// ScriptPlugin script_create made).
[[nodiscard]] const DtreTrainPlugin& script_table();
// Reads, compiles and runs `file`, then its OnInit; nullptr and `error`.
[[nodiscard]] void* script_create(NativeLocomotive& loco, std::shared_ptr<const core::Vfs> vfs, const core::VirtualPath& file,
                                  std::string& error);
[[nodiscard]] bool script_failed(const void* context) noexcept;
[[nodiscard]] std::string script_failure(const void* context);
// OnSave()'s value as JSON5 ("" none); OnLoad(data) with one.
[[nodiscard]] std::string script_save(void* context);
void script_load(void* context, std::string_view text);

} // namespace detail
} // namespace openrts::trainplugin
