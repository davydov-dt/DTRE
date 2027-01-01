// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Where a freight car carries the tail disc when its own .sd names none
// (testers 2026-12-28: "the disc always at the train's tail"; of the test
// install's 6161 freight cars 1846 have an object with DISK.s, the others showed nothing in RTS either). The shared disc
// (GLOBAL\SHAPES\DISK.s) goes where the content's authors put theirs: on the
// end beam, right of the coupler seen from behind, 1.05 to 1.45 m over the
// shape's zero, on a flat place of the car's own geometry.

#include <array>
#include <optional>
#include <string_view>
#include <vector>

#include <openrts/assets/model.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/cab_description.hpp>
#include <openrts/formats/rolling_stock.hpp>

namespace openrts::assets {

// The disc's Position at the car's front end (+z: at -x, turned by 180
// degrees) and at its rear (-z: at +x); none where that end has no flat
// place for it.
struct TailDiscPlaces {
    std::optional<std::array<float, 3>> front, rear;
};
[[nodiscard]] TailDiscPlaces tail_disc_places(const Model& model);

// A tail disc of the car's own .sd: a hose's object with a shape of its own
// (most on BrakePipeA / B; where those are the hoses' nodes, on
// ChargingPipeA / B: the mdd_Tanker, the mdd_Flatcar_trainz).
[[nodiscard]] bool own_tail_disc(const formats::WagonObject& object);
// Whether a car takes the shared disc: a freight car whose .sd (`details`)
// names none and whose file has no Lights (a mail van's red lamps, a diesel's
// section), of a folder with no engine (engine_folder).
[[nodiscard]] bool takes_shared_tail_disc(const formats::WagonDefinition& car, const formats::ExteriorDetails& details);
// Whether TRAINS\TRAINSET\<folder> has an .eng: a locomotive's section is
// Type ( Freight ) too. It lists the folder, some milliseconds with thousands
// of cars in it: asked once a folder.
[[nodiscard]] bool engine_folder(const core::Vfs& vfs, std::string_view folder);
// It as the .sd would name it: BrakePipeA / BrakePipeB with DISK.s, shown
// while the hose at that end is off, as the content's own.
[[nodiscard]] std::vector<formats::WagonObject> shared_tail_discs(const TailDiscPlaces& places);

// The outermost point of the car's nearest level at rest over (x, y), seen
// from its front (or its rear) end; wheels and bogies left out. For the
// survey of the content's own discs (openrts-train-check --tail-discs).
[[nodiscard]] std::optional<float> car_end_face(const Model& model, bool front, float x, float y);

} // namespace openrts::assets
