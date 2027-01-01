// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/build.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <map>
#include <mutex>
#include <numbers>
#include <set>
#include <tuple>
#include <unordered_map>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <openrts/core/json5.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/track/alignment.hpp>
#include <openrts/track/bundle.hpp>
#include <openrts/track/check.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/formula.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/library.hpp>
#include <openrts/track/model.hpp>
#include <openrts/track/piece.hpp>
#include <openrts/track/placements.hpp>
#include <openrts/track/sections.hpp>

namespace openrts::track {
namespace {

namespace json5 = core::json5;

constexpr double pi = std::numbers::pi;
constexpr double degrees = pi / 180.0;
constexpr double fit_tolerance = 0.0005;   // m: the arcs off the curve they lay
constexpr double height_tolerance = 0.005; // m: a section's chord rule off the profile
constexpr double item_reach = 1.0;         // m: an item put again on track this near
constexpr double item_same = 0.01;         // m: a scene's item this near its TDB place stays as the TDB has it
constexpr double line_join = 0.02;         // m: a line's own parts joined this near

using WorldKey = std::tuple<std::int32_t, std::int32_t, std::uint32_t>;
using Port = std::pair<std::size_t, std::uint32_t>; // unit, connector

std::string format(const char* pattern, const auto... values) {
    char buffer[128];
    std::snprintf(buffer, sizeof buffer, pattern, values...);
    return buffer;
}

double wrap(const double a) { return wrap_angle(a); }

// A sample of a curve in the route: its length along, place and heading.
struct CurvePoint {
    double sigma = 0.0;
    glm::dvec3 position{0.0};
    double heading = 0.0;
};

// A section laid: its geometry, and a piece's library number.
struct Laid {
    FittedSection section;
    std::optional<std::uint32_t> number;
    bool reversed = false;
    std::size_t unit = 0; // whose object it lies on
};

FittedSection reversed(const FittedSection& s) {
    const auto end = section_point(s, s.length);
    FittedSection r = s;
    r.start = end.at;
    r.heading = wrap(end.heading + pi);
    r.angle = -s.angle;
    r.pitch = -s.pitch;
    return r;
}

double forward_of(const bool curved, const double radius, const double angle, const double length) {
    return curved && radius > 0.0 ? radius * std::sin(std::abs(angle)) : length;
}

// The pitch (+ downhill) that takes `drop` metres down over `forward`.
double pitch_for(const double drop, const double forward) {
    return forward > 1e-9 ? std::asin(std::clamp(drop / forward, -1.0, 1.0)) : 0.0;
}

// One unit of the network: an object's (or a line's part's) connectors
// and paths.
struct Unit {
    const scene::Object* object = nullptr;
    const TrackPart* part = nullptr;
    std::string key;
    std::vector<Connector> connectors;
    struct Path {
        std::uint32_t from = 0, to = 0;
    };
    std::vector<Path> paths;
    std::shared_ptr<const TrackPieceDefinition> piece;
    std::optional<std::uint32_t> msts_shape;
    std::string piece_key;  // an own piece's (track/library.hpp)
    std::string piece_file; // its file, as the scene names it
    bool by_hand = false;   // thrown by hand by its object's word (TrackPiece::by_hand)
    // A piece's place (its object's Transform, or a line's crossover piece's).
    glm::dvec3 position{0.0};
    glm::dquat rotation{1.0, 0.0, 0.0, 0.0};
    glm::dvec3 scale{1.0};
    [[nodiscard]] glm::dvec3 point(const glm::dvec3& local) const { return position + rotation * (local * scale); }
    std::shared_ptr<const BundleShape> line;
    const BundleRun* run = nullptr;
    std::shared_ptr<const FormulaShape> formula;
    std::optional<AlignmentShape> alignment;
    // A line's run end that is one of the line's connectors (its track's
    // start 2n, end 2n + 1), by the unit's connector.
    std::map<std::uint32_t, std::uint32_t> outer;
};

struct Step {
    std::size_t unit = 0;
    std::size_t path = 0;
    bool reversed = false;
};

enum class End : std::uint8_t { free, branch, trunk };
struct Terminal {
    End kind = End::free;
    Port port{}; // free: the chain's own end; branch, trunk: the junction's
};

struct Chain {
    std::vector<Step> steps;
    Terminal start, end;
    std::vector<Laid> sections;
    double length = 0.0;
    std::uint32_t number = 0;
    std::string key;
};

struct JunctionNode {
    Port port;
    std::vector<std::size_t> branches; // chains, in path order
    std::optional<std::size_t> trunk;  // a chain, else an end node
    std::uint32_t number = 0;
    std::uint32_t trunk_end = 0;       // the end node standing for a missing trunk
};

struct EndNode {
    Port port;
    std::optional<std::size_t> chain; // a chain's end (none: a junction's trunk)
    bool chain_start = false;
    std::optional<std::size_t> junction;
    std::uint32_t number = 0;
};

// A TDB section as a FittedSection (no skew).
FittedSection fitted_of(const formats::TrackVectorSection& v, const formats::TrackSectionDefinition& d) {
    FittedSection s;
    s.curved = d.curved && d.radius > 0.0f;
    s.length = d.length;
    s.radius = s.curved ? d.radius : 0.0;
    s.angle = s.curved ? d.angle_degrees * degrees : 0.0;
    s.start = {v.tile_x * msts_tile_size + v.x, v.y, v.tile_z * msts_tile_size + v.z};
    s.heading = v.heading;
    s.pitch = v.pitch;
    return s;
}

// The original TDB's runs: its vector nodes as chains of world objects.
struct Original {
    const formats::TrackDatabase* tdb = nullptr;
    const formats::TrackSectionLibrary* sections = nullptr;
    std::vector<std::vector<WorldKey>> runs; // by node
    std::vector<double> lengths;             // by node
    std::vector<std::array<glm::dvec3, 3>> ends; // by node: its start, middle and end
    std::map<WorldKey, std::vector<std::uint32_t>> nodes_of;
    std::map<WorldKey, std::vector<std::uint32_t>> junctions_of;

    void index(const formats::TrackDatabase& t, const formats::TrackSectionLibrary& s) {
        tdb = &t;
        sections = &s;
        runs.assign(t.nodes.size(), {});
        lengths.assign(t.nodes.size(), 0.0);
        ends.assign(t.nodes.size(), {});
        for (const auto& node : t.nodes) {
            if (node.index == 0) continue;
            if (node.kind == formats::TrackNodeKind::junction && node.uid)
                junctions_of[{node.uid->world_tile_x, node.uid->world_tile_z, node.uid->world_uid}].push_back(node.index);
            if (node.kind != formats::TrackNodeKind::vector) continue;
            auto& list = runs[node.index];
            for (const auto& section : node.sections) {
                const WorldKey key{section.world_tile_x, section.world_tile_z, section.world_uid};
                if (list.empty() || list.back() != key) list.push_back(key);
                if (const auto* d = s.section(section.section)) lengths[node.index] += d->length;
            }
            if (!node.sections.empty()) {
                const auto& first = node.sections.front();
                const auto& last = node.sections.back();
                auto& e = ends[node.index];
                e[0] = {first.tile_x * msts_tile_size + first.x, first.y, first.tile_z * msts_tile_size + first.z};
                e[1] = e[2] = {last.tile_x * msts_tile_size + last.x, last.y, last.tile_z * msts_tile_size + last.z};
                if (const auto* d = s.section(last.section)) e[2] = section_point(fitted_of(last, *d), d->length).at;
                double half = lengths[node.index] * 0.5;
                for (const auto& v : node.sections) {
                    const auto* d = s.section(v.section);
                    if (!d) break;
                    if (half <= d->length) {
                        e[1] = section_point(fitted_of(v, *d), half).at;
                        break;
                    }
                    half -= d->length;
                }
            }
            std::set<WorldKey> seen;
            for (const auto& key : list)
                if (seen.insert(key).second) nodes_of[key].push_back(node.index);
        }
    }
};

class Builder {
public:
    Builder(const TrackBuildInput& input, BuiltTrack& out) : in_(input), out_(out) {}

    void run() {
        if (!in_.scene || !in_.sections) {
            out_.error = "no scene or no section library";
            return;
        }
        parts_ = track_parts(*in_.scene, in_.pieces);
        if (in_.original) original_.index(*in_.original, *in_.sections);
        make_units();
        link_units();
        find_junctions();
        walk();
        lay();
        number_nodes();
        write_nodes();
        std::sort(out_.spans.begin(), out_.spans.end(), [](const TrackSpan& a, const TrackSpan& b) {
            return a.node != b.node ? a.node < b.node : a.start < b.start;
        });
        locate_steps();
        index_switch_ways();
        scene_heads();
        place_items();
        out_.stats.vector_nodes = chains_.size();
        out_.stats.junctions = junctions_.size();
        out_.stats.ends = ends_.size();
    }

private:
    const TrackBuildInput& in_;
    BuiltTrack& out_;
    TrackParts parts_;
    Original original_;
    std::vector<Unit> units_;
    std::map<scene::ObjectId, std::size_t> unit_of_;              // a plain object's unit
    std::map<scene::ObjectId, std::vector<std::size_t>> line_of_; // a line's units
    std::map<Port, Port> links_;
    std::set<Port> junction_ports_;
    std::vector<Chain> chains_;
    std::map<Port, std::size_t> junction_at_;
    std::vector<JunctionNode> junctions_;
    std::vector<EndNode> ends_;
    std::map<std::tuple<std::int64_t, std::int64_t>, std::uint32_t> library_arcs_;
    // Where each unit's path lies in its chain (by unit and path).
    struct StepPlace {
        std::size_t chain = 0;
        double start = 0.0, length = 0.0; // along the chain
        bool reversed = false;
    };
    std::map<std::pair<std::size_t, std::uint32_t>, StepPlace> step_place_;
    // The scene's signal heads placed by their attachments.
    struct OnNode {
        std::uint32_t node = 0;
        double offset = 0.0;
        bool forward = true;
        glm::dvec3 at{0.0};
    };
    struct HeadItem {
        std::uint32_t id = 0;
        const SignalHead* head = nullptr;
        std::optional<OnNode> on;
        scene::ObjectId object = 0;
    };
    std::vector<HeadItem> head_items_;
    struct PostItem {
        std::uint32_t id = 0;
        const TrackSpeedPost* post = nullptr;
        const SpeedPostItem* item = nullptr;
        std::optional<OnNode> on;
        scene::ObjectId object = 0;
        std::optional<double> travel; // the way its trains run (its attachment's facing)
    };
    std::vector<PostItem> post_items_;
    // A platform's or siding's end (0 the first, 1 the last).
    struct SpanItem {
        std::uint32_t id = 0;
        std::uint32_t end = 0;
        const TrackPlatform* platform = nullptr;
        const TrackSiding* siding = nullptr;
        std::optional<OnNode> on;
        scene::ObjectId object = 0;
    };
    std::vector<SpanItem> span_items_;
    struct CrossingItem {
        std::uint32_t id = 0;
        std::optional<OnNode> on;
        scene::ObjectId object = 0;
    };
    std::vector<CrossingItem> crossing_items_;
    std::set<std::uint32_t> claimed_; // named by a head (placed or kept)
    std::set<formats::TrackItemKind> owned_;

    void issue(const TrackBuildIssueKind kind, std::string message, std::vector<std::string> arguments, const glm::dvec3& at,
               std::vector<scene::ObjectId> objects, const std::uint32_t item = 0) {
        out_.issues.push_back({kind, std::move(message), std::move(arguments), at, std::move(objects), item});
    }

    std::string port_key(const Port& p) const { return units_[p.first].key + ":" + std::to_string(p.second); }
    // A unit that is its whole object (a piece, drawn whole or as its
    // paths; an alignment; a formula), not a line's part.
    static bool whole(const TrackPart& p) {
        return p.kind == TrackPart::Kind::piece || p.kind == TrackPart::Kind::piece_path || p.kind == TrackPart::Kind::curve;
    }

    // --- the units -------------------------------------------------------

    void make_units() {
        for (const auto& part : parts_.parts) {
            const auto* object = in_.scene->find(part.object);
            if (!object) continue;
            Unit u;
            u.object = object;
            u.part = &part;
            u.key = std::to_string(object->id());
            const auto& t = object->transform();
            switch (part.kind) {
            case TrackPart::Kind::signal: continue; // on the track, not track
            case TrackPart::Kind::piece_path:
                // A piece drawn as its paths: one unit, its first path's part.
                if (part.index != 0) continue;
                [[fallthrough]];
            case TrackPart::Kind::piece: {
                const auto* piece = object->get<TrackPiece>();
                auto definition = piece && in_.pieces ? in_.pieces(*piece) : nullptr;
                if (!definition) {
                    issue(TrackBuildIssueKind::unknown_piece, "a piece whose definition is not known: left out of the track", {}, t.position,
                          {object->id()});
                    continue;
                }
                u.piece = definition;
                u.msts_shape = piece->msts_shape;
                // Its own file's piece, when that is what it is (not its
                // shape's); a mirrored one a shape of the route's own, and
                // a turnout made one thrown by hand.
                bool by_file = false;
                if (!piece->piece.path.empty()) {
                    TrackPiece own;
                    own.piece = piece->piece;
                    own.mirrored = piece->mirrored;
                    by_file = in_.pieces(own) == definition;
                }
                u.by_hand = piece->by_hand && !definition->by_hand && definition->paths.size() > 1;
                if (by_file || piece->mirrored || u.by_hand) {
                    u.msts_shape.reset();
                    u.piece_key = by_file ? piece_key(piece->piece.path) : "shape " + std::to_string(piece->msts_shape.value_or(0));
                    if (piece->mirrored) u.piece_key += " mirrored";
                    if (u.by_hand) u.piece_key += " by hand";
                    if (by_file) u.piece_file = piece->piece.path;
                }
                u.position = t.position;
                u.rotation = glm::normalize(glm::dquat(t.rotation));
                u.scale = glm::dvec3(t.scale);
                u.connectors = piece_connectors(*definition, t);
                for (const auto& path : definition->paths) u.paths.push_back({path.from, path.to});
                break;
            }
            case TrackPart::Kind::curve: {
                if (const auto* alignment = object->get<TrackAlignment>()) {
                    u.alignment.emplace(*alignment);
                    const auto ends = alignment_connectors(*u.alignment, t);
                    u.connectors = {ends[0], ends[1]};
                } else if (const auto* formula = object->get<TrackFormula>()) {
                    u.formula = formula_shape(*formula);
                    if (!u.formula->ok()) continue;
                    const auto ends = formula_connectors(*u.formula, t);
                    u.connectors = {ends[0], ends[1]};
                } else {
                    continue;
                }
                u.paths.push_back({0, 1});
                break;
            }
            case TrackPart::Kind::run:
            case TrackPart::Kind::link: {
                u.line = bundle_shape(*object, in_.pieces);
                if (!u.line) continue;
                const bool run = part.kind == TrackPart::Kind::run;
                const auto& list = run ? u.line->runs() : u.line->links();
                if (part.index >= list.size()) continue;
                u.run = &list[part.index];
                u.key += (run ? "/r" : "/l") + std::to_string(part.index);
                u.connectors = {u.run->start(), u.run->end()};
                u.paths.push_back({0, 1});
                if (run) {
                    if (!u.run->from_crossover) u.outer[0] = 2 * u.run->track;
                    if (!u.run->to_crossover) u.outer[1] = 2 * u.run->track + 1;
                }
                break;
            }
            case TrackPart::Kind::crossover_piece: {
                u.line = bundle_shape(*object, in_.pieces);
                if (!u.line) continue;
                const auto x = part.index >> 2, n = part.index & 3;
                if (x >= u.line->crossovers().size() || n >= u.line->crossovers()[x].pieces.size()) continue;
                const auto& place = u.line->crossovers()[x];
                const auto& piece = place.pieces[n];
                if (!piece.piece) continue;
                u.key += "/x" + std::to_string(x) + "." + std::to_string(n);
                u.piece = piece.piece;
                u.position = piece.position;
                u.rotation = glm::normalize(piece.rotation);
                u.connectors = piece_connectors(*piece.piece, piece.position, piece.rotation);
                for (const auto& path : piece.piece->paths) u.paths.push_back({path.from, path.to});
                if (const auto* bundle = object->get<TrackBundle>(); bundle && place.index < bundle->crossovers.size())
                    u.msts_shape = bundle->crossovers[place.index].msts_shape;
                break;
            }
            }
            const auto index = units_.size();
            if (whole(part)) unit_of_[object->id()] = index;
            else line_of_[object->id()].push_back(index);
            units_.push_back(std::move(u));
        }
        // A reversed arc's library twin: (radius in mm, angle in 1e-5 degrees).
        for (const auto& [index, d] : in_.sections->sections)
            if (d.curved && d.radius > 0.0f && !d.skewed)
                library_arcs_.try_emplace({std::llround(d.radius * 1000.0), std::llround(d.angle_degrees * 1e5)}, index);
    }

    // The joint of a unit's connector to another object (the scene's).
    const TrackJoint* joint(const Unit& u, const std::uint32_t c) const {
        if (!u.run && !u.piece && !u.alignment && !u.formula) return nullptr;
        if (whole(*u.part)) return joint_of(*u.object, c);
        const auto it = u.outer.find(c);
        if (it == u.outer.end()) return nullptr;
        const auto* bundle = u.object->get<TrackBundle>();
        const auto track = it->second / 2;
        if (!bundle || track >= bundle->tracks.size()) return nullptr;
        return it->second % 2 == 0 ? &bundle->tracks[track].start : &bundle->tracks[track].end;
    }

    // The object-level connector a unit's connector is (a line's: 2n, 2n + 1).
    std::optional<std::uint32_t> object_connector(const Unit& u, const std::uint32_t c) const {
        if (whole(*u.part)) return c;
        if (const auto it = u.outer.find(c); it != u.outer.end()) return it->second;
        return std::nullopt;
    }

    // An object's connector as a unit's.
    std::optional<Port> port_of(const scene::ObjectId object, const std::uint32_t connector) const {
        if (const auto it = unit_of_.find(object); it != unit_of_.end()) {
            if (connector < units_[it->second].connectors.size()) return Port{it->second, connector};
            return std::nullopt;
        }
        if (const auto it = line_of_.find(object); it != line_of_.end())
            for (const auto u : it->second)
                for (const auto& [c, outer] : units_[u].outer)
                    if (outer == connector) return Port{u, c};
        return std::nullopt;
    }

    void link_units() {
        // The scene's joints, both ways.
        for (std::size_t u = 0; u < units_.size(); ++u) {
            const auto& unit = units_[u];
            for (std::uint32_t c = 0; c < unit.connectors.size(); ++c) {
                const auto* j = joint(unit, c);
                if (!j || !j->joined()) continue;
                const auto other = port_of(j->object.id, j->connector);
                if (!other) continue;
                const auto* back = joint(units_[other->first], other->second);
                const auto mine = object_connector(unit, c);
                if (!back || !mine || back->object.id != unit.object->id() || back->connector != *mine) continue;
                links_[{u, c}] = *other;
            }
        }
        // A line's own parts: its runs' ends at its crossovers' pieces, two
        // turnouts' diverging ends, the straights between them.
        for (const auto& [object, list] : line_of_) {
            for (std::size_t a = 0; a < list.size(); ++a)
                for (std::uint32_t ca = 0; ca < units_[list[a]].connectors.size(); ++ca) {
                    if (units_[list[a]].outer.contains(ca)) continue;
                    const Port pa{list[a], ca};
                    if (links_.contains(pa)) continue;
                    std::optional<Port> best;
                    double nearest = line_join;
                    for (std::size_t b = 0; b < list.size(); ++b) {
                        if (b == a) continue;
                        for (std::uint32_t cb = 0; cb < units_[list[b]].connectors.size(); ++cb) {
                            if (units_[list[b]].outer.contains(cb)) continue;
                            const double d = glm::length(units_[list[a]].connectors[ca].position - units_[list[b]].connectors[cb].position);
                            if (d < nearest) {
                                nearest = d;
                                best = Port{list[b], cb};
                            }
                        }
                    }
                    if (best && !links_.contains(*best)) {
                        links_[pa] = *best;
                        links_[*best] = pa;
                    }
                }
        }
    }

    // How many of a unit's paths touch a connector.
    std::vector<std::size_t> touching(const std::size_t u, const std::uint32_t c) const {
        std::vector<std::size_t> out;
        const auto& paths = units_[u].paths;
        for (std::size_t k = 0; k < paths.size(); ++k)
            if (paths[k].from == c || paths[k].to == c) out.push_back(k);
        return out;
    }

    void find_junctions() {
        for (std::size_t u = 0; u < units_.size(); ++u)
            for (std::uint32_t c = 0; c < units_[u].connectors.size(); ++c)
                if (touching(u, c).size() >= 2) junction_ports_.insert({u, c});
    }

    // --- the chains --------------------------------------------------------

    struct Next {
        std::optional<Step> step;
        Terminal terminal;
    };

    // Past a port where a step leaves (`exit`) or enters: the next unit's
    // path, or where the chain ends.
    Next beyond(const Port& here, const bool leaving) const {
        if (junction_ports_.contains(here)) return {std::nullopt, {End::branch, here}};
        const auto it = links_.find(here);
        if (it == links_.end()) return {std::nullopt, {End::free, here}};
        const auto other = it->second;
        if (junction_ports_.contains(other)) return {std::nullopt, {End::trunk, other}};
        const auto paths = touching(other.first, other.second);
        if (paths.size() != 1) return {std::nullopt, {End::free, here}};
        const auto& path = units_[other.first].paths[paths.front()];
        // Leaving here: the next step enters at `other`; entering here: the
        // step before leaves at it.
        const bool reversed = leaving ? path.to == other.second : path.from == other.second;
        return {Step{other.first, paths.front(), reversed}, {}};
    }

    Port entry(const Step& s) const {
        const auto& p = units_[s.unit].paths[s.path];
        return {s.unit, s.reversed ? p.to : p.from};
    }
    Port exit(const Step& s) const {
        const auto& p = units_[s.unit].paths[s.path];
        return {s.unit, s.reversed ? p.from : p.to};
    }

    void walk() {
        std::set<std::pair<std::size_t, std::size_t>> visited;
        const auto guard = units_.size() * 8 + 16;
        for (std::size_t u = 0; u < units_.size(); ++u)
            for (std::size_t k = 0; k < units_[u].paths.size(); ++k) {
                if (visited.contains({u, k})) continue;
                const Step first{u, k, false};
                Chain chain;
                std::vector<Step> back;
                bool loop = false;
                Step at = first;
                for (std::size_t n = 0;; ++n) {
                    const auto next = beyond(entry(at), false);
                    if (!next.step) {
                        chain.start = next.terminal;
                        break;
                    }
                    if ((next.step->unit == first.unit && next.step->path == first.path) || n > guard) {
                        loop = true;
                        break;
                    }
                    back.push_back(*next.step);
                    at = *next.step;
                }
                if (loop) {
                    // A ring with no junction or end: left out.
                    std::vector<scene::ObjectId> objects;
                    Step s = first;
                    for (std::size_t n = 0; n <= guard; ++n) {
                        visited.insert({s.unit, s.path});
                        objects.push_back(units_[s.unit].object->id());
                        const auto next = beyond(exit(s), true);
                        if (!next.step || visited.contains({next.step->unit, next.step->path})) break;
                        s = *next.step;
                    }
                    std::sort(objects.begin(), objects.end());
                    objects.erase(std::unique(objects.begin(), objects.end()), objects.end());
                    issue(TrackBuildIssueKind::loop, "a closed ring of track with no junction or end: left out of the track", {},
                          units_[u].connectors.front().position, std::move(objects));
                    continue;
                }
                chain.steps.assign(back.rbegin(), back.rend());
                chain.steps.push_back(first);
                at = first;
                for (std::size_t n = 0;; ++n) {
                    const auto next = beyond(exit(at), true);
                    if (!next.step || n > guard) {
                        chain.end = next.terminal;
                        break;
                    }
                    chain.steps.push_back(*next.step);
                    at = *next.step;
                }
                for (const auto& s : chain.steps) visited.insert({s.unit, s.path});
                chains_.push_back(std::move(chain));
            }
        // The junctions: each junction port's branches (its paths' chains,
        // in path order) and its trunk.
        for (const auto& port : junction_ports_) {
            JunctionNode j;
            j.port = port;
            junction_at_[port] = junctions_.size();
            junctions_.push_back(std::move(j));
        }
        for (std::size_t c = 0; c < chains_.size(); ++c) {
            for (const auto* t : {&chains_[c].start, &chains_[c].end}) {
                if (t->kind != End::trunk) continue;
                if (const auto it = junction_at_.find(t->port); it != junction_at_.end()) junctions_[it->second].trunk = c;
            }
        }
        for (auto& j : junctions_) {
            for (const auto k : touching(j.port.first, j.port.second))
                for (std::size_t c = 0; c < chains_.size(); ++c) {
                    const auto& chain = chains_[c];
                    const auto& f = chain.steps.front();
                    const auto& l = chain.steps.back();
                    if ((f.unit == j.port.first && f.path == k && entry(f) == j.port) || (l.unit == j.port.first && l.path == k && exit(l) == j.port)) {
                        j.branches.push_back(c);
                        break;
                    }
                }
            if (!j.trunk) {
                const auto it = links_.find(j.port);
                if (it != links_.end() && junction_ports_.contains(it->second))
                    issue(TrackBuildIssueKind::junctions_joined, "two junctions joined toe to toe: each ends there", {},
                          units_[j.port.first].connectors[j.port.second].position,
                          {units_[j.port.first].object->id(), units_[it->second.first].object->id()});
                EndNode e;
                e.port = j.port;
                e.junction = static_cast<std::size_t>(&j - junctions_.data());
                ends_.push_back(e);
            }
        }
        for (std::size_t c = 0; c < chains_.size(); ++c) {
            if (chains_[c].start.kind == End::free) ends_.push_back({chains_[c].start.port, c, true, std::nullopt});
            if (chains_[c].end.kind == End::free) ends_.push_back({chains_[c].end.port, c, false, std::nullopt});
        }
    }

    // --- the sections ------------------------------------------------------

    // Arcs within fit_tolerance of a curve's samples (biarcs between
    // them, halved where they stray), heights by the samples'.
    void fit(const std::vector<CurvePoint>& points, std::vector<Laid>& out) {
        if (points.size() < 2) return;
        const auto height_at = [&](const double sigma) {
            const auto it = std::lower_bound(points.begin(), points.end(), sigma, [](const CurvePoint& p, const double v) { return p.sigma < v; });
            if (it == points.begin()) return points.front().position.y;
            if (it == points.end()) return points.back().position.y;
            const auto& b = *it;
            const auto& a = *(it - 1);
            const double t = b.sigma > a.sigma ? (sigma - a.sigma) / (b.sigma - a.sigma) : 0.0;
            return a.position.y + (b.position.y - a.position.y) * t;
        };
        const auto plan = [](const glm::dvec3& p) { return glm::dvec2{p.x, p.z}; };
        const auto dir = [](const double h) { return glm::dvec2{std::sin(h), std::cos(h)}; };
        std::function<void(std::size_t, std::size_t)> span = [&](const std::size_t i, const std::size_t j) {
            const auto& a = points[i];
            const auto& b = points[j];
            const auto pieces = biarc(plan(a.position), dir(a.heading), plan(b.position), dir(b.heading));
            double deviation = 0.0, height = 0.0;
            for (std::size_t k = i + 1; k < j; ++k) {
                double d = std::numeric_limits<double>::max();
                for (const auto& piece : pieces) d = (std::min)(d, piece_distance(piece, plan(points[k].position)));
                deviation = (std::max)(deviation, d);
                const double t = (points[k].sigma - a.sigma) / (std::max)(b.sigma - a.sigma, 1e-9);
                height = (std::max)(height, std::abs(points[k].position.y - (a.position.y + (b.position.y - a.position.y) * t)));
            }
            if ((deviation > fit_tolerance || height > height_tolerance) && j - i >= 2) {
                const auto m = (i + j) / 2;
                span(i, m);
                span(m, j);
                return;
            }
            out_.stats.fit_deviation = (std::max)(out_.stats.fit_deviation, deviation);
            double total = 0.0;
            for (const auto& piece : pieces) total += piece.length;
            double sigma = a.sigma;
            for (const auto& piece : pieces) {
                const double next = total > 0.0 ? sigma + (b.sigma - a.sigma) * piece.length / total : b.sigma;
                Laid laid;
                auto& s = laid.section;
                s.curved = piece.curved;
                s.length = piece.length;
                s.radius = piece.radius;
                s.angle = piece.angle;
                const double y0 = height_at(sigma), y1 = height_at(next);
                s.start = {piece.from.x, y0, piece.from.y};
                s.heading = wrap(plan_heading(piece.tangent));
                s.pitch = pitch_for(y0 - y1, s.forward());
                out.push_back(laid);
                sigma = next;
            }
        };
        span(0, points.size() - 1);
    }

    // An alignment's straights and arcs as they are (split where the
    // chord rule leaves the profile), its transitions fitted.
    void lay_alignment(const Unit& u, std::vector<Laid>& out) {
        const auto& shape = *u.alignment;
        const auto& t = u.object->transform();
        const auto pose = [&](const double c) { return alignment_pose(shape, t, c); };
        std::vector<double> profile_breaks;
        if (const auto* a = u.object->get<TrackAlignment>())
            for (const auto& p : a->profile) profile_breaks.push_back(p.chainage);
        for (const auto& e : shape.plan.elements) {
            const double c0 = e.chainage, c1 = e.chainage + e.element.length;
            if (e.element.length <= 1e-9) continue;
            if (e.element.kind == ElementKind::clothoid) {
                std::vector<CurvePoint> points;
                const int n = (std::max)(2, static_cast<int>(std::ceil(e.element.length)));
                for (int k = 0; k <= n; ++k) {
                    const double c = c0 + (c1 - c0) * k / n;
                    const auto p = pose(c);
                    points.push_back({c, p.position, p.heading});
                }
                fit(points, out);
                continue;
            }
            const double curvature = e.element.curvature_start;
            const bool curved = e.element.kind == ElementKind::arc && std::abs(curvature) > 1e-12;
            std::vector<double> cuts{c0};
            for (const double b : profile_breaks)
                if (b > c0 + 1e-6 && b < c1 - 1e-6) cuts.push_back(b);
            cuts.push_back(c1);
            std::function<void(double, double)> section = [&](const double a, const double b) {
                const auto pa = pose(a);
                const double len = b - a;
                Laid laid;
                auto& s = laid.section;
                s.curved = curved;
                s.length = len;
                s.radius = curved ? 1.0 / std::abs(curvature) : 0.0;
                s.angle = curved ? curvature * len : 0.0;
                s.start = pa.position;
                s.heading = wrap(pa.heading);
                const double yb = pose(b).position.y;
                s.pitch = pitch_for(pa.position.y - yb, s.forward());
                if (len > 2.0) {
                    double off = 0.0;
                    for (const double f : {0.25, 0.5, 0.75}) {
                        const double run = forward_of(curved, s.radius, s.angle * f, len * f);
                        off = (std::max)(off, std::abs(pa.position.y - std::sin(s.pitch) * run - pose(a + len * f).position.y));
                    }
                    if (off > height_tolerance) {
                        section(a, a + len * 0.5);
                        section(a + len * 0.5, b);
                        return;
                    }
                }
                out.push_back(laid);
            };
            for (std::size_t i = 0; i + 1 < cuts.size(); ++i) section(cuts[i], cuts[i + 1]);
        }
    }

    void lay_formula(const Unit& u, std::vector<Laid>& out) {
        const auto& shape = *u.formula;
        const auto& t = u.object->transform();
        std::vector<double> at;
        const double length = shape.length();
        const int n = (std::max)(2, static_cast<int>(std::ceil(length)));
        for (int k = 0; k <= n; ++k) at.push_back(length * k / n);
        for (const double b : shape.breaks())
            if (b > 0.0 && b < length) at.push_back(b);
        std::sort(at.begin(), at.end());
        at.erase(std::unique(at.begin(), at.end(), [](const double a, const double b) { return b - a < 1e-6; }), at.end());
        std::vector<CurvePoint> points;
        for (const double s : at) {
            const auto p = formula_pose(shape, t, s);
            points.push_back({s, p.position, p.heading});
        }
        fit(points, out);
    }

    void lay_run(const Unit& u, std::vector<Laid>& out) {
        std::vector<CurvePoint> points;
        for (const auto& s : u.run->samples) points.push_back({s.sigma, s.position, s.heading});
        fit(points, out);
    }

    void lay_piece(const Unit& u, const std::size_t k, const bool backwards, std::vector<Laid>& out) {
        const auto& path = u.piece->paths[k];
        // Its TrackShape's sections, one an element.
        const formats::TrackShapePath* shape_path = nullptr;
        if (u.msts_shape)
            if (const auto* shape = in_.sections->shape(*u.msts_shape); shape && k < shape->paths.size()
                                                                         && shape->paths[k].sections.size() == path.elements.size())
                shape_path = &shape->paths[k];
        std::vector<Laid> laid;
        PlanPose at{{path.start.x, path.start.z}, path.heading * degrees};
        const glm::dquat& rotation = u.rotation;
        for (std::size_t e = 0; e < path.elements.size(); ++e) {
            const auto element = path.elements[e].element();
            const auto end = advance(at, element, element.length);
            if (element.kind == ElementKind::clothoid) {
                std::vector<CurvePoint> points;
                const int n = (std::max)(2, static_cast<int>(std::ceil(element.length)));
                for (int i = 0; i <= n; ++i) {
                    const auto p = advance(at, element, element.length * i / n);
                    const auto d = rotation * glm::dvec3{std::sin(p.heading), 0.0, std::cos(p.heading)};
                    points.push_back({element.length * i / n, u.point({p.position.x, path.start.y, p.position.y}),
                                      std::atan2(d.x, d.z)});
                }
                fit(points, laid);
                at = end;
                continue;
            }
            Laid l;
            auto& s = l.section;
            s.curved = element.kind == ElementKind::arc && std::abs(element.curvature_start) > 1e-12;
            s.length = element.length;
            s.radius = s.curved ? 1.0 / std::abs(element.curvature_start) : 0.0;
            s.angle = s.curved ? element.curvature_start * element.length : 0.0;
            s.start = u.point({at.position.x, path.start.y, at.position.y});
            const auto d = rotation * glm::dvec3{std::sin(at.heading), 0.0, std::cos(at.heading)};
            s.heading = wrap(std::atan2(d.x, d.z));
            s.pitch = -std::asin(std::clamp(d.y / (std::max)(glm::length(d), 1e-12), -1.0, 1.0));
            if (shape_path) l.number = shape_path->sections[e];
            laid.push_back(l);
            at = end;
        }
        if (!backwards) {
            out.insert(out.end(), laid.begin(), laid.end());
            return;
        }
        for (auto it = laid.rbegin(); it != laid.rend(); ++it) {
            Laid r = *it;
            r.section = reversed(it->section);
            r.reversed = true;
            if (r.number && r.section.curved) {
                // The library's arc of the other hand, else the route's own.
                const auto* d = in_.sections->section(*r.number);
                r.number.reset();
                if (d && !d->skewed) {
                    const auto twin = library_arcs_.find({std::llround(d->radius * 1000.0), std::llround(-d->angle_degrees * 1e5)});
                    if (twin != library_arcs_.end()) r.number = twin->second;
                }
            }
            out.push_back(r);
        }
    }

    void lay() {
        for (auto& chain : chains_) {
            for (const auto& step : chain.steps) {
                const auto& u = units_[step.unit];
                std::vector<Laid> laid;
                if (u.piece) {
                    lay_piece(u, step.path, step.reversed, laid);
                } else {
                    if (u.alignment) lay_alignment(u, laid);
                    else if (u.formula) lay_formula(u, laid);
                    else if (u.run) lay_run(u, laid);
                    if (step.reversed) {
                        std::reverse(laid.begin(), laid.end());
                        for (auto& l : laid) {
                            l.section = reversed(l.section);
                            l.reversed = true;
                        }
                    }
                }
                for (auto& l : laid) {
                    l.unit = step.unit;
                    chain.length += l.section.length;
                }
                chain.sections.insert(chain.sections.end(), laid.begin(), laid.end());
            }
        }
    }

    // --- the numbers -------------------------------------------------------

    void reverse_chain(Chain& chain) {
        std::reverse(chain.steps.begin(), chain.steps.end());
        for (auto& s : chain.steps) s.reversed = !s.reversed;
        std::swap(chain.start, chain.end);
        std::reverse(chain.sections.begin(), chain.sections.end());
        for (auto& l : chain.sections) {
            l.section = reversed(l.section);
            l.reversed = !l.reversed;
            if (l.number && l.section.curved) {
                const auto* d = in_.sections->section(*l.number);
                l.number.reset();
                if (d && !d->skewed)
                    if (const auto twin = library_arcs_.find({std::llround(d->radius * 1000.0), std::llround(-d->angle_degrees * 1e5)});
                        twin != library_arcs_.end())
                        l.number = twin->second;
            }
        }
        for (auto& e : ends_)
            if (e.chain && &chains_[*e.chain] == &chain) e.chain_start = !e.chain_start;
    }

    // A chain by its ends and the paths it leaves them by (a turnout's
    // two branches start at one toe, a double track's two paths may end at
    // the same two).
    std::string chain_key(const Chain& chain) const {
        const auto& f = chain.steps.front();
        const auto& l = chain.steps.back();
        return "v " + port_key(entry(f)) + "/" + std::to_string(f.path) + " " + port_key(exit(l)) + "/" + std::to_string(l.path);
    }
    std::string chain_key_reversed(const Chain& chain) const {
        const auto& f = chain.steps.front();
        const auto& l = chain.steps.back();
        return "v " + port_key(exit(l)) + "/" + std::to_string(l.path) + " " + port_key(entry(f)) + "/" + std::to_string(f.path);
    }

    // The original vector nodes a chain may be: those through the same
    // objects in the same order (either way), each with how far its ends are
    // from the chain's (several run through one double track or crossing).
    struct Candidate {
        double cost = 0.0;
        std::size_t chain = 0;
        std::uint32_t node = 0;
        bool backward = false;
        auto operator<=>(const Candidate&) const = default;
    };
    void original_candidates(const std::size_t c, std::vector<Candidate>& out) const {
        const auto& chain = chains_[c];
        if (chain.sections.empty()) return;
        struct Key {
            std::optional<WorldKey> world;
            std::optional<std::pair<std::uint32_t, std::uint32_t>> note; // node, uid
        };
        std::vector<Key> keys;
        for (const auto& s : chain.steps) {
            const auto& u = units_[s.unit];
            if (!whole(*u.part)) return;
            Key k;
            if (const auto* link = u.object->get<scene::MstsLink>()) k.world = WorldKey{link->tile_x, link->tile_z, link->uid};
            else if (const auto* note = u.object->get<TrackConversionNote>()) k.note = std::pair{note->tdb_node, note->uid};
            else return;
            keys.push_back(k);
        }
        std::set<std::uint32_t> nodes;
        if (keys.front().world) {
            if (const auto it = original_.nodes_of.find(*keys.front().world); it != original_.nodes_of.end()) nodes.insert(it->second.begin(), it->second.end());
        } else {
            nodes.insert(keys.front().note->first);
        }
        if (keys.back().note) nodes.insert(keys.back().note->first);
        const auto start = chain.sections.front().section.start;
        const auto end = section_point(chain.sections.back().section, chain.sections.back().section.length).at;
        auto middle = start;
        double half = chain.length * 0.5;
        for (const auto& l : chain.sections) {
            if (half <= l.section.length) {
                middle = section_point(l.section, half).at;
                break;
            }
            half -= l.section.length;
        }
        const auto plan = [](const glm::dvec3& a, const glm::dvec3& b) { return glm::length(glm::dvec2(a.x - b.x, a.z - b.z)); };
        for (const auto n : nodes) {
            if (n == 0 || n >= original_.runs.size()) continue;
            const auto& runs = original_.runs[n];
            if (runs.size() != keys.size()) continue;
            const auto same = [&](const Key& k, const WorldKey& run) {
                if (k.world) return *k.world == run;
                return k.note->first == n && k.note->second == std::get<2>(run);
            };
            bool forward = true, backward = true;
            for (std::size_t i = 0; i < keys.size(); ++i) {
                forward = forward && same(keys[i], runs[i]);
                backward = backward && same(keys[i], runs[runs.size() - 1 - i]);
            }
            const auto& [a, m, b] = original_.ends[n];
            if (forward) out.push_back({plan(start, a) + plan(end, b) + plan(middle, m), c, n, false});
            if (backward) out.push_back({plan(start, b) + plan(end, a) + plan(middle, m), c, n, true});
        }
    }

    void number_nodes() {
        auto& ids = out_.ids;
        std::set<std::uint32_t> taken;
        std::uint32_t highest = 0;
        const auto take = [&](const std::uint32_t n) {
            if (n == 0 || taken.contains(n)) return false;
            taken.insert(n);
            highest = (std::max)(highest, n);
            return true;
        };
        std::uint32_t next = 0;
        const auto fresh = [&](std::uint32_t& n) {
            if (n) return;
            if (next == 0) {
                next = (std::max)(in_.ids.next, highest + 1);
                if (original_.tdb) next = (std::max)(next, static_cast<std::uint32_t>(original_.tdb->nodes.size()));
            }
            while (taken.contains(next)) ++next;
            n = next++;
            take(n);
            ++out_.stats.numbers_new;
        };
        const auto kept = [&](const std::string& key, std::uint32_t& n) {
            if (const auto it = in_.ids.nodes.find(key); it != in_.ids.nodes.end() && take(it->second)) {
                n = it->second;
                ++out_.stats.numbers_kept;
                return true;
            }
            return false;
        };

        // The vector nodes. 1. Those of the last build, by both ends.
        for (auto& chain : chains_) {
            chain.key = chain_key(chain);
            if (kept(chain.key, chain.number)) continue;
            if (kept(chain_key_reversed(chain), chain.number)) {
                reverse_chain(chain);
                chain.key = chain_key(chain);
            }
        }
        // 2. A converted route's: its TDB's where its chains of objects are
        // still there, the nearest pairs first.
        if (original_.tdb) {
            std::vector<Candidate> candidates;
            for (std::size_t c = 0; c < chains_.size(); ++c)
                if (!chains_[c].number) original_candidates(c, candidates);
            std::sort(candidates.begin(), candidates.end());
            for (const auto& found : candidates) {
                auto& chain = chains_[found.chain];
                if (chain.number || !take(found.node)) continue;
                if (found.backward) reverse_chain(chain);
                chain.key = chain_key(chain);
                chain.number = found.node;
                ++out_.stats.numbers_original;
            }
        }
        // 3. The last build's by one end (the other end's track extended,
        // cut or split): the number goes on with the start it had.
        {
            std::map<std::string, std::vector<std::pair<std::uint32_t, bool>>> by_end; // an end → (number, its start)
            for (const auto& [key, n] : in_.ids.nodes) {
                if (!key.starts_with("v ") || taken.contains(n)) continue;
                const auto space = key.find(' ', 2);
                if (space == std::string::npos) continue;
                by_end[key.substr(2, space - 2)].emplace_back(n, true);
                by_end[key.substr(space + 1)].emplace_back(n, false);
            }
            for (auto& chain : chains_) {
                if (chain.number) continue;
                const auto& f = chain.steps.front();
                const auto& l = chain.steps.back();
                const auto first = port_key(entry(f)) + "/" + std::to_string(f.path);
                const auto last = port_key(exit(l)) + "/" + std::to_string(l.path);
                for (const auto& [end, its_start] : {std::pair{first, true}, std::pair{last, false}}) {
                    const auto it = by_end.find(end);
                    if (it == by_end.end()) continue;
                    for (const auto& [n, start] : it->second) {
                        if (!take(n)) continue;
                        if (start != its_start) reverse_chain(chain);
                        chain.key = chain_key(chain);
                        chain.number = n;
                        ++out_.stats.numbers_kept;
                        break;
                    }
                    if (chain.number) break;
                }
            }
        }
        for (auto& chain : chains_) fresh(chain.number);

        // The junctions: by their toe; a converted route's by its UiD.
        for (auto& j : junctions_) kept("j " + port_key(j.port), j.number);
        if (original_.tdb)
            for (auto& j : junctions_) {
                if (j.number) continue;
                const auto* link = units_[j.port.first].object->get<scene::MstsLink>();
                if (!link || !units_[j.port.first].piece) continue;
                const auto it = original_.junctions_of.find({link->tile_x, link->tile_z, link->uid});
                if (it == original_.junctions_of.end()) continue;
                const auto& at = units_[j.port.first].connectors[j.port.second].position;
                std::uint32_t best = 0;
                double nearest = 2.0;
                for (const auto n : it->second) {
                    const auto& uid = *original_.tdb->node(n)->uid;
                    const glm::dvec3 p{uid.tile_x * msts_tile_size + uid.x, uid.y, uid.tile_z * msts_tile_size + uid.z};
                    const double d = glm::length(glm::dvec2(p.x - at.x, p.z - at.z));
                    if (d < nearest && !taken.contains(n)) {
                        nearest = d;
                        best = n;
                    }
                }
                if (take(best)) {
                    j.number = best;
                    ++out_.stats.numbers_original;
                }
            }
        for (auto& j : junctions_) fresh(j.number);

        // The ends: by the node they end (its start or end) or the junction
        // whose trunk they stand for; a converted route's by its pins.
        for (auto& e : ends_) kept(end_key(e), e.number);
        if (original_.tdb)
            for (auto& e : ends_) {
                if (e.number || !e.chain) continue;
                const auto& chain = chains_[*e.chain];
                const auto* node = original_.tdb->node(chain.number);
                if (!node || node->kind != formats::TrackNodeKind::vector || node->pins.size() < 2) continue;
                const auto pin = node->pins[e.chain_start ? 0 : 1].node;
                const auto* other = original_.tdb->node(pin);
                if (other && other->kind == formats::TrackNodeKind::end && take(pin)) {
                    e.number = pin;
                    ++out_.stats.numbers_original;
                }
            }
        for (auto& e : ends_) fresh(e.number);

        ids.nodes.clear();
        for (const auto& chain : chains_) ids.nodes[chain.key] = chain.number;
        for (const auto& j : junctions_) ids.nodes["j " + port_key(j.port)] = j.number;
        for (const auto& e : ends_) ids.nodes[end_key(e)] = e.number;
        ids.next = (std::max)({next, highest + 1, in_.ids.next});
        // The ends standing for a missing trunk.
        for (const auto& e : ends_)
            if (e.junction) junctions_[*e.junction].trunk_end = e.number;
    }

    std::string end_key(const EndNode& e) const {
        if (e.chain) return "e " + std::to_string(chains_[*e.chain].number) + (e.chain_start ? " start" : " end");
        return "e j" + std::to_string(junctions_[*e.junction].number);
    }

    // --- the database ------------------------------------------------------

    // Every section of `built` where `was` has it: the same objects, its
    // start within the MSTS sections' imprecision, the same way.
    static bool same_place(const formats::TrackNode& was, const formats::TrackNode& built) {
        if (was.sections.size() != built.sections.size()) return false;
        for (std::size_t i = 0; i < was.sections.size(); ++i) {
            const auto& a = was.sections[i];
            const auto& b = built.sections[i];
            if (a.world_tile_x != b.world_tile_x || a.world_tile_z != b.world_tile_z || a.world_uid != b.world_uid) return false;
            const double dx = (a.tile_x - b.tile_x) * msts_tile_size + a.x - b.x, dz = (a.tile_z - b.tile_z) * msts_tile_size + a.z - b.z;
            if (std::sqrt(dx * dx + dz * dz) > msts_joint_gap || std::abs(a.y - b.y) > msts_joint_gap) return false;
            if (std::abs(wrap(a.heading - b.heading)) > 0.01) return false;
        }
        return true;
    }
    static void continue_pins(formats::TrackNode& node, const Chain& chain, const auto& terminal_node) {
        node.in_pin_count = 1;
        node.out_pin_count = 1;
        node.pins = {terminal_node(chain, true), terminal_node(chain, false)};
    }

    void write_nodes() {
        auto& db = out_.database;
        db.serial = original_.tdb ? original_.tdb->serial : 1;
        std::uint32_t highest = 0;
        for (const auto& c : chains_) highest = (std::max)(highest, c.number);
        for (const auto& j : junctions_) highest = (std::max)(highest, j.number);
        for (const auto& e : ends_) highest = (std::max)(highest, e.number);
        db.nodes.assign(highest + 1, {});
        // The route's own sections, past every number the library has.
        std::uint32_t first = 0;
        for (const auto& [index, _] : in_.sections->sections) first = (std::max)(first, index + 1);
        SectionTable table{.next = first};
        // The own pieces as TrackShapes, past every shape the library has.
        std::uint32_t first_shape = 1;
        for (const auto& [index, _] : in_.sections->shapes) first_shape = (std::max)(first_shape, index + 1);
        std::map<std::string, const Unit*> own_units;
        for (const auto& u : units_)
            if (u.piece && !u.piece_key.empty()) own_units.try_emplace(u.piece_key, &u);
        // Their numbers kept (past the library's), new ones after every
        // number given before.
        std::map<std::string, std::uint32_t> own_shape;
        std::set<std::uint32_t> taken;
        for (const auto& [key, u] : own_units)
            if (const auto it = in_.ids.shapes.find(key); it != in_.ids.shapes.end() && it->second >= first_shape && taken.insert(it->second).second)
                own_shape[key] = it->second;
        std::uint32_t next_shape = (std::max)(first_shape, in_.ids.next_shape);
        for (const auto n : taken) next_shape = (std::max)(next_shape, n + 1);
        for (const auto& [key, u] : own_units)
            if (!own_shape.contains(key)) own_shape[key] = next_shape++;
        out_.ids.shapes = own_shape;
        out_.ids.next_shape = own_units.empty() ? in_.ids.next_shape : (std::max)(next_shape, in_.ids.next_shape);
        std::uint32_t highest_shape = first_shape;
        std::string shapes_text;
        for (const auto& [key, u] : own_units) {
            const auto number = own_shape.at(key);
            highest_shape = (std::max)(highest_shape, number + 1);
            const auto& piece = *u->piece;
            // Its file name: its model's, else its own file's.
            auto file = !piece.model.path.empty() ? piece.model.path : u->piece_file;
            if (const auto slash = file.find_last_of("/\\"); slash != std::string::npos) file.erase(0, slash + 1);
            shapes_text += format("\tTrackShape ( %u\r\n\t\tFileName ( \"%s\" )\r\n\t\tNumPaths ( %zu )\r\n", number, file.c_str(), piece.paths.size());
            // Each path's sections in the piece's own frame.
            Unit local = *u;
            local.position = glm::dvec3(0.0);
            local.rotation = glm::dquat(1.0, 0.0, 0.0, 0.0);
            local.scale = glm::dvec3(1.0);
            for (std::size_t k = 0; k < piece.paths.size(); ++k) {
                std::vector<Laid> laid;
                lay_piece(local, k, false, laid);
                const auto& path = piece.paths[k];
                shapes_text += format("\t\tSectionIdx ( %zu %.4f %.4f %.4f %.6f", laid.size(), path.start.x, path.start.y, path.start.z, path.heading);
                for (const auto& l : laid) shapes_text += format(" %u", table.number(l.section));
                shapes_text += " )\r\n";
            }
            if (piece.main_route) shapes_text += format("\t\tMainRoute ( %u )\r\n", *piece.main_route);
            if (piece.clearance > 0.0f) shapes_text += format("\t\tClearanceDist ( %.3f )\r\n", piece.clearance);
            if (piece.by_hand || u->by_hand) shapes_text += "\t\tManualJunctionShape ( )\r\n";
            shapes_text += "\t)\r\n";
        }
        out_.stats.own_shapes = own_shape.size();
        // Where a chain end attaches: the node there and the pin's direction
        // as the other node reads it.
        const auto terminal_node = [&](const Chain& chain, const bool start) -> formats::TrackPin {
            const auto& t = start ? chain.start : chain.end;
            if (t.kind == End::free) {
                for (const auto& e : ends_)
                    if (e.chain && &chains_[*e.chain] == &chain && e.chain_start == start) return {e.number, 1};
                return {0, 1};
            }
            const auto& j = junctions_[junction_at_.at(t.port)];
            return {j.number, t.kind == End::trunk ? 1u : 0u};
        };
        for (const auto& chain : chains_) {
            auto& node = db.nodes[chain.number];
            node.index = chain.number;
            node.kind = formats::TrackNodeKind::vector;
            // Its objects' stretches along it.
            double along = 0.0;
            for (const auto& l : chain.sections) {
                const auto object = units_[l.unit].object->id();
                if (out_.spans.empty() || out_.spans.back().node != chain.number || out_.spans.back().object != object)
                    out_.spans.push_back({chain.number, along, along, object});
                along += l.section.length;
                out_.spans.back().end = along;
            }
            // Each section with its object's place.
            for (const auto& l : chain.sections) {
                const auto& u = units_[l.unit];
                formats::TrackVectorSection v;
                v.section = l.number.value_or(0);
                v.shape = u.msts_shape.value_or(0);
                v.world_tile_x = u.part->tile_x;
                v.world_tile_z = u.part->tile_z;
                v.world_uid = u.part->uid;
                v.flags1 = l.reversed ? 1 : 0;
                v.flags2 = l.reversed ? 0 : 1;
                const auto p = tile_place(l.section.start);
                v.tile_x = p.tile_x;
                v.tile_z = p.tile_z;
                v.x = static_cast<float>(p.x);
                v.y = static_cast<float>(p.y);
                v.z = static_cast<float>(p.z);
                v.pitch = static_cast<float>(l.section.pitch);
                v.heading = static_cast<float>(l.section.heading);
                node.sections.push_back(v);
                ++out_.stats.sections;
            }
            // A converted route's node where its objects still lie as it
            // had them (within the MSTS sections' imprecision): its own
            // sections as they were, so its paths, activities and signals
            // find the track as RTS did.
            if (const auto* was = original_.tdb ? original_.tdb->node(chain.number) : nullptr;
                was && was->kind == formats::TrackNodeKind::vector && same_place(*was, node)) {
                node.sections = was->sections;
                ++out_.stats.geometry_kept;
                continue_pins(node, chain, terminal_node);
                continue;
            }
            for (std::size_t i = 0; i < node.sections.size(); ++i)
                if (!chain.sections[i].number) node.sections[i].section = table.number(chain.sections[i].section);
            continue_pins(node, chain, terminal_node);
        }
        out_.stats.own_sections = table.count;
        out_.sections_text = "TrackSections ( " + std::to_string(table.next) + "\r\n" + table.text + ")\r\n";
        if (!shapes_text.empty())
            out_.sections_text += "TrackShapes ( " + std::to_string(highest_shape) + "\r\n" + shapes_text + ")\r\n";
        const auto uid_at = [&](const Unit& u, const Connector& c) {
            formats::TrackNodeUid uid;
            uid.world_tile_x = u.part->tile_x;
            uid.world_tile_z = u.part->tile_z;
            uid.world_uid = u.part->uid;
            const auto p = tile_place(c.position);
            uid.tile_x = p.tile_x;
            uid.tile_z = p.tile_z;
            uid.x = static_cast<float>(p.x);
            uid.y = static_cast<float>(p.y);
            uid.z = static_cast<float>(p.z);
            uid.heading = static_cast<float>(wrap(c.heading + pi));
            return uid;
        };
        // A pin to a chain from a node at one of its ends.
        const auto pin_to = [&](const std::size_t c, const Port& port) -> formats::TrackPin {
            const auto& chain = chains_[c];
            const bool starts_here = entry(chain.steps.front()) == port || (chain.start.kind != End::free && chain.start.port == port);
            return {chain.number, starts_here ? 1u : 0u};
        };
        // A converted route's junction or end where it was: its UiD as it was.
        const auto kept_uid = [&](const std::uint32_t number, const formats::TrackNodeKind kind, formats::TrackNodeUid uid) {
            const auto* was = original_.tdb ? original_.tdb->node(number) : nullptr;
            if (!was || was->kind != kind || !was->uid) return uid;
            const auto& o = *was->uid;
            const double dx = (o.tile_x - uid.tile_x) * msts_tile_size + o.x - uid.x, dz = (o.tile_z - uid.tile_z) * msts_tile_size + o.z - uid.z;
            if (o.world_tile_x != uid.world_tile_x || o.world_tile_z != uid.world_tile_z || o.world_uid != uid.world_uid
                || std::sqrt(dx * dx + dz * dz) > msts_joint_gap)
                return uid;
            return o;
        };
        for (const auto& j : junctions_) {
            auto& node = db.nodes[j.number];
            node.index = j.number;
            node.kind = formats::TrackNodeKind::junction;
            const auto& u = units_[j.port.first];
            node.junction_shape = u.msts_shape.value_or(0);
            if (const auto own = own_shape.find(u.piece_key); !u.msts_shape && own != own_shape.end()) node.junction_shape = own->second;
            out_.spans.push_back({j.number, 0.0, 0.0, u.object->id()});
            node.uid = kept_uid(j.number, node.kind, uid_at(u, u.connectors[j.port.second]));
            // A converted route's junction: its other two numbers as they were.
            if (const auto* was = original_.tdb ? original_.tdb->node(j.number) : nullptr;
                was && was->kind == formats::TrackNodeKind::junction && was->junction_shape == node.junction_shape) {
                node.junction_first = was->junction_first;
                node.junction_last = was->junction_last;
            }
            node.in_pin_count = 1;
            node.out_pin_count = static_cast<std::uint32_t>(j.branches.size());
            if (j.trunk) {
                // The trunk chain ends at the port linked to the junction.
                const auto& chain = chains_[*j.trunk];
                node.pins.push_back({chain.number, chain.start.kind == End::trunk && chain.start.port == j.port ? 1u : 0u});
            } else {
                node.pins.push_back({j.trunk_end, 1});
            }
            for (const auto c : j.branches) node.pins.push_back(pin_to(c, j.port));
        }
        for (const auto& e : ends_) {
            auto& node = db.nodes[e.number];
            node.index = e.number;
            node.kind = formats::TrackNodeKind::end;
            const auto& u = units_[e.port.first];
            node.uid = kept_uid(e.number, node.kind, uid_at(u, u.connectors[e.port.second]));
            node.in_pin_count = 1;
            node.out_pin_count = 0;
            if (e.chain) node.pins.push_back({chains_[*e.chain].number, e.chain_start ? 1u : 0u});
            else node.pins.push_back({junctions_[*e.junction].number, 1});
        }
    }

    // --- the items ---------------------------------------------------------

    void locate_steps() {
        for (std::size_t c = 0; c < chains_.size(); ++c) {
            const auto& chain = chains_[c];
            std::size_t i = 0;
            double along = 0.0;
            for (const auto& step : chain.steps) {
                StepPlace place{c, along, 0.0, step.reversed};
                while (i < chain.sections.size() && chain.sections[i].unit == step.unit) {
                    place.length += chain.sections[i].section.length;
                    ++i;
                }
                along += place.length;
                step_place_.try_emplace({step.unit, static_cast<std::uint32_t>(step.path)}, place);
            }
        }
    }

    // A unit's path's own length (its geometry's, not as laid).
    double unit_path_length(const Unit& u, const std::uint32_t path) const {
        if (u.piece) return path < u.piece->paths.size() ? path_length(u.piece->paths[path]) : 0.0;
        if (u.alignment) return u.alignment->plan.length;
        if (u.formula) return u.formula->length();
        if (u.run) return u.run->length();
        return 0.0;
    }

    // A line's run: the distance along its own track at the axis's s.
    static double sigma_at(const BundleRun& run, const double s) {
        const auto& samples = run.samples;
        if (samples.empty()) return 0.0;
        const auto it = std::lower_bound(samples.begin(), samples.end(), s, [](const BundleSample& a, const double v) { return a.s < v; });
        if (it == samples.begin()) return 0.0;
        if (it == samples.end()) return samples.back().sigma - samples.front().sigma;
        const auto& b = *it;
        const auto& a = *(it - 1);
        const double t = b.s > a.s ? (s - a.s) / (b.s - a.s) : 0.0;
        return a.sigma + (b.sigma - a.sigma) * t - samples.front().sigma;
    }

    // A place on a track object's path (TrackAttachment's) in the chains:
    // its step and its offset along the chain.
    std::optional<std::pair<StepPlace, double>> locate(const scene::ObjectId object, const std::uint32_t path, const double distance) const {
        std::optional<std::size_t> unit;
        std::uint32_t unit_path = path;
        double along = distance;
        if (const auto it = unit_of_.find(object); it != unit_of_.end()) {
            unit = it->second;
        } else if (const auto line = line_of_.find(object); line != line_of_.end()) {
            for (const auto u : line->second) {
                const auto* run = units_[u].run;
                if (!run || units_[u].part->kind != TrackPart::Kind::run || run->track != path) continue;
                if (distance < run->from - 1e-6 || distance > run->to + 1e-6) continue;
                unit = u;
                unit_path = 0;
                along = sigma_at(*run, distance);
                break;
            }
        }
        if (!unit) return std::nullopt;
        const auto place = step_place_.find({*unit, unit_path});
        if (place == step_place_.end()) return std::nullopt;
        const double length = unit_path_length(units_[*unit], unit_path);
        const double share = length > 0.0 ? std::clamp(along / length, 0.0, 1.0) : 0.0;
        const auto& sp = place->second;
        return std::pair{sp, sp.start + (sp.reversed ? 1.0 - share : share) * sp.length};
    }

    LinePoint chain_point(const Chain& chain, double offset) const {
        for (std::size_t i = 0; i < chain.sections.size(); ++i) {
            const auto& l = chain.sections[i];
            if (offset <= l.section.length || i + 1 == chain.sections.size()) return section_point(l.section, std::clamp(offset, 0.0, l.section.length));
            offset -= l.section.length;
        }
        return {};
    }

    // The scene's signal heads and speed posts' items: their numbers, their
    // places.
    void scene_heads() {
        using Kind = formats::TrackItemKind;
        for (const auto* object : in_.scene->ordered())
            if (const auto* owned = object->get<TrackItemsOwned>())
                for (const auto& kind : owned->kinds)
                    for (const auto k : {Kind::signal, Kind::speed_post, Kind::level_crossing, Kind::platform, Kind::siding})
                        if (kind == formats::to_string(k)) owned_.insert(k);
        const auto* tdb = original_.tdb;
        const auto tdb_kind = [&](const std::uint32_t id) -> std::optional<Kind> {
            if (!tdb || id >= tdb->items.size()) return std::nullopt;
            return tdb->items[id].kind;
        };
        struct Want {
            const scene::Object* object;
            Kind kind = Kind::signal;
            std::uint32_t index = 0;               // a head's sub-object, a post's item
            const SignalHead* head = nullptr;
            const TrackSpeedPost* post = nullptr;
            const SpeedPostItem* post_item = nullptr;
            const TrackPlatform* platform = nullptr;
            const TrackSiding* siding = nullptr;
            std::optional<std::uint32_t> item;
            bool carried = false;                  // kept as the TDB has it
            std::optional<OnNode> on;              // where its attachment puts it
            std::optional<double> travel;          // a post's: the way its trains run
        };
        // A key's other kind: an item of another kind (or none) in the TDB.
        const auto other_kind = [&](const Want& w, const std::uint32_t id) {
            const auto k = tdb_kind(id);
            return k && *k != w.kind;
        };
        std::vector<Want> wants;
        for (const auto* object : in_.scene->ordered()) {
            if (object->parent() || !object->active_in_hierarchy()) continue;
            const auto* attachment = object->get<TrackAttachment>();
            if (const auto* signal = object->get<TrackSignal>()) {
                for (const auto& head : signal->heads) {
                    Want w{object, Kind::signal, head.sub_object, &head};
                    w.item = head.item;
                    w.carried = head.kept || !attachment;
                    if (!w.carried)
                        if (const auto where = locate(attachment->track.id, attachment->path, attachment->distance + head.offset)) {
                            const auto& chain = chains_[where->first.chain];
                            const bool along_path = attachment->reversed == head.backward;
                            w.on = OnNode{chain.number, where->second, along_path != where->first.reversed, chain_point(chain, where->second).at};
                        }
                    wants.push_back(w);
                }
            } else if (const auto* post = object->get<TrackSpeedPost>()) {
                // The way its trains run: its attachment's facing.
                std::optional<double> travel;
                if (attachment)
                    if (const auto where = locate(attachment->track.id, attachment->path, attachment->distance)) {
                        const auto& chain = chains_[where->first.chain];
                        const bool along_node = (!attachment->reversed) != where->first.reversed;
                        travel = chain_point(chain, where->second).heading + (along_node ? 0.0 : std::numbers::pi);
                    }
                for (std::uint32_t k = 0; k < post->items.size(); ++k) {
                    const auto& item = post->items[k];
                    Want w{object, Kind::speed_post, k, nullptr, post, &item};
                    w.item = item.item;
                    w.carried = item.kept;
                    w.travel = travel;
                    if (!w.carried)
                        if (const auto where = locate(item.track.id, item.path, item.distance)) {
                            const auto& chain = chains_[where->first.chain];
                            const auto p = chain_point(chain, where->second);
                            w.on = OnNode{chain.number, where->second, !travel || std::cos(p.heading - *travel) >= 0.0, p.at};
                        }
                    wants.push_back(w);
                }
            } else if (const auto* crossing = object->get<TrackLevelCrossing>()) {
                for (std::uint32_t k = 0; k < crossing->items.size(); ++k) {
                    const auto& item = crossing->items[k];
                    Want w{object, Kind::level_crossing, k};
                    w.item = item.item;
                    w.carried = item.kept;
                    if (!w.carried)
                        if (const auto where = locate(item.track.id, item.path, item.distance)) {
                            const auto& chain = chains_[where->first.chain];
                            w.on = OnNode{chain.number, where->second, true, chain_point(chain, where->second).at};
                        }
                    wants.push_back(w);
                }
            } else if (object->get<TrackPlatform>() || object->get<TrackSiding>()) {
                // Its first end where its attachment is, its last `length`
                // metres on the way it faces, on that node.
                const auto* platform = object->get<TrackPlatform>();
                const auto* siding = platform ? nullptr : object->get<TrackSiding>();
                const bool kept = platform ? platform->kept : siding->kept;
                const double length = platform ? platform->length : siding->length;
                const auto first_item = platform ? platform->first_item : siding->first_item;
                const auto last_item = platform ? platform->last_item : siding->last_item;
                std::optional<OnNode> first_on, last_on;
                if (!kept && attachment)
                    if (const auto where = locate(attachment->track.id, attachment->path, attachment->distance)) {
                        const auto& chain = chains_[where->first.chain];
                        const bool along = (!attachment->reversed) != where->first.reversed;
                        const double from = where->second, to = from + (along ? length : -length);
                        const double last = std::clamp(to, 0.0, chain.length);
                        if (std::abs(last - to) > item_same)
                            issue(TrackBuildIssueKind::span_past_node, "%s: its track node ends %s m short of its far end: that end put at the node's end",
                                  {object->name, std::to_string(static_cast<long long>(std::lround(std::abs(last - to))))}, chain_point(chain, last).at,
                                  {object->id()});
                        first_on = OnNode{chain.number, from, along, chain_point(chain, from).at};
                        last_on = OnNode{chain.number, last, along, chain_point(chain, last).at};
                    }
                for (std::uint32_t end = 0; end < 2; ++end) {
                    if (kept && end == 1 && !last_item) continue; // a lone item kept
                    Want w{object, platform ? Kind::platform : Kind::siding, end};
                    w.platform = platform;
                    w.siding = siding;
                    w.item = end == 0 ? first_item : last_item;
                    w.carried = kept;
                    w.on = end == 0 ? first_on : last_on;
                    wants.push_back(w);
                }
            }
        }
        const auto same_place = [](const Want& a, const Want& b) {
            if (a.carried || b.carried) return a.carried && b.carried;
            if (a.kind != b.kind || !a.on || !b.on) return false;
            return a.on->node == b.on->node && std::abs(a.on->offset - b.on->offset) < item_same
                   && (a.kind != formats::TrackItemKind::signal || a.on->forward == b.on->forward);
        };
        const auto key_of = [](const Want& w) {
            switch (w.kind) {
            case Kind::signal: return signal_head_key(w.object->id(), w.index);
            case Kind::level_crossing: return crossing_item_key(w.object->id(), w.index);
            case Kind::platform: return span_item_key(w.object->id(), false, w.index);
            case Kind::siding: return span_item_key(w.object->id(), true, w.index);
            default: return speed_post_item_key(w.object->id(), w.index);
            }
        };
        std::vector<std::optional<std::uint32_t>> ids(wants.size());
        std::vector<bool> shared(wants.size(), false);
        std::map<std::uint32_t, std::size_t> taken; // by the one first named it
        // Their own numbers first. One an earlier one took: shared when both
        // stand at one place (RTS's signals may name one item; a copy left
        // where it was), else a new one; one of another kind's item, a new
        // one.
        for (std::size_t i = 0; i < wants.size(); ++i) {
            const auto& item = wants[i].item;
            if (!item || other_kind(wants[i], *item)) continue;
            if (const auto [it, first] = taken.try_emplace(*item, i); first) {
                ids[i] = *item;
            } else if (same_place(wants[it->second], wants[i])) {
                ids[i] = *item;
                shared[i] = true;
            }
        }
        // Then the numbers given before, then new ones past the table.
        std::vector<bool> given(wants.size(), false);
        for (std::size_t i = 0; i < wants.size(); ++i) {
            if (ids[i]) continue;
            const auto it = in_.ids.items.find(key_of(wants[i]));
            if (it != in_.ids.items.end() && !other_kind(wants[i], it->second) && taken.try_emplace(it->second, i).second) {
                ids[i] = it->second;
                given[i] = true;
            }
        }
        std::uint32_t next = (std::max)(in_.ids.next_item, tdb ? static_cast<std::uint32_t>(tdb->items.size()) : 0u);
        if (!taken.empty()) next = (std::max)(next, taken.rbegin()->first + 1);
        bool any_given = false;
        for (std::size_t i = 0; i < wants.size(); ++i) {
            if (!ids[i]) {
                while (taken.contains(next) || tdb_kind(next)) ++next;
                ids[i] = next++;
                taken.emplace(*ids[i], i);
                given[i] = true;
                ++out_.stats.scene_items_new;
            }
            if (given[i]) {
                out_.ids.items[key_of(wants[i])] = *ids[i];
                any_given = true;
            }
        }
        out_.ids.next_item = any_given ? (std::max)(in_.ids.next_item, next) : in_.ids.next_item;
        // Each placed where its attachment puts it (a shared one by the
        // one that named it first); a kept one as the TDB has it.
        for (std::size_t i = 0; i < wants.size(); ++i) {
            const auto& w = wants[i];
            const auto id = *ids[i];
            out_.item_numbers[{w.object->id(), w.index}] = id;
            claimed_.insert(id);
            const auto k = tdb_kind(id);
            if (shared[i] || (w.carried && k && *k == w.kind)) continue;
            ++out_.stats.scene_items;
            if (!w.on) {
                ++out_.stats.scene_items_off;
                const char* message = "%s: speed post item %s (item %s) is not on built track: left off it";
                if (w.kind == Kind::signal) message = "%s: signal head %s (item %s) is not on built track: left off it";
                else if (w.kind == Kind::level_crossing) message = "%s: level crossing item %s (item %s) is not on built track: left off it";
                else if (w.kind == Kind::platform || w.kind == Kind::siding) message = "%s: end %s (item %s) is not on built track: left off it";
                issue(TrackBuildIssueKind::item_off_track, message, {w.object->name, std::to_string(w.index), std::to_string(id)},
                      w.object->transform().position, {w.object->id()}, id);
            }
            if (w.kind == Kind::signal) head_items_.push_back({id, w.head, w.on, w.object->id()});
            else if (w.kind == Kind::speed_post) post_items_.push_back({id, w.post, w.post_item, w.on, w.object->id(), w.travel});
            else if (w.kind == Kind::level_crossing) crossing_items_.push_back({id, w.on, w.object->id()});
            else span_items_.push_back({id, w.index, w.platform, w.siding, w.on, w.object->id()});
        }
    }

    // A chain's step as a head's way names it: its object and path (a
    // line's: its track); none for a line's links and crossovers.
    std::optional<std::pair<scene::ObjectId, std::uint32_t>> step_way(const Step& step) const {
        const auto& u = units_[step.unit];
        switch (u.part->kind) {
        case TrackPart::Kind::piece:
        case TrackPart::Kind::piece_path: return std::pair{u.object->id(), static_cast<std::uint32_t>(step.path)};
        case TrackPart::Kind::curve: return std::pair{u.object->id(), 0u};
        case TrackPart::Kind::run: return u.run ? std::optional{std::pair{u.object->id(), u.run->track}} : std::nullopt;
        default: return std::nullopt;
        }
    }

    // The switches each way names (a branch's step at its junction: RTS's
    // link is the junction a head's way last passes, facing it into that
    // branch or trailing it out of it).
    void index_switch_ways() {
        const auto& nodes = out_.database.nodes;
        std::map<std::uint32_t, const Chain*> built;
        for (const auto& c : chains_) built[c.number] = &c;
        for (const auto& node : nodes) {
            if (node.kind != formats::TrackNodeKind::junction) continue;
            for (std::uint32_t b = 0; b + 1 < node.pins.size(); ++b) {
                const auto branch = node.pins[1 + b].node;
                const auto it = built.find(branch);
                if (branch >= nodes.size() || nodes[branch].kind != formats::TrackNodeKind::vector || nodes[branch].pins.size() < 2
                    || it == built.end() || it->second->steps.empty())
                    continue;
                const bool from_start = nodes[branch].pins[0].node == node.index;
                if (const auto way = step_way(from_start ? it->second->steps.front() : it->second->steps.back()))
                    out_.switch_ways[*way].emplace_back(node.index, b);
            }
        }
    }

    // A head's link (TrSignalDir: junction, 1, branch, 0) worked out from its
    // way: the switch whose branch begins with it, when the head's trains
    // reach it along the built nodes (into that branch facing it, or out of
    // it trailing it) within link_reach. None: no switch's branch, or not
    // ahead of the head.
    std::optional<SignalLink> way_link(const OnNode& on, const SignalHead& head, const std::map<std::uint32_t, const Chain*>& built) {
        constexpr double link_reach = 10000.0;
        const auto& nodes = out_.database.nodes;
        const auto vector_node = [&](const std::uint32_t n) { return n < nodes.size() && nodes[n].kind == formats::TrackNodeKind::vector && nodes[n].pins.size() >= 2; };
        const auto candidates = out_.switch_ways.find({head.route.id, head.route_path});
        if (candidates == out_.switch_ways.end()) return std::nullopt;
        const auto length_of = [&](const std::uint32_t n) {
            const auto it = built.find(n);
            return it == built.end() ? 0.0 : it->second->length;
        };
        struct At {
            std::uint32_t node;
            bool forward;
            double walked;
        };
        std::vector<At> stack{{on.node, on.forward, on.forward ? length_of(on.node) - on.offset : on.offset}};
        std::set<std::pair<std::uint32_t, bool>> seen;
        while (!stack.empty()) {
            const auto [node, forward, walked] = stack.back();
            stack.pop_back();
            if (walked > link_reach || !vector_node(node) || !seen.emplace(node, forward).second) continue;
            const auto at = nodes[node].pins[forward ? 1 : 0].node;
            if (at >= nodes.size() || nodes[at].kind != formats::TrackNodeKind::junction || nodes[at].pins.size() < 2) continue;
            const auto& junction = nodes[at];
            const bool facing = junction.pins[0].node == node;
            for (const auto& [j, b] : candidates->second)
                if (j == at && (facing || junction.pins[1 + b].node == node)) return SignalLink{at, {1u, b, 0u}};
            const auto go = [&](const std::uint32_t next) {
                if (vector_node(next)) stack.push_back({next, nodes[next].pins[0].node == at, walked + length_of(next)});
            };
            if (facing)
                for (std::size_t k = 1; k < junction.pins.size(); ++k) go(junction.pins[k].node);
            else
                go(junction.pins[0].node);
        }
        return std::nullopt;
    }

    void place_items() {
        auto& db = out_.database;
        static const formats::TrackDatabase none;
        const auto& tdb = original_.tdb ? *original_.tdb : none;
        db.items = tdb.items;
        out_.stats.items = 0;
        // The scene's items by number: where they are, whether their way
        // counts (a signal's; a speed post's angle says its own).
        std::map<std::uint32_t, std::pair<const std::optional<OnNode>*, bool>> from_scene;
        for (const auto& h : head_items_) from_scene[h.id] = {&h.on, true};
        for (const auto& p : post_items_) from_scene[p.id] = {&p.on, false};
        for (const auto& s : span_items_) from_scene[s.id] = {&s.on, false};
        for (const auto& c : crossing_items_) from_scene[c.id] = {&c.on, false};
        std::set<std::uint32_t> where_they_were;
        // The built chains by number.
        std::map<std::uint32_t, const Chain*> built;
        for (const auto& c : chains_) built[c.number] = &c;
        // The centre lines for putting items again: points every 2 m.
        struct Mark {
            std::uint32_t node;
            double offset;
            glm::dvec3 at;
            double heading;
        };
        std::vector<Mark> marks;
        constexpr double cell = 16.0;
        std::unordered_map<long long, std::vector<std::size_t>> grid;
        const auto key = [&](const double x, const double z) {
            return (static_cast<long long>(std::floor(x / cell)) << 32) ^ static_cast<long long>(static_cast<std::uint32_t>(std::floor(z / cell)));
        };
        for (const auto& c : chains_) {
            double offset = 0.0;
            for (const auto& l : c.sections) {
                const int n = (std::max)(1, static_cast<int>(std::ceil(l.section.length / 2.0)));
                for (int k = 0; k <= n; ++k) {
                    const double s = l.section.length * k / n;
                    const auto p = section_point(l.section, s);
                    grid[key(p.at.x, p.at.z)].push_back(marks.size());
                    marks.push_back({c.number, offset + s, p.at, p.heading});
                }
                offset += l.section.length;
            }
        }
        const auto original_heading = [&](const formats::TrackNode& node, double offset) -> std::optional<double> {
            for (const auto& v : node.sections) {
                const auto* d = in_.sections->section(v.section);
                if (!d) return std::nullopt;
                if (offset <= d->length) return section_point(fitted_of(v, *d), offset).heading;
                offset -= d->length;
            }
            return std::nullopt;
        };
        std::map<std::uint32_t, std::vector<std::pair<double, std::uint32_t>>> refs;
        std::set<std::uint32_t> moved_into;
        for (const auto& node : tdb.nodes) {
            if (node.index == 0 || node.kind != formats::TrackNodeKind::vector || node.items.empty()) continue;
            const auto it = built.find(node.index);
            const bool same = it != built.end() && std::abs(it->second->length - original_.lengths[node.index]) < 0.01;
            for (const auto id : node.items) {
                if (id >= db.items.size()) continue;
                // The scene's: where the TDB had it (this node, within a
                // centimetre, the same way), the TDB's item as it was;
                // placed below else.
                if (const auto s = from_scene.find(id); s != from_scene.end()) {
                    const auto& on = *s->second.first;
                    const auto& was = tdb.items[id];
                    if (same && on && on->node == node.index && std::abs(on->offset - was.distance) < item_same
                        && (!s->second.second || on->forward == (was.signal_direction == 0))) {
                        refs[node.index].emplace_back(was.distance, id);
                        where_they_were.insert(id);
                        ++out_.stats.scene_items_same;
                    }
                    continue;
                }
                // A kind the scene holds that no head names: its object gone.
                if (owned_.contains(tdb.items[id].kind) && !claimed_.contains(id)) {
                    ++out_.stats.items_dropped;
                    continue;
                }
                ++out_.stats.items;
                auto& item = db.items[id];
                if (same) {
                    refs[node.index].emplace_back(item.distance, id);
                    ++out_.stats.items_kept;
                    continue;
                }
                const glm::dvec3 at{item.tile_x * msts_tile_size + item.x, item.y, item.tile_z * msts_tile_size + item.z};
                const Mark* best = nullptr;
                double nearest = item_reach;
                const auto cx = static_cast<long long>(std::floor(at.x / cell)), cz = static_cast<long long>(std::floor(at.z / cell));
                for (long long gx = cx - 1; gx <= cx + 1; ++gx)
                    for (long long gz = cz - 1; gz <= cz + 1; ++gz) {
                        const auto g = grid.find((gx << 32) ^ static_cast<long long>(static_cast<std::uint32_t>(gz)));
                        if (g == grid.end()) continue;
                        for (const auto m : g->second) {
                            const double d = glm::length(glm::dvec2(marks[m].at.x - at.x, marks[m].at.z - at.z));
                            if (d < nearest + 2.0 && (!best || d < glm::length(glm::dvec2(best->at.x - at.x, best->at.z - at.z)))) best = &marks[m];
                        }
                    }
                // Projected on the centre line there.
                if (best) {
                    const glm::dvec2 along{std::sin(best->heading), std::cos(best->heading)};
                    const glm::dvec2 off{at.x - best->at.x, at.z - best->at.z};
                    const double ahead = glm::dot(off, along);
                    const double aside = std::abs(off.x * along.y - off.y * along.x);
                    if (aside > item_reach || std::abs(ahead) > 2.5) best = nullptr;
                    else {
                        const double offset = (std::max)(0.0, best->offset + ahead);
                        // A signal turned with its track.
                        if (item.kind == formats::TrackItemKind::signal)
                            if (const auto was = original_heading(node, item.distance))
                                if (std::cos(*was - best->heading) < 0.0) item.signal_direction = item.signal_direction ? 0u : 1u;
                        item.distance = static_cast<float>(offset);
                        refs[best->node].emplace_back(offset, id);
                        moved_into.insert(best->node);
                        ++out_.stats.items_moved;
                        issue(TrackBuildIssueKind::item_moved, "track item %s (%s) put again on the track: its track changed",
                              {std::to_string(id), formats::to_string(item.kind)}, at, {}, id);
                        continue;
                    }
                }
                ++out_.stats.items_lost;
                issue(TrackBuildIssueKind::item_lost, "track item %s (%s) refers to track that is gone: left off the track",
                      {std::to_string(id), formats::to_string(item.kind)}, at, {}, id);
            }
        }
        // The scene's items: their records (an edited head's type, flags,
        // links), where their attachments put them.
        for (const auto& h : head_items_) {
            while (db.items.size() <= h.id) {
                formats::TrackItem empty;
                empty.id = static_cast<std::uint32_t>(db.items.size());
                empty.keyword = "EmptyItem";
                db.items.push_back(std::move(empty));
            }
            auto& item = db.items[h.id];
            if (item.kind != formats::TrackItemKind::signal) {
                item = {};
                item.id = h.id;
                item.kind = formats::TrackItemKind::signal;
                item.keyword = "SignalItem";
                item.data_flags = 2;
            }
            item.name = h.head->type;
            item.signal_flags = h.head->flags;
            item.signal_angle = h.head->angle;
            item.signal_directions.clear();
            auto links = h.head->links;
            // Its link from its way: a new or moved head's (one left where
            // the TDB has it keeps RTS's, its link only checked).
            const bool where_it_was = where_they_were.contains(h.id);
            if (h.head->route.id != 0 && h.on) {
                const auto link = way_link(*h.on, *h.head, built);
                if (where_it_was) {
                    ++out_.stats.head_links_kept;
                    if (link && links.size() == 1 && links[0].junction == link->junction && links[0].values[1] == link->values[1])
                        ++out_.stats.head_links_kept_same;
                    if (!link) ++out_.stats.head_links_kept_unreached;
                    // None written for it: the way's.
                    if (link && links.empty()) links = {*link};
                } else if (link) {
                    links = {*link};
                    ++out_.stats.head_links;
                } else {
                    ++out_.stats.head_ways_lost;
                    const auto* object = in_.scene->find(h.object);
                    issue(TrackBuildIssueKind::head_way_not_found, "%s: signal head %s (item %s): its way is not ahead of it on the built track: its links left as they were",
                          {object ? object->name : std::string(), std::to_string(h.head->sub_object), std::to_string(h.id)}, h.on->at, {h.object}, h.id);
                }
            }
            for (const auto& link : links) item.signal_directions.push_back({link.junction, {link.values[0], link.values[1], link.values[2]}});
            if (where_it_was || !h.on) continue;
            item.signal_direction = h.on->forward ? 0u : 1u;
            item.distance = static_cast<float>(h.on->offset);
            const auto place = tile_place(h.on->at);
            item.has_position = true;
            item.tile_x = place.tile_x;
            item.tile_z = place.tile_z;
            item.x = static_cast<float>(place.x);
            item.y = static_cast<float>(place.y);
            item.z = static_cast<float>(place.z);
            item.has_rdata = true;
            item.rdata[0] = item.x;
            item.rdata[1] = item.y;
            item.rdata[2] = item.z;
            item.rdata_tile[0] = item.tile_x;
            item.rdata_tile[1] = item.tile_z;
            refs[h.on->node].emplace_back(h.on->offset, h.id);
            moved_into.insert(h.on->node);
        }
        // The speed posts' items: what the post says, its angle (the one it
        // has while it faces the trains that angle is for, else its
        // facing's), where their attachments put them.
        for (const auto& p : post_items_) {
            while (db.items.size() <= p.id) {
                formats::TrackItem empty;
                empty.id = static_cast<std::uint32_t>(db.items.size());
                empty.keyword = "EmptyItem";
                db.items.push_back(std::move(empty));
            }
            auto& item = db.items[p.id];
            if (item.kind != formats::TrackItemKind::speed_post) {
                item = {};
                item.id = p.id;
                item.kind = formats::TrackItemKind::speed_post;
                item.keyword = "SpeedPostItem";
                item.data_flags = 6;
            }
            const bool where_it_was = where_they_were.contains(p.id);
            float angle = p.post->angle.value_or(p.travel ? speed_post_angle(*p.travel) : 0.0f);
            if (p.travel && p.post->angle) {
                const double agree = std::cos(speed_post_travel(angle) - *p.travel);
                if (!(agree > 0.5 || (where_it_was && agree > 0.0))) angle = speed_post_angle(*p.travel);
            }
            item.speed_post_data = speed_post_data(*p.post, *p.item, angle);
            if (where_it_was || !p.on) continue;
            item.distance = static_cast<float>(p.on->offset);
            const auto place = tile_place(p.on->at);
            item.has_position = true;
            item.tile_x = place.tile_x;
            item.tile_z = place.tile_z;
            item.x = static_cast<float>(place.x);
            item.y = static_cast<float>(place.y);
            item.z = static_cast<float>(place.z);
            item.has_rdata = true;
            item.rdata[0] = item.x;
            item.rdata[1] = item.y;
            item.rdata[2] = item.z;
            item.rdata_tile[0] = item.tile_x;
            item.rdata_tile[1] = item.tile_z;
            item.has_pdata = true;
            item.pdata[0] = item.x;
            item.pdata[1] = item.z;
            item.pdata_tile[0] = item.tile_x;
            item.pdata_tile[1] = item.tile_z;
            refs[p.on->node].emplace_back(p.on->offset, p.id);
            moved_into.insert(p.on->node);
        }
        const auto item_for = [&](const std::uint32_t id, const formats::TrackItemKind kind, const char* keyword, const std::uint32_t data_flags) -> formats::TrackItem& {
            while (db.items.size() <= id) {
                formats::TrackItem empty;
                empty.id = static_cast<std::uint32_t>(db.items.size());
                empty.keyword = "EmptyItem";
                db.items.push_back(std::move(empty));
            }
            auto& item = db.items[id];
            if (item.kind != kind) {
                item = {};
                item.id = id;
                item.kind = kind;
                item.keyword = keyword;
                item.data_flags = data_flags;
            }
            return item;
        };
        const auto put_at = [&](formats::TrackItem& item, const OnNode& on, const bool pdata) {
            item.distance = static_cast<float>(on.offset);
            const auto place = tile_place(on.at);
            item.has_position = true;
            item.tile_x = place.tile_x;
            item.tile_z = place.tile_z;
            item.x = static_cast<float>(place.x);
            item.y = static_cast<float>(place.y);
            item.z = static_cast<float>(place.z);
            item.has_rdata = true;
            item.rdata[0] = item.x;
            item.rdata[1] = item.y;
            item.rdata[2] = item.z;
            item.rdata_tile[0] = item.tile_x;
            item.rdata_tile[1] = item.tile_z;
            item.has_pdata = pdata;
            if (pdata) {
                item.pdata[0] = item.x;
                item.pdata[1] = item.z;
                item.pdata_tile[0] = item.tile_x;
                item.pdata_tile[1] = item.tile_z;
            }
            refs[on.node].emplace_back(on.offset, item.id);
            moved_into.insert(on.node);
        };
        // The platforms' and sidings' ends: their fields, each naming the
        // other, the first's flags 0, the last's 0xFFFF0000.
        for (const auto& s : span_items_) {
            auto& item = s.platform ? item_for(s.id, formats::TrackItemKind::platform, "PlatformItem", 2)
                                    : item_for(s.id, formats::TrackItemKind::siding, "SidingItem", 2);
            const auto other = out_.item_numbers.find({s.object, s.end == 0 ? 1u : 0u});
            item.linked = other != out_.item_numbers.end() ? other->second : 0xFFFFFFFFu;
            item.item_flags = s.end == 0 ? 0u : span_last_flags;
            item.name = s.platform ? s.platform->name : s.siding->name;
            if (s.platform) {
                item.station = s.platform->station;
                item.station_code = formats::take_station_code(item.station);
                item.min_wait = s.platform->min_wait;
                item.passengers = s.platform->passengers;
            }
            if (where_they_were.contains(s.id) || !s.on) continue;
            put_at(item, *s.on, false);
        }
        // The level crossings' items: where their attachments put them.
        for (const auto& c : crossing_items_) {
            auto& item = item_for(c.id, formats::TrackItemKind::level_crossing, "LevelCrItem", 6);
            if (where_they_were.contains(c.id) || !c.on) continue;
            put_at(item, *c.on, true);
        }
        for (auto& [n, list] : refs) {
            if (moved_into.contains(n)) std::stable_sort(list.begin(), list.end());
            auto& node = db.nodes[n];
            for (const auto& [offset, id] : list) node.items.push_back(id);
        }
    }
};

} // namespace

std::string track_build_issue_message(const TrackBuildIssue& issue) {
    std::string out;
    std::size_t next = 0;
    for (std::size_t i = 0; i < issue.message.size(); ++i) {
        if (issue.message[i] == '%' && i + 1 < issue.message.size() && issue.message[i + 1] == 's') {
            out += next < issue.arguments.size() ? issue.arguments[next] : std::string();
            ++next;
            ++i;
        } else {
            out += issue.message[i];
        }
    }
    return out;
}

std::string save_track_ids(const TrackIds& ids) {
    std::string out = "// The track's node numbers (docs/editor.md, stage 4, part 6): kept from\n"
                      "// build to build by their ends; a number once given is not given again.\n"
                      "{\n  format: \"openrts.track_ids\",\n  version: 1,\n";
    out += "  next: " + std::to_string(ids.next) + ",\n  nodes: {\n";
    for (const auto& [key, n] : ids.nodes) out += "    " + json5::quote(key) + ": " + std::to_string(n) + ",\n";
    out += "  },\n";
    // The route's own TrackShapes (part 7).
    if (!ids.shapes.empty() || ids.next_shape) {
        out += "  next_shape: " + std::to_string(ids.next_shape) + ",\n  shapes: {\n";
        for (const auto& [key, n] : ids.shapes) out += "    " + json5::quote(key) + ": " + std::to_string(n) + ",\n";
        out += "  },\n";
    }
    // The items' numbers given (stage 5).
    if (!ids.items.empty() || ids.next_item) {
        out += "  next_item: " + std::to_string(ids.next_item) + ",\n  items: {\n";
        for (const auto& [key, n] : ids.items) out += "    " + json5::quote(key) + ": " + std::to_string(n) + ",\n";
        out += "  },\n";
    }
    out += "}\n";
    return out;
}

std::optional<TrackIds> load_track_ids(const std::string_view text, std::string& error) {
    const auto parsed = json5::parse(text);
    if (!parsed.ok() || !parsed.value->is_object()) {
        error = parsed.ok() ? "not an object" : parsed.error;
        return std::nullopt;
    }
    const auto& v = *parsed.value;
    const auto* format = v.find("format");
    if (!format || !format->is_string() || format->string != "openrts.track_ids") {
        error = "not a track_ids file";
        return std::nullopt;
    }
    TrackIds ids;
    if (const auto* next = v.find("next"); next && next->is_number() && next->number >= 1) ids.next = static_cast<std::uint32_t>(next->number);
    if (const auto* nodes = v.find("nodes"); nodes && nodes->is_object())
        for (const auto& [key, n] : nodes->members) {
            if (!n.is_number() || n.number < 1) {
                error = n.where() + ": " + key + ": a node number expected";
                return std::nullopt;
            }
            ids.nodes[key] = static_cast<std::uint32_t>(n.number);
        }
    if (const auto* next = v.find("next_shape"); next && next->is_number() && next->number >= 0) ids.next_shape = static_cast<std::uint32_t>(next->number);
    if (const auto* shapes = v.find("shapes"); shapes && shapes->is_object())
        for (const auto& [key, n] : shapes->members) {
            if (!n.is_number() || n.number < 1) {
                error = n.where() + ": " + key + ": a shape number expected";
                return std::nullopt;
            }
            ids.shapes[key] = static_cast<std::uint32_t>(n.number);
        }
    if (const auto* next = v.find("next_item"); next && next->is_number() && next->number >= 0) ids.next_item = static_cast<std::uint32_t>(next->number);
    if (const auto* items = v.find("items"); items && items->is_object())
        for (const auto& [key, n] : items->members) {
            if (!n.is_number() || n.number < 0) {
                error = n.where() + ": " + key + ": an item number expected";
                return std::nullopt;
            }
            ids.items[key] = static_cast<std::uint32_t>(n.number);
        }
    return ids;
}

std::size_t number_track_items(scene::Scene& scene, const BuiltTrack& built) {
    std::size_t changed = 0;
    for (auto* object : scene.ordered()) {
        if (auto* signal = object->get<TrackSignal>())
            for (auto& head : signal->heads) {
                const auto it = built.item_numbers.find({object->id(), head.sub_object});
                if (it == built.item_numbers.end() || it->second == head.item) continue;
                head.item = it->second;
                ++changed;
            }
        if (auto* post = object->get<TrackSpeedPost>())
            for (std::uint32_t k = 0; k < post->items.size(); ++k) {
                const auto it = built.item_numbers.find({object->id(), k});
                if (it == built.item_numbers.end() || it->second == post->items[k].item) continue;
                post->items[k].item = it->second;
                ++changed;
            }
        if (auto* crossing = object->get<TrackLevelCrossing>())
            for (std::uint32_t k = 0; k < crossing->items.size(); ++k) {
                const auto it = built.item_numbers.find({object->id(), k});
                if (it == built.item_numbers.end() || it->second == crossing->items[k].item) continue;
                crossing->items[k].item = it->second;
                ++changed;
            }
        const auto ends = [&](std::optional<std::uint32_t>& first, std::optional<std::uint32_t>& last) {
            for (std::uint32_t end = 0; end < 2; ++end) {
                auto& number = end == 0 ? first : last;
                const auto it = built.item_numbers.find({object->id(), end});
                if (it == built.item_numbers.end() || it->second == number) continue;
                number = it->second;
                ++changed;
            }
        };
        if (auto* platform = object->get<TrackPlatform>()) ends(platform->first_item, platform->last_item);
        else if (auto* siding = object->get<TrackSiding>()) ends(siding->first_item, siding->last_item);
    }
    return changed;
}

BuiltTrack build_track(const TrackBuildInput& input) {
    BuiltTrack out;
    Builder builder(input, out);
    builder.run();
    return out;
}

PieceSource msts_piece_source(std::shared_ptr<const formats::TrackSectionLibrary> sections) {
    return library_piece_source(std::move(sections), nullptr);
}

std::set<WorldKey> track_database_objects(const formats::TrackDatabase& database) {
    std::set<WorldKey> out;
    for (const auto& node : database.nodes)
        if (node.kind == formats::TrackNodeKind::vector)
            for (const auto& s : node.sections) out.emplace(s.world_tile_x, s.world_tile_z, s.world_uid);
    return out;
}

RouteTrackFiles route_track_files(const BuiltTrack& built, const std::string_view route_sections) {
    RouteTrackFiles out;
    out.database = formats::utf16_file_bytes("SIMISA@@@@@@@@@@JINX0T0t______\r\n\r\n" + formats::write_track_database(built.database));
    out.sections = formats::utf16_file_bytes(
        formats::append_track_sections(route_sections, built.stats.own_sections || built.stats.own_shapes ? built.sections_text : std::string()));
    return out;
}

} // namespace openrts::track
