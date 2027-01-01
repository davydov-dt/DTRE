// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// openrts-signalling --flanks and --clearance: what the interlocking takes of the flank switches and of the joints that
// do not clear, and what it only offers (include/openrts/signalling/flanks.hpp, Infrastructure::tight).

#include <openrts/signalling/infrastructure.hpp>
#include <openrts/signalling/route_infrastructure.hpp>

#include <memory>
#include <string>

namespace openrts::tools {

void flanks_report(const signalling::Infrastructure& infra, const std::string& name, bool list);
void clearance_report(const signalling::Infrastructure& infra, const signalling::RouteReport& report, const std::string& name, bool list);

// The stretches' tracks with an automatic block, those of four aspects among them (RouteReport::block_masts), and how many
// signals show a yellow and a green with no train on the line, for a line built with RouteBuildOptions::four_aspects.
void four_aspects_report(const std::shared_ptr<const signalling::Infrastructure>& infra, const signalling::RouteReport& report, const std::string& name, bool list);

} // namespace openrts::tools
