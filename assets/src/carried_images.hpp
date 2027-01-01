// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The images a model that is not built carries: a .glb's, an FBX's, a
// material's colour. A build writes them beside the model as
// `<model file>.image0.png` (project/build.hpp); until then they are given
// under the same names from the model's import, kept here for a while
// (assets::exists, assets::load_texture).

#include <optional>
#include <vector>

#include <openrts/assets/model_import.hpp>
#include <openrts/core/vfs.hpp>

namespace openrts::assets::detail {

// Whether `path` is such an image of a model that is there.
[[nodiscard]] bool carries(const core::Vfs& vfs, const core::VirtualPath& path);
[[nodiscard]] std::optional<ImportedImage> carried_image(const core::Vfs& vfs, const core::VirtualPath& path);

// `model`'s, as its import gave them (none is an answer too).
void keep_carried(const core::Vfs& vfs, const core::VirtualPath& model, std::vector<ImportedImage> images);

// `model` (a glTF, an OBJ, an FBX) imported from the VFS as it is, with the
// files and images beside it (model_loader.cpp).
[[nodiscard]] ModelImport import_unbuilt(const core::Vfs& vfs, const core::VirtualPath& model);

} // namespace openrts::assets::detail
