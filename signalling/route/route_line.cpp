// A real route as a line for the interlocking (include/openrts/signalling/route_line.hpp).

#include <openrts/signalling/route_line.hpp>

#include <openrts/formats/route_database.hpp>
#include <openrts/formats/signal_config.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/track_network.hpp>

#include <openrts/core/json5.hpp>
#include <openrts/signalling/canonical.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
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
    // The builder's name of a section: the interlocking's names of its track, by the metres under each.
    std::map<std::string, std::map<std::string, double>> renamed;
    std::vector<diagram::TrackPiece> tracks;
    for (std::size_t k = 0; k < built.layout.tracks.size(); ++k) {
        const auto& piece = built.layout.tracks[k];
        const auto* src = k < source.pieces.size() && source.pieces[k].edge != diagram::no_edge ? &source.pieces[k] : nullptr;
        const auto spans = src ? line.binding.pieces.find(src->tdb) : line.binding.pieces.end();
        struct Part {
            double t0 = 0.0, t1 = 0.0; // along the piece, a to b
            std::string section;
        };
        std::vector<Part> parts;
        if (src && spans != line.binding.pieces.end() && std::abs(src->to - src->from) > 1e-6) {
            const double lo = std::min(src->from, src->to), hi = std::max(src->from, src->to);
            for (const auto& span : spans->second) {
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
    for (auto& l : out.track_labels) follow(l, false);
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
        const auto spans = line.binding.pieces.find(src.tdb);
        if (spans == line.binding.pieces.end()) continue;
        const double lo = std::min(src.from, src.to), hi = std::max(src.from, src.to);
        const auto at = [&](const double offset) {
            const float t = static_cast<float>((offset - src.from) / (src.to - src.from));
            return diagram::Point{piece.a.x + (piece.b.x - piece.a.x) * t, piece.a.y + (piece.b.y - piece.a.y) * t};
        };
        for (const auto& span : spans->second) {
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

RouteLineResult build_route_line(const simulation::TrackNetwork& network, const formats::RouteDatabase& database,
                                 const std::span<const diagram::Edit> edits, const RouteBuildOptions& options, const formats::SignalConfig* lamps,
                                 const simulation::Electrification* wire) {
    RouteLineResult result;
    auto line = std::make_shared<RouteLine>();
    auto t0 = std::chrono::steady_clock::now();
    line->track = route_track(network, database);
    if (lamps && lamps->ok()) add_white_lenses(line->track, network.database(), *lamps);
    line->stations = derive_stations(line->track, network, database);
    if (wire) line->wire = route_wire(line->track, *wire);
    line->derive_ms = since(t0);
    t0 = std::chrono::steady_clock::now();
    line->diagrams.resize(line->stations.stations.size());
    // The stations' diagrams are independent of one another: laid out on several threads
    // (a big route's consoles took seconds one after another).
    const auto lay_out = [&](const std::size_t i) {
        auto& d = line->diagrams[i];
        try {
            d.slice = diagram::slice(line->track, line->stations.stations[i]);
            if (d.slice.edges.empty()) return;
            // For the ДСП's console: its own spacing (the testers on the first real station:
            // the switches and the signals were pressed into one another).
            d.built = diagram::build(d.slice, edits, diagram::console_spacing);
            d.made = true;
        } catch (const std::exception&) {
            d.made = false; // the station still gets its sections and routes, numbered here
        }
    };
    {
        const std::size_t count = line->diagrams.size();
        const std::size_t workers =
            std::min<std::size_t>(count, std::max(1u, std::thread::hardware_concurrency()));
        std::atomic<std::size_t> next{0};
        const auto work = [&] {
            for (std::size_t i = next++; i < count; i = next++) lay_out(i);
        };
        std::vector<std::thread> threads;
        for (std::size_t k = 1; k < workers; ++k) threads.emplace_back(work);
        work();
        for (auto& t : threads) t.join();
    }
    line->diagrams_ms = since(t0);
    t0 = std::chrono::steady_clock::now();
    line->names = route_names(line->stations, line->diagrams, edits);
    auto built = build_route(line->track, line->stations, line->names, options);
    line->build_ms = since(t0);
    line->report = std::move(built.report);
    if (!built.ok()) {
        result.error = std::move(built.error);
        return result;
    }
    line->infra = std::move(built.infra);
    line->binding = std::move(built.binding);
    result.line = std::move(line);
    return result;
}

} // namespace openrts::signalling
