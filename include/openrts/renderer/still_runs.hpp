// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A list kept by the places of the route's visible instances
// (RouteStreamer::visible_instances()), brought over when a tile comes or
// goes: that moves nearly every instance to another place and changes none
// of them. What was worked out for them moves along, and only the tiles that
// were not in the list before are worked out.

#include <openrts/renderer/route_streamer.hpp>

#include <algorithm>
#include <cstddef>
#include <span>
#include <vector>

namespace openrts::renderer {

// The entries [from, from + count) of the list before: now from `to` on.
struct StillRun {
    std::size_t from = 0;
    std::size_t to = 0;
    std::size_t count = 0;
};

// The tiles listed `before` that are listed `now` too and did not change
// since, in the order of this list.
[[nodiscard]] inline std::vector<StillRun> kept_runs(const std::span<const VisibleTile> before, const std::span<const VisibleTile> now) {
    std::vector<StillRun> runs;
    for (const auto& tile : now) {
        if (tile.count == 0) continue;
        const auto had = std::find_if(before.begin(), before.end(), [&](const VisibleTile& each) { return each.same(tile); });
        if (had == before.end()) continue;
        if (!runs.empty() && runs.back().from + runs.back().count == had->first && runs.back().to + runs.back().count == tile.first) {
            runs.back().count += tile.count;
        } else {
            runs.push_back({.from = had->first, .to = tile.first, .count = tile.count});
        }
    }
    return runs;
}

// The places of a list of `count` that `runs` leave: `each(first, how many)`.
template <typename Each>
void each_gap(const std::size_t count, const std::span<const StillRun> runs, Each&& each) {
    std::size_t at = 0;
    for (const auto& run : runs) {
        if (run.to > at) each(at, run.to - at);
        at = run.to + run.count;
    }
    if (at < count) each(at, count - at);
}

// `list` made `count` long, the entries of `runs` where they are now; the
// others hold anything and are to be set. `spare`: its other half, kept for
// the next time.
template <typename T>
void carry_over(std::vector<T>& list, std::vector<T>& spare, const std::size_t count, const std::span<const StillRun> runs) {
    spare.resize(count);
    for (const auto& run : runs)
        std::copy_n(list.begin() + static_cast<std::ptrdiff_t>(run.from), run.count, spare.begin() + static_cast<std::ptrdiff_t>(run.to));
    list.swap(spare);
}

} // namespace openrts::renderer
