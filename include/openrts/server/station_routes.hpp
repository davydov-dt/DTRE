// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The station routes moved to simulation (2026-12-04: the КЛУБ's electronic
// map takes its ways from them too); the server's names for them.
#include <openrts/simulation/station_routes.hpp>

namespace openrts::server {

using simulation::StationRoutes;
namespace route_flag = simulation::route_flag;
namespace point_flag = simulation::point_flag;

} // namespace openrts::server
