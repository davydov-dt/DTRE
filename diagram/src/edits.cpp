// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The edits (builder.hpp): constraints on the builder by what they name,
// never coordinates — a track so many rows up or down from where the
// builder puts it, a switch so many columns along, a signal not drawn, a
// track's or a neighbour's text, a section's name. One whose object is
// gone is reported.

#include "builder_work.hpp"

#include <openrts/ui/text.hpp>

#include <charconv>
#include <cstdio>
#include <string>

namespace openrts::diagram::detail {
namespace {

std::string_view after(const std::string_view key, const std::string_view prefix) {
    return key.starts_with(prefix) ? key.substr(prefix.size()) : std::string_view{};
}

bool place_of(const std::string_view place, std::int32_t& tx, std::int32_t& tz, std::uint32_t& uid) {
    // "tile_x,tile_z,uid"
    const auto c1 = place.find(',');
    if (c1 == std::string_view::npos) return false;
    const auto c2 = place.find(',', c1 + 1);
    if (c2 == std::string_view::npos) return false;
    const auto num = [](const std::string_view s, auto& out) {
        const auto r = std::from_chars(s.data(), s.data() + s.size(), out);
        return r.ec == std::errc{} && r.ptr == s.data() + s.size();
    };
    return num(place.substr(0, c1), tx) && num(place.substr(c1 + 1, c2 - c1 - 1), tz) && num(place.substr(c2 + 1), uid);
}

} // namespace

void read_edits(Work& w, const std::span<const Edit> edits, Report& report) {
    const Slice& sl = *w.slice;
    w.row_edits.clear();
    w.column_edits.clear();
    w.label_edits_track.assign(sl.tracks.size(), {});
    w.label_edits_exit.clear();
    w.section_names.clear();
    const auto lost = [&](const Edit& e) {
        ++report.edits_lost;
        report.lines.push_back(ui::trf("the edit of «%s» is not applied: the station has no such object now", e.object.c_str()));
    };
    for (const auto& e : edits) {
        const std::string_view key = e.object;
        if (const auto number = after(key, "track:"); !number.empty()) {
            int track = -1;
            for (std::size_t t = 0; t < sl.tracks.size(); ++t)
                if (sl.tracks[t].number == number) track = static_cast<int>(t);
            if (track < 0) {
                lost(e);
                continue;
            }
            if (e.kind == EditKind::label) {
                w.label_edits_track[static_cast<std::size_t>(track)] = e.text;
                ++report.edits_applied;
                continue;
            }
            if (e.kind != EditKind::row) {
                lost(e);
                continue;
            }
            int unit = -1;
            for (std::size_t u = 0; u < w.units.size() && unit < 0; ++u)
                if (w.units[u].track == track) unit = static_cast<int>(u);
            for (const auto& r : w.runs)
                if (unit < 0 && r.track == track && r.unit >= 0) unit = r.unit;
            if (unit < 0) {
                lost(e);
                continue;
            }
            w.row_edits.emplace_back(unit, e.amount);
            ++report.edits_applied;
        } else if (const auto switch_number = after(key, "switch:"); !switch_number.empty()) {
            std::uint32_t node = none;
            std::int32_t tx = 0, tz = 0;
            std::uint32_t uid = 0;
            if (!e.place.empty() && place_of(e.place, tx, tz, uid)) {
                for (std::uint32_t v = 0; v < w.nodes.size() && node == none; ++v) {
                    const auto& n = w.nodes[v];
                    if (n.kind != Node::Kind::switch_ || n.slice_node == none) continue;
                    const auto& sn = sl.nodes[n.slice_node];
                    if (sn.tile_x == tx && sn.tile_z == tz && sn.uid == uid) node = v;
                }
            }
            if (node == none)
                for (std::uint32_t v = 0; v < w.nodes.size() && node == none; ++v)
                    if (w.nodes[v].kind == Node::Kind::switch_ && w.nodes[v].number == switch_number) node = v;
            if (node == none || e.kind != EditKind::column) {
                lost(e);
                continue;
            }
            w.column_edits.emplace_back(node, e.amount);
            ++report.edits_applied;
        } else if (const auto name = after(key, "signal:"); !name.empty()) {
            bool found = false;
            for (std::size_t s = 0; s < sl.signals.size(); ++s)
                if (sl.signals[s].name == name && e.kind == EditKind::hide) {
                    w.signal_hidden[s] = true;
                    found = true;
                }
            if (!found) {
                lost(e);
                continue;
            }
            ++report.edits_applied;
        } else if (const auto beyond = after(key, "exit:"); !beyond.empty()) {
            bool found = false;
            for (const auto& n : sl.nodes)
                if (n.kind == Slice::Node::Kind::cut && n.beyond == beyond) found = true;
            if (!found || e.kind != EditKind::label) {
                lost(e);
                continue;
            }
            w.label_edits_exit.emplace_back(std::string(beyond), e.text);
            ++report.edits_applied;
        } else if (const auto section = after(key, "section:"); !section.empty()) {
            // Whether the builder has it is known once it draws: emit counts it.
            if (e.kind != EditKind::label || e.text.empty()) {
                lost(e);
                continue;
            }
            w.section_names.emplace_back(std::string(section), e.text);
        } else {
            lost(e);
        }
    }
}

} // namespace openrts::diagram::detail
