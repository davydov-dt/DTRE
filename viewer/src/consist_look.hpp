// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// How the consist editor's pictures stand a car (docs/consist-editor.md, "The
// 3D view", "The catalogue"): what its files say of its model and its
// load, and with the model in, its lift onto the rails and its standing
// pose, as the game fits a car's shape (TrainView::fit_shapes): the
// pantographs down, the doors shut, no chocks, the hoses and end cocks by
// what the car's ends are coupled to. The train's picture
// (consist_studio.cpp) and the cards' (consist_pictures.cpp) share it.

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/assets/model.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/cab_description.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/renderer/model_renderer.hpp>

namespace openrts::viewer {

// As the game puts a car on the rails (train_view.cpp): the rail head
// above the track's centre line, a car's lift with no WHEELS nodes.
inline constexpr float consist_rail_top = 0.325f;
inline constexpr float consist_default_lift = 0.3f;
// A stand-in's size across and up where its file gives none, m.
inline constexpr float consist_stand_in_width = 3.1f, consist_stand_in_height = 3.9f;

// A part of a car shown by its state at an end of it (a hose, an end cock,
// a cable; train_view.cpp's state parts): its nodes in the car's shape.
struct ConsistEndPart {
    enum class Kind : std::uint8_t { hose, cock, cable, other } kind = Kind::other;
    bool shape_front = true; // A: the shape's front (+z)
    std::size_t object = 0;  // in the details' wagon_objects
    std::vector<std::int32_t> nodes;
    float last_frame = 0.0f;
};

// What a car's files say of how it is drawn; `fitted`: with its model in.
struct ConsistCarLook {
    bool read = false;
    formats::WagonDefinition definition;
    core::VirtualPath shape;       // empty: none, or its file is not there
    core::VirtualPath named;       // the model its file names, there or not
    core::VirtualPath own_freight; // the car file's FreightAnim
    std::vector<core::VirtualPath> attached; // of the definition's points: their models (empty: none, or nowhere)
    formats::ExteriorDetails details;
    bool fitted = false;
    float lift = consist_default_lift;
    // As it stands cold: the pantographs down, the doors shut, the chocks
    // away, the keyed nodes nothing moves at their first frame.
    std::vector<renderer::NodeAdjustment> rest;
    std::vector<ConsistEndPart> parts;
    glm::vec3 box_low{-0.5f * consist_stand_in_width, 0.0f, 0.0f}, box_high{0.5f * consist_stand_in_width, consist_stand_in_height, 0.0f};
};

// A file's stamp: where its effective copy lies, its size, when it (or the
// archive holding it) was written; "" for no file. The watcher publishes
// the files anew every few minutes whether any changed or not (its
// reconcile): by its stamp a file is seen to have changed.
[[nodiscard]] std::string consist_file_stamp(const core::Vfs& vfs, const core::VirtualPath& path);
// The stamps of the files directly in a folder as one ("" none there): a
// car's textures and the files beside its model (its .sd, openRTS's own)
// lie in its folder; one of them changed, put there or taken away gives
// another.
[[nodiscard]] std::string consist_folder_stamp(const core::Vfs& vfs, const core::VirtualPath& folder);
// `companion`: the car's companion in place of the one the files have (the
// editor's; null: the files'); `route`: the open project's built one, whose
// models the car's points may name.
[[nodiscard]] ConsistCarLook consist_read_look(const core::Vfs& vfs, const std::string& folder, const std::string& name, bool engine,
                                               const std::string* companion = nullptr, const core::VirtualPath& route = {});
// With the car's model in: `rig` its nodes, hierarchy and animations,
// `wheel` a WHEELS node's wheel as drawn (none: not drawn).
void consist_fit_look(ConsistCarLook& look, const assets::Model& rig, const std::function<std::optional<formats::ShapeWheel>(std::size_t node)>& wheel);
// The nodes' poses of a fitted car standing with the ends of its shape
// (A its front, +z; B its rear) free or coupled: a free end's hoses hang
// apart and its cock is shut.
[[nodiscard]] std::vector<renderer::NodeAdjustment> consist_adjustments(const ConsistCarLook& look, bool free_a, bool free_b);

} // namespace openrts::viewer
