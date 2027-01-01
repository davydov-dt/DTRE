// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <openrts/core/vfs.hpp>

#include <string>

namespace openrts::tools {

// --by-hand: the route's switches thrown on foot, and the stations they are in.
int hand_switches_report(core::Vfs& vfs, const std::string& name, bool list);

} // namespace openrts::tools
