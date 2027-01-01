// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Loading a model as openRTS's own (docs/editor.md, 2.2), in this order:
//  1. a built one beside its source: `<file>.orc` (assets::locate);
//  2. the import cache (the user data's cache/assets/, when the program set
//     one with set_model_cache_directory): for installed MSTS content, keyed
//     by the file's path, where it comes from, its size and time and the
//     importer's and container's versions;
//  3. the importer (and the result put in the cache).

#include <filesystem>
#include <optional>
#include <string>

#include <openrts/assets/model.hpp>
#include <openrts/core/hash.hpp>
#include <openrts/core/vfs.hpp>

namespace openrts::assets {

// `path` with ".orc" when such a built file is there, else `path` itself.
[[nodiscard]] core::VirtualPath locate(const core::Vfs& vfs, const core::VirtualPath& path);

// Whether `path` is there as itself or built (`<path>.orc`: a built route
// keeps only the built form of its models and textures), as an image a
// model that is not built carries (`<model file>.image0.png`, the name a
// build gives it; assets::load_texture reads it), or as a texture's `.ktx2`
// or other image beside a legacy `.ace` name (resolve_texture_path).
[[nodiscard]] bool exists(const core::Vfs& vfs, const core::VirtualPath& path);

// A modern model of the same name beside a legacy MSTS shape: `<stem>.gltf`,
// else `<stem>.glb` (file or built `.orc`). While both formats are read,
// load_msts_shape takes it instead of the `.s`. nullopt for another file or
// when there is none.
[[nodiscard]] std::optional<core::VirtualPath> model_replacement(const core::Vfs& vfs, const core::VirtualPath& shape);

// Where imported models are cached; empty (the default): no cache.
void set_model_cache_directory(std::filesystem::path directory);
[[nodiscard]] std::filesystem::path model_cache_directory();

// The import key of an MSTS shape file as the VFS has it now (path, source,
// size, time, versions); nullopt when the file is not there.
[[nodiscard]] std::optional<core::Hash128> msts_shape_key(const core::Vfs& vfs, const core::VirtualPath& shape);

struct LoadedModel {
    Model model;
    enum class From { built, cache, import } from = From::import;
};

// The MSTS shape `shape` (its geometry: the .s itself, not an .sd or a
// repaint) as a model; `model.error` says what went wrong. No .sd, no
// override: the caller adds them.
[[nodiscard]] LoadedModel load_msts_shape(const core::Vfs& vfs, const core::VirtualPath& shape);

} // namespace openrts::assets
