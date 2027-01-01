// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A layout as its JSON5 file (builder.hpp: write_layout): the keys
// load_layout reads (arm/demo/berezovo.layout.json5), each object's TDB
// source as keys it passes over (tdb, junction, place, items).

#include <openrts/diagram/builder.hpp>

#include <cmath>
#include <cstdio>
#include <string>

namespace openrts::diagram {
namespace {

std::string num(const double v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.3f", std::abs(v) < 5e-4 ? 0.0 : v);
    std::string s = buf;
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

std::string str(const std::string_view v) {
    std::string out = "\"";
    for (const char c : v) {
        if (c == '"' || c == '\\') out += '\\';
        if (c == '\n') {
            out += "\\n";
            continue;
        }
        out += c;
    }
    return out + "\"";
}

std::string pt(const Point p) { return "[" + num(p.x) + ", " + num(p.y) + "]"; }

const char* kind_name(const SignalKind k) {
    switch (k) {
    case SignalKind::entry: return "entry";
    case SignalKind::exit: return "exit";
    case SignalKind::block: return "block";
    case SignalKind::shunt: return "shunt";
    case SignalKind::route: return "route";
    }
    return "exit";
}

} // namespace

std::string write_layout(const Layout& layout, const LayoutSource* source, const std::string_view comment) {
    std::string o;
    if (!comment.empty()) {
        std::size_t start = 0;
        while (start <= comment.size()) {
            const auto end = comment.find('\n', start);
            o += "// " + std::string(comment.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start)) + "\n";
            if (end == std::string_view::npos) break;
            start = end + 1;
        }
    }
    o += "{\n";
    o += "  station: " + str(layout.station) + ",\n";
    o += "  view: [" + num(layout.view[0]) + ", " + num(layout.view[1]) + ", " + num(layout.view[2]) + ", " + num(layout.view[3]) + "],\n";
    // The spacing a console draws it with (layout.hpp): the columns, the rows, the labels' unit.
    if (layout.xscale > 0.0 && layout.yscale > 0.0)
        o += "  scale: [" + num(layout.xscale) + ", " + num(layout.yscale) + ", " + num(layout.unit) + "],\n";
    o += "  tracks: [\n";
    for (std::size_t i = 0; i < layout.tracks.size(); ++i) {
        const auto& t = layout.tracks[i];
        o += "    {section: " + str(t.section) + ", a: " + pt(t.a) + ", b: " + pt(t.b);
        if (t.stretch_dir != 0) o += std::string(", stretch: ") + (t.stretch_dir > 0 ? "+1" : "-1");
        if (source && i < source->pieces.size() && source->pieces[i].edge != no_edge) {
            const auto& p = source->pieces[i];
            o += ", tdb: [" + std::to_string(p.tdb) + ", " + num(p.from) + ", " + num(p.to) + "]";
        }
        o += "},\n";
    }
    o += "  ],\n  switches: [\n";
    for (std::size_t i = 0; i < layout.switches.size(); ++i) {
        const auto& s = layout.switches[i];
        o += "    {number: " + str(s.number) + ", at: " + pt(s.at) + ", stem: " + pt(s.stem) + ", plus: " + pt(s.plus) + ", minus: " + pt(s.minus);
        if (std::abs(s.stroke_from - 0.32f) > 1e-4f || std::abs(s.stroke_to - 1.0f) > 1e-4f)
            o += ", stroke: [" + num(s.stroke_from) + ", " + num(s.stroke_to) + "]";
        if (s.between) o += ", between: true";
        if (s.other_side) o += ", other_side: true";
        if (s.trap) o += ", trap: true";
        if (source && i < source->switches.size()) {
            const auto& w = source->switches[i];
            o += ", junction: " + std::to_string(w.tdb) + ", place: " + str(std::to_string(w.tile_x) + "," + std::to_string(w.tile_z) + "," + std::to_string(w.uid));
        }
        o += "},\n";
    }
    o += "  ],\n  signals: [\n";
    for (std::size_t i = 0; i < layout.signals.size(); ++i) {
        const auto& s = layout.signals[i];
        o += "    {name: " + str(s.name) + ", at: " + pt(s.at) + ", dir: " + (s.dir > 0 ? "+1" : "-1") + ", kind: \"" + kind_name(s.kind) + "\"";
        if (!s.lenses.empty()) o += ", lenses: " + str(s.lenses);
        if (s.wrong_track) o += ", wrong_track: true";
        if (s.name_ahead) o += ", name_ahead: true";
        if (s.other_side) o += ", other_side: true";
        if (source && i < source->signals.size() && !source->signals[i].items.empty()) {
            o += ", items: [";
            for (std::size_t k = 0; k < source->signals[i].items.size(); ++k) o += (k ? ", " : "") + std::to_string(source->signals[i].items[k]);
            o += "]";
        }
        o += "},\n";
    }
    o += "  ],\n";
    const auto labels = [&](const char* key, const std::vector<Label>& list) {
        o += std::string("  ") + key + ": [\n";
        for (const auto& l : list) {
            o += "    {text: " + str(l.text) + ", at: " + pt(l.at) + ", section: " + str(l.section);
            if (l.small) o += ", small: true";
            if (l.below) o += ", below: true";
            o += "},\n";
        }
        o += "  ],\n";
    };
    labels("track_labels", layout.track_labels);
    labels("section_labels", layout.section_labels);
    o += "  platforms: [\n";
    for (const auto& p : layout.platforms) o += "    {a: " + pt(p.a) + ", b: " + pt(p.b) + ", text: " + str(p.text) + "},\n";
    o += "  ],\n  buffers: [";
    for (std::size_t i = 0; i < layout.buffers.size(); ++i) o += (i ? ", " : "") + pt(layout.buffers[i]);
    o += "],\n  stretch_ends: [\n";
    for (const auto& e : layout.stretch_ends) {
        o += "    {name: " + str(e.name) + ", info: " + str(e.info) + ", at: " + pt(e.at);
        if (e.right) o += ", right: true";
        o += "},\n";
    }
    o += "  ],\n  direction_marks: [\n";
    for (const auto& m : layout.direction_marks)
        o += "    {stretch: " + str(m.stretch) + ", track: " + str(m.track) + ", at: " + pt(m.at) + ", normal: " + (m.normal_dir > 0 ? "+1" : "-1") + "},\n";
    o += "  ],\n";
    // The tracks with no wire over them: keys an older console passes over.
    if (layout.wire != WireCover::unknown)
        o += std::string("  wire: \"") + (layout.wire == WireCover::whole ? "whole" : layout.wire == WireCover::parts ? "parts" : "none") + "\",\n";
    if (!layout.bare.empty()) {
        o += "  bare: [";
        for (std::size_t i = 0; i < layout.bare.size(); ++i) {
            const auto& b = layout.bare[i];
            o += (i ? ", [" : "[") + num(b.a.x) + ", " + num(b.a.y) + ", " + num(b.b.x) + ", " + num(b.b.y) + "]";
        }
        o += "],\n";
    }
    if (!layout.level_crossings.empty()) { // such a key too
        o += "  level_crossings: [\n";
        for (const auto& c : layout.level_crossings) {
            o += c.id >= 0 ? "    {id: " + std::to_string(c.id) + ", at: [" : std::string("    {at: [");
            for (std::size_t i = 0; i < c.at.size(); ++i) o += (i ? ", " : "") + pt(c.at[i]);
            o += "]";
            if (!c.text.empty()) o += ", text: " + str(c.text);
            o += "},\n";
        }
        o += "  ],\n";
    }
    o += "  routes: [],\n}\n";
    return o;
}

} // namespace openrts::diagram
