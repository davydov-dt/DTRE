// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The report of the group signals (openrts-signalling --groups; include/openrts/signalling/group_signals.hpp).

#include <openrts/signalling/route_infrastructure.hpp>

#include <string>

namespace openrts::tools {

// Every mast the rule finds, with its tracks; `list`: with the ways from them and the mast's items of the track database. Those the line's file names are marked.
void groups_report(const signalling::Infrastructure& in, const signalling::RouteBinding& binding, const std::string& name, bool list);

} // namespace openrts::tools
