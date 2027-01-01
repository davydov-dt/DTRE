// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/convert.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <set>
#include <span>

#include <glm/gtc/quaternion.hpp>

#include <openrts/scene/components.hpp>
#include <openrts/track/attach.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/model.hpp>
#include <openrts/track/piece.hpp>

namespace openrts::track {

namespace {

constexpr double tile_size = 2048.0;
constexpr double degrees = std::numbers::pi / 180.0;
constexpr std::size_t none = static_cast<std::size_t>(-1);
// Farther than this from an object's connectors, the TDB's sections are
// not its paths; two ends farther apart are not joined.
constexpr double off_limit = 0.5;

std::string utf8(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

struct SectionPoint {
    glm::dvec3 position{0.0};
    double heading = 0.0;
};

SectionPoint section_start(const formats::TrackVectorSection& p) {
    return {{p.tile_x * tile_size + p.x, p.y, p.tile_z * tile_size + p.z}, p.heading};
}

Element element_of(const formats::TrackSectionDefinition& d) {
    if (d.curved && d.radius > 0.0f) return Element::arc(d.radius, d.angle_degrees * degrees);
    auto e = Element::straight(d.length);
    if (d.skewed) e.skew = d.angle_degrees * degrees;
    return e;
}

// A section's end as RTS has it (simulation/track_geometry.cpp): the plan
// along its curve, the height by the start pitch along the chord.
SectionPoint section_end(const formats::TrackVectorSection& p, const formats::TrackSectionDefinition& d) {
    const auto s = section_start(p);
    const auto e = element_of(d);
    const PlanPose start{{s.position.x, s.position.z}, p.heading};
    const auto end = advance(start, e, e.length);
    const double forward = glm::dot(end.position - start.position, ahead(p.heading));
    return {{end.position.x, s.position.y - std::sin(p.pitch) * forward, end.position.y}, end.heading};
}

// Sections of one world object one after another along a vector node.
struct Run {
    std::uint32_t node = 0;
    std::size_t first = 0, count = 0;
    WorldKey key{};
    SectionPoint start, end;
};

// An object made, and its connectors in the route.
struct Made {
    scene::Object* object = nullptr;
    bool piece = false;
    std::vector<Connector> connectors;
};

// A connector of a made object.
struct End {
    std::size_t made = none;
    std::uint32_t connector = 0;
};

// An alignment through sections (see convert.hpp).
void make_alignment(scene::Object& object, const std::span<const formats::TrackVectorSection> run,
                    const formats::TrackSectionLibrary& sections) {
    auto& alignment = object.add<TrackAlignment>();
    const auto origin = section_start(run.front()).position;
    object.transform().position = origin;
    alignment.points.push_back({});
    alignment.profile.push_back({});
    double chainage = 0.0;
    // The plan chained from the first section's start (its intersection
    // points agree with each other to the micrometre; the TDB's own section
    // starts are within its rounding of it), the heights each section's.
    PlanPose at{glm::dvec2(0.0), run.front().heading};
    for (const auto& section : run) {
        const auto* d = sections.section(section.section);
        if (!d) continue;
        const auto e = element_of(*d);
        if (e.kind == ElementKind::arc && e.length > 1e-9) {
            const double radius = d->radius;
            const double angle = d->angle_degrees * degrees;
            const int parts = (std::max)(1, static_cast<int>(std::ceil(std::abs(angle) / (0.5 * std::numbers::pi) - 1e-9)));
            const double part = angle / parts;
            const double tangent = radius * std::tan(0.5 * std::abs(part));
            for (int i = 0; i < parts; ++i) {
                alignment.points.push_back({at.position + tangent * ahead(at.heading), radius});
                at = advance(at, Element::arc(radius, part), radius * std::abs(part));
            }
        } else {
            at = advance(at, e, e.length);
        }
        chainage += e.length;
        alignment.profile.push_back({chainage, section_end(section, *d).position.y - origin.y, 0.0});
    }
    alignment.points.push_back({at.position});
}

} // namespace

void place(scene::Transform& transform, const formats::WorldObjectPlacement& p) {
    transform.position = {p.position.tile_x * tile_size + p.position.x, p.position.y, p.position.tile_z * tile_size + p.position.z};
    transform.rotation = glm::quat(p.rotation[3], -p.rotation[0], -p.rotation[1], -p.rotation[2]);
    transform.scale = {p.scale[0], p.scale[1], p.scale[2]};
}

TrackConversion track_scene_from_msts(const formats::TrackDatabase& tdb, const formats::TrackSectionLibrary& sections,
                                      const std::map<WorldKey, formats::WorldObjectPlacement>& objects,
                                      const std::map<WorldKey, formats::WorldObjectPlacement>& signals,
                                      const std::map<std::uint32_t, SignalUnit>& units) {
    TrackConversion result;
    result.scene = std::make_unique<scene::Scene>();
    auto& scene = *result.scene;

    // The vector nodes' runs.
    std::vector<Run> runs;
    std::vector<std::pair<std::size_t, std::size_t>> node_runs(tdb.nodes.size(), {0, 0}); // first, count
    for (const auto& node : tdb.nodes) {
        if (node.kind != formats::TrackNodeKind::vector || node.sections.empty()) continue;
        node_runs[node.index].first = runs.size();
        for (std::size_t i = 0; i < node.sections.size();) {
            const auto& s = node.sections[i];
            const WorldKey key{s.world_tile_x, s.world_tile_z, s.world_uid};
            std::size_t j = i + 1;
            while (j < node.sections.size() && WorldKey{node.sections[j].world_tile_x, node.sections[j].world_tile_z,
                                                        node.sections[j].world_uid} == key)
                ++j;
            Run run{node.index, i, j - i, key, section_start(s), section_start(node.sections[j - 1])};
            if (const auto* d = sections.section(node.sections[j - 1].section)) run.end = section_end(node.sections[j - 1], *d);
            runs.push_back(run);
            i = j;
        }
        node_runs[node.index].second = runs.size() - node_runs[node.index].first;
    }

    std::vector<Made> made;
    std::map<WorldKey, std::size_t> piece_of;
    std::set<WorldKey> referred;
    std::map<std::uint32_t, std::optional<TrackPieceDefinition>> definitions;
    const auto definition = [&](const std::uint32_t shape) -> const TrackPieceDefinition* {
        auto [it, inserted] = definitions.try_emplace(shape);
        if (inserted) {
            if (const auto* s = sections.shape(shape)) {
                std::string error;
                auto piece = piece_from_msts(*s, sections, error);
                if (error.empty()) it->second = std::move(piece);
            }
        }
        return it->second ? &*it->second : nullptr;
    };
    // A TrackObj's piece, made once (none: not a TrackObj, or its shape unknown).
    const auto piece = [&](const WorldKey& key, const std::uint32_t shape, const std::uint32_t node) -> std::size_t {
        referred.insert(key);
        if (const auto it = piece_of.find(key); it != piece_of.end()) return it->second;
        const auto object = objects.find(key);
        if (object == objects.end() || object->second.kind != formats::WorldObjectKind::track) {
            piece_of.emplace(key, none);
            return none;
        }
        const auto* d = definition(shape);
        if (!d) {
            result.issues.push_back({ConversionIssueKind::unknown_shape, node, key, shape});
            piece_of.emplace(key, none);
            return none;
        }
        const auto& p = object->second;
        std::string name = utf8(p.shape_file.filename());
        auto& o = scene.create((name.empty() ? std::string("TrackObj") : name) + " #" + std::to_string(p.uid));
        place(o.transform(), p);
        auto& link = o.add<scene::MstsLink>();
        link.tile_x = std::get<0>(key);
        link.tile_z = std::get<1>(key);
        link.uid = std::get<2>(key);
        if (!p.shape_file.empty()) o.add<scene::Model>().file.path = utf8(p.shape_file);
        auto& component = o.add<TrackPiece>();
        component.msts_shape = shape;
        component.joints.resize(d->connectors.size());
        made.push_back({&o, true, piece_connectors(*d, o.transform())});
        ++result.pieces;
        piece_of.emplace(key, made.size() - 1);
        return made.size() - 1;
    };

    // Each run's object: a piece, else an alignment of its own.
    std::vector<std::size_t> run_made(runs.size(), none);
    std::vector<bool> run_alignment(runs.size(), false);
    std::set<WorldKey> dyntracks_made;
    for (std::size_t r = 0; r < runs.size(); ++r) {
        const auto& run = runs[r];
        const auto& node = *tdb.node(run.node);
        const auto& first = node.sections[run.first];
        const auto object = objects.find(run.key);
        referred.insert(run.key);
        // Why an alignment is made (none: a Dyntrack's, as it should be).
        struct Note {
            ConversionNoteKind kind;
            std::uint32_t shape;
            double distance;
        };
        std::optional<Note> note;
        const auto noted = [&](const ConversionNoteKind kind, const std::uint32_t shape, const double distance) {
            note = Note{kind, shape, distance};
        };
        if (object != objects.end() && object->second.kind == formats::WorldObjectKind::track) {
            // The piece when the run's ends are at its connectors.
            if (const auto* d = definition(first.shape)) {
                scene::Transform placed;
                place(placed, object->second);
                const auto connectors = piece_connectors(*d, placed);
                double off = 0.0;
                for (const auto* p : {&run.start.position, &run.end.position}) {
                    double best = std::numeric_limits<double>::max();
                    for (const auto& c : connectors) best = (std::min)(best, glm::length(c.position - *p));
                    off = (std::max)(off, best);
                }
                if (off <= off_limit) {
                    run_made[r] = piece(run.key, first.shape, run.node);
                    if (run_made[r] != none) continue;
                } else {
                    result.issues.push_back({ConversionIssueKind::off_object, run.node, run.key, 0, off});
                    noted(ConversionNoteKind::off_object, 0, off);
                }
            } else {
                result.issues.push_back({ConversionIssueKind::unknown_shape, run.node, run.key, first.shape});
                noted(ConversionNoteKind::unknown_shape, first.shape, 0.0);
            }
        } else if (object == objects.end()) {
            result.issues.push_back({ConversionIssueKind::missing_object, run.node, run.key, 0});
            noted(ConversionNoteKind::missing_object, 0, 0.0);
        }
        const bool dyntrack = object != objects.end() && object->second.kind == formats::WorldObjectKind::dynamic_track;
        std::string name = dyntrack ? "Dyntrack #" + std::to_string(std::get<2>(run.key))
                                    : "TDB " + std::to_string(run.node) + " #" + std::to_string(std::get<2>(run.key));
        auto& o = scene.create(name);
        make_alignment(o, std::span(node.sections).subspan(run.first, run.count), sections);
        if (note) {
            auto& n = o.add<TrackConversionNote>();
            n.kind = note->kind;
            n.tdb_node = run.node;
            n.uid = std::get<2>(run.key);
            n.shape = note->shape;
            n.distance = note->distance;
        }
        if (dyntrack && dyntracks_made.insert(run.key).second) {
            auto& link = o.add<scene::MstsLink>();
            link.tile_x = std::get<0>(run.key);
            link.tile_z = std::get<1>(run.key);
            link.uid = std::get<2>(run.key);
        }
        const AlignmentShape shape(*o.get<TrackAlignment>());
        const auto ends = alignment_connectors(shape, o.transform());
        made.push_back({&o, false, {ends[0], ends[1]}});
        run_made[r] = made.size() - 1;
        run_alignment[r] = true;
        ++result.alignments;
    }

    const auto nearest = [&](const std::size_t m, const glm::dvec3& at) -> End {
        End end{m, 0};
        double best = std::numeric_limits<double>::max();
        for (std::uint32_t c = 0; c < made[m].connectors.size(); ++c) {
            const double d = glm::length(made[m].connectors[c].position - at);
            if (d < best) {
                best = d;
                end.connector = c;
            }
        }
        return end;
    };
    // A run's end (0 its start, 1 its end) as a connector.
    const auto run_end = [&](const std::size_t r, const int side) -> End {
        if (run_made[r] == none) return {};
        if (run_alignment[r]) return {run_made[r], static_cast<std::uint32_t>(side)};
        return nearest(run_made[r], side == 0 ? runs[r].start.position : runs[r].end.position);
    };
    const auto joint = [&](const End& e) -> TrackJoint& {
        auto& m = made[e.made];
        if (m.piece) return m.object->get<TrackPiece>()->joints[e.connector];
        auto* a = m.object->get<TrackAlignment>();
        return e.connector == 0 ? a->start : a->end;
    };
    std::vector<double> gaps;
    const auto join = [&](const End& a, const End& b, const std::uint32_t node) {
        if (a.made == none || b.made == none || a.made == b.made) return;
        auto& ja = joint(a);
        auto& jb = joint(b);
        const reflect::ObjectRef ra{made[a.made].object->id()}, rb{made[b.made].object->id()};
        if (ja.joined() && ja.object == rb && ja.connector == b.connector) return; // the other side's link
        if (ja.joined() || jb.joined()) {
            result.issues.push_back({ConversionIssueKind::joint_taken, node, {}, 0});
            return;
        }
        const double gap = glm::length(made[a.made].connectors[a.connector].position - made[b.made].connectors[b.connector].position);
        if (gap > off_limit) {
            result.issues.push_back({ConversionIssueKind::joint_apart, node, {}, 0, gap});
            return;
        }
        ja = {rb, b.connector};
        jb = {ra, a.connector};
        ++result.joints;
        gaps.push_back(gap);
    };

    // Junctions: their objects (a junction with no run of its own too).
    std::vector<std::size_t> junction_made(tdb.nodes.size(), none);
    for (const auto& node : tdb.nodes) {
        if (node.kind != formats::TrackNodeKind::junction || !node.uid) continue;
        const WorldKey key{node.uid->world_tile_x, node.uid->world_tile_z, node.uid->world_uid};
        junction_made[node.index] = piece(key, node.junction_shape, node.index);
        if (junction_made[node.index] == none && !objects.contains(key))
            result.issues.push_back({ConversionIssueKind::missing_object, node.index, key, 0});
    }

    for (const auto& node : tdb.nodes) {
        if (node.kind != formats::TrackNodeKind::vector) continue;
        const auto [first, count] = node_runs[node.index];
        if (count == 0) continue;
        for (std::size_t r = first; r + 1 < first + count; ++r) join(run_end(r, 1), run_end(r + 1, 0), node.index);
        // Its pins: the start's, then the end's.
        for (std::size_t side = 0; side < 2 && side < node.pins.size(); ++side) {
            const std::size_t r = side == 0 ? first : first + count - 1;
            const End here = run_end(r, static_cast<int>(side));
            const auto& pin = node.pins[side];
            const auto* other = tdb.node(pin.node);
            if (!other) continue;
            if (other->kind == formats::TrackNodeKind::junction) {
                const auto m = junction_made[other->index];
                if (m == none) continue;
                join(here, nearest(m, side == 0 ? runs[r].start.position : runs[r].end.position), node.index);
            } else if (other->kind == formats::TrackNodeKind::vector) {
                const auto [of, oc] = node_runs[other->index];
                if (oc == 0) continue;
                join(here, pin.direction == 1 ? run_end(of, 0) : run_end(of + oc - 1, 1), node.index);
            }
        }
    }

    for (const auto& m : made) {
        if (m.piece) {
            for (const auto& j : m.object->get<TrackPiece>()->joints) result.free_ends += j.joined() ? 0 : 1;
        } else {
            const auto* a = m.object->get<TrackAlignment>();
            result.free_ends += (a->start.joined() ? 0 : 1) + (a->end.joined() ? 0 : 1);
        }
    }
    for (const auto& [key, _] : objects) result.unused_objects += referred.contains(key) ? 0 : 1;

    // The signals on the track objects made.
    if (!signals.empty()) {
        // Each item's node and offset.
        std::map<std::uint32_t, std::pair<std::uint32_t, double>> item_at;
        for (const auto& node : tdb.nodes)
            if (node.kind == formats::TrackNodeKind::vector)
                for (const auto id : node.items)
                    if (id < tdb.items.size()) item_at.try_emplace(id, node.index, tdb.items[id].distance);
        // Each run's start along its node and its length.
        std::vector<std::pair<double, double>> run_span(runs.size(), {0.0, 0.0});
        std::vector<double> node_length(tdb.nodes.size(), 0.0);
        for (const auto& node : tdb.nodes) {
            if (node.kind != formats::TrackNodeKind::vector) continue;
            const auto [first, count] = node_runs[node.index];
            double along = 0.0;
            for (std::size_t r = first; r < first + count; ++r) {
                double length = 0.0;
                for (std::size_t k = runs[r].first; k < runs[r].first + runs[r].count; ++k)
                    if (const auto* d = sections.section(node.sections[k].section)) length += element_of(*d).length;
                run_span[r] = {along, length};
                along += length;
            }
            if (node.index < node_length.size()) node_length[node.index] = along;
        }
        // Whether a head's link names a switch ahead of it: its trains reach
        // the link's junction from its item along the TDB's nodes (facing it
        // into the linked branch, or trailing it out of that branch) within
        // 10 km, as the build works a moved head's link out from its way.
        const auto link_ahead = [&](const std::uint32_t id, const formats::TrackSignalDirection& link) {
            constexpr double reach = 10000.0;
            const auto at = item_at.find(id);
            if (at == item_at.end()) return false;
            const auto vector_node = [&](const std::uint32_t n) {
                return n < tdb.nodes.size() && tdb.nodes[n].kind == formats::TrackNodeKind::vector && tdb.nodes[n].pins.size() >= 2;
            };
            struct At {
                std::uint32_t node;
                bool forward;
                double walked;
            };
            const auto [start, offset] = at->second;
            const bool ahead = tdb.items[id].signal_direction == 0;
            std::vector<At> stack{{start, ahead, ahead ? node_length[start] - offset : offset}};
            std::set<std::pair<std::uint32_t, bool>> seen;
            while (!stack.empty()) {
                const auto [node, forward, walked] = stack.back();
                stack.pop_back();
                if (walked > reach || !vector_node(node) || !seen.emplace(node, forward).second) continue;
                const auto j = tdb.nodes[node].pins[forward ? 1 : 0].node;
                if (j >= tdb.nodes.size() || tdb.nodes[j].kind != formats::TrackNodeKind::junction || tdb.nodes[j].pins.size() < 2) continue;
                const auto& junction = tdb.nodes[j];
                const bool facing = junction.pins[0].node == node;
                const auto b = link.values[1];
                if (j == link.junction && 1 + b < junction.pins.size() && (facing || junction.pins[1 + b].node == node)) return true;
                const auto go = [&](const std::uint32_t next) {
                    if (vector_node(next)) stack.push_back({next, tdb.nodes[next].pins[0].node == j, walked + node_length[next]});
                };
                if (facing)
                    for (std::size_t k = 1; k < junction.pins.size(); ++k) go(junction.pins[k].node);
                else
                    go(junction.pins[0].node);
            }
            return false;
        };
        // A made object's path as a line.
        const auto path_line = [&](const std::size_t m, const std::uint32_t path) -> std::optional<TrackPathLine> {
            auto& object = *made[m].object;
            if (!made[m].piece) {
                auto shape = std::make_shared<const AlignmentShape>(*object.get<TrackAlignment>());
                TrackPathLine line;
                line.length = shape->plan.length;
                line.pose = [shape, t = transform_held(object.transform()), length = line.length](const double s) {
                    return alignment_pose(*shape, *t, std::clamp(s, 0.0, length));
                };
                return line;
            }
            const auto* d = definition(*object.get<TrackPiece>()->msts_shape);
            if (!d || path >= d->paths.size()) return std::nullopt;
            return piece_path_line(*d, path, object.transform());
        };
        // Where an item lies on the made objects: the object, its path,
        // the distance along it, whether the item's way runs with it.
        struct OnObject {
            std::size_t made = none;
            std::uint32_t path = 0;
            double distance = 0.0;
            bool along = true;
        };
        // A place on a vector node (its offset, `with_node`: the way along
        // it) on the made objects.
        const auto on_node = [&](const std::uint32_t node, const double offset, const bool with_node) -> std::optional<OnObject> {
            if (node >= node_runs.size()) return std::nullopt;
            const auto [first, count] = node_runs[node];
            for (std::size_t r = first; r < first + count; ++r) {
                const auto [start, length] = run_span[r];
                if (offset > start + length + 1e-3 && r + 1 < first + count) continue;
                if (run_made[r] == none) return std::nullopt;
                const double in_run = std::clamp(offset - start, 0.0, length);
                if (run_alignment[r]) return OnObject{run_made[r], 0, in_run, with_node};
                // A piece: the path whose ends the run's are, the way the
                // run's start heading goes into it (a short piece's ends
                // are near both of the run's), then the nearest.
                const auto* object = made[run_made[r]].object;
                const auto* d = definition(*object->get<TrackPiece>()->msts_shape);
                if (!d) return std::nullopt;
                const auto& connectors = made[run_made[r]].connectors;
                std::optional<OnObject> best;
                double nearest = 2.0 * off_limit;
                for (std::uint32_t k = 0; k < d->paths.size(); ++k) {
                    const auto& path = d->paths[k];
                    if (path.from >= connectors.size() || path.to >= connectors.size()) continue;
                    const auto& a = connectors[path.from].position;
                    const auto& b = connectors[path.to].position;
                    const double length_k = path_length(path);
                    // A connector's heading points out of the piece.
                    const auto into = [&](const std::uint32_t c) { return std::cos(runs[r].start.heading - connectors[c].heading - std::numbers::pi); };
                    const double ahead = glm::length(a - runs[r].start.position) + glm::length(b - runs[r].end.position) + (into(path.from) < 0.0 ? 100.0 : 0.0);
                    const double back = glm::length(b - runs[r].start.position) + glm::length(a - runs[r].end.position) + (into(path.to) < 0.0 ? 100.0 : 0.0);
                    if (ahead <= nearest && ahead <= back) {
                        nearest = ahead;
                        best = OnObject{run_made[r], k, std::clamp(in_run, 0.0, length_k), with_node};
                    } else if (back <= nearest) {
                        nearest = back;
                        best = OnObject{run_made[r], k, std::clamp(length_k - in_run, 0.0, length_k), !with_node};
                    }
                }
                return best;
            }
            return std::nullopt;
        };
        const auto on_object = [&](const std::uint32_t id) -> std::optional<OnObject> {
            const auto at = item_at.find(id);
            if (at == item_at.end() || tdb.items[id].kind != formats::TrackItemKind::signal) return std::nullopt;
            return on_node(at->second.first, at->second.second, tdb.items[id].signal_direction == 0);
        };
        // A head's way from its link (junction, branch): the made object and
        // path the branch's node begins with at the junction.
        const auto way_of = [&](const formats::TrackSignalDirection& link) -> std::optional<OnObject> {
            if (link.junction >= tdb.nodes.size()) return std::nullopt;
            const auto& junction = tdb.nodes[link.junction];
            const auto b = link.values[1];
            if (junction.kind != formats::TrackNodeKind::junction || 1 + b >= junction.pins.size()) return std::nullopt;
            const auto branch = junction.pins[1 + b].node;
            if (branch >= tdb.nodes.size() || tdb.nodes[branch].pins.size() < 2 || branch >= node_runs.size()) return std::nullopt;
            const bool from_start = tdb.nodes[branch].pins[0].node == link.junction;
            const auto [first, count] = node_runs[branch];
            if (count == 0) return std::nullopt;
            const auto [start, length] = run_span[first + count - 1];
            return on_node(branch, from_start ? 0.0 : start + length, from_start);
        };
        for (const auto& [key, p] : signals) {
            if (p.kind != formats::WorldObjectKind::signal) continue;
            std::string name = utf8(p.shape_file.filename());
            auto& o = scene.create((name.empty() ? std::string("Signal") : name) + " #" + std::to_string(p.uid));
            place(o.transform(), p);
            auto& link = o.add<scene::MstsLink>();
            link.tile_x = std::get<0>(key);
            link.tile_z = std::get<1>(key);
            link.uid = std::get<2>(key);
            if (!p.shape_file.empty()) o.add<scene::Model>().file.path = utf8(p.shape_file);
            auto& signal = o.add<TrackSignal>();
            signal.sub_objects = p.signal_sub_objects;
            signal.static_flags = p.static_flags;
            signal.collide_flags = p.collide_flags;
            ++result.signals;
            // The first head on the track puts the object there.
            std::optional<OnObject> first;
            std::vector<std::optional<OnObject>> places;
            for (const auto& unit : p.signal_units) {
                places.push_back(on_object(unit.track_item));
                if (!first && places.back()) first = places.back();
            }
            std::optional<TrackPathLine> line;
            if (first) line = path_line(first->made, first->path);
            if (first && line) {
                auto& a = o.add<TrackAttachment>();
                a.track = reflect::ObjectRef{made[first->made].object->id()};
                a.path = first->path;
                a.distance = first->distance;
                a.reversed = !first->along;
                attach_offsets(a, line->pose(a.distance), o.transform().position, glm::dquat(o.transform().rotation));
            }
            for (std::size_t u = 0; u < p.signal_units.size(); ++u) {
                const auto& unit = p.signal_units[u];
                SignalHead head;
                head.sub_object = unit.sub_object;
                head.item = unit.track_item;
                if (unit.track_item < tdb.items.size()) {
                    const auto& item = tdb.items[unit.track_item];
                    head.type = item.name;
                    head.flags = item.signal_flags;
                    head.angle = item.signal_angle;
                    for (const auto& d : item.signal_directions) head.links.push_back({d.junction, {d.values[0], d.values[1], d.values[2]}});
                    // Its way: the track its link's branch begins with
                    // (the build works the link out from it once it moves).
                    if (!item.signal_directions.empty()) {
                        if (const auto way = way_of(item.signal_directions.front())) {
                            head.route = reflect::ObjectRef{made[way->made].object->id()};
                            head.route_path = way->path;
                            ++result.signal_ways;
                        }
                        if (!link_ahead(unit.track_item, item.signal_directions.front())) ++result.signal_links_not_ahead;
                    }
                }
                const auto& at = places[u];
                if (first && line && at && at->made == first->made && at->path == first->path) {
                    head.offset = at->distance - first->distance;
                    head.backward = at->along != first->along;
                    ++result.signal_heads;
                } else {
                    head.kept = true;
                    ++result.signal_heads_kept;
                }
                signal.heads.push_back(std::move(head));
            }
            // What the route database says of its heads one way and the
            // other; where two of them differ (heads on several tracks, or
            // left where the TDB has them) it stays the database's to say.
            for (const bool back : {false, true}) {
                const SignalUnit* told = nullptr;
                bool one = true;
                for (const auto& head : signal.heads)
                    if (const auto it = head.backward == back && head.item ? units.find(*head.item) : units.end(); it != units.end()) {
                        one = one && (!told || *told == it->second);
                        told = &it->second;
                    }
                if (!told || !one) continue;
                (back ? signal.unit_back : signal.unit) = *told;
                ++result.signal_units;
            }
        }
        // The speed posts: each on its first item's track, facing the
        // trains its angle is for; each item on its own track.
        bool any_posts = false;
        for (const auto& [key, p] : signals) {
            if (p.kind != formats::WorldObjectKind::speed_post) continue;
            any_posts = true;
            std::string name = utf8(p.shape_file.filename());
            auto& o = scene.create((name.empty() ? std::string("Speedpost") : name) + " #" + std::to_string(p.uid));
            place(o.transform(), p);
            auto& link = o.add<scene::MstsLink>();
            link.tile_x = std::get<0>(key);
            link.tile_z = std::get<1>(key);
            link.uid = std::get<2>(key);
            if (!p.shape_file.empty()) o.add<scene::Model>().file.path = utf8(p.shape_file);
            auto& post = o.add<TrackSpeedPost>();
            post.digit_texture = p.speed_digit_texture;
            for (const auto& s : p.speed_signs) post.plates.push_back({s[0], s[1], s[2], s[3]});
            post.text_size = p.speed_text_size;
            post.static_flags = p.static_flags;
            post.collide_flags = p.collide_flags;
            ++result.speed_posts;
            bool read = false;
            std::optional<OnObject> first_on;
            for (const auto id : p.rail_items) {
                SpeedPostItem item;
                item.item = id;
                if (id < tdb.items.size() && tdb.items[id].kind == formats::TrackItemKind::speed_post) {
                    const auto& data = tdb.items[id].speed_post_data;
                    if (!read) read = read_speed_post_data(data, post, item);
                    TrackSpeedPost mine;
                    SpeedPostItem own;
                    if (!read_speed_post_data(data, mine, own)) {
                        item.data = data;
                    } else {
                        item.trains = own.trains;
                        if (speed_post_data(post, item, post.angle.value_or(0.0f)) != data) item.data = data;
                    }
                    if (!item.data.empty()) ++result.speed_post_items_own;
                }
                const auto at = item_at.find(id);
                const auto on = at == item_at.end() || id >= tdb.items.size() || tdb.items[id].kind != formats::TrackItemKind::speed_post
                                    ? std::nullopt
                                    : on_node(at->second.first, at->second.second, true);
                if (on) {
                    item.track = reflect::ObjectRef{made[on->made].object->id()};
                    item.path = on->path;
                    item.distance = on->distance;
                    if (!first_on) first_on = on;
                    ++result.speed_post_items;
                } else {
                    item.kept = true;
                    ++result.speed_post_items_kept;
                }
                post.items.push_back(std::move(item));
            }
            // On its first item's track, facing the trains it is for.
            if (first_on)
                if (const auto line = path_line(first_on->made, first_on->path)) {
                    auto& a = o.add<TrackAttachment>();
                    a.track = reflect::ObjectRef{made[first_on->made].object->id()};
                    a.path = first_on->path;
                    a.distance = first_on->distance;
                    a.reversed = std::cos(speed_post_travel(post.angle.value_or(0.0f)) - line->pose(a.distance).heading) < 0.0;
                    attach_offsets(a, line->pose(a.distance), o.transform().position, glm::dquat(o.transform().rotation));
                }
        }
        // The level crossings: each on its first item's track, an item on
        // each track it crosses.
        bool any_crossings = false;
        for (const auto& [key, p] : signals) {
            if (p.kind != formats::WorldObjectKind::level_crossing) continue;
            any_crossings = true;
            std::string name = utf8(p.shape_file.filename());
            auto& o = scene.create((name.empty() ? std::string("LevelCr") : name) + " #" + std::to_string(p.uid));
            place(o.transform(), p);
            auto& link = o.add<scene::MstsLink>();
            link.tile_x = std::get<0>(key);
            link.tile_z = std::get<1>(key);
            link.uid = std::get<2>(key);
            if (!p.shape_file.empty()) o.add<scene::Model>().file.path = utf8(p.shape_file);
            auto& crossing = o.add<TrackLevelCrossing>();
            crossing.parameters = p.crossing_parameters;
            crossing.crash_probability = p.crash_probability;
            crossing.flags = p.crossing_flags;
            crossing.tracks = p.crossing_tracks;
            crossing.timing = p.crossing_timing;
            crossing.road_items = p.road_items;
            crossing.static_flags = p.static_flags;
            crossing.collide_flags = p.collide_flags;
            ++result.crossings;
            std::optional<OnObject> first_on;
            for (const auto id : p.rail_items) {
                LevelCrossingItem item;
                item.item = id;
                const auto at = item_at.find(id);
                const auto on = at == item_at.end() || id >= tdb.items.size() || tdb.items[id].kind != formats::TrackItemKind::level_crossing
                                    ? std::nullopt
                                    : on_node(at->second.first, at->second.second, true);
                if (on) {
                    item.track = reflect::ObjectRef{made[on->made].object->id()};
                    item.path = on->path;
                    item.distance = on->distance;
                    if (!first_on) first_on = on;
                    ++result.crossing_items;
                } else {
                    item.kept = true;
                    ++result.crossing_items_kept;
                }
                crossing.items.push_back(std::move(item));
            }
            if (first_on)
                if (const auto line = path_line(first_on->made, first_on->path)) {
                    auto& a = o.add<TrackAttachment>();
                    a.track = reflect::ObjectRef{made[first_on->made].object->id()};
                    a.path = first_on->path;
                    a.distance = first_on->distance;
                    attach_offsets(a, line->pose(a.distance), o.transform().position, glm::dquat(o.transform().rotation));
                }
        }
        // The TDB's level crossing items no world crossing names: an object
        // each (no model: nothing placed), so the build keeps them.
        {
            std::set<std::uint32_t> named;
            for (const auto& [key, p] : signals)
                if (p.kind == formats::WorldObjectKind::level_crossing) named.insert(p.rail_items.begin(), p.rail_items.end());
            for (const auto& item : tdb.items) {
                if (item.kind != formats::TrackItemKind::level_crossing || named.contains(item.id)) continue;
                any_crossings = true;
                auto& o = scene.create("LevelCrItem " + std::to_string(item.id));
                o.transform().position = {item.tile_x * tile_size + item.x, item.y, item.tile_z * tile_size + item.z};
                auto& crossing = o.add<TrackLevelCrossing>();
                LevelCrossingItem own;
                own.item = item.id;
                const auto at = item_at.find(item.id);
                const auto on = at == item_at.end() ? std::nullopt : on_node(at->second.first, at->second.second, true);
                std::optional<TrackPathLine> line;
                if (on) line = path_line(on->made, on->path);
                if (on && line) {
                    own.track = reflect::ObjectRef{made[on->made].object->id()};
                    own.path = on->path;
                    own.distance = on->distance;
                    auto& a = o.add<TrackAttachment>();
                    a.track = own.track;
                    a.path = on->path;
                    a.distance = on->distance;
                    o.transform().position = line->pose(a.distance).position;
                    ++result.crossing_items;
                } else {
                    own.kept = true;
                    ++result.crossing_items_kept;
                }
                crossing.items.push_back(std::move(own));
                ++result.crossing_items_alone;
            }
        }
        // The platforms and sidings: a pair of items (the first end's flags
        // 0, the last's 0xFFFF0000, each naming the other) on one node, its
        // fields the same at both ends, an object from the first the way to
        // the last; else (a lone item, a pair that is not one) kept as the
        // TDB has it.
        bool any_platforms = false, any_sidings = false;
        std::set<std::uint32_t> spanned;
        const auto same_fields = [](const formats::TrackItem& a, const formats::TrackItem& b) {
            return a.name == b.name && a.station == b.station && a.min_wait == b.min_wait && a.passengers == b.passengers && a.data_flags == b.data_flags;
        };
        for (const auto& first : tdb.items) {
            const bool siding = first.kind == formats::TrackItemKind::siding;
            if ((first.kind != formats::TrackItemKind::platform && !siding) || spanned.contains(first.id)) continue;
            const formats::TrackItem* last = nullptr;
            if (first.linked < tdb.items.size() && first.linked != first.id && tdb.items[first.linked].kind == first.kind
                && tdb.items[first.linked].linked == first.id && !spanned.contains(first.linked))
                last = &tdb.items[first.linked];
            // The first end: flags 0 (else the lower number).
            if (last && first.item_flags != 0 && last->item_flags == 0) continue;
            spanned.insert(first.id);
            if (last) spanned.insert(last->id);
            (siding ? any_sidings : any_platforms) = true;
            std::string name = first.name.empty() ? std::string(siding ? "Siding" : "Platform") : first.name;
            if (!siding && !first.station.empty()) name = first.station + ": " + name;
            auto& o = scene.create(name);
            o.transform().position = {first.tile_x * tile_size + first.x, first.y, first.tile_z * tile_size + first.z};
            const auto at_first = item_at.find(first.id);
            const auto at_last = last ? item_at.find(last->id) : item_at.end();
            const bool pair = last && first.item_flags == 0 && last->item_flags == span_last_flags && same_fields(first, *last)
                              && at_first != item_at.end() && at_last != item_at.end() && at_first->second.first == at_last->second.first;
            std::optional<OnObject> on;
            double length = 0.0;
            if (pair) {
                const double from = at_first->second.second, to = at_last->second.second;
                on = on_node(at_first->second.first, from, to >= from);
                length = std::abs(to - from);
            }
            std::optional<TrackPathLine> line;
            if (on) line = path_line(on->made, on->path);
            const bool kept = !on || !line;
            if (!kept) {
                auto& a = o.add<TrackAttachment>();
                a.track = reflect::ObjectRef{made[on->made].object->id()};
                a.path = on->path;
                a.distance = on->distance;
                a.reversed = !on->along;
                const auto pose = line->pose(a.distance);
                o.transform().position = pose.position;
            }
            const auto set = [&](auto& span) {
                span.name = first.name;
                span.length = length;
                span.first_item = first.id;
                if (last) span.last_item = last->id;
                span.kept = kept;
            };
            if (siding) {
                set(o.add<TrackSiding>());
                ++result.sidings;
            } else {
                auto& platform = o.add<TrackPlatform>();
                set(platform);
                platform.station = first.station + first.station_code;
                platform.min_wait = first.min_wait;
                platform.passengers = first.passengers;
                ++result.platforms;
            }
            if (kept) ++result.spans_kept;
        }
        auto& owner = scene.create("Track items");
        auto& owned = owner.add<TrackItemsOwned>();
        if (!signals.empty()) owned.kinds.push_back(formats::to_string(formats::TrackItemKind::signal));
        if (any_posts) owned.kinds.push_back(formats::to_string(formats::TrackItemKind::speed_post));
        if (any_crossings) owned.kinds.push_back(formats::to_string(formats::TrackItemKind::level_crossing));
        if (any_platforms) owned.kinds.push_back(formats::to_string(formats::TrackItemKind::platform));
        if (any_sidings) owned.kinds.push_back(formats::to_string(formats::TrackItemKind::siding));
    }

    if (!gaps.empty()) {
        std::sort(gaps.begin(), gaps.end());
        result.gap_median = gaps[gaps.size() / 2];
        result.gap_max = gaps.back();
    }
    return result;
}

} // namespace openrts::track
