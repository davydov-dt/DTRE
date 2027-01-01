// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A rig as bytes: the SKEL section of a model's container.

#include <memory>

#include <openrts/anim/clip.hpp>
#include <openrts/anim/skeleton.hpp>

#include "binary_io.hpp"

namespace openrts::assets::detail {

void put_rig(Writer& w, const anim::Rig& rig);
// Null with Reader::bad set for a malformed one: every number in it that
// leads somewhere is checked.
[[nodiscard]] std::shared_ptr<const anim::Rig> get_rig(Reader& r);

} // namespace openrts::assets::detail
