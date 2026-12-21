// Every installed route's track as the track scene (docs/editor.md, stage
// 4, "The converter"): each TDB vector node's sections laid on the pieces
// and alignments made of them (their ends at the objects' connectors, an
// alignment's every section start on its curve), each TDB link a joint,
// and the scene written and read back the same; then the scene built back
// into a track database (part 6): the TDB's numbers kept, every node's
// length and centre line as the TDB's, its links the same, its items where
// they were, and the database's text read back the same. The world
// signals go on the track scene's objects too (stage 5): built back, each
// head's item where the TDB had it, and the signals the game makes of the
// built track (the heads, placed, their nodes, offsets and ways) the same
// as of the TDB.
//
//   openrts_track_scene_test <RTS installation>
//
// OPENRTS_TRACK_BUILD_DEBUG=<route> builds that route only and lists the
// nodes not matched to its TDB and the centre lines off it.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <mutex>
#include <numbers>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include <openrts/assets/world_scene.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/track_database.hpp>
#include <openrts/formats/track_sections.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/formats/signal_config.hpp>
#include <openrts/formats/signal_script.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/track/build.hpp>
#include <openrts/track/convert.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/model.hpp>
#include <openrts/track/placements.hpp>
#include <openrts/track/sections.hpp>

using namespace openrts;
namespace fs = std::filesystem;

namespace {

// OPENRTS_TRACK_BUILD_DEBUG's route ("" unset).
std::string debug_route() {
    std::string out;
#ifdef _WIN32
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, "OPENRTS_TRACK_BUILD_DEBUG") == 0 && value) out = value;
    std::free(value);
#else
    if (const char* value = std::getenv("OPENRTS_TRACK_BUILD_DEBUG")) out = value;
#endif
    return out;
}

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << what << '\n';
    }
}

struct Stats {
    std::vector<double> values;
    void add(const double v) { values.push_back(v); }
    [[nodiscard]] double at(const double fraction) {
        if (values.empty()) return 0.0;
        std::sort(values.begin(), values.end());
        return values[std::min(values.size() - 1, static_cast<std::size_t>(fraction * values.size()))];
    }
};

constexpr double tile_size = 2048.0;

glm::dvec3 route_point(const formats::TrackVectorSection& s) { return {s.tile_x * tile_size + s.x, s.y, s.tile_z * tile_size + s.z}; }

// A node's point `offset` metres along it (its sections as RTS evaluates them).
std::optional<glm::dvec3> node_point(const formats::TrackNode& node, const formats::TrackSectionLibrary& library, double offset) {
    for (const auto& v : node.sections) {
        const auto* d = library.section(v.section);
        if (!d) return std::nullopt;
        if (offset <= d->length || &v == &node.sections.back()) {
            track::FittedSection f;
            f.curved = d->curved && d->radius > 0.0f;
            f.length = d->length;
            f.radius = f.curved ? d->radius : 0.0;
            f.angle = f.curved ? d->angle_degrees * std::numbers::pi / 180.0 : 0.0;
            f.start = route_point(v);
            f.heading = v.heading;
            f.pitch = v.pitch;
            if (d->skewed) {
                // A skewed straight: as RTS bends it.
                const double s = std::clamp(offset, 0.0, static_cast<double>(d->length));
                const double turn = d->angle_degrees * std::numbers::pi / 180.0 * (d->length > 0.0f ? s / d->length : 0.0);
                const double h = v.heading;
                auto p = f.start;
                p.x += std::sin(h) * std::cos(turn) * s + std::cos(h) * std::sin(turn) * s;
                p.z += std::cos(h) * std::cos(turn) * s - std::sin(h) * std::sin(turn) * s;
                p.y -= std::sin(v.pitch) * std::cos(turn) * s;
                return p;
            }
            return track::section_point(f, offset).at;
        }
        offset -= d->length;
    }
    return std::nullopt;
}

double node_length(const formats::TrackNode& node, const formats::TrackSectionLibrary& library) {
    double length = 0.0;
    for (const auto& v : node.sections)
        if (const auto* d = library.section(v.section)) length += d->length;
    return length;
}

// The signals the game makes: each head's item, where it stands, its way.
using HeadPlace = std::tuple<std::uint32_t, std::uint32_t, bool, std::int64_t, bool>; // item, node, placed, offset mm, forward
std::vector<HeadPlace> head_places(const simulation::SignalSystem& system) {
    std::vector<HeadPlace> out;
    for (const auto& h : system.heads()) out.emplace_back(h.track_item, h.node, h.placed, std::llround(h.offset * 1000.0), h.forward);
    std::sort(out.begin(), out.end());
    return out;
}

void signal_checks(const std::string& name, const core::Vfs& vfs, const core::VirtualPath& route, const scene::Scene& scene,
                   const formats::TrackDatabase& tdb, const formats::TrackSectionLibrary& sections, const track::BuiltTrack& built,
                   const formats::TrackSectionLibrary& library, const std::map<track::WorldKey, formats::WorldObjectPlacement>& signals,
                   const track::PieceSource& pieces) {
    const auto config = formats::load_signal_config(vfs, route);
    if (!config.ok()) return;
    auto shared_config = std::make_shared<const formats::SignalConfig>(config);
    auto scripts = std::make_shared<const formats::SignalScriptFile>(formats::load_signal_scripts(vfs, route, config));
    // The TDB's: the world files' signals.
    std::vector<formats::WorldObjectPlacement> world;
    for (const auto& [_, p] : signals)
        if (p.kind == formats::WorldObjectKind::signal) world.push_back(p);
    simulation::TrackNetwork tdb_network(tdb, sections);
    const simulation::SignalSystem from_tdb(tdb_network, shared_config, scripts, world);
    // The built track's: the track scene's placements (numbered as built).
    std::vector<formats::WorldObjectPlacement> placed;
    track::TrackPlacer placer;
    for (const auto& [_, list] : placer.place(scene, pieces).tiles)
        for (const auto& p : list)
            if (p.placement.kind == formats::WorldObjectKind::signal) {
                auto copy = p.placement;
                for (auto& unit : copy.signal_units)
                    if (const auto it = built.item_numbers.find({p.part.object, unit.sub_object}); it != built.item_numbers.end()) unit.track_item = it->second;
                placed.push_back(std::move(copy));
            }
    simulation::TrackNetwork built_network(built.database, library);
    const simulation::SignalSystem from_built(built_network, shared_config, scripts, placed);
    const auto a = head_places(from_tdb), b = head_places(from_built);
    std::size_t same = 0;
    for (std::size_t i = 0; i < (std::min)(a.size(), b.size()); ++i) same += a[i] == b[i];
    if (name == debug_route()) {
        int shown = 0;
        for (std::size_t i = 0; i < (std::min)(a.size(), b.size()) && shown < 12; ++i)
            if (a[i] != b[i]) {
                ++shown;
                const auto& [ia, na, pa, oa, fa] = a[i];
                const auto& [ib, nb, pb, ob, fb] = b[i];
                std::printf("    head: TDB item %u node %u %.3f %s | built item %u node %u %.3f %s\n", ia, na, oa / 1000.0, fa ? "fwd" : "back", ib, nb,
                            ob / 1000.0, fb ? "fwd" : "back");
                for (const auto* o : scene.ordered()) {
                    const auto* signal = o->get<track::TrackSignal>();
                    const auto* at = o->get<track::TrackAttachment>();
                    if (!signal || !at) continue;
                    for (const auto& h : signal->heads)
                        if (h.item == ia) {
                            const auto* t = scene.find(at->track.id);
                            const auto* piece = t ? t->get<track::TrackPiece>() : nullptr;
                            std::printf("      on %s (shape %u) path %u at %.3f%s, head offset %.3f%s\n", t ? t->name.c_str() : "?",
                                        piece && piece->msts_shape ? *piece->msts_shape : 0u, at->path, at->distance, at->reversed ? " reversed" : "",
                                        h.offset, h.backward ? " backward" : "");
                        }
                }
            }
    }
    const auto& st = built.stats;
    std::printf("  %s signals: %zu world, %zu placed by the scene; heads %zu / %zu (unplaced %zu / %zu, without a script %zu / %zu), "
                "%zu the same place; scene items %zu: where they were %zu, new %zu, off the track %zu; dropped %zu\n",
                name.c_str(), world.size(), placed.size(), from_tdb.heads().size(), from_built.heads().size(), from_tdb.stats().unplaced,
                from_built.stats().unplaced, from_tdb.stats().without_script, from_built.stats().without_script, same, st.scene_items,
                st.scene_items_same, st.scene_items_new, st.scene_items_off, st.items_dropped);
    check(placed.size() == world.size(), name + ": every world signal placed from the track scene");
    check(from_built.heads().size() == from_tdb.heads().size(), name + ": the signals' heads as many as the TDB's");
    check(from_built.stats().unplaced <= from_tdb.stats().unplaced, name + ": no head off the track that the TDB had on it");
    check(from_built.stats().without_script == from_tdb.stats().without_script, name + ": the heads without a script the same");
    check(st.scene_items_new == 0 && st.items_dropped == 0, name + ": no signal item new or dropped");
    // The heads' ways (from RTS's links): the link the build works out from
    // a way is RTS's own where the head stands where the TDB has it.
    std::printf("  %s ways: %zu heads left in place with a way, %zu of them the link RTS has, %zu with no link ahead; %zu worked out "
                "(moved), %zu lost\n",
                name.c_str(), st.head_links_kept, st.head_links_kept_same, st.head_links_kept_unreached, st.head_links, st.head_ways_lost);
    if (name == "Kuban_RTS") {
        check(st.head_links_kept > 0 && st.head_links_kept_same == st.head_links_kept, name + ": every way gives back the link RTS has");
        check(same == a.size(), name + ": every head where the TDB has it (node, offset, way)");
        check(st.scene_items_same == st.scene_items, name + ": every scene signal item where the TDB had it");
    }
}

// The scene built back into a track database, against the TDB it came from.
// The speed posts built back from the scene: each world post's items
// what the TDB says, where the TDB has them (within half a metre, their
// world places); the kilometre posts' readings the same.
void speed_post_checks(const std::string& name, const scene::Scene& scene, const formats::TrackDatabase& tdb, const track::BuiltTrack& built) {
    const auto& db = built.database;
    std::size_t items = 0, same_data = 0, near = 0, posts = 0, numbered = 0;
    double worst = 0.0;
    const auto place = [](const formats::TrackItem& i) {
        return glm::dvec2(i.tile_x * formats::route_tile_size + i.x, i.tile_z * formats::route_tile_size + i.z);
    };
    for (const auto* object : scene.ordered()) {
        const auto* post = object->get<track::TrackSpeedPost>();
        if (!post) continue;
        ++posts;
        for (std::uint32_t k = 0; k < post->items.size(); ++k) {
            const auto it = built.item_numbers.find({object->id(), k});
            if (it == built.item_numbers.end()) continue;
            ++numbered;
            const auto id = it->second;
            if (!post->items[k].item || *post->items[k].item != id || id >= tdb.items.size() || id >= db.items.size()) continue;
            ++items;
            const auto& was = tdb.items[id];
            const auto& now = db.items[id];
            same_data += was.speed_post_data == now.speed_post_data;
            const double d = glm::length(place(was) - place(now));
            worst = (std::max)(worst, d);
            near += d < 0.5;
        }
    }
    // The kilometre posts' readings: by number, their places.
    const auto readings = [&](const formats::TrackDatabase& d) {
        std::multiset<std::pair<long long, std::pair<long long, long long>>> out;
        for (const auto& node : d.nodes)
            if (node.kind == formats::TrackNodeKind::vector)
                for (const auto id : node.items)
                    if (id < d.items.size())
                        if (const auto p = formats::speed_post(d.items[id]); p && !p->limit && !p->warning)
                            out.insert({std::llround(p->number * 1000.0f),
                                        {std::llround(place(d.items[id]).x / 2.0), std::llround(place(d.items[id]).y / 2.0)}});
        return out;
    };
    const auto a = readings(tdb), b = readings(db);
    std::printf("  %s speed posts: %zu, items numbered %zu; %zu items with their TDB numbers: values the same %zu, within 0.5 m %zu (worst %.3f m); "
                "kilometre post readings %zu / %zu\n",
                name.c_str(), posts, numbered, items, same_data, near, worst, b.size(), a.size());
    check(same_data == items, name + ": every speed post item says what the TDB says");
    if (name == "Kuban_RTS") {
        check(items > 0 && near == items, name + ": every speed post item where the TDB has it");
        check(a == b, name + ": the kilometre posts read the same");
    }
}

// The platforms, sidings and level crossings built back from the scene:
// each of the TDB's items of those kinds on the same node, as far along it
// (within a centimetre), saying the same (names, flags, the other end);
// each world level crossing placed from the scene as its world file has
// it (its items numbered as built).
void span_checks(const std::string& name, const scene::Scene& scene, const formats::TrackDatabase& tdb, const track::BuiltTrack& built,
                 const std::map<track::WorldKey, formats::WorldObjectPlacement>& signals, const track::PieceSource& pieces) {
    const auto& db = built.database;
    const auto node_of = [](const formats::TrackDatabase& d) {
        std::map<std::uint32_t, std::uint32_t> out;
        for (const auto& node : d.nodes)
            if (node.kind == formats::TrackNodeKind::vector)
                for (const auto id : node.items) out.emplace(id, node.index);
        return out;
    };
    const auto a = node_of(tdb), b = node_of(db);
    std::map<formats::TrackItemKind, std::tuple<std::size_t, std::size_t, std::size_t>> counts; // all, saying the same, there too
    int shown = 0;
    for (const auto& was : tdb.items) {
        if (was.kind != formats::TrackItemKind::platform && was.kind != formats::TrackItemKind::siding && was.kind != formats::TrackItemKind::level_crossing)
            continue;
        auto& [all, same, there] = counts[was.kind];
        ++all;
        if (was.id >= db.items.size()) continue;
        const auto& now = db.items[was.id];
        const auto na = a.find(was.id), nb = b.find(was.id);
        const bool says = now.kind == was.kind && now.name == was.name && now.station == was.station && now.min_wait == was.min_wait
                          && now.passengers == was.passengers && now.item_flags == was.item_flags && now.linked == was.linked
                          && now.data_flags == was.data_flags && (na == a.end()) == (nb == b.end());
        const bool ok = says && (na == a.end() || na->second == nb->second) && std::abs(now.distance - was.distance) < 0.01f && now.has_rdata == was.has_rdata;
        same += says;
        there += ok;
        if (!ok && name == debug_route() && shown++ < 8)
            std::printf("    %s item %u: node %u %.3f flags %08x linked %u | built node %u %.3f flags %08x linked %u\n", formats::to_string(was.kind), was.id,
                        na == a.end() ? 0u : na->second, was.distance, was.item_flags, was.linked, nb == b.end() ? 0u : nb->second, now.distance,
                        now.item_flags, now.linked);
    }
    // The level crossings placed.
    std::size_t world = 0, placed = 0, placed_same = 0;
    for (const auto& [_, p] : signals) world += p.kind == formats::WorldObjectKind::level_crossing;
    track::TrackPlacer placer;
    for (const auto& [_, list] : placer.place(scene, pieces).tiles)
        for (const auto& p : list) {
            if (p.placement.kind != formats::WorldObjectKind::level_crossing) continue;
            ++placed;
            const auto* object = scene.find(p.part.object);
            const auto* link = object ? object->get<scene::MstsLink>() : nullptr;
            const auto it = link ? signals.find({link->tile_x, link->tile_z, link->uid}) : signals.end();
            if (it == signals.end()) continue;
            const auto& w = it->second;
            const auto& q = p.placement;
            const glm::dvec3 at_w{w.position.tile_x * formats::route_tile_size + w.position.x, w.position.y, w.position.tile_z * formats::route_tile_size + w.position.z};
            const glm::dvec3 at_q{q.position.tile_x * formats::route_tile_size + q.position.x, q.position.y, q.position.tile_z * formats::route_tile_size + q.position.z};
            // Its items as built (a shared one renumbered).
            auto rail = q.rail_items;
            for (std::uint32_t k = 0; k < rail.size(); ++k)
                if (const auto n = built.item_numbers.find({p.part.object, k}); n != built.item_numbers.end()) rail[k] = n->second;
            const bool ok = rail == w.rail_items && q.road_items == w.road_items && q.crossing_parameters == w.crossing_parameters
                            && q.crash_probability == w.crash_probability && q.crossing_flags == w.crossing_flags && q.crossing_tracks == w.crossing_tracks
                            && q.crossing_timing == w.crossing_timing && glm::length(at_w - at_q) < 0.01
                            // Its UiD while it stands in its world file's tile (else a new one there).
                            && (q.uid == w.uid || q.position.tile_x != link->tile_x || q.position.tile_z != link->tile_z);
            placed_same += ok;
            if (!ok && name == debug_route() && shown++ < 16)
                std::printf("    crossing %u: items %zu / %zu (%u / %u) road %zu / %zu uid %u / %u %.3f m apart, shape %s / %s\n", w.uid, rail.size(),
                            w.rail_items.size(), rail.empty() ? 0u : rail[0], w.rail_items.empty() ? 0u : w.rail_items[0], q.road_items.size(),
                            w.road_items.size(), q.uid, w.uid, glm::length(at_w - at_q), q.shape_file.string().c_str(), w.shape_file.string().c_str());
        }
    const auto count = [&](const formats::TrackItemKind k) { return counts[k]; };
    const auto [pa, ps, pt] = count(formats::TrackItemKind::platform);
    const auto [sa, ss, st] = count(formats::TrackItemKind::siding);
    const auto [la, ls, lt] = count(formats::TrackItemKind::level_crossing);
    std::printf("  %s spans: platform items %zu, saying the same %zu, where they were %zu; siding items %zu, %zu, %zu; level crossing items %zu, "
                "%zu, %zu; level crossings %zu, placed %zu, as their world files have them %zu\n",
                name.c_str(), pa, ps, pt, sa, ss, st, la, ls, lt, world, placed, placed_same);
    for (const auto& [kind, c] : counts) {
        check(std::get<0>(c) == std::get<1>(c), name + ": every " + formats::to_string(kind) + " item says what the TDB says");
        if (name == "Kuban_RTS") check(std::get<0>(c) == std::get<2>(c), name + ": every " + formats::to_string(kind) + " item where the TDB has it");
    }
    check(placed == world && placed_same == world, name + ": every world level crossing placed from the track scene as it was");
}

void build_checks(const std::string& name, const scene::Scene& scene, const formats::TrackDatabase& tdb, const formats::TrackSectionLibrary& sections,
                  const core::Vfs& vfs, const core::VirtualPath& route, const std::map<track::WorldKey, formats::WorldObjectPlacement>& signals) {
    const auto started = std::chrono::steady_clock::now();
    auto shared = std::make_shared<const formats::TrackSectionLibrary>(sections);
    const auto built = track::build_track({.scene = &scene, .pieces = track::msts_piece_source(shared), .sections = &sections, .original = &tdb});
    check(built.ok(), name + ": built: " + built.error);
    auto library = sections;
    library.merge(formats::parse_track_sections(built.sections_text));
    const auto& db = built.database;
    std::size_t vectors = 0, same_number = 0, same_pins = 0, same_items = 0, lengths_off = 0;
    Stats offsets;
    double worst_length = 0.0;
    std::uint32_t worst_node = 0;
    for (const auto& node : tdb.nodes) {
        if (node.kind != formats::TrackNodeKind::vector || node.index == 0) continue;
        ++vectors;
        const auto* mine = db.node(node.index);
        if (!mine || mine->kind != formats::TrackNodeKind::vector) continue;
        ++same_number;
        const double a = node_length(node, sections), b = node_length(*mine, library);
        if (std::abs(a - b) > 0.01) ++lengths_off;
        if (std::abs(a - b) > worst_length) {
            worst_length = std::abs(a - b);
            worst_node = node.index;
        }
        double node_worst = 0.0, worst_at = 0.0;
        for (double s = 0.0; s <= (std::min)(a, b); s += 5.0) {
            const auto p = node_point(node, sections, s), q = node_point(*mine, library, s);
            if (!p || !q) continue;
            const double d = glm::length(glm::dvec2(p->x - q->x, p->z - q->z));
            offsets.add(d);
            if (d > node_worst) {
                node_worst = d;
                worst_at = s;
            }
        }
        if (node_worst > 0.05 && !debug_route().empty())
            std::printf("    node %u: centre line %.3f m off at %.1f of %.1f m\n", node.index, node_worst, worst_at, a);
        bool pins = node.pins.size() == mine->pins.size();
        for (std::size_t i = 0; pins && i < node.pins.size(); ++i) pins = node.pins[i].node == mine->pins[i].node && node.pins[i].direction == mine->pins[i].direction;
        same_pins += pins;
        same_items += node.items == mine->items;
    }
    if (!debug_route().empty() && name == debug_route()) {
        const auto runs_of = [&](const formats::TrackNode& n) {
            std::string out;
            std::uint32_t last = 0;
            for (const auto& v : n.sections)
                if (v.world_uid != last) {
                    out += " " + std::to_string(v.world_uid) + "/" + std::to_string(v.shape);
                    last = v.world_uid;
                }
            return out;
        };
        const auto pins_of = [&](const formats::TrackDatabase& d, const formats::TrackNode& n) {
            std::string out;
            for (const auto& p : n.pins) {
                const auto* o = d.node(p.node);
                out += " " + std::to_string(p.node) + (o ? (o->kind == formats::TrackNodeKind::end ? "e" : o->kind == formats::TrackNodeKind::junction ? "j" : "v") : "?")
                       + std::to_string(p.direction);
            }
            return out;
        };
        int shown = 0;
        for (const auto& node : tdb.nodes) {
            if (node.kind != formats::TrackNodeKind::vector || node.index == 0) continue;
            const auto* mine = db.node(node.index);
            const bool matched = mine && mine->kind == formats::TrackNodeKind::vector;
            const double a = node_length(node, sections), b = matched ? node_length(*mine, library) : 0.0;
            if (matched && std::abs(a - b) < 0.01) continue;
            if (++shown > 12) break;
            std::printf("TDB %u len %.3f runs%s pins%s\n", node.index, a, runs_of(node).c_str(), pins_of(tdb, node).c_str());
            if (matched) std::printf("   built %u len %.3f runs%s pins%s\n", node.index, b, runs_of(*mine).c_str(), pins_of(db, *mine).c_str());
            const auto first = node.sections.empty() ? 0u : node.sections.front().world_uid;
            for (const auto& m : db.nodes)
                if (m.kind == formats::TrackNodeKind::vector && m.index != node.index)
                    for (const auto& v : m.sections)
                        if (v.world_uid == first) {
                            std::printf("   has it: built %u len %.3f runs%s pins%s\n", m.index, node_length(m, library), runs_of(m).c_str(), pins_of(db, m).c_str());
                            break;
                        }
        }
    }
    signal_checks(name, vfs, route, scene, tdb, sections, built, library, signals, track::msts_piece_source(shared));
    speed_post_checks(name, scene, tdb, built);
    span_checks(name, scene, tdb, built, signals, track::msts_piece_source(shared));
    const auto text = formats::write_track_database(db);
    const auto back = formats::parse_track_database(text);
    check(back.ok() && formats::write_track_database(back) == text, name + ": the built database's text read back the same");
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    const auto& st = built.stats;
    std::printf("  %s built: %zu vector nodes (TDB %zu: %zu kept their numbers, %zu the same links, %zu the same items, %zu lengths over 1 cm off, "
                "worst %.4f m node %u), %zu junctions, %zu ends, %zu sections (%zu own), centre lines median %.4f p99 %.4f max %.3f m, "
                "numbers %zu kept %zu original %zu new; %zu nodes with the TDB's sections; items %zu: kept %zu, moved %zu, lost %zu; arcs off %.5f m; "
                "%zu issues; %.1f s\n",
                name.c_str(), st.vector_nodes, vectors, same_number, same_pins, same_items, lengths_off, worst_length, worst_node, st.junctions, st.ends,
                st.sections, st.own_sections, offsets.at(0.5), offsets.at(0.99), offsets.at(1.0), st.numbers_kept, st.numbers_original,
                st.numbers_new, st.geometry_kept, st.items, st.items_kept, st.items_moved, st.items_lost, st.fit_deviation, built.issues.size(), seconds);
    if (name == "Kuban_RTS") {
        check(same_number * 100 >= vectors * 99, name + ": the TDB's vector nodes keep their numbers (99 %)");
        check(offsets.at(0.5) < 0.005, name + ": the centre lines as the TDB's (median within 5 mm)");
        check(st.items_kept * 100 >= st.items * 95, name + ": the items stay where they were (95 %)");
        // Nothing moved: the TDB itself, written as openRTS writes one.
        {
            const auto original = formats::write_track_database(tdb);
            if (original != text) {
                std::size_t at = 0;
                while (at < text.size() && at < original.size() && text[at] == original[at]) ++at;
                const auto from = text.rfind('\n', at);
                const auto line = [&](const std::string& t) { return t.substr(from == std::string::npos ? 0 : from + 1, 200); };
                std::printf("    against the TDB: first change at %zu:\n      %s\n      %s\n", at, line(original).c_str(), line(text).c_str());
            }
            check(original == text, name + ": nothing moved, the database is the TDB");
        }
        // Built again with the numbers just given: the same database.
        const auto again = track::build_track(
            {.scene = &scene, .pieces = track::msts_piece_source(shared), .sections = &sections, .original = &tdb, .ids = built.ids});
        const auto again_text = formats::write_track_database(again.database);
        if (again_text != text) {
            std::size_t at = 0;
            while (at < text.size() && at < again_text.size() && text[at] == again_text[at]) ++at;
            const auto from = text.rfind('\n', at);
            const auto line = [&](const std::string& t) { return t.substr(from == std::string::npos ? 0 : from + 1, 160); };
            std::printf("    built again: first change at %zu:\n      %s\n      %s\n", at, line(text).c_str(), line(again_text).c_str());
        }
        if (again.ids != built.ids) std::printf("    built again: the numbers changed (%zu, %zu)\n", built.ids.nodes.size(), again.ids.nodes.size());
        check(again_text == text && again.ids == built.ids, name + ": built again the same");
    }
}

void route_checks(const fs::path& root, const std::string& name, const bool round_trip) {
    const auto started = std::chrono::steady_clock::now();
    core::Vfs vfs;
    vfs.mount_directory(root);
    vfs.build_index();
    const auto route = *core::VirtualPath::parse("ROUTES/" + name);
    const auto tdb = formats::load_track_database(vfs, route);
    if (!tdb.ok()) return;
    const auto sections = formats::load_track_sections(vfs, route);
    if (!sections.ok()) return;

    std::map<track::WorldKey, formats::WorldObjectPlacement> objects, signals;
    {
        std::error_code ec;
        std::vector<fs::path> worlds;
        for (const auto& w : fs::directory_iterator(root / "ROUTES" / name / "WORLD", ec))
            if (formats::parse_world_file_name(w.path().filename().string())) worlds.push_back(w.path());
        std::atomic<std::size_t> next{0};
        std::mutex mutex;
        const auto work = [&] {
            for (;;) {
                const auto i = next.fetch_add(1);
                if (i >= worlds.size()) return;
                const auto world = formats::load_world_tile(worlds[i]);
                if (!world.ok()) continue;
                const std::lock_guard lock(mutex);
                for (const auto& o : world.objects) {
                    if (o.kind == formats::WorldObjectKind::track || o.kind == formats::WorldObjectKind::dynamic_track)
                        objects.emplace(track::WorldKey{world.tile_x, world.tile_z, o.uid}, o);
                    else if (o.kind == formats::WorldObjectKind::signal || o.kind == formats::WorldObjectKind::speed_post
                             || o.kind == formats::WorldObjectKind::level_crossing)
                        signals.emplace(track::WorldKey{world.tile_x, world.tile_z, o.uid}, o);
                }
            }
        };
        std::vector<std::jthread> pool;
        for (unsigned t = 1; t < (std::max)(1u, std::thread::hardware_concurrency()); ++t) pool.emplace_back(work);
        work();
    }

    const auto converted = track::track_scene_from_msts(tdb, sections, objects, signals);
    std::printf("  %s: %zu signals made, %zu heads on the track, %zu kept as the TDB has them, %zu given a way, RTS's links not to a "
                "switch ahead %zu\n",
                name.c_str(), converted.signals, converted.signal_heads, converted.signal_heads_kept, converted.signal_ways,
                converted.signal_links_not_ahead);
    const auto world_count = [&](const formats::WorldObjectKind kind) {
        return static_cast<std::size_t>(std::count_if(signals.begin(), signals.end(), [&](const auto& s) { return s.second.kind == kind; }));
    };
    check(converted.signals == world_count(formats::WorldObjectKind::signal), name + ": every world signal made");
    std::printf("  %s: %zu speed posts made, %zu items on the track, %zu kept as the TDB has them, %zu with values of their own\n", name.c_str(),
                converted.speed_posts, converted.speed_post_items, converted.speed_post_items_kept, converted.speed_post_items_own);
    check(converted.speed_posts == world_count(formats::WorldObjectKind::speed_post), name + ": every world speed post made");
    std::printf("  %s: %zu platforms, %zu sidings made (%zu kept as the TDB has them); %zu level crossings made, %zu items on the track, %zu kept\n",
                name.c_str(), converted.platforms, converted.sidings, converted.spans_kept, converted.crossings, converted.crossing_items,
                converted.crossing_items_kept);
    check(converted.crossings == world_count(formats::WorldObjectKind::level_crossing), name + ": every world level crossing made");
    const auto& scene = *converted.scene;
    check(converted.pieces + converted.alignments > 0, name + ": track made");

    // Each object by its world key; alignments by the node and section they start at.
    std::map<track::WorldKey, const scene::Object*> by_key;
    std::vector<const scene::Object*> alignments;
    for (const auto* o : scene.ordered()) {
        if (const auto* link = o->get<scene::MstsLink>(); link && o->get<track::TrackPiece>())
            by_key[{link->tile_x, link->tile_z, link->uid}] = o;
        if (o->get<track::TrackAlignment>()) alignments.push_back(o);
    }
    // Alignments: made of TDB sections, no issues of their own.
    std::multimap<std::tuple<double, double, double>, const scene::Object*> alignment_at;
    for (const auto* o : alignments) {
        const auto* a = o->get<track::TrackAlignment>();
        const auto& p = o->transform().position;
        alignment_at.emplace(std::tuple{p.x, p.y, p.z}, o);
        const track::AlignmentShape shape(*a);
        if (!shape.plan.issues.empty()) {
            std::string kinds;
            for (const auto& issue : shape.plan.issues)
                kinds += " " + std::to_string(static_cast<int>(issue.kind)) + "@" + std::to_string(issue.point) + "/"
                         + std::to_string(a->points.size());
            check(false, name + ": " + o->name + ": an alignment of TDB sections has no issues:" + kinds);
        }
    }
    // Each run of sections of one object: an alignment starting at it, each
    // section start on its curve; else its piece, the run's ends at its
    // connectors.
    std::map<std::uint32_t, track::TrackPieceDefinition> definitions;
    Stats piece_ends, alignment_points;
    std::size_t runs = 0, end_nodes = 0;
    for (const auto& node : tdb.nodes) {
        if (node.kind == formats::TrackNodeKind::end) ++end_nodes;
        if (node.kind != formats::TrackNodeKind::vector) continue;
        for (std::size_t i = 0; i < node.sections.size();) {
            const auto& s = node.sections[i];
            const track::WorldKey key{s.world_tile_x, s.world_tile_z, s.world_uid};
            std::size_t j = i + 1;
            while (j < node.sections.size()
                   && track::WorldKey{node.sections[j].world_tile_x, node.sections[j].world_tile_z, node.sections[j].world_uid} == key)
                ++j;
            ++runs;
            const auto start = route_point(s);
            // The alignments starting here (a missing switch's branches
            // start together): the one the sections lie on.
            double best_alignment = 1e30;
            const auto range = alignment_at.equal_range({start.x, start.y, start.z});
            for (auto it = range.first; it != range.second; ++it) {
                const auto* o = it->second;
                const track::AlignmentShape shape(*o->get<track::TrackAlignment>());
                double chainage = 0.0, worst = 0.0;
                for (std::size_t k = i; k < j; ++k) {
                    const auto* d = sections.section(node.sections[k].section);
                    if (!d) continue;
                    const auto pose = track::alignment_pose(shape, o->transform(), chainage);
                    worst = (std::max)(worst, glm::length(pose.position - route_point(node.sections[k])));
                    chainage += d->curved && d->radius > 0.0f ? std::abs(d->angle_degrees) * std::numbers::pi / 180.0 * d->radius
                                                              : d->length;
                }
                best_alignment = (std::min)(best_alignment, worst);
            }
            double best_piece = 1e30;
            if (const auto it = by_key.find(key); it != by_key.end()) {
                const auto* piece = it->second->get<track::TrackPiece>();
                auto [d, made] = definitions.try_emplace(*piece->msts_shape);
                if (made) {
                    std::string error;
                    d->second = track::piece_from_msts(*sections.shape(*piece->msts_shape), sections, error);
                }
                for (const auto& c : track::piece_connectors(d->second, it->second->transform()))
                    best_piece = (std::min)(best_piece, glm::length(c.position - start));
            }
            if (best_alignment < best_piece) {
                alignment_points.add(best_alignment);
                if (best_alignment > 0.01)
                    std::printf("    %s: node %u: its sections up to %.3f m off their alignment\n", name.c_str(), node.index, best_alignment);
            } else if (best_piece < 1e30) {
                piece_ends.add(best_piece);
            } else {
                check(false, name + ": node " + std::to_string(node.index) + ": a run made nothing");
            }
            i = j;
        }
    }

    std::size_t taken = 0, missing = 0, unknown = 0, off = 0, apart = 0;
    for (const auto& issue : converted.issues) {
        taken += issue.kind == track::ConversionIssueKind::joint_taken;
        missing += issue.kind == track::ConversionIssueKind::missing_object;
        unknown += issue.kind == track::ConversionIssueKind::unknown_shape;
        off += issue.kind == track::ConversionIssueKind::off_object;
        apart += issue.kind == track::ConversionIssueKind::joint_apart;
    }
    const double piece_median = piece_ends.at(0.5), piece_p99 = piece_ends.at(0.99);
    const double align_median = alignment_points.at(0.5), align_p99 = alignment_points.at(0.99);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    std::printf("  %s: %zu pieces, %zu alignments, %zu joints, %zu free ends (%zu end nodes), %zu objects not in the TDB; "
                "runs %zu; piece ends median %.4f p99 %.4f max %.3f m; alignment points median %.5f p99 %.4f max %.3f m; "
                "joint gaps median %.4f max %.3f m; taken %zu, missing %zu, unknown shapes %zu, off objects %zu, apart %zu; %.1f s\n",
                name.c_str(), converted.pieces, converted.alignments, converted.joints, converted.free_ends, end_nodes,
                converted.unused_objects, runs, piece_median, piece_p99, piece_ends.at(1.0), align_median, align_p99,
                alignment_points.at(1.0), converted.gap_median, converted.gap_max, taken, missing, unknown, off, apart, seconds);
    check(piece_median < 0.01, name + ": pieces' connectors at the TDB's section ends (median within 1 cm)");
    check(alignment_points.values.empty() || align_median < 0.001, name + ": alignments through the TDB's sections (median within 1 mm)");
    check(converted.joints > 0, name + ": joints made");
    check(converted.free_ends >= end_nodes || converted.free_ends > 0, name + ": free ends at least the end nodes");

    build_checks(name, scene, tdb, sections, vfs, route, signals);

    if (round_trip) {
        const auto text = scene::save_scene(scene);
        const auto loaded = scene::load_scene(text, assets::world_registry());
        check(loaded.ok() && scene::save_scene(*loaded.scene) == text, name + ": the track scene read back the same");
    }
}

} // namespace

int main(const int argc, char** argv) {
    if (argc < 2) {
        std::cout << "track scene: no installation given, nothing checked\n";
        return 0;
    }
    const fs::path root = argv[1];
    std::error_code ec;
    std::size_t routes = 0;
    for (const auto& entry : fs::directory_iterator(root / "ROUTES", ec)) {
        if (!entry.is_directory(ec)) continue;
        const auto name = entry.path().filename().string();
        bool has_tdb = false;
        for (const auto& f : fs::directory_iterator(entry.path(), ec)) {
            auto extension = f.path().extension().string();
            for (auto& c : extension) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            has_tdb = has_tdb || extension == ".tdb";
        }
        if (!has_tdb || !fs::is_directory(entry.path() / "WORLD", ec)) continue;
        ++routes;
        if (const auto only = debug_route(); !only.empty() && name != only) continue;
        route_checks(root, name, name == "Kuban_RTS");
    }
    check(routes > 0, "installed routes found");
    std::cout << (failures ? "FAILED" : "track scene: all checks passed") << '\n';
    return failures ? 1 : 0;
}
