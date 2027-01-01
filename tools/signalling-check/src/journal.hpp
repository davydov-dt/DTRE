// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The journal of the two signallings compared (server.md, "The two
// signallings compared"), read: its groups, or cases as cards.

#include <filesystem>
#include <vector>

#include <openrts/signalling/infrastructure.hpp>

namespace openrts::tools {

// `cases`: their cards, else the groups. `in`: the journal's route's line; with it a case's snapshot is
// restored and the signal's aspect in it told beside the journal's. Not 0: no journal, or no such case.
int journal_report(const std::filesystem::path& file, const std::vector<long long>& cases, const signalling::Infrastructure* in);

} // namespace openrts::tools
