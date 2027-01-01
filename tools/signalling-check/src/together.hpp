// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <openrts/signalling/route_line.hpp>

#include <cstddef>
#include <string>

namespace openrts::tools {

// --together: which routes of a station can stand at once. Each route is set in an empty World, each other one of its
// station is asked after it; what stands against that other one only because of the first is the first's doing.
struct Together {
    std::size_t routes = 0, never = 0; // a line's routes; those that cannot be set at all
    std::size_t pairs = 0, together = 0; // of two routes of one station; those that can stand at once
    std::size_t lost = 0, gained = 0;    // against the file of another program's (--against)
};

// `out`: a file with every station's matrix, empty: none; `against`: such a file, the pairs that differ are said with
// the reason, every one with `list`, else by station and kind of reason.
[[nodiscard]] Together together_report(const signalling::Infrastructure& infra, const std::string& name, const std::string& out, const std::string& against, bool list);

} // namespace openrts::tools
