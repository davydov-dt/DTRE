#include "route_writer.hpp"

#include "electrification.hpp"
#include "msts_text.hpp"
#include "signal_set.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <numbers>
#include <optional>
#include <tuple>

#include <glm/geometric.hpp>
#include <glm/vec2.hpp>

#include <openrts/formats/route_database.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/train_path.hpp>

namespace openrts::zds {
namespace {

namespace fs = std::filesystem;
constexpr double pi = std::numbers::pi;
constexpr double tile_size = 2048.0;
constexpr std::uint32_t none = 0xFFFFFFFFu;

[[nodiscard]] double cross(const glm::dvec2 a, const glm::dvec2 b) { return a.x * b.y - a.y * b.x; }

// ZDS plan heading (x right, y along) as MSTS's: clockwise from +y.
[[nodiscard]] double heading_of(const glm::dvec2 t) { return std::atan2(t.x, t.y); }

// An arc (or a straight) from `from` along `tangent` to `to`, in ZDS's plan.
struct PlanPiece {
    bool curved = false;
    double length{}, radius{}, angle{}; // angle + to the right (MSTS)
    glm::dvec2 from{}, tangent{};
};

[[nodiscard]] PlanPiece arc_to(const glm::dvec2 from, const glm::dvec2 tangent, const glm::dvec2 to) {
    PlanPiece piece{.from = from, .tangent = tangent};
    const auto chord = to - from;
    const double c = glm::length(chord);
    const double phi = std::atan2(cross(tangent, chord), glm::dot(tangent, chord)); // + to the left
    // A straight when the arc would stand off the chord by under a
    // millimetre (or its radius would be huge).
    const double sagitta = c * 0.5 * std::abs(std::tan(phi * 0.5));
    if (std::abs(phi) < 1e-12 || sagitta < 0.001) {
        piece.length = c;
        return piece;
    }
    piece.curved = true;
    piece.radius = c / (2.0 * std::abs(std::sin(phi)));
    piece.angle = -2.0 * phi;
    piece.length = piece.radius * std::abs(piece.angle);
    return piece;
}

// The tangent at `b` of the circle through a, b, c (|c|^2 a + |a|^2 c of
// the chords a = b - a and c = c - b).
[[nodiscard]] glm::dvec2 circle_tangent(const glm::dvec2 a, const glm::dvec2 b, const glm::dvec2 c) {
    const auto in = b - a, out = c - b;
    const auto v = glm::dot(out, out) * in + glm::dot(in, in) * out;
    return glm::length(v) > 1e-12 ? glm::normalize(v) : glm::normalize(out);
}

// The biarc from (p0, t0) to (p1, t1): one piece when one arc (or a
// straight) does it, else two meeting halfway with equal tangent lengths.
[[nodiscard]] std::vector<PlanPiece> biarc(const glm::dvec2 p0, const glm::dvec2 t0, const glm::dvec2 p1, const glm::dvec2 t1) {
    const auto single = arc_to(p0, t0, p1);
    // Where the one arc ends heading: within 1e-6 rad of t1, it is enough.
    const double end_heading = heading_of(t0) + single.angle;
    double miss = std::remainder(end_heading - heading_of(t1), 2.0 * pi);
    if (std::abs(miss) < 1e-6) return {single};
    const auto v = p1 - p0;
    const double vt = glm::dot(v, t0 + t1);
    const double denom = 2.0 * (1.0 - glm::dot(t0, t1));
    double d{};
    if (denom < 1e-12) {
        const double along = glm::dot(v, t0);
        if (std::abs(along) < 1e-9) return {single};
        d = glm::dot(v, v) / (4.0 * along);
    } else {
        d = (-vt + std::sqrt(vt * vt + denom * glm::dot(v, v))) / denom;
    }
    const auto q1 = p0 + d * t0;
    const auto q2 = p1 - d * t1;
    const auto middle = (q1 + q2) * 0.5;
    const auto q = q2 - q1;
    if (glm::length(q) < 1e-12) return {single};
    const auto tm = glm::normalize(q);
    auto first = arc_to(p0, t0, middle);
    auto second = arc_to(middle, tm, p1);
    second.tangent = tm;
    // Two arcs of one curvature: the single arc.
    const auto curvature = [](const PlanPiece& piece) { return piece.curved ? piece.angle / piece.length : 0.0; };
    if (std::abs(curvature(first) - curvature(second)) < 1e-7) return {single};
    return {first, second};
}

[[nodiscard]] glm::dvec2 plan(const glm::dvec3 p) { return {p.x, p.y}; }

// The position `s` metres into a section, as openRTS's evaluate_section
// (simulation/track_geometry.cpp) and RTS take it.
[[nodiscard]] LinePoint evaluate(const FittedSection& section, const double s_in) {
    const double s = std::clamp(s_in, 0.0, section.length);
    double forward = s, lateral = 0.0, turn = 0.0;
    if (section.curved && section.radius > 0.0) {
        turn = section.angle * (section.length > 0.0 ? s / section.length : 0.0);
        forward = section.radius * std::sin(std::abs(turn));
        lateral = section.radius * (1.0 - std::cos(turn)) * (turn > 0.0 ? 1.0 : -1.0);
    }
    const double h = section.heading;
    LinePoint point{.at = section.start, .heading = h + turn};
    point.at.x += std::sin(h) * forward + std::cos(h) * lateral;
    point.at.z += std::cos(h) * forward - std::sin(h) * lateral;
    point.at.y -= std::sin(section.pitch) * forward;
    return point;
}

// --- writing -----------------------------------------------------------------



// A position in MSTS axes from the origin tile's centre as a tile and the
// place in it.
struct TilePlace {
    std::int32_t tile_x{}, tile_z{};
    double x{}, y{}, z{};
};

[[nodiscard]] TilePlace place(const glm::dvec3 p, const RouteWriteOptions& options) {
    const auto offset = [](const double v) { return static_cast<std::int32_t>(std::floor((v + tile_size * 0.5) / tile_size)); };
    const auto dx = offset(p.x), dz = offset(p.z);
    return {options.origin_tile_x + dx, options.origin_tile_z + dz, p.x - dx * tile_size, p.y, p.z - dz * tile_size};
}

// MSTS's QDirection of an object heading `h` and pitched down `p` (checked on
// Kuban_RTS's track objects: the conjugate openRTS applies, route_space.cpp,
// turns +z to (cos p sin h, -sin p, cos p cos h)).
[[nodiscard]] std::array<double, 4> qdirection(const double h, const double p) {
    const double sp = std::sin(p * 0.5), cp = std::cos(p * 0.5), sh = std::sin(h * 0.5), ch = std::cos(h * 0.5);
    return {-sp * ch, -cp * sh, sp * sh, cp * ch};
}

// The route's own sections, one number for each distinct one.
struct SectionTable {
    std::uint32_t next{};
    std::map<std::tuple<bool, std::int64_t, std::int64_t>, std::uint32_t> numbers;
    std::string text;
    std::size_t count{};

    std::uint32_t number(const FittedSection& s) {
        // Straights by length (0.1 mm), arcs by angle (1e-9 rad) and radius (0.1 mm).
        const auto key = s.curved ? std::tuple{true, std::llround(s.angle * 1e9), std::llround(s.radius * 1e4)}
                                  : std::tuple{false, std::llround(s.length * 1e4), std::int64_t{0}};
        if (const auto it = numbers.find(key); it != numbers.end()) return it->second;
        const auto n = next++;
        numbers.emplace(key, n);
        ++count;
        text += s.curved ? format("\tTrackSection ( SectionCurve ( 1 ) %u %.9g %.4f )\r\n", n, std::get<1>(key) * 1e-9, std::get<2>(key) * 1e-4)
                         : format("\tTrackSection ( SectionCurve ( 0 ) %u %.4f 0 )\r\n", n, std::get<1>(key) * 1e-4);
        return n;
    }
};

// A world file being filled.
struct WorldFile {
    std::uint32_t next_uid = 1;
    std::string objects;
    std::size_t count{};
};

[[nodiscard]] std::string world_name(const std::int32_t x, const std::int32_t z) { return format("w%+07d%+07d.w", x, z); }

} // namespace

double FittedSection::forward() const { return curved && radius > 0.0 ? radius * std::sin(std::abs(angle)) : length; }

ElementKind element_kind(const std::string& command) {
    if (command.empty() || command == "m:" || command == "---") return ElementKind::straight;
    char* end = nullptr;
    const double value = std::strtod(command.c_str(), &end);
    if (end != command.c_str() && *end == '\0') {
        if (value == 0.0) return ElementKind::straight;
        if (std::abs(value) >= 50.0) return ElementKind::curve;
    }
    return ElementKind::other;
}

std::vector<FittedElement> fit_track(const std::vector<glm::dvec3>& points, const std::vector<ElementKind>& given_kinds) {
    std::vector<FittedElement> out;
    if (points.size() < 2) return out;
    const std::size_t n = points.size() - 1;
    out.resize(n);
    std::vector<glm::dvec2> flat;
    for (const auto& p : points) flat.push_back(plan(p));
    // An element shorter than a centimetre stays empty (no sections); the
    // others' numbers keep ZDS's.
    std::vector<bool> real(n);
    std::vector<ElementKind> kinds(n, ElementKind::other);
    std::vector<glm::dvec2> chord(n), start_tangent(n), end_tangent(n);
    for (std::size_t i = 0; i < n; ++i) {
        real[i] = glm::length(flat[i + 1] - flat[i]) >= 0.01;
        if (real[i]) chord[i] = glm::normalize(flat[i + 1] - flat[i]);
        if (i < given_kinds.size()) kinds[i] = given_kinds[i];
        start_tangent[i] = end_tangent[i] = chord[i];
    }
    // A chord in line with the one before or after it lies on a straight,
    // whatever its command: a turnout's S (Kyiv-Poltava's 1track1+22, 25 m
    // elements `1+22` shifting the track 7.5 m: 0, 1.0, 4.1, 6.6, 7.5 m, on
    // its model's centre line) leaves the straight before it tangent to it.
    // Until 2026-11-30 the point there took the circle through its
    // neighbours' tangent and the straight element before bent towards the
    // S, the track up to 0.7 m off the rails ahead of the turnout (testers).
    const auto in_line = [&](const std::size_t a, const std::size_t b) {
        return real[a] && real[b] && std::abs(std::atan2(cross(chord[a], chord[b]), glm::dot(chord[a], chord[b]))) < 0.05 * pi / 180.0;
    };
    const auto straight = [&](const std::size_t i) {
        return kinds[i] == ElementKind::straight || (i >= 1 && in_line(i - 1, i)) || (i + 1 < n && in_line(i, i + 1));
    };
    for (std::size_t j = 1; j < n; ++j) {
        if (!real[j - 1] || !real[j]) continue;
        const bool before = straight(j - 1), after = straight(j);
        glm::dvec2 t{};
        if (before && after) {
            const double kink = std::atan2(cross(chord[j - 1], chord[j]), glm::dot(chord[j - 1], chord[j]));
            if (std::abs(kink) < 0.2 * pi / 180.0) continue; // each keeps its own heading
            t = circle_tangent(flat[j - 1], flat[j], flat[j + 1]);
        } else if (before) {
            t = chord[j - 1];
        } else if (after) {
            t = chord[j];
        } else {
            t = circle_tangent(flat[j - 1], flat[j], flat[j + 1]);
        }
        end_tangent[j - 1] = start_tangent[j] = t;
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (!real[i]) continue;
        const auto pieces = biarc(flat[i], start_tangent[i], flat[i + 1], end_tangent[i]);
        auto& element = out[i];
        double run = 0.0;
        for (const auto& piece : pieces) {
            FittedSection s{.curved = piece.curved, .length = piece.length, .radius = piece.radius, .angle = piece.angle};
            run += s.forward();
            element.sections.push_back(s);
        }
        // One grade over the element: its height comes down by sin(pitch)
        // times each section's forward run, to the end point's.
        const double drop = points[i].z - points[i + 1].z;
        const double pitch = run > 0.0 ? std::asin(std::clamp(drop / run, -1.0, 1.0)) : 0.0;
        double height = points[i].z;
        for (std::size_t k = 0; k < element.sections.size(); ++k) {
            auto& s = element.sections[k];
            s.start = {pieces[k].from.x, height, pieces[k].from.y};
            s.heading = heading_of(pieces[k].tangent);
            s.pitch = pitch;
            height -= std::sin(pitch) * s.forward();
        }
    }
    return out;
}

LinePoint point_along(const std::vector<FittedElement>& line, double along) {
    LinePoint last{};
    for (const auto& element : line) {
        for (const auto& s : element.sections) {
            if (along <= s.length) return evaluate(s, along);
            along -= s.length;
            last = evaluate(s, s.length);
        }
    }
    return last;
}

WrittenRoute write_route(const formats::ZdsRoute& route, const Layout& layout, const RouteWriteOptions& options) {
    WrittenRoute result;
    const auto folder = options.routes_folder / fs::path(std::u8string(options.route_id.begin(), options.route_id.end()));
    result.folder = folder;
    std::error_code ec;
    fs::create_directories(folder / "WORLD", ec);
    fs::create_directories(folder / "PATHS", ec);
    if (ec) {
        result.error = "cannot make " + folder.string() + ": " + ec.message();
        return result;
    }

    std::array<std::vector<FittedElement>, 2> lines;
    for (std::size_t t = 0; t < 2; ++t) {
        std::vector<ElementKind> kinds;
        for (const auto& e : route.tracks[t]) kinds.push_back(element_kind(e.command));
        lines[t] = fit_track(layout.mains[t], kinds);
    }

    // ZDS gives a single-track stretch in both files, the same points: such
    // an element of track 2 is track 1's. Track 2 is its own where it is
    // not, leaving track 1 at a junction and joining it again at another.
    const auto& one = route.tracks[0];
    const auto& two = route.tracks[1];
    std::vector<bool> shared(lines[1].size(), false);
    for (std::size_t i = 0; i < shared.size() && i < one.size() && i < two.size(); ++i) {
        const auto near = [](const formats::ZdsPoint& a, const formats::ZdsPoint& b) { return std::hypot(a.x - b.x, a.y - b.y) < 0.2; };
        shared[i] = near(one[i].begin, two[i].begin) && near(one[i].end, two[i].end);
    }
    const auto drawn = [&](const std::size_t t, const std::size_t e) {
        return !lines[t][e].sections.empty() && !(t == 1 && shared[e]);
    };

    // Each line's distance at each element's start (and the last one's end).
    std::array<std::vector<double>, 2> element_start;
    for (std::size_t t = 0; t < 2; ++t) {
        double run = 0.0;
        for (const auto& element : lines[t]) {
            element_start[t].push_back(run);
            for (const auto& s : element.sections) run += s.length;
        }
        element_start[t].push_back(run);
    }
    // Where a point of a track's numbering stands on its line: an element's
    // start on track 1, its end on track 2 (its trains come in there; as
    // layout.cpp's at_element).
    const auto at_element = [&](const std::size_t t, const std::int32_t element) {
        const auto& starts = element_start[t];
        const auto i = static_cast<std::size_t>(std::clamp<std::int64_t>(std::int64_t{element} + (t == 1 ? 1 : 0), 0, static_cast<std::int64_t>(starts.size()) - 1));
        return starts[i];
    };
    const auto line_length = [&](const std::size_t t) { return element_start[t].empty() ? 0.0 : element_start[t].back(); };

    // The signals: svetofor1/2.dat's, each where ZDS's own model of it
    // stands (the nearest signal model of route1.map with its liter as the
    // caption, within 150 m along and 15 m across), else at the element on
    // the right of the track; that model is left out of the scenery.
    struct SignalPlan {
        std::size_t track{};
        double along{};        // on lines[track]
        const SignalStyle* style{};
        std::string liter;
        glm::dvec3 position{}; // the object's, MSTS
        double facing{};       // the object's heading (its lenses towards its trains)
        bool at_model = false;
    };
    std::vector<SignalPlan> signal_plans;
    std::vector<char> left_out(options.scenery ? options.scenery->size() : 0, 0);
    std::vector<std::size_t> closed_objects; // the scenery's signal models lit closed
    if (options.signals) {
        for (std::size_t t = 0; t < 2; ++t) {
            if (lines[t].empty()) continue;
            for (const auto& signal : route.signals[t]) {
                const auto* style = options.signals->style_of(signal);
                if (!style) continue;
                SignalPlan plan{.track = t, .along = at_element(t, signal.element), .style = style, .liter = signal.liter};
                const auto point = point_along(lines[t], plan.along);
                const double travel = point.heading + (t == 1 ? pi : 0.0);
                const glm::dvec2 forward{std::sin(travel), std::cos(travel)}, right{std::cos(travel), -std::sin(travel)};
                std::optional<std::size_t> best;
                double best_miss = 1e9, best_along = 0.0;
                if (options.scenery && !signal.liter.empty()) {
                    for (std::size_t k = 0; k < options.scenery->size(); ++k) {
                        const auto& object = (*options.scenery)[k];
                        if (left_out[k] || object.caption != signal.liter || !object.source.starts_with("sig")) continue;
                        const glm::dvec2 d{object.position.x - point.at.x, object.position.z - point.at.z};
                        const double along = glm::dot(d, forward), across = glm::dot(d, right);
                        if (std::abs(along) > 150.0 || std::abs(across) > 15.0) continue;
                        if (std::abs(along) + std::abs(across) < best_miss) {
                            best_miss = std::abs(along) + std::abs(across);
                            best = k;
                            best_along = along;
                        }
                    }
                }
                if (best) {
                    left_out[*best] = 1;
                    plan.at_model = true;
                    plan.position = (*options.scenery)[*best].position;
                    plan.along = std::clamp(plan.along + (t == 0 ? best_along : -best_along), 0.0, line_length(t));
                } else {
                    // Its side, then its config's offset (right, along the way
                    // its trains run, up).
                    plan.position = point.at + glm::dvec3{right.x, 0.0, right.y} * (style->side + style->offset_x) +
                                    glm::dvec3{forward.x, 0.0, forward.y} * style->offset_y + glm::dvec3{0.0, style->offset_z, 0.0};
                }
                // RTS's signal shapes show their lenses down their own -z, so
                // the object heads the way its trains run (checked by eye on
                // Kuban_RTS's block signal).
                plan.facing = travel + style->turn;
                signal_plans.push_back(std::move(plan));
            }
        }
    }

    SectionTable sections{.next = options.first_section};
    // Paths (a Dyntrack's TrackPath) numbered after the sections: counted
    // first, numbered once the sections are known.
    struct PathEntry {
        std::vector<std::uint32_t> sections;
    };
    std::vector<PathEntry> paths;
    std::map<std::pair<std::int32_t, std::int32_t>, WorldFile> worlds;
    struct ElementPlace {
        std::int32_t world_x{}, world_z{};
        std::uint32_t uid{};
        std::size_t path{};
    };
    std::array<std::vector<ElementPlace>, 2> placed;
    for (std::size_t t = 0; t < 2; ++t) {
        placed[t].resize(lines[t].size());
        for (std::size_t e = 0; e < lines[t].size(); ++e) {
            if (!drawn(t, e)) continue;
            const auto& element = lines[t][e];
            const auto where = place(element.sections.front().start, options);
            auto& world = worlds[{where.tile_x, where.tile_z}];
            placed[t][e] = {where.tile_x, where.tile_z, world.next_uid++, paths.size()};
            PathEntry path;
            for (const auto& s : element.sections) path.sections.push_back(sections.number(s));
            paths.push_back(std::move(path));
        }
    }
    const std::uint32_t first_path = sections.next;
    const auto path_number = [&](const std::size_t i) { return first_path + static_cast<std::uint32_t>(i); };
    const std::uint32_t junction_shape = first_path + static_cast<std::uint32_t>(paths.size());

    // World objects: a Dyntrack an element, its sections in MSTS's five
    // slots (straight, curve, straight, curve, straight).
    if (options.dynamic_track) {
        for (std::size_t t = 0; t < 2; ++t) {
            const auto& line = lines[t];
            for (std::size_t e = 0; e < line.size(); ++e) {
                if (!drawn(t, e)) continue;
                const auto& element = line[e];
                const auto& p = placed[t][e];
                const auto& first = element.sections.front();
                const auto where = place(first.start, options);
                std::array<std::string, 5> slots;
                for (std::size_t k = 0; k < 5; ++k) slots[k] = format("\t\t\tTrackSection ( SectionCurve ( %d ) 4294967295 0 0 )\r\n", static_cast<int>(k % 2));
                std::size_t slot = 0;
                const auto& numbers = paths[p.path].sections;
                for (std::size_t k = 0; k < element.sections.size(); ++k) {
                    const auto& s = element.sections[k];
                    while (slot < 5 && (slot % 2 == 1) != s.curved) ++slot;
                    if (slot >= 5) break;
                    slots[slot++] = s.curved ? format("\t\t\tTrackSection ( SectionCurve ( 1 ) %u %.9g %.4f )\r\n", numbers[k], s.angle, s.radius)
                                             : format("\t\t\tTrackSection ( SectionCurve ( 0 ) %u %.4f 0 )\r\n", numbers[k], s.length);
                }
                const auto q = qdirection(first.heading, first.pitch);
                auto& world = worlds[{p.world_x, p.world_z}];
                world.objects += "\tDyntrack (\r\n" + format("\t\tUiD ( %u )\r\n", p.uid) + "\t\tTrackSections (\r\n";
                for (const auto& slot_text : slots) world.objects += slot_text;
                world.objects += "\t\t)\r\n" + format("\t\tSectionIdx ( %u )\r\n", path_number(p.path)) +
                                 format("\t\tElevation ( %.9g )\r\n", first.pitch) + "\t\tCollideFlags ( 39 )\r\n\t\tStaticFlags ( 00100000 )\r\n" +
                                 format("\t\tPosition ( %.4f %.4f %.4f )\r\n", where.x, where.y, where.z) +
                                 format("\t\tQDirection ( %.9g %.9g %.9g %.9g )\r\n", q[0], q[1], q[2], q[3]) + "\t\tVDbId ( 4294967295 )\r\n\t)\r\n";
                ++world.count;
            }
        }
    }

    // The scenery: a Static an object, in the tile it stands in.
    if (options.scenery) {
        for (std::size_t k = 0; k < options.scenery->size(); ++k) {
            if (left_out[k]) continue;
            const auto& object = (*options.scenery)[k];
            // A signal model of the scenery: a closed signal (below).
            if (options.signals && options.signals->closed_types.contains(object.source)) {
                closed_objects.push_back(k);
                continue;
            }
            const auto where = place(object.position, options);
            auto& world = worlds[{where.tile_x, where.tile_z}];
            const auto q = qdirection(object.heading, object.pitch);
            world.objects += "\tStatic (\r\n" + format("\t\tUiD ( %u )\r\n", world.next_uid++) + "\t\tFileName ( " + object.shape + " )\r\n" +
                             format("\t\tPosition ( %.4f %.4f %.4f )\r\n", where.x, where.y, where.z) +
                             format("\t\tQDirection ( %.9g %.9g %.9g %.9g )\r\n", q[0], q[1], q[2], q[3]) + "\t\tVDbId ( 4294967295 )\r\n\t)\r\n";
            ++world.count;
            ++result.statics;
        }
    }

    // The track database's graph. Track 1 is cut where track 2 leaves or
    // joins it; a junction there: where track 2 leaves (the way of rising
    // numbers), its trunk the piece before, branch 0 track 1 on, branch 1
    // track 2; where it joins, its trunk the piece after, branch 0 track 2,
    // branch 1 track 1. The main route (branch 0) keeps each way's trains
    // on their own track: track 1's run with the numbers, track 2's against.
    const std::size_t n1 = lines[0].size(), n2 = lines[1].size();
    struct Run {
        std::size_t first{}, last{};
    };
    std::vector<Run> runs;
    for (std::size_t i = 0; i < n2;) {
        if (shared[i]) {
            ++i;
            continue;
        }
        auto j = i;
        while (j + 1 < n2 && !shared[j + 1]) ++j;
        bool any = false;
        for (auto e = i; e <= j; ++e) any = any || drawn(1, e);
        if (any) runs.push_back({i, j});
        i = j + 1;
    }
    std::map<std::size_t, bool> leaves; // track 1's point -> track 2 leaves there (else joins)
    for (const auto& run : runs) {
        if (run.first > 0 && run.first < n1) leaves[run.first] = true;
        if (run.last + 1 < n2 && run.last + 1 < n1) leaves[run.last + 1] = false;
    }
    struct Pin {
        std::uint32_t node{}, direction{};
    };
    enum class Kind { end, junction, vector };
    struct GraphNode {
        Kind kind{};
        std::size_t track{}, first{}, last{}; // a vector node's elements
        LinePoint at{};                       // an end's or a junction's place
        double pitch{};
        std::size_t element{}; // the element whose world tile the UiD names
        std::vector<Pin> pins;
    };
    std::vector<GraphNode> graph(1);
    const auto add = [&](GraphNode node) {
        graph.push_back(std::move(node));
        return static_cast<std::uint32_t>(graph.size() - 1);
    };
    // A track's point: the start of element `p`'s line, or the end of the
    // last element before it with sections.
    const auto point_of = [&](const std::size_t t, std::size_t p) -> std::pair<LinePoint, double> {
        if (p < lines[t].size() && !lines[t][p].sections.empty()) {
            const auto& s = lines[t][p].sections.front();
            return {{s.start, s.heading}, s.pitch};
        }
        while (p > 0) {
            --p;
            if (!lines[t][p].sections.empty()) {
                const auto& s = lines[t][p].sections.back();
                return {evaluate(s, s.length), s.pitch};
            }
        }
        return {};
    };
    const auto end_node = [&](const std::size_t t, const std::size_t p) {
        const auto [at, pitch] = point_of(t, p);
        return add({.kind = Kind::end, .track = t, .at = at, .pitch = pitch, .element = (std::min)(p, lines[t].size() - 1)});
    };
    std::map<std::size_t, std::uint32_t> junction_at; // track 1's point -> node
    std::map<std::size_t, std::uint32_t> piece_from;  // track 1's piece starting at a point
    std::map<std::size_t, std::uint32_t> piece_to;    // ... and ending at one
    if (n1 > 0) {
        std::vector<std::size_t> bounds{0};
        for (const auto& [p, leaving] : leaves) bounds.push_back(p);
        bounds.push_back(n1);
        const auto start = end_node(0, 0);
        std::uint32_t previous = start;
        for (std::size_t k = 0; k + 1 < bounds.size(); ++k) {
            const auto piece = add({.kind = Kind::vector, .track = 0, .first = bounds[k], .last = bounds[k + 1] - 1});
            piece_from[bounds[k]] = piece;
            piece_to[bounds[k + 1]] = piece;
            if (k + 2 < bounds.size()) {
                const auto [at, pitch] = point_of(0, bounds[k + 1]);
                junction_at[bounds[k + 1]] = add({.kind = Kind::junction, .track = 0, .at = at, .pitch = pitch, .element = bounds[k + 1]});
            }
            previous = piece;
        }
        const auto finish = end_node(0, n1);
        // Track 1's pins.
        graph[start].pins = {{piece_from[0], 1}};
        graph[finish].pins = {{piece_to[n1], 0}};
        for (std::size_t k = 0; k + 1 < bounds.size(); ++k) {
            auto& piece = graph[piece_from[bounds[k]]];
            const auto a = bounds[k], b = bounds[k + 1];
            // Its start's trunk where track 2 joins at a, its end's where it leaves at b.
            piece.pins.push_back(a == 0 ? Pin{start, 1} : Pin{junction_at[a], leaves[a] ? 0u : 1u});
            piece.pins.push_back(b == n1 ? Pin{finish, 1} : Pin{junction_at[b], leaves[b] ? 1u : 0u});
        }
        (void)previous;
    }
    // Track 2's own runs.
    for (const auto& run : runs) {
        const auto piece = add({.kind = Kind::vector, .track = 1, .first = run.first, .last = run.last});
        Pin start_pin{}, end_pin{};
        if (const auto it = junction_at.find(run.first); run.first > 0 && it != junction_at.end()) {
            start_pin = {it->second, 0};
            // Track 2 leaves: trunk the piece before, branch 0 track 1 on, branch 1 this.
            graph[it->second].pins = {{piece_to[run.first], 0}, {piece_from[run.first], 1}, {piece, 1}};
        } else {
            const auto own = end_node(1, run.first);
            graph[own].pins = {{piece, 1}};
            start_pin = {own, 1};
        }
        if (const auto it = junction_at.find(run.last + 1); run.last + 1 < n2 && it != junction_at.end()) {
            end_pin = {it->second, 0};
            // Track 2 joins: trunk the piece after, branch 0 this, branch 1 track 1.
            graph[it->second].pins = {{piece_from[run.last + 1], 1}, {piece, 0}, {piece_to[run.last + 1], 0}};
        } else {
            const auto own = end_node(1, run.last + 1);
            graph[own].pins = {{piece, 0}};
            end_pin = {own, 1};
        }
        graph[piece].pins = {start_pin, end_pin};
    }

    // Where each element lies in the database: its vector node and its
    // start's offset there (a shared track-2 element: track 1's).
    struct OnNode {
        std::uint32_t node{};
        double offset{};
    };
    std::array<std::vector<OnNode>, 2> on_node{std::vector<OnNode>(lines[0].size()), std::vector<OnNode>(lines[1].size())};
    std::vector<double> node_length(graph.size(), 0.0);
    for (const std::size_t t : {std::size_t{0}, std::size_t{1}}) {
        for (std::uint32_t index = 1; index < graph.size(); ++index) {
            const auto& node = graph[index];
            if (node.kind != Kind::vector || node.track != t) continue;
            double run = 0.0;
            for (auto e = node.first; e <= node.last && e < lines[t].size(); ++e) {
                if (t == 1 && shared[e]) continue;
                on_node[t][e] = {index, run};
                if (drawn(t, e))
                    for (const auto& s : lines[t][e].sections) run += s.length;
            }
            node_length[index] = run;
        }
    }
    for (std::size_t e = 0; e < shared.size() && e < on_node[0].size(); ++e)
        if (shared[e]) on_node[1][e] = on_node[0][e];
    // A point `along` a track's line in the database: its node and offset
    // (the nodes run with the elements' numbers, both tracks'), its place
    // and the line's heading there.
    struct ItemPlace {
        std::uint32_t node{};
        double offset{};
        LinePoint point{};
    };
    const auto item_place = [&](const std::size_t t, const double along_in) -> std::optional<ItemPlace> {
        const auto& starts = element_start[t];
        if (lines[t].empty() || starts.size() < 2) return std::nullopt;
        const double along = std::clamp(along_in, 0.0, starts.back());
        auto e = static_cast<std::size_t>(std::upper_bound(starts.begin(), starts.end(), along) - starts.begin());
        e = e == 0 ? 0 : (std::min)(e - 1, lines[t].size() - 1);
        const auto& on = on_node[t][e];
        if (on.node == 0) return std::nullopt;
        return ItemPlace{on.node, std::clamp(on.offset + along - starts[e], 0.0, node_length[on.node]), point_along(lines[t], along)};
    };
    const auto normal_angle = [](double a) {
        a = std::fmod(a, 2.0 * pi);
        return a < 0.0 ? a + 2.0 * pi : a;
    };
    const auto quoted = [](std::string text) {
        std::replace(text.begin(), text.end(), '"', '\'');
        return "\"" + text + "\"";
    };
    struct WrittenItem {
        std::uint32_t node{};
        double offset{};
    };
    std::vector<WrittenItem> item_list;
    std::string items_text;
    formats::RouteDatabase names;
    const auto r_data = [&](const LinePoint& point) {
        const auto where = place(point.at, options);
        return format("\t\t\tTrItemRData ( %.4f %.4f %.4f %d %d )\r\n", where.x, where.y, where.z, where.tile_x, where.tile_z);
    };
    // The signals: a SignalItem a head, the object in the world file.
    for (const auto& plan : signal_plans) {
        const auto at = item_place(plan.track, plan.along);
        if (!at) continue;
        const bool along_node = plan.track == 0;
        std::vector<std::pair<std::uint32_t, std::uint32_t>> units; // sub-object, item
        for (const auto& [sub, type] : plan.style->heads) {
            const auto id = static_cast<std::uint32_t>(item_list.size());
            item_list.push_back({at->node, at->offset});
            items_text += "\t\tSignalItem (\r\n" + format("\t\t\tTrItemId ( %u )\r\n", id) + format("\t\t\tTrItemSData ( %.4f 00000002 )\r\n", at->offset) +
                          r_data(at->point) +
                          format("\t\t\tTrSignalType ( 00000000 %u %.7g %s )\r\n", along_node ? 0u : 1u,
                                 normal_angle(at->point.heading + (along_node ? 0.0 : pi)), type.c_str()) +
                          "\t\t)\r\n";
            units.emplace_back(sub, id);
            const auto where = place(at->point.at, options);
            names.signal_units.push_back({.position = {.tile_x = where.tile_x, .tile_z = where.tile_z, .x = where.x, .y = where.y, .z = where.z},
                                          .items = 1,
                                          .name = plan.liter,
                                          .default_aspect = "STOP"});
        }
        const auto where = place(plan.position, options);
        auto& world = worlds[{where.tile_x, where.tile_z}];
        const auto q = qdirection(plan.facing, 0.0);
        world.objects += "\tSignal (\r\n" + format("\t\tUiD ( %u )\r\n", world.next_uid++) + "\t\tFileName ( " + plan.style->shape + " )\r\n" +
                         format("\t\tPosition ( %.4f %.4f %.4f )\r\n", where.x, where.y, where.z) +
                         format("\t\tQDirection ( %.9g %.9g %.9g %.9g )\r\n", q[0], q[1], q[2], q[3]) + "\t\tVDbId ( 4294967295 )\r\n" +
                         format("\t\tSignalSubObj ( %08x )\r\n", plan.style->sub_objects) + format("\t\tSignalUnits ( %zu\r\n", units.size());
        for (const auto& [sub, id] : units) world.objects += format("\t\t\tSignalUnit ( %u\r\n\t\t\t\tTrItemId ( 0 %u )\r\n\t\t\t)\r\n", sub, id);
        world.objects += "\t\t)\r\n\t)\r\n";
        ++world.count;
        ++result.signals;
        if (plan.at_model) ++result.signals_at_models;
    }
    // The scenery's signal models (the side tracks' and shunting ones):
    // closed, an INFO head each whose item stands on no node (no train sees
    // it; openRTS runs its script all the same), named by the map's caption.
    for (const auto k : closed_objects) {
        const auto& object = (*options.scenery)[k];
        const auto& type = options.signals->closed_types.at(object.source);
        const auto where = place(object.position, options);
        const auto id = static_cast<std::uint32_t>(item_list.size());
        item_list.push_back({0, 0.0}); // on no node
        items_text += "\t\tSignalItem (\r\n" + format("\t\t\tTrItemId ( %u )\r\n", id) + "\t\t\tTrItemSData ( 0 00000002 )\r\n" +
                      format("\t\t\tTrItemRData ( %.4f %.4f %.4f %d %d )\r\n", where.x, where.y, where.z, where.tile_x, where.tile_z) +
                      format("\t\t\tTrSignalType ( 00000000 0 %.7g %s )\r\n", normal_angle(object.heading), type.c_str()) + "\t\t)\r\n";
        if (!object.caption.empty())
            names.signal_units.push_back({.position = {.tile_x = where.tile_x, .tile_z = where.tile_z, .x = where.x, .y = where.y, .z = where.z},
                                          .items = 1,
                                          .name = object.caption,
                                          .default_aspect = "STOP"});
        auto& world = worlds[{where.tile_x, where.tile_z}];
        const auto q = qdirection(object.heading, object.pitch);
        world.objects += "\tSignal (\r\n" + format("\t\tUiD ( %u )\r\n", world.next_uid++) + "\t\tFileName ( " + object.shape + " )\r\n" +
                         format("\t\tPosition ( %.4f %.4f %.4f )\r\n", where.x, where.y, where.z) +
                         format("\t\tQDirection ( %.9g %.9g %.9g %.9g )\r\n", q[0], q[1], q[2], q[3]) + "\t\tVDbId ( 4294967295 )\r\n" +
                         "\t\tSignalSubObj ( 00000001 )\r\n\t\tSignalUnits ( 1\r\n" +
                         format("\t\t\tSignalUnit ( 0\r\n\t\t\t\tTrItemId ( 0 %u )\r\n\t\t\t)\r\n", id) + "\t\t)\r\n\t)\r\n";
        ++world.count;
        ++result.closed_signals;
    }
    // The speeds: a limit post where each of speeds1/2.dat's stretches
    // begins (as its trains come to it), its sign turned to them
    // (SpeedLimits: travel along a node is limited by a sign facing back
    // along it); no sign in the world.
    if (options.speed_posts) {
        for (std::size_t t = 0; t < 2; ++t) {
            double last = -1.0;
            for (const auto& speed : route.speeds[t]) {
                if (speed.kmh <= 0.0 || speed.kmh == last) continue;
                last = speed.kmh;
                const auto at = item_place(t, at_element(t, speed.from));
                if (!at) continue;
                const double angle = normal_angle((t == 0 ? 0.5 : 1.5) * pi - at->point.heading);
                const auto where = place(at->point.at, options);
                const auto id = static_cast<std::uint32_t>(item_list.size());
                item_list.push_back({at->node, at->offset});
                items_text += "\t\tSpeedPostItem (\r\n" + format("\t\t\tTrItemId ( %u )\r\n", id) +
                              format("\t\t\tTrItemSData ( %.4f 00000006 )\r\n", at->offset) +
                              format("\t\t\tTrItemPData ( %.4f %.4f %d %d )\r\n", where.x, where.z, where.tile_x, where.tile_z) + r_data(at->point) +
                              format("\t\t\tSpeedpostTrItemData ( 642 %g %.7g )\r\n", speed.kmh, angle) + "\t\t)\r\n";
                ++result.speed_posts;
            }
        }
    }
    // The kilometre posts (the КЛУБ's, САУТ's and recorder's coordinate,
    // simulation/milepost.hpp: a speed post with flag 0x80 and no limit,
    // its number the km), from the .trk's pickets (below). No sign in the
    // world.
    {
        const auto post = [&](const std::size_t t, const double along, const double km) {
            const auto at = item_place(t, along);
            if (!at) return;
            const double angle = normal_angle((t == 0 ? 0.5 : 1.5) * pi - at->point.heading);
            const auto where = place(at->point.at, options);
            const auto id = static_cast<std::uint32_t>(item_list.size());
            item_list.push_back({at->node, at->offset});
            items_text += "\t\tSpeedPostItem (\r\n" + format("\t\t\tTrItemId ( %u )\r\n", id) +
                          format("\t\t\tTrItemSData ( %.4f 00000006 )\r\n", at->offset) +
                          format("\t\t\tTrItemPData ( %.4f %.4f %d %d )\r\n", where.x, where.z, where.tile_x, where.tile_z) + r_data(at->point) +
                          format("\t\t\tSpeedpostTrItemData ( 128 %.4f %.7g )\r\n", km, angle) + "\t\t)\r\n";
            ++result.kilometre_posts;
        };
        // A track's stretches of one picket (ZDS cuts a 100 m picket into
        // shorter elements on curves and turnouts, each with the picket's
        // number): where two meet, the coordinate is the higher one's
        // number (a picket runs from its number up). Between two such
        // points that run on with the distance, a post at each whole km;
        // where the numbers jump (a line's numbering starts anew) and at a
        // stretch's start, a post with the coordinate there, a km's fraction.
        for (std::size_t t = 0; t < 2; ++t) {
            const auto& elements = route.tracks[t];
            const auto n = (std::min)(elements.size(), lines[t].size());
            // No pickets in the .trk (all 0): no posts, the coordinate unknown.
            if (std::all_of(elements.begin(), elements.begin() + static_cast<std::ptrdiff_t>(n), [](const auto& e) { return e.ordinate == 0; }))
                continue;
            const auto& starts = element_start[t];
            const auto own = [&](const std::size_t e) { return !(t == 1 && e < shared.size() && shared[e]); };
            // The pickets' runs: [first, end) elements of one number.
            struct Run {
                std::size_t first{}, end{};
                double number{};
            };
            std::vector<Run> pickets;
            for (std::size_t e = 0; e < n; ++e) {
                if (!own(e)) continue;
                const auto number = static_cast<double>(elements[e].ordinate);
                if (!pickets.empty() && pickets.back().end == e && pickets.back().number == number) pickets.back().end = e + 1;
                else pickets.push_back({e, e + 1, number});
            }
            const auto length = [&](const Run& r) { return starts[r.end] - starts[r.first]; };
            for (std::size_t i = 0; i < pickets.size(); ++i) {
                const auto& run = pickets[i];
                const bool joined = i > 0 && pickets[i - 1].end == run.first;
                const bool on = joined && std::abs(run.number - pickets[i - 1].number) <= 1.5 * (length(pickets[i - 1]) + length(run)) / 2.0 + 50.0;
                if (!on) {
                    // A stretch's start or a jump: the way its numbers run
                    // from the next run's, the coordinate at its start.
                    const bool next_on = i + 1 < pickets.size() && pickets[i + 1].first == run.end;
                    const bool rising = !next_on || pickets[i + 1].number > run.number;
                    post(t, starts[run.first], (rising ? run.number : run.number + length(run)) / 1000.0);
                    continue;
                }
                // From the last run's meeting point on to this one's.
                const auto& last = pickets[i - 1];
                const double here = starts[run.first];
                const double coordinate = (std::max)(run.number, last.number);
                const bool rising = run.number > last.number;
                const double back = here - length(last);
                const double before = rising ? last.number : last.number + length(last);
                for (double km = std::ceil((std::min)(before, coordinate) / 1000.0); km * 1000.0 <= (std::max)(before, coordinate); ++km) {
                    const double meter = km * 1000.0;
                    if (meter == before) continue;
                    const double share = coordinate == before ? 1.0 : (meter - before) / (coordinate - before);
                    post(t, back + (here - back) * share, km);
                }
            }
        }
        if (result.kilometre_posts > 0) result.notes.push_back(std::to_string(result.kilometre_posts) + " kilometre posts (the КЛУБ's coordinate)");
    }
    // The stations: a platform on each main track, 250 m about the
    // station's element (start_kilometers*.dat gives a point, not the
    // platform's ends: PROBABLE), a pair of items on its node.
    if (options.platforms) {
        constexpr double half = 125.0;
        for (const auto& station : route.stations) {
            for (std::size_t t = 0; t < 2; ++t) {
                const auto element = t == 0 ? station.forward : station.backward;
                if (element < 0 || static_cast<std::size_t>(element) >= lines[t].size()) continue;
                if (t == 1 && shared[static_cast<std::size_t>(element)]) continue; // the single track's: one platform
                const auto centre = item_place(t, at_element(t, element));
                if (!centre) continue;
                const double c = at_element(t, element);
                auto a = item_place(t, c - half), b = item_place(t, c + half);
                if (!a || !b) continue;
                // Both ends on the centre's node.
                if (a->node != centre->node) a = ItemPlace{centre->node, 0.0, a->point};
                if (b->node != centre->node) b = ItemPlace{centre->node, node_length[centre->node], b->point};
                if (b->offset - a->offset < 10.0) continue;
                const auto first = static_cast<std::uint32_t>(item_list.size());
                const auto name = quoted(station.name), platform = quoted(station.name + " п." + std::to_string(t + 1));
                for (int k = 0; k < 2; ++k) {
                    const auto& end = k == 0 ? *a : *b;
                    item_list.push_back({end.node, end.offset});
                    items_text += "\t\tPlatformItem (\r\n" + format("\t\t\tTrItemId ( %u )\r\n", first + k) +
                                  format("\t\t\tTrItemSData ( %.4f 00000002 )\r\n", end.offset) + r_data(end.point) +
                                  format("\t\t\tPlatformTrItemData ( %s %u )\r\n", k == 0 ? "00000000" : "ffff0000", k == 0 ? first + 1 : first) +
                                  "\t\t\tPlatformName ( " + platform + " )\r\n\t\t\tStation ( " + name + " )\r\n" +
                                  "\t\t\tPlatformMinWaitingTime ( 60 )\r\n\t\t\tPlatformNumPassengersWaiting ( 20 )\r\n\t\t)\r\n";
                }
                ++result.platforms;
            }
        }
    }
    // Each vector node's items by their offset.
    std::map<std::uint32_t, std::vector<std::pair<double, std::uint32_t>>> node_items;
    for (std::uint32_t id = 0; id < item_list.size(); ++id)
        if (item_list[id].node != 0) node_items[item_list[id].node].emplace_back(item_list[id].offset, id);
    for (auto& [node, list] : node_items) std::stable_sort(list.begin(), list.end());

    const auto uid_text = [&](const GraphNode& node, const bool world_object) {
        const auto where = place(node.at.at, options);
        const auto& p = placed[node.track][(std::min)(node.element, placed[node.track].size() - 1)];
        return format("\t\t\tUiD ( %d %d %u 1 %d %d %.4f %.4f %.4f %.9g %.9g 0 )\r\n", world_object ? p.world_x : where.tile_x,
                      world_object ? p.world_z : where.tile_z, world_object ? p.uid : 0u, where.tile_x, where.tile_z, where.x, where.y, where.z,
                      node.pitch, node.at.heading);
    };
    const auto pins_text = [](const std::vector<Pin>& pins, const std::size_t in) {
        std::string text = format("\t\t\tTrPins ( %zu %zu\r\n", in, pins.size() - in);
        for (const auto& pin : pins) text += format("\t\t\t\tTrPin ( %u %u )\r\n", pin.node, pin.direction);
        return text + "\t\t\t)\r\n";
    };
    std::string nodes_text;
    std::size_t junctions = 0;
    for (std::uint32_t index = 1; index < graph.size(); ++index) {
        const auto& node = graph[index];
        nodes_text += format("\t\tTrackNode ( %u\r\n", index);
        if (node.kind == Kind::end) {
            nodes_text += "\t\t\tTrEndNode ( 0 )\r\n" + uid_text(node, true) + pins_text(node.pins, 1);
        } else if (node.kind == Kind::junction) {
            ++junctions;
            // No world object of its own yet (stage 2b: the turnouts).
            nodes_text += format("\t\t\tTrJunctionNode ( 0 %u 0 )\r\n", junction_shape) + uid_text(node, false) + pins_text(node.pins, 1);
        } else {
            std::size_t count = 0;
            std::string list;
            for (auto e = node.first; e <= node.last && e < lines[node.track].size(); ++e) {
                if (!drawn(node.track, e)) continue;
                const auto& p = placed[node.track][e];
                for (std::size_t k = 0; k < lines[node.track][e].sections.size(); ++k) {
                    const auto& s = lines[node.track][e].sections[k];
                    const auto where = place(s.start, options);
                    list += format(" %u %u %d %d %u 0 1 00 %d %d %.4f %.4f %.4f %.9g %.9g 0", paths[p.path].sections[k], path_number(p.path), p.world_x,
                                   p.world_z, p.uid, where.tile_x, where.tile_z, where.x, where.y, where.z, s.pitch, s.heading);
                    ++count;
                }
            }
            std::string refs;
            if (const auto it = node_items.find(index); it != node_items.end()) {
                refs = format("\t\t\t\tTrItemRefs ( %zu\r\n", it->second.size());
                for (const auto& [offset, id] : it->second) refs += format("\t\t\t\t\tTrItemRef ( %u )\r\n", id);
                refs += "\t\t\t\t)\r\n";
            }
            nodes_text += "\t\t\tTrVectorNode (\r\n" + format("\t\t\t\tTrVectorSections ( %zu", count) + list + " )\r\n" + refs + "\t\t\t)\r\n" +
                          pins_text(node.pins, 1);
        }
        nodes_text += "\t\t)\r\n";
    }
    const std::uint32_t node_count = static_cast<std::uint32_t>(graph.size() - 1);
    result.junctions = junctions;
    if (junctions > 0) result.notes.push_back(std::to_string(junctions) + " junctions where track 2 leaves or joins track 1 (single-track stretches)");
    const auto file_stem = std::u8string(options.route_id.begin(), options.route_id.end());
    bool ok = write_unicode(folder / (file_stem + u8".tdb"), "SIMISA@@@@@@@@@@JINX0T0t______\r\n\r\nTrackDB (\r\n\tSerial ( 1 )\r\n" +
                                                                 format("\tTrackNodes ( %u\r\n", node_count) + nodes_text + "\t)\r\n" +
                                                                 format("\tTrItemTable ( %zu\r\n", item_list.size()) + items_text + "\t)\r\n)\r\n");
    // The signals' liters: the route database's signal units (RTS reads the
    // names from it, at each signal item's place). A database there already
    // keeps the rest of it (the station routes the player made in RTS's
    // editor for the dispatcher).
    {
        const auto file = folder / (file_stem + u8".rtsdb");
        std::string original;
        if (std::ifstream in(file, std::ios::binary); in) original.assign(std::istreambuf_iterator<char>(in), {});
        if (!names.signal_units.empty() || !original.empty()) {
            std::string database_error;
            const auto database = formats::write_route_database(original, names, database_error);
            if (!database_error.empty()) {
                result.notes.push_back("the signals' names not written: " + database_error);
                if (!original.empty()) note_written(file); // left as it was, not removed as an old one
            } else {
                std::ofstream out(file, std::ios::binary);
                note_written(file);
                out.write(database.data(), static_cast<std::streamsize>(database.size()));
                ok = static_cast<bool>(out) && ok;
            }
        }
    }
    // The electrification from ZDS's current of each element.
    if (options.electrification) {
        ElectrificationInput input{.origin_tile_x = options.origin_tile_x, .origin_tile_z = options.origin_tile_z};
        for (std::size_t t = 0; t < 2; ++t) {
            const auto n = (std::min)(lines[t].size(), route.tracks[t].size());
            input.along[t] = element_start[t];
            input.along[t].resize(n + 1, element_start[t].empty() ? 0.0 : element_start[t].back());
            for (std::size_t e = 0; e < n; ++e) {
                input.voltage[t].push_back(route.tracks[t][e].voltage);
                input.ordinate[t].push_back(route.tracks[t][e].ordinate);
                // An element without sections (under a centimetre): where the one before ends.
                input.at[t].push_back(!lines[t][e].sections.empty() ? lines[t][e].sections.front().start
                                      : e > 0                         ? input.at[t].back()
                                                                      : glm::dvec3{});
            }
        }
        for (const auto& station : route.stations) input.stations.push_back({station.name, {station.forward, station.backward}});
        for (std::uint32_t index = 1; index < graph.size(); ++index) {
            const auto& node = graph[index];
            if (node.kind != Kind::vector) continue;
            NodeElements list{.node = index, .track = node.track, .length = node_length[index]};
            for (auto e = node.first; e <= node.last && e < lines[node.track].size(); ++e) {
                if (node.track == 1 && shared[e]) continue;
                double length = 0.0;
                if (drawn(node.track, e))
                    for (const auto& s : lines[node.track][e].sections) length += s.length;
                list.elements.push_back({.index = e, .offset = on_node[node.track][e].offset, .length = length});
            }
            input.nodes.push_back(std::move(list));
        }
        const auto electric = make_electrification(input);
        if (!electric.empty()) {
            ok = write_unicode(folder / (file_stem + u8".electrotype"), electric.types) && ok;
            ok = write_unicode(folder / (file_stem + u8".electrodb"), electric.database) && ok;
            result.substations = electric.substations;
            result.electrified_nodes = electric.nodes;
            result.ac = electric.ac;
            result.dc = electric.dc;
            result.notes.push_back(std::string("the electrification from ZDS's current (") +
                                   (electric.ac && electric.dc ? "25 kV AC and 3 kV DC" : electric.ac ? "25 kV AC" : "3 kV DC") + "): " +
                                   std::to_string(electric.substations) + " substations, an electrosection each, wire over " +
                                   std::to_string(electric.nodes) + " track nodes");
        }
    }
    if (result.signals > 0)
        result.notes.push_back(std::to_string(result.signals) + " signals (" + std::to_string(result.signals_at_models) + " where ZDS's own model of theirs stood)");
    if (result.closed_signals > 0)
        result.notes.push_back(std::to_string(result.closed_signals) + " signals of the station tracks lit closed (no side tracks yet)");
    if (result.speed_posts > 0) result.notes.push_back(std::to_string(result.speed_posts) + " speed limits");
    if (result.platforms > 0) result.notes.push_back(std::to_string(result.platforms) + " platforms");

    // The route's tsection.dat: its sections, its dynamic tracks' paths and
    // the junctions' shape (its main route 0; no shape file of its own yet).
    std::string tsection = "SIMISA@@@@@@@@@@JINX0T0t______\r\n\r\n" + format("TrackSections ( %u\r\n", sections.next) + sections.text + ")\r\n";
    if (junctions > 0) {
        tsection += format("TrackShapes ( %u\r\n", junction_shape + 1) + format("\tTrackShape ( %u\r\n", junction_shape) +
                    "\t\tFileName ( ZDS_Junction.s )\r\n\t\tNumPaths ( 2 )\r\n\t\tSectionIdx ( 0 0 0 0 0 )\r\n\t\tSectionIdx ( 0 0 0 0 0 )\r\n"
                    "\t\tMainRoute ( 0 )\r\n\t)\r\n)\r\n";
    }
    tsection += format("SectionIdx ( %zu\r\n", paths.size());
    for (std::size_t i = 0; i < paths.size(); ++i) {
        tsection += format("\tTrackPath ( %u %zu", path_number(i), paths[i].sections.size());
        for (const auto n : paths[i].sections) tsection += format(" %u", n);
        tsection += " )\r\n";
    }
    tsection += ")\r\n";
    ok = write_unicode(folder / "tsection.dat", tsection) && ok;

    // World files.
    for (const auto& [tile, world] : worlds) {
        ok = write_unicode(folder / "WORLD" / world_name(tile.first, tile.second),
                           "SIMISA@@@@@@@@@@JINX0w0t______\r\n\r\nTr_Worldfile (\r\n" + world.objects + ")\r\n") &&
             ok;
        result.objects += world.count;
    }
    result.world_files = worlds.size();

    // The route file.
    double top_speed = 0.0;
    for (const auto& list : route.speeds)
        for (const auto& s : list) top_speed = (std::max)(top_speed, s.kmh);
    bool electrified = false;
    for (const auto& track : route.tracks)
        for (const auto& e : track) electrified = electrified || e.voltage != 0;
    const auto route_start = lines[0].empty() ? TilePlace{} : place(lines[0].front().sections.front().start, options);
    std::string description = "Маршрут ZDSimulator, переведённый openrts-zds-convert со своей копии игры из Steam.";
    std::string trk = "SIMISA@@@@@@@@@@JINX0r1t______\r\n\r\nTr_RouteFile (\r\n" + format("\tRouteID ( %s )\r\n", options.route_id.c_str()) +
                      "\tName ( \"" + options.name + "\" )\r\n\tDescription ( \"" + description + "\" )\r\n" +
                      format("\tFileName ( %s )\r\n", options.route_id.c_str()) + format("\tElectrified ( %08x )\r\n", electrified ? 1u : 0u) +
                      "\tMountains ( 00000000 )\r\n\tOverheadWireHeight ( 6 )\r\n\tPassengerRuleSet ( 0 )\r\n\tFreightRuleSet ( 0 )\r\n"
                      "\tSignalSet ( 0 )\r\n\tGantrySet ( 0 )\r\n\tTrackGauge ( 0 )\r\n\tEra ( 0 )\r\n" +
                      format("\tSpeedLimit ( %.4f )\r\n", (top_speed > 0.0 ? top_speed : 120.0) / 3.6) + "\tTerrainErrorScale ( 1 )\r\n" +
                      format("\tRouteStart ( %d %d %.3f %.3f )\r\n", route_start.tile_x, route_start.tile_z, route_start.x, route_start.z) +
                      "\tMilepostUnitsKilometers ( )\r\n\tTempRestrictedSpeed ( 6.9444447 )\r\n";
    // The shared folders its objects come from too (openRTS mounts them onto
    // the route; RTS skips the token).
    for (const auto& mounted : options.mount_routes) trk += "\tORTSAddMountRoutePath ( \"" + mounted + "\" )\r\n";
    // The sky and weather of an installed route: its ENVFILES and the
    // seasons' files its .trk names.
    if (!options.environment_from.empty()) {
        const auto definition = formats::load_route_definition(options.environment_from);
        const auto source = options.environment_from / "ENVFILES";
        std::error_code copy_error;
        if (!definition.ok() || definition.environments.empty() || !fs::is_directory(source, copy_error)) {
            result.notes.push_back("no sky taken: " + options.environment_from.string() + " has no ENVFILES or no Environment in its .trk");
        } else {
            fs::copy(source, folder / "ENVFILES", fs::copy_options::recursive | fs::copy_options::overwrite_existing, copy_error);
            if (copy_error) result.notes.push_back("ENVFILES not copied: " + copy_error.message());
            std::error_code walk_error;
            for (auto it = fs::recursive_directory_iterator(source, walk_error); !walk_error && it != fs::recursive_directory_iterator(); it.increment(walk_error))
                if (it->is_regular_file(walk_error)) note_written(folder / "ENVFILES" / it->path().lexically_relative(source));
            trk += "\tEnvironment (\r\n";
            for (const auto& entry : definition.environments) trk += "\t\t" + entry.condition + " ( " + entry.file + " )\r\n";
            trk += "\t)\r\n";
        }
    }
    trk += ")\r\n";
    ok = write_unicode(folder / (file_stem + u8".trk"), trk) && ok;

    // A path a main track: a kilometre in, to 200 m before its far end;
    // track 2's trains run from its far end.
    for (int t = 0; t < 2; ++t) {
        const auto& line = lines[static_cast<std::size_t>(t)];
        if (line.empty()) continue;
        double length = 0.0;
        for (const auto& element : line)
            for (const auto& s : element.sections) length += s.length;
        const double margin_start = (std::min)(1000.0, length * 0.25), margin_end = (std::min)(200.0, length * 0.1);
        const double from = t == 0 ? margin_start : length - margin_start;
        const double to = t == 0 ? length - margin_end : margin_end;
        formats::TrainPath path;
        const auto number = std::to_string(t + 1);
        path.id = options.route_id + " " + number;
        path.name = options.name + ": путь " + number;
        path.start = "путь " + number;
        path.end = "путь " + number;
        for (const double along : {from, to}) {
            const auto at = place(point_along(line, along).at, options);
            path.points.push_back({.position = {at.tile_x, at.tile_z, at.x, at.y, at.z}, .kind = 1, .flags = 1});
        }
        path.nodes = {{.flags = 0, .next = 1, .next_siding = formats::PathNode::invalid, .point = 0},
                      {.flags = 0, .next = formats::PathNode::invalid, .next_siding = formats::PathNode::invalid, .point = 1}};
        const auto bytes = formats::write_train_path(path);
        const auto file = folder / "PATHS" / (file_stem + u8"_" + std::u8string(number.begin(), number.end()) + u8".pat");
        std::ofstream out(file, std::ios::binary);
        note_written(file);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        ok = static_cast<bool>(out) && ok;
    }

    result.sections = sections.count;
    result.paths = paths.size();
    result.nodes = node_count;
    if (sections.next + paths.size() > 65536)
        result.notes.push_back("section and path numbers go past 65535 (" + std::to_string(sections.next + paths.size()) + ")");
    if (!ok) result.error = "some files could not be written in " + folder.string();
    return result;
}

} // namespace openrts::zds
