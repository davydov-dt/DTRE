// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A real route as a line for the interlocking (include/openrts/signalling/route_line.hpp).

#include <openrts/signalling/route_line.hpp>

#include <openrts/signalling/author.hpp>
#include <openrts/signalling/crossing_watch.hpp>
#include <openrts/signalling/group_signals.hpp>

#include <openrts/formats/route_database.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/signal_config.hpp>
#include <openrts/simulation/retarders.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/track_network.hpp>

#include <openrts/core/json5.hpp>
#include <openrts/signalling/canonical.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <optional>
#include <set>
#include <exception>
#include <string_view>
#include <thread>
#include <atomic>
#include <vector>

namespace openrts::signalling {

namespace {

double since(const std::chrono::steady_clock::time_point from) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
}

// The binding's spans as a station's console draws them. A switch's part before a throat's part with no
// switch (Section::plain) is some 50 m, on a long piece less than the gap a way not set is drawn with
// (diagram/src/draw.cpp): their joint is drawn this many columns from the switch at least, but no farther
// than a third of a piece between two switches, a half of any other. A drawing only: a train is found by
// the metres of the binding.
struct DrawnSpans {
    using Spans = std::vector<RouteBinding::Span>;
    const RouteBinding& binding;
    std::map<std::uint32_t, Spans> moved;

    DrawnSpans(const RouteLine& line, const diagram::BuildResult& built) : binding(line.binding) {
        constexpr double least = 0.8;
        const auto& in = *line.infra;
        struct Run {
            double lo, hi, columns;
        };
        std::map<std::uint32_t, std::vector<Run>> drawn; // by TDB node, along it
        for (std::size_t k = 0; k < built.layout.tracks.size() && k < built.source.pieces.size(); ++k) {
            const auto& src = built.source.pieces[k];
            const auto& t = built.layout.tracks[k];
            if (src.edge == diagram::no_edge || std::abs(src.to - src.from) < 1e-6) continue;
            drawn[src.tdb].push_back({std::min(src.from, src.to), std::max(src.from, src.to), std::hypot(t.b.x - t.a.x, t.b.y - t.a.y)});
        }
        const auto section = [&](const RouteBinding::Span& s) -> const Section& { return in.at(in.edges[s.edge].section); };
        // Is the joint at a span's end an assumed one, no signal there, and a switch's part past it?
        const auto assumed = [&](const RouteBinding::Span& s, const bool at_from, const RouteBinding::Span& past) {
            const auto& e = in.edges[s.edge];
            const auto node = s.forward == at_from ? e.a : e.b;
            return in.signal_at(node, +1) == SignalId::none && in.signal_at(node, -1) == SignalId::none && !section(past).switches.empty();
        };
        for (auto& entry : drawn) {
            const auto tdb = entry.first;
            auto& runs = entry.second;
            const auto it = binding.pieces.find(tdb);
            if (it == binding.pieces.end() || std::none_of(it->second.begin(), it->second.end(), [&](const auto& s) { return section(s).plain(); })) continue;
            std::sort(runs.begin(), runs.end(), [](const Run& a, const Run& b) { return a.lo < b.lo; });
            const auto columns_to = [&](const double metres) {
                double c = 0.0;
                for (const auto& r : runs) c += r.columns * std::clamp((metres - r.lo) / (r.hi - r.lo), 0.0, 1.0);
                return c;
            };
            const auto metres_at = [&](double c) {
                for (const auto& r : runs) {
                    if (c <= r.columns && r.columns > 0.0) return r.lo + (r.hi - r.lo) * c / r.columns;
                    c -= r.columns;
                }
                return runs.back().hi;
            };
            auto spans = it->second;
            for (std::size_t i = 0; i < spans.size(); ++i) {
                if (!section(spans[i]).plain()) continue;
                // The part is spans i to j, a switch's parts k to i - 1 before it and j + 1 to n after it.
                std::size_t j = i, k = i, n = i;
                while (j + 1 < spans.size() && &section(spans[j + 1]) == &section(spans[i])) ++j;
                n = j;
                if (i > 0 && assumed(spans[i], true, spans[i - 1]))
                    while (k > 0 && &section(spans[k - 1]) == &section(spans[i - 1])) --k;
                if (j + 1 < spans.size() && assumed(spans[j], false, spans[j + 1]))
                    while (n + 1 < spans.size() && &section(spans[n + 1]) == &section(spans[j + 1])) ++n;
                const double begin = columns_to(spans[k].from), end = columns_to(spans[n].to);
                const double want = std::min(least, (end - begin) / (k < i && n > j ? 3.0 : 2.0));
                if (want > 1e-3 && k < i && columns_to(spans[i].from) - begin < want)
                    spans[i - 1].to = spans[i].from = std::min(metres_at(begin + want), (spans[i].from + spans[i].to) / 2);
                if (want > 1e-3 && n > j && end - columns_to(spans[j].to) < want)
                    spans[j].to = spans[j + 1].from = std::max(metres_at(end - want), (spans[j].from + spans[j].to) / 2);
                i = j;
            }
            moved.emplace(tdb, std::move(spans));
        }
    }
    [[nodiscard]] const Spans* find(const std::uint32_t tdb) const {
        if (const auto it = moved.find(tdb); it != moved.end()) return &it->second;
        const auto it = binding.pieces.find(tdb);
        return it != binding.pieces.end() ? &it->second : nullptr;
    }
};

} // namespace

void add_white_lenses(RouteTrack& track, const formats::TrackDatabase& tdb, const formats::SignalConfig& config) {
    const auto types_of = [&](const RouteTrack::Signal& s) {
        std::vector<const formats::SignalType*> types;
        for (const auto item : s.items)
            if (item < tdb.items.size())
                if (const auto* type = config.find_type(tdb.items[item].name)) types.push_back(type);
        return types;
    };
    for (auto& s : track.signals) {
        const bool train = s.lenses.find("Ж") != std::string::npos || s.lenses.find("З") != std::string::npos;
        if (!train || s.lenses.find("Б") != std::string::npos) continue;
        const auto types = types_of(s);
        bool white = simulation::invitation_lamps(types, config).white;
        // Or the lens stands apart: a signal of white lamps alone some metres along the same track,
        // facing the same way (T_Head_I beside the masts of some routes).
        for (const auto& o : track.signals) {
            if (white) break;
            if (&o == &s || o.piece != s.piece || o.dir != s.dir || std::abs(o.offset - s.offset) > simulation::invitation_head_reach) continue;
            white = simulation::white_lens_apart(types, types_of(o), config);
        }
        if (white) s.lenses += "Б";
    }
}

void mark_block_ends(RouteTrack& track, const formats::TrackDatabase& tdb, const formats::SignalConfig& config) {
    using BlockEnd = RouteTrack::Signal::BlockEnd;
    for (auto& s : track.signals) {
        bool unknown = s.items.empty();
        s.block_end = BlockEnd::no;
        for (const auto item : s.items) {
            const auto* type = item < tdb.items.size() ? config.find_type(tdb.items[item].name) : nullptr;
            if (!type) unknown = true;
            else if (type->function == formats::SignalFunction::normal) s.block_end = BlockEnd::yes;
            // (A crossing's barrier signal is not a NORMAL one: it is nobody's letter to give.)
            if (!type || type->function != formats::SignalFunction::normal || !s.lenses.empty()) continue;
            for (const auto& light : type->lights) {
                if (light.position[1] <= 0.0f) continue; // under the ground: a head that stands for no signal (T_Always_W)
                const auto* colour = config.find_colour(light.colour);
                const auto seen = colour ? simulation::light_colour(colour->argb) : std::nullopt;
                using C = simulation::LightColour;
                const std::string_view lens = !seen ? "" : *seen == C::red ? "К" : *seen == C::yellow ? "Ж" : *seen == C::green ? "З" : *seen == C::white ? "Б" : *seen == C::blue ? "С" : "";
                if (!lens.empty() && s.lamps.find(lens) == std::string::npos) s.lamps += lens;
            }
        }
        if (unknown && s.block_end == BlockEnd::no) s.block_end = BlockEnd::unknown;
    }
}

void mark_yellow_green(RouteTrack& track, const formats::TrackDatabase& tdb, const formats::SignalConfig& config) {
    std::map<const formats::SignalType*, bool> known;
    const auto lights = [&](const formats::SignalType& type) {
        const auto [it, fresh] = known.try_emplace(&type, false);
        if (!fresh) return it->second;
        for (const auto& state : type.draw_states) {
            simulation::SignalHead head;
            head.type = &type;
            head.draw_state = static_cast<float>(state.index);
            const auto lit = simulation::head_lights(head, config);
            const auto one = [&](const simulation::LightColour colour) {
                return std::count_if(lit.begin(), lit.end(), [&](const auto& l) { return l.colour == colour && !l.flashing && !l.stripe; }) == 1;
            };
            it->second = it->second || (lit.size() == 2 && one(simulation::LightColour::yellow) && one(simulation::LightColour::green));
        }
        return it->second;
    };
    for (auto& s : track.signals)
        s.yellow_green = std::any_of(s.items.begin(), s.items.end(), [&](const std::uint32_t item) {
            const auto* type = item < tdb.items.size() ? config.find_type(tdb.items[item].name) : nullptr;
            return type && lights(*type);
        });
}

RouteNames route_names(const RouteStations& stations, const std::vector<RouteLine::Diagram>& diagrams, const std::span<const diagram::Edit> edits) {
    RouteNames names;
    for (std::size_t i = 0; i < stations.stations.size() && i < diagrams.size(); ++i) {
        const auto& d = diagrams[i];
        if (!d.made) continue;
        auto& station = names.stations[stations.stations[i].key];
        const auto& layout = d.built.layout;
        const auto& source = d.built.source;
        for (std::size_t k = 0; k < layout.switches.size() && k < source.switches.size(); ++k)
            if (source.switches[k].tdb != 0 && !layout.switches[k].number.empty()) station.switches.emplace(source.switches[k].tdb, layout.switches[k].number);
        // The author's names of the sections: every station tries them, as the diagrams do.
        constexpr std::string_view prefix = "section:";
        for (const auto& e : edits)
            if (e.kind == diagram::EditKind::label && e.object.starts_with(prefix) && !e.text.empty())
                station.sections.emplace_back(e.object.substr(prefix.size()), e.text);
    }
    return names;
}

diagram::Layout console_layout(const RouteLine& line, const std::size_t station, ConsoleFiles* counts) {
    diagram::Layout out;
    if (station >= line.diagrams.size() || station >= line.binding.stations.size() || !line.diagrams[station].made) return out;
    const auto sid = line.binding.stations[station];
    if (sid == StationId::none) return out;
    const auto& in = *line.infra;
    const auto& built = line.diagrams[station].built;
    const auto& source = built.source;
    out = built.layout;
    out.station = in.at(sid).name;
    out.routes.clear();
    const std::string prefix = in.at(sid).name + ":";
    // A section's name on this station's console; empty: not this station's.
    const auto name_of = [&](const SectionId id) -> std::string {
        const auto& s = in.at(id);
        if (s.key.starts_with(prefix)) return s.key.substr(prefix.size());
        for (const auto& other : s.also)
            if (other.starts_with(prefix)) return other.substr(prefix.size());
        return {};
    };
    const DrawnSpans drawn(line, built);
    // The builder's name of a section: the interlocking's names of its track, by the metres under each.
    std::map<std::string, std::map<std::string, double>> renamed;
    std::vector<diagram::TrackPiece> tracks;
    for (std::size_t k = 0; k < built.layout.tracks.size(); ++k) {
        const auto& piece = built.layout.tracks[k];
        const auto* src = k < source.pieces.size() && source.pieces[k].edge != diagram::no_edge ? &source.pieces[k] : nullptr;
        const auto* spans = src ? drawn.find(src->tdb) : nullptr;
        struct Part {
            double t0 = 0.0, t1 = 0.0; // along the piece, a to b
            std::string section;
        };
        std::vector<Part> parts;
        if (spans && std::abs(src->to - src->from) > 1e-6) {
            const double lo = std::min(src->from, src->to), hi = std::max(src->from, src->to);
            for (const auto& span : *spans) {
                const double a = std::max(lo, span.from), b = std::min(hi, span.to);
                if (b - a < 0.5 && b - a < (hi - lo) * 0.5) continue; // a touch at a joint
                auto name = name_of(in.edges[span.edge].section);
                if (name.empty()) continue;
                double t0 = (a - src->from) / (src->to - src->from), t1 = (b - src->from) / (src->to - src->from);
                if (t0 > t1) std::swap(t0, t1);
                renamed[piece.section][name] += b - a;
                parts.push_back({t0, t1, std::move(name)});
            }
            std::sort(parts.begin(), parts.end(), [](const Part& x, const Part& y) { return x.t0 < y.t0; });
            // One section's parts in a row are one piece; the whole piece is covered.
            std::vector<Part> merged;
            for (auto& p : parts) {
                if (!merged.empty() && merged.back().section == p.section) merged.back().t1 = p.t1;
                else merged.push_back(std::move(p));
            }
            parts = std::move(merged);
            if (!parts.empty()) {
                parts.front().t0 = 0.0;
                parts.back().t1 = 1.0;
                for (std::size_t i = 0; i + 1 < parts.size(); ++i) parts[i].t1 = parts[i + 1].t0 = (parts[i].t1 + parts[i + 1].t0) * 0.5;
            }
        }
        if (parts.empty()) {
            // A stub past the border (the builder names it as the interlocking does), or a piece off the graph.
            tracks.push_back(piece);
            if (counts) {
                if (in.section(prefix + piece.section) == SectionId::none) ++counts->pieces_unbound;
                else ++counts->pieces;
            }
            continue;
        }
        if (counts) {
            counts->pieces += parts.size();
            if (parts.size() > 1) ++counts->pieces_cut;
        }
        const auto at = [&](const double t) { return diagram::Point{piece.a.x + (piece.b.x - piece.a.x) * t, piece.a.y + (piece.b.y - piece.a.y) * t}; };
        for (const auto& p : parts) tracks.push_back({p.section, at(p.t0), at(p.t1), piece.stretch_dir});
    }
    out.tracks = std::move(tracks);
    // A label names the section most of its old one became; a section's own name as its text follows it.
    const auto follow = [&](diagram::Label& label, const bool text_too) {
        const auto it = renamed.find(label.section);
        if (it == renamed.end() || it->second.empty()) return;
        const auto best = std::max_element(it->second.begin(), it->second.end(), [](const auto& x, const auto& y) { return x.second < y.second; });
        if (text_too && label.text == label.section) label.text = best->first;
        label.section = best->first;
    };
    for (auto& l : out.track_labels) {
        const auto was = l.section;
        follow(l, false);
        // Of two tracks of one number each label has its own one's section, the one it stands over.
        if (std::count_if(built.layout.track_labels.begin(), built.layout.track_labels.end(), [&](const diagram::Label& o) { return o.section == was; }) < 2) continue;
        const auto under = std::find_if(out.tracks.begin(), out.tracks.end(), [&](const diagram::TrackPiece& t) {
            return std::abs(t.a.y - l.at.y) < 1e-6 && std::abs(t.b.y - l.at.y) < 1e-6 && std::min(t.a.x, t.b.x) <= l.at.x && std::max(t.a.x, t.b.x) >= l.at.x;
        });
        if (under != out.tracks.end() && renamed[was].contains(under->section)) l.section = under->section;
    }
    for (auto& l : out.section_labels) follow(l, true);
    // The switches by their junctions.
    std::map<std::uint32_t, SwitchId> by_junction;
    for (std::size_t i = 0; i < line.binding.switch_junction.size(); ++i) by_junction[line.binding.switch_junction[i]] = static_cast<SwitchId>(i);
    for (std::size_t k = 0; k < out.switches.size(); ++k) {
        const auto it = k < source.switches.size() ? by_junction.find(source.switches[k].tdb) : by_junction.end();
        if (it == by_junction.end() || !in.at(it->second).key.starts_with(prefix)) {
            if (counts) ++counts->switches_unbound;
            continue;
        }
        out.switches[k].number = in.at(it->second).number;
        if (counts) ++counts->switches;
    }
    // The signals by their TDB items; one the interlocking does not know is not drawn.
    std::map<std::uint32_t, SignalId> by_item;
    for (std::size_t i = 0; i < line.binding.signal_items.size(); ++i)
        if (in.signals[i].key.starts_with(prefix))
            for (const auto item : line.binding.signal_items[i]) by_item.emplace(item, static_cast<SignalId>(i));
    std::vector<diagram::SignalGlyph> signals;
    for (std::size_t k = 0; k < out.signals.size(); ++k) {
        SignalId found = SignalId::none;
        if (k < source.signals.size())
            for (const auto item : source.signals[k].items)
                if (const auto it = by_item.find(item); it != by_item.end() && found == SignalId::none) found = it->second;
        if (found == SignalId::none) {
            if (counts) ++counts->signals_dropped;
            continue;
        }
        auto glyph = out.signals[k];
        glyph.name = in.at(found).name;
        signals.push_back(std::move(glyph));
        if (counts) ++counts->signals;
    }
    out.signals = std::move(signals);
    out.wire = line.wire.cover;
    out.bare = bare_lines(built, line.wire);
    out.finish();
    out.level_crossings = crossing_signs(built, out, line.crossings);
    return out;
}

std::vector<diagram::BareLine> bare_lines(const diagram::BuildResult& built, const RouteWire& wire) {
    std::vector<diagram::BareLine> out;
    if (wire.cover != diagram::WireCover::parts) return out;
    const auto& tracks = built.layout.tracks;
    const auto& source = built.source.pieces;
    const auto same = [](const diagram::Point p, const diagram::Point q) { return std::abs(p.x - q.x) < 1e-6 && std::abs(p.y - q.y) < 1e-6; };
    const auto length = [](const diagram::TrackPiece& t) { return std::hypot(t.b.x - t.a.x, t.b.y - t.a.y); };
    // A run goes on in the one before it where they lie on one straight line.
    const auto put = [&](const diagram::Point a, const diagram::Point b) {
        if (!out.empty() && same(out.back().b, a)) {
            const auto& o = out.back();
            const double cross = (o.b.x - o.a.x) * (b.y - a.y) - (o.b.y - o.a.y) * (b.x - a.x);
            if (std::abs(cross) < 1e-6) {
                out.back().b = b;
                return;
            }
        }
        out.push_back({a, b});
    };
    for (std::size_t k = 0; k < tracks.size() && k < source.size();) {
        const auto& src = source[k];
        // The pieces a corner parts have one place on the track between them.
        std::size_t end = k + 1;
        while (end < tracks.size() && end < source.size() && source[end].edge == src.edge && source[end].from == src.from && source[end].to == src.to &&
               same(tracks[end - 1].b, tracks[end].a))
            ++end;
        const auto runs = src.edge == diagram::no_edge ? wire.bare.end() : wire.bare.find(src.tdb);
        if (runs != wire.bare.end() && std::abs(src.to - src.from) > 1e-6) {
            double total = 0.0;
            for (std::size_t i = k; i < end; ++i) total += length(tracks[i]);
            for (std::size_t r = 0; r < runs->second.size(); ++r) {
                const auto& run = runs->second[src.to > src.from ? r : runs->second.size() - 1 - r];
                double t0 = (run[0] - src.from) / (src.to - src.from), t1 = (run[1] - src.from) / (src.to - src.from);
                if (t0 > t1) std::swap(t0, t1);
                const double from = std::max(0.0, t0) * total, to = std::min(1.0, t1) * total;
                double at = 0.0;
                for (std::size_t i = k; i < end; ++i) {
                    const auto& t = tracks[i];
                    const double l = length(t), a = std::max(from, at), b = std::min(to, at + l);
                    if (b - a > 1e-6) {
                        const auto point = [&](const double s) { return diagram::Point{t.a.x + (t.b.x - t.a.x) * (s - at) / l, t.a.y + (t.b.y - t.a.y) * (s - at) / l}; };
                        put(point(a), point(b));
                    }
                    at += l;
                }
            }
        }
        k = end;
    }
    // The stretches' arrows past the border, outward from it.
    for (bool more = true; more;) {
        more = false;
        for (const auto& t : tracks) {
            if (t.stretch_dir == 0) continue;
            const auto touches = [&](const diagram::Point p) { return std::any_of(out.begin(), out.end(), [&](const diagram::BareLine& b) { return same(b.a, p) || same(b.b, p); }); };
            const bool a = touches(t.a), b = touches(t.b);
            if (a == b) continue; // neither end, or drawn already
            out.push_back({t.a, t.b});
            more = true;
        }
    }
    return out;
}

std::map<std::uint32_t, std::vector<diagram::Point>> console_shapes(const RouteLine& line, const std::size_t station) {
    std::map<std::uint32_t, std::vector<diagram::Point>> shapes;
    if (station >= line.diagrams.size() || !line.diagrams[station].made) return shapes;
    const auto& built = line.diagrams[station].built;
    const auto& source = built.source;
    const DrawnSpans drawn(line, built);
    // A part of an edge on one drawn piece: its ends as the edge runs (a to b), and how far along the edge's own span.
    struct Part {
        std::uint32_t tdb = 0;
        double at = 0.0;
        diagram::Point from, to;
    };
    std::map<std::uint32_t, std::vector<Part>> parts;
    for (std::size_t k = 0; k < built.layout.tracks.size() && k < source.pieces.size(); ++k) {
        const auto& piece = built.layout.tracks[k];
        const auto& src = source.pieces[k];
        if (src.edge == diagram::no_edge || std::abs(src.to - src.from) < 1e-6) continue;
        const auto* spans = drawn.find(src.tdb);
        if (!spans) continue;
        const double lo = std::min(src.from, src.to), hi = std::max(src.from, src.to);
        const auto at = [&](const double offset) {
            const float t = static_cast<float>((offset - src.from) / (src.to - src.from));
            return diagram::Point{piece.a.x + (piece.b.x - piece.a.x) * t, piece.a.y + (piece.b.y - piece.a.y) * t};
        };
        for (const auto& span : *spans) {
            const double a = std::max(lo, span.from), b = std::min(hi, span.to);
            if (b - a < 1e-3) continue;
            if (span.forward) parts[span.edge].push_back({src.tdb, a - span.from, at(a), at(b)});
            else parts[span.edge].push_back({src.tdb, span.to - b, at(b), at(a)});
        }
    }
    const auto near = [](const diagram::Point& p, const diagram::Point& q) { return std::abs(p.x - q.x) < 0.02f && std::abs(p.y - q.y) < 0.02f; };
    for (auto& [edge, list] : parts) {
        // Along each TDB node in the edge's order; an edge over several of them: the one nothing leads into first.
        std::sort(list.begin(), list.end(), [](const Part& x, const Part& y) { return x.tdb != y.tdb ? x.tdb < y.tdb : x.at < y.at; });
        std::vector<std::vector<diagram::Point>> chains;
        for (std::size_t i = 0; i < list.size(); ++i) {
            if (i == 0 || list[i].tdb != list[i - 1].tdb) chains.emplace_back();
            auto& chain = chains.back();
            if (chain.empty() || !near(chain.back(), list[i].from)) chain.push_back(list[i].from);
            if (!near(chain.back(), list[i].to)) chain.push_back(list[i].to);
        }
        std::vector<diagram::Point> points;
        std::vector<char> used(chains.size(), 0);
        for (std::size_t n = 0; n < chains.size(); ++n) {
            std::size_t next = chains.size();
            for (std::size_t c = 0; c < chains.size() && next == chains.size(); ++c) {
                if (used[c]) continue;
                if (points.empty()) {
                    bool led_into = false;
                    for (std::size_t o = 0; o < chains.size(); ++o) led_into = led_into || (o != c && near(chains[o].back(), chains[c].front()));
                    if (!led_into) next = c;
                } else if (near(points.back(), chains[c].front())) {
                    next = c;
                }
            }
            if (next == chains.size())
                for (std::size_t c = 0; c < chains.size() && next == chains.size(); ++c)
                    if (!used[c]) next = c;
            used[next] = 1;
            for (const auto& p : chains[next])
                if (points.empty() || !near(points.back(), p)) points.push_back(p);
        }
        if (points.size() >= 2) shapes[edge] = std::move(points);
    }
    return shapes;
}

ConsoleFiles console_files(const RouteLine& line, const std::string_view name, const std::string_view route, const RouteSearch& search) {
    ConsoleFiles files;
    files.main = "line.json5";
    const auto& in = *line.infra;
    // The derivation's station of each of the interlocking's.
    std::vector<std::size_t> derived(in.stations.size(), line.diagrams.size());
    for (std::size_t i = 0; i < line.binding.stations.size(); ++i)
        if (line.binding.stations[i] != StationId::none && ix(line.binding.stations[i]) < derived.size()) derived[ix(line.binding.stations[i])] = i;
    std::string main = "{ name: " + core::json5::quote(name) + ", route: " + core::json5::quote(route) + ", infrastructure: \"infrastructure.json5\",\n  stations: [\n";
    std::vector<std::pair<std::string, std::string>> layouts;
    for (std::size_t s = 0; s < in.stations.size(); ++s) {
        const auto file = std::to_string(s) + ".layout.json5";
        diagram::Layout layout;
        if (derived[s] < line.diagrams.size()) layout = console_layout(line, derived[s], &files);
        if (layout.tracks.empty()) {
            ++files.stations_without;
            layout.station = in.stations[s].name;
            layout.finish();
        }
        layouts.emplace_back(file, diagram::write_layout(layout));
        main += "    { name: " + core::json5::quote(in.stations[s].name) + ", km: " + core::json5::number(static_cast<double>(in.stations[s].at_mm) / 1e6) +
                ", layout: " + core::json5::quote(file);
        // The edges on the diagram, for the routes' bands: an edge and its points, to a hundredth of the grid.
        if (derived[s] < line.diagrams.size()) {
            main += ",\n      shapes: [";
            char number[32];
            for (const auto& [edge, points] : console_shapes(line, derived[s])) {
                main += "[" + std::to_string(edge);
                for (const auto& p : points) {
                    std::snprintf(number, sizeof number, ",%.2f,%.2f", static_cast<double>(p.x), static_cast<double>(p.y));
                    main += number;
                }
                main += "],";
            }
            main += "]";
        }
        main += " },\n";
    }
    main += "  ],\n}\n";
    files.texts.emplace_back(files.main, std::move(main));
    files.texts.emplace_back("infrastructure.json5", core::json5::write(infrastructure_value(in, search)));
    for (auto& l : layouts) files.texts.push_back(std::move(l));
    return files;
}

namespace {

diagram::Slice station_slice(const RouteLine& line, const std::size_t station) {
    auto slice = diagram::slice(line.track, line.stations.stations[station]);
    if (!slice.edges.empty()) slice.roads = crossing_roads(line.crossings);
    return slice;
}

std::optional<SignalKind> kind_of(const SignalFunction f) {
    switch (f) {
    case SignalFunction::entry: return SignalKind::entry;
    case SignalFunction::exit: return SignalKind::exit;
    case SignalFunction::route: return SignalKind::route;
    case SignalFunction::shunt: return SignalKind::shunt;
    case SignalFunction::block: return SignalKind::block;
    case SignalFunction::other: break;
    }
    return std::nullopt;
}

SignalFunction function_of(const std::optional<SignalKind> kind) {
    if (!kind) return SignalFunction::other;
    switch (*kind) {
    case SignalKind::entry: return SignalFunction::entry;
    case SignalKind::exit: return SignalFunction::exit;
    case SignalKind::route: return SignalFunction::route;
    case SignalKind::shunt: return SignalFunction::shunt;
    case SignalKind::block: return SignalFunction::block;
    }
    return SignalFunction::other;
}

// What the author says his signals are for, before the stations are found: they end at the entry signals. An edit made
// over another value than is derived now is not taken.
void author_functions(RouteLine& line, const LineExtras& extras) {
    auto& report = line.author;
    auto& signals = line.track.signals;
    report.signals.assign(signals.size(), {});
    std::map<SignalKey, bool> found; // the author's, by whether one of the object's signals takes it
    for (std::size_t i = 0; i < signals.size(); ++i) {
        auto& s = signals[i];
        auto& r = report.signals[i];
        r.derived = kind_of(s.function);
        if (!extras.places) continue;
        for (const auto item : s.items)
            if (const auto it = extras.places->find(item); it != extras.places->end()) {
                r.key = it->second;
                break;
            }
        if (!r.key || !extras.author) continue;
        const auto edit = extras.author->signals.find(*r.key);
        if (edit == extras.author->signals.end()) continue;
        r.edit = edit->second;
        r.conflict = main_function(edit->second.was) != r.derived;
        auto& taken = found[*r.key];
        taken = taken || !r.conflict;
        if (r.conflict) continue;
        const auto set = main_function(edit->second.set);
        s.function = function_of(set);
        if (set != SignalKind::entry) s.wrong_track = false;
    }
    if (extras.author && extras.places)
        for (const auto& [key, edit] : extras.author->signals)
            if (!found.contains(key)) report.signals_gone.push_back(key);
    // A mast with heads for both ways is two signals of one object: the edit is of the one it was made over.
    for (auto& r : report.signals)
        if (r.conflict && found[*r.key]) {
            r.conflict = false;
            r.edit.reset();
        }
}

// Which of his signals are group ones, by his own word.
void author_groups(RouteLine& line, const AuthorEdits& edits, const Infrastructure& in, const RouteBinding& binding, std::vector<GroupSignal>& groups) {
    std::map<std::uint32_t, SignalId> by_item;
    for (std::size_t i = 0; i < binding.signal_items.size(); ++i)
        for (const auto item : binding.signal_items[i]) by_item.emplace(item, static_cast<SignalId>(i));
    for (const auto& [key, edit] : edits.groups) {
        bool taken = false; // a mast with heads for both ways is two signals of one object
        for (std::size_t i = 0; i < line.author.signals.size(); ++i) {
            if (line.author.signals[i].key != key) continue;
            for (const auto item : line.track.signals[i].items)
                if (const auto it = by_item.find(item); it != by_item.end()) {
                    if (edit_group(groups, in, it->second, edit.on, edit.tracks)) taken = true;
                    break;
                }
        }
        if (!taken) line.author.groups_gone.push_back(key);
    }
}

} // namespace

SignalPlaces signal_places(const std::span<const formats::WorldObjectPlacement> objects) {
    SignalPlaces out;
    for (const auto& object : objects)
        for (const auto& unit : object.signal_units) out.emplace(unit.track_item, SignalKey{object.position.tile_x, object.position.tile_z, object.uid});
    return out;
}

std::set<std::pair<std::int32_t, std::int32_t>> signal_tiles(const AuthorEdits& edits) {
    std::set<std::pair<std::int32_t, std::int32_t>> out;
    for (const auto& [key, edit] : edits.signals) out.emplace(key.tile_x, key.tile_z);
    for (const auto& [key, edit] : edits.groups) out.emplace(key.tile_x, key.tile_z);
    return out;
}

RouteLine::Diagram draw_station(const RouteLine& line, const std::size_t station, const std::span<const diagram::Edit> edits,
                                const std::atomic<bool>* cancel) {
    RouteLine::Diagram d;
    try {
        d.slice = station_slice(line, station);
        if (d.slice.edges.empty()) return d;
        // For the ДСП's console: its own spacing (the testers on the first real station:
        // the switches and the signals were pressed into one another).
        auto options = diagram::console_spacing;
        options.cancel = cancel;
        d.built = diagram::build(d.slice, edits, options);
        d.made = true;
    } catch (const std::exception&) {
        d.made = false; // the station still gets its sections and routes, numbered here
    }
    return d;
}

std::vector<RetarderPlace> retarder_places(const simulation::TrackNetwork& network, const Infrastructure& in, const RouteBinding& binding) {
    std::vector<RetarderPlace> places;
    const auto* retarders = network.retarders();
    if (!retarders) return places;
    for (const auto& p : retarders->points()) {
        if (!p.placed) continue;
        const auto spans = binding.pieces.find(p.node);
        if (spans == binding.pieces.end()) continue;
        for (const auto& s : spans->second) {
            if (p.offset < s.from || p.offset > s.to) continue;
            const double share = s.to > s.from ? (p.offset - s.from) / (s.to - s.from) : 0.0;
            const auto length = static_cast<double>(in.edges[s.edge].length_mm);
            const auto* own = retarders->retarder(p.retarder);
            const auto mm = [](const double m) { return static_cast<std::int32_t>(std::lround(m * 1000.0)); };
            places.push_back({.id = p.retarder,
                              .edge = s.edge,
                              .at_mm = static_cast<std::int32_t>(std::lround((s.forward ? share : 1.0 - share) * length)),
                              .reach_mm = mm(p.reach),
                              .full_mm = mm(std::clamp(p.radius, 0.0f, p.reach)),
                              .force = own ? std::max(0.0f, own->max_force) : 0.0f});
            break;
        }
    }
    return places;
}

RouteLineResult build_route_line(const simulation::TrackNetwork& network, const formats::RouteDatabase& database,
                                 const std::span<const diagram::Edit> edits, const RouteBuildOptions& options, const formats::SignalConfig* lamps,
                                 const simulation::Electrification* wire, const std::vector<formats::WorldObjectPlacement>* world,
                                 const float route_limit, const RouteCorrections& corrections, const LineExtras& extras) {
    RouteLineResult result;
    const auto cancelled = [&] {
        result.cancelled = extras.cancel && extras.cancel->load(std::memory_order_relaxed);
        return result.cancelled;
    };
    auto line = std::make_shared<RouteLine>();
    auto t0 = std::chrono::steady_clock::now();
    line->track = route_track(network, database);
    line->correction_notes = mark_trap_switches(line->track, corrections);
    if (lamps && lamps->ok()) {
        add_white_lenses(line->track, network.database(), *lamps);
        mark_block_ends(line->track, network.database(), *lamps);
        mark_yellow_green(line->track, network.database(), *lamps);
    }
    if (extras.author || extras.places) author_functions(*line, extras);
    if (cancelled()) return result;
    line->stations = derive_stations(line->track, network, database);
    for (auto& note : find_trap_switches(line->track, line->stations, corrections)) line->correction_notes.push_back(std::move(note));
    if (wire) line->wire = route_wire(line->track, *wire);
    if (world) line->crossings = route_crossings(network.database(), *world);
    line->derive_ms = since(t0);
    t0 = std::chrono::steady_clock::now();
    line->diagrams.resize(line->stations.stations.size());
    line->reused.assign(line->stations.stations.size(), 0);
    if (cancelled()) return result;
    // The stations' diagrams are independent of one another: laid out on several threads
    // (a big route's consoles took seconds one after another).
    const auto named = extras.author ? stations_named(*extras.author) : std::vector<std::string>{};
    const auto lay_out = [&](const std::size_t i) {
        if (extras.drawn && edits.empty())
            if (const auto was = extras.drawn->find(line->stations.stations[i].key); was != extras.drawn->end() && was->second && was->second->made) {
                auto slice = station_slice(*line, i);
                if (slice == was->second->slice) {
                    line->diagrams[i] = *was->second;
                    line->reused[i] = 1;
                    return;
                }
            }
        if (extras.draw || std::find(named.begin(), named.end(), line->stations.stations[i].name) != named.end()) line->diagrams[i] = draw_station(*line, i, edits, extras.cancel);
    };
    {
        const std::size_t count = line->diagrams.size();
        const std::size_t workers =
            std::min<std::size_t>(count, std::max(1u, std::thread::hardware_concurrency()));
        std::atomic<std::size_t> next{0};
        const auto work = [&] {
            for (std::size_t i = next++; i < count; i = next++) {
                if (extras.cancel && extras.cancel->load(std::memory_order_relaxed)) return;
                lay_out(i);
            }
        };
        std::vector<std::thread> threads;
        for (std::size_t k = 1; k < workers; ++k) threads.emplace_back(work);
        work();
        for (auto& t : threads) t.join();
    }
    line->diagrams_ms = since(t0);
    if (cancelled()) return result;
    t0 = std::chrono::steady_clock::now();
    line->names = route_names(line->stations, line->diagrams, edits);
    auto ways = options;
    ways.semi_automatic = corrections.semi_automatic_block;
    ways.automatic = corrections.automatic_block;
    ways.four_aspect = corrections.four_aspect_block;
    ways.three_aspect = corrections.three_aspect_block;
    if (extras.author && !extras.author->stretches.empty()) ways.author_stretches = &extras.author->stretches;
    auto built = build_route(line->track, line->stations, line->names, ways);
    line->build_ms = since(t0);
    line->report = std::move(built.report);
    if (cancelled()) return result;
    for (const auto& note : line->report.unknown_stretches) line->correction_notes.push_back(note);
    if (!built.ok()) {
        result.error = std::move(built.error);
        result.questions = std::make_shared<const std::vector<Question>>(trackless_stations(line->track, line->stations, nullptr));
        return result;
    }
    if (world && !line->crossings.empty())
        built.infra->set_road_crossings(road_crossings(network, line->crossings, *world, *built.infra, built.binding, route_limit));
    if (extras.author) {
        auto own = author_rules(*extras.author, *built.infra, extras.side_tracks);
        line->author.problems = std::move(own.problems);
        if (!own.rules.empty()) built.infra->set_author(std::move(own.rules));
    }
    if (!corrections.humps.empty()) {
        const auto places = retarder_places(network, *built.infra, built.binding);
        built.infra->set_humps(derive_humps(corrections.humps, *built.infra, places, &line->correction_notes));
    }
    auto groups = corrections.group_signals.empty() ? std::vector<GroupSignal>() : derive_group_signals(corrections.group_signals, *built.infra, &line->correction_notes);
    if (extras.author && !extras.author->groups.empty()) author_groups(*line, *extras.author, *built.infra, built.binding, groups);
    if (!groups.empty()) built.infra->set_groups(std::move(groups));
    line->infra = std::move(built.infra);
    line->binding = std::move(built.binding);
    result.line = std::move(line);
    return result;
}

} // namespace openrts::signalling
