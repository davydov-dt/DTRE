// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A platform's mesh (platform_body.hpp): bands along its edge (the coping,
// the yellow line, the tactile strip, the top), the wall or the posts under
// it, its ends, its railing. Everything is asked of the line at (along,
// back), so the pieces meet and a ramp goes on from the top.

#include <openrts/track/platform_body.hpp>

#include "structure_builder.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>
#include <vector>

#include <glm/geometric.hpp>

namespace openrts::track {

namespace {

using Stuff = StructureStuff;

constexpr double piece_length = 100.0; // m
constexpr std::array<float, 3> level_far{160.0f, 500.0f, 5000.0f};
constexpr int levels = 3;
constexpr std::array<double, levels> chord{0.008, 0.03, 0.15}, longest_step{10.0, 20.0, 50.0};

constexpr double nose = 0.16;       // m: the coping's thickness
constexpr double slab = 0.26;       // of a deck on posts
constexpr double overhang = 0.12;   // m the coping stands over the wall
constexpr double foot = 0.6;        // m the walls go on under the ground
constexpr double ramp_slope = 0.1;  // rise per metre
constexpr double step_rise = 0.155, step_run = 0.32;
constexpr double low_drop = 0.7;    // a top no higher over the ground has its ramps as wide as itself
constexpr double way_wide = 3.0;    // m: a high platform's ramp or stairs
constexpr double way_from_edge = 0.6;
constexpr double way_least = 0.9;
constexpr double rail_in = 0.10;    // m from an edge to the railing's axis
constexpr double rail_post_step = 2.0, rail_height = 1.10;
constexpr double support_step = 6.0;

glm::dvec2 plan_of(const glm::dvec3& p) { return {p.x, p.z}; }
constexpr glm::dvec3 up{0.0, 1.0, 0.0};

Stuff top_of(const PlatformSurface s) {
    switch (s) {
    case PlatformSurface::asphalt: return Stuff::platform_asphalt;
    case PlatformSurface::paving: return Stuff::paving;
    case PlatformSurface::slabs: return Stuff::platform_slabs;
    }
    return Stuff::platform_asphalt;
}

// A place across: metres from the edge, or from the far one.
struct Bound {
    double off = 0.0;
    bool far = false;
    [[nodiscard]] double at(const double width) const { return far ? width - off : off; }
};
struct Band {
    Bound from, to;
    Stuff stuff{};
    bool top = false; // the platform's own surface (its material)
};

} // namespace

std::size_t platform_piece_count(const double length) noexcept {
    return (std::max)(std::size_t{1}, static_cast<std::size_t>(std::lround(length / piece_length)));
}

glm::dvec3 platform_piece_origin(const PlatformLine& line, const std::size_t piece) {
    return line.at(line.length() * (static_cast<double>(piece) + 0.5) / static_cast<double>(platform_piece_count(line.length()))).edge;
}

struct PlatformShape::Impl {
    PlatformFields platform;
    std::shared_ptr<const PlatformLine> line;
    std::vector<Band> bands;
    std::size_t count = 1;

    // What an end has: a way down `run` long between two places across.
    struct Way {
        PlatformEnd kind = PlatformEnd::wall;
        double at = 0.0;   // along the platform
        double sign = 1.0; // past its last end; -1 before its first
        double from = 0.0, to = 0.0;
        double run = 0.0;
        int steps = 0;
        double drop = 0.0; // its top over the ground, in its middle
    };
    std::array<Way, 2> ways;

    [[nodiscard]] double y(const double s, const double a) const { return line->at(s).top(a); }
    [[nodiscard]] glm::dvec3 at(const double s, const double a, const double height) const {
        const auto place = line->at(s);
        const auto p = plan_of(place.edge) + place.back * a;
        return {p.x, height, p.y};
    }
    [[nodiscard]] double ground(const double s) const { return line->at(s).ground; }
    [[nodiscard]] double piece_start(const std::size_t i) const { return line->length() * static_cast<double>(i) / static_cast<double>(count); }

    void lay_out() {
        const double width = line->narrowest();
        const auto top = top_of(platform.surface);
        const auto mirrored = [&](const double from, const double to, const Stuff stuff, const bool own = false) {
            bands.push_back({{from, false}, {to, false}, stuff, own});
            if (platform.island) bands.push_back({{to, true}, {from, true}, stuff, own});
        };
        const double coping = width >= 2.2 ? 0.60 : width >= 1.3 ? 0.45 : 0.0;
        double done = 0.0;
        if (coping > 0.0) mirrored(0.0, coping, Stuff::edging), done = coping;
        if (coping > 0.0 && platform.warning) {
            mirrored(done, done + 0.10, Stuff::yellow);
            done += 0.10;
            if (width >= (platform.island ? 3.6 : 2.2)) {
                mirrored(done, done + 0.10, top, true);
                mirrored(done + 0.10, done + 0.60, Stuff::tactile);
                done += 0.60;
            }
        }
        // The kerb at the back.
        const double kerb = !platform.island && width >= 1.3 ? 0.15 : 0.0;
        bands.push_back({{done, false}, {platform.island ? done : kerb, true}, top, true});
        if (kerb > 0.0) bands.push_back({{kerb, true}, {0.0, true}, Stuff::edging, false});

        for (const bool last : {false, true}) {
            auto& way = ways[last ? 1 : 0];
            way.kind = last ? platform.end : platform.start;
            way.at = last ? line->length() : 0.0;
            way.sign = last ? 1.0 : -1.0;
            const auto place = line->at(way.at);
            way.drop = place.top(place.width * 0.5) - place.ground;
            if (way.kind == PlatformEnd::wall || way.drop < 0.05) {
                way.kind = PlatformEnd::wall;
                continue;
            }
            const bool low = way.drop <= low_drop;
            const double room = place.width - (platform.island ? 2.0 : 1.0) * (low ? 0.0 : way_from_edge);
            const double wide = low ? place.width : (std::min)(room, way_wide);
            if (wide < way_least) {
                way.kind = PlatformEnd::wall;
                continue;
            }
            way.from = platform.island ? (place.width - wide) * 0.5 : place.width - wide;
            way.to = way.from + wide;
            if (way.kind == PlatformEnd::ramp) {
                way.run = way.drop / ramp_slope;
            } else {
                way.steps = (std::max)(1, static_cast<int>(std::lround(way.drop / step_rise)));
                way.run = step_run * static_cast<double>(way.steps - 1);
            }
        }
    }

    // A way down's sides there: an island's tracks may come together.
    [[nodiscard]] std::pair<double, double> way_across(const Way& way, const double s) const {
        if (!platform.island) return {way.from, way.to};
        const double width = line->at(s).width, room = (std::max)(width - 0.2, 0.3);
        const double wide = (std::min)(way.to - way.from, room), middle = (std::min)((way.from + way.to) * 0.5, width - wide * 0.5);
        return {middle - wide * 0.5, middle + wide * 0.5};
    }
    // The height on it `past` metres from the platform's end, as a slope.
    [[nodiscard]] double way_height(const Way& way, const double past, const double a) const {
        const double t = way.run > 0.0 ? std::clamp(past / way.run, 0.0, 1.0) : 1.0;
        const double from = y(way.at, a), to = ground(way.at + way.sign * way.run) + (way.kind == PlatformEnd::stairs ? way.drop / way.steps : 0.02);
        return from + (to - from) * t;
    }

    // ---- The mesh ----

    // The rows of a stretch: as far apart as the curves let them.
    [[nodiscard]] std::vector<double> rows(const double from, const double to, const int level) const {
        std::vector<double> out{from};
        const auto bent = [&](const double a, const double b) {
            const auto p = line->at(a), q = line->at(b);
            for (const double t : {0.25, 0.5, 0.75}) {
                const auto m = line->at(a + (b - a) * t);
                const auto far = [](const PlatformPlace& x) {
                    const auto f = plan_of(x.edge) + x.back * x.width;
                    return glm::dvec3{f.x, x.far_height, f.y};
                };
                if (glm::length(p.edge + (q.edge - p.edge) * t - m.edge) > chord[static_cast<std::size_t>(level)]) return true;
                if (glm::length(far(p) + (far(q) - far(p)) * t - far(m)) > chord[static_cast<std::size_t>(level)]) return true;
            }
            return false;
        };
        while (out.back() < to - 1e-6) {
            const double s = out.back();
            double by = (std::min)(longest_step[static_cast<std::size_t>(level)], to - s);
            while (by > 1.0 && bent(s, s + by)) by *= 0.5;
            // (No sliver of a row at the end.)
            if (to - s - by < 0.3) by = to - s;
            out.push_back(s + by);
        }
        out.back() = to;
        return out;
    }

    [[nodiscard]] glm::dvec2 worn(const double s, const double a) const {
        const double width = line->at((std::clamp)(s, 0.0, line->length())).width;
        // (An island has no back, where dust and snow gather: both its edges are trodden.)
        return {std::clamp(a / (std::max)(width, 0.1) * (platform.island ? 0.6 : 1.0), 0.004, 0.996), s / 64.0};
    }

    // A quad of four places, the normal its plane's.
    void face(Builder& out, const Stuff stuff, const int material, const std::array<glm::dvec3, 4>& p, const std::array<glm::dvec2, 4>& uv,
              const std::array<glm::dvec2, 4>& across, const glm::dvec3& towards) const {
        structure_face(out, stuff, material, p, uv, across, towards);
    }
    // A wall between two places from their tops down to `under` the ground:
    // its picture's "across" is metres down from the top.
    void wall(Builder& out, const Stuff stuff, const glm::dvec3& a, const glm::dvec3& b, const double low_a, const double low_b, const double ua, const double ub,
              const glm::dvec3& towards) const {
        const auto down = [&](const glm::dvec3& p, const double low) { return glm::dvec3{p.x, low, p.z}; };
        const double deep_a = a.y - low_a, deep_b = b.y - low_b;
        const auto share = [](const double deep) { return std::clamp((deep - foot) > 0.05 ? deep / (deep - foot) : 1.0, 0.0, 3.0); };
        // (The wear's across: 0 at the top, 1 at the ground; what is under it does not show.)
        face(out, stuff, 0, {a, b, down(b, low_b), down(a, low_a)}, {{{0.0, ua}, {0.0, ub}, {deep_b, ub}, {deep_a, ua}}},
             {{{0.004, ua / 64.0}, {0.004, ub / 64.0}, {0.996 * share(deep_b), ub / 64.0}, {0.996 * share(deep_a), ua / 64.0}}}, towards);
    }

    // A box: its middle, half its sides; `faces` bit by bit: +x -x +y -y +z -z.
    void box(Builder& out, const Stuff stuff, const glm::dvec3& middle, const glm::dvec3& x, const glm::dvec3& y_, const glm::dvec3& z, const int faces) const {
        structure_box(out, stuff, middle, x, y_, z, faces);
    }

    // Posts and rails along places on the ground of a run.
    void railing(Builder& out, const std::vector<glm::dvec3>& at, const int level) const {
        if (level >= 2 || at.size() < 2) return;
        for (std::size_t i = 0; i < at.size(); ++i) {
            const auto way = at[(std::min)(i + 1, at.size() - 1)] - at[i > 0 ? i - 1 : 0];
            auto flat = glm::dvec3{way.x, 0.0, way.z};
            if (glm::length(flat) < 1e-6) continue;
            flat = glm::normalize(flat);
            const auto side = glm::cross(up, flat);
            box(out, Stuff::steel, at[i] + up * (rail_height * 0.5), side * 0.025, up * (rail_height * 0.5), flat * 0.025, 0b110111);
            if (i + 1 == at.size()) break;
            const auto along = at[i + 1] - at[i];
            const double long_ = glm::length(along);
            if (long_ < 0.05) continue;
            const auto dir = along / long_;
            const auto over = glm::normalize(glm::cross(dir, side));
            const auto rail = [&](const double height, const double half) {
                box(out, Stuff::steel, at[i] + along * 0.5 + up * height, side * half, over * (glm::dot(over, up) < 0.0 ? -half : half), dir * (long_ * 0.5), 0b001111);
            };
            rail(rail_height, 0.028);
            if (level == 0) rail(0.74, 0.016), rail(0.38, 0.016);
        }
    }
    // Every `rail_post_step` from..to, both given.
    [[nodiscard]] static std::vector<double> post_places(const double from, const double to) {
        std::vector<double> out{from};
        const int parts = (std::max)(1, static_cast<int>(std::ceil(std::abs(to - from) / rail_post_step - 1e-6)));
        for (int i = 1; i <= parts; ++i) out.push_back(from + (to - from) * i / parts);
        return out;
    }

    void add_body(Builder& out, const double from, const double to, const int level) const {
        const auto along = rows(from, to, level);
        const bool on_posts = platform.wall == PlatformWall::posts;
        const double thick = on_posts ? slab : nose;
        const int own = platform.material.path.empty() ? 0 : 1;
        for (std::size_t i = 0; i + 1 < along.size(); ++i) {
            const std::array<double, 2> s{along[i], along[i + 1]};
            const std::array<PlatformPlace, 2> place{line->at(s[0]), line->at(s[1])};
            const auto point = [&](const std::size_t e, const double a, const double height) {
                const auto p = plan_of(place[e].edge) + place[e].back * a;
                return glm::dvec3{p.x, height, p.y};
            };
            // The top's bands; an island's ridge has a row of its own.
            for (const auto& band : bands) {
                std::array<std::array<double, 3>, 2> a{};
                bool any = false;
                const bool ridge = platform.island && band.from.far != band.to.far;
                for (std::size_t e = 0; e < 2; ++e) {
                    a[e][0] = band.from.at(place[e].width);
                    a[e][2] = (std::max)(band.to.at(place[e].width), a[e][0]);
                    a[e][1] = ridge ? std::clamp(place[e].width * 0.5, a[e][0], a[e][2]) : a[e][2];
                    any = any || a[e][2] > a[e][0] + 1e-6;
                }
                if (!any) continue;
                for (std::size_t k = 0; k < (ridge ? 2u : 1u); ++k) {
                    std::array<std::uint32_t, 4> v{};
                    const std::array<std::pair<std::size_t, std::size_t>, 4> corner{{{0, k}, {1, k}, {1, k + 1}, {0, k + 1}}};
                    for (std::size_t c = 0; c < 4; ++c) {
                        const auto [e, j] = corner[c];
                        const double across = a[e][j];
                        const auto edge = plan_of(place[e].edge) + place[e].back * across;
                        const double tilt = (place[e].top((std::min)(across + 0.05, place[e].width)) - place[e].top((std::max)(across - 0.05, 0.0))) / 0.1;
                        const auto n = glm::normalize(glm::dvec3{-place[e].back.x * tilt, 1.0, -place[e].back.y * tilt});
                        // (The coping's and the lines' own pictures begin at their edges.)
                        const double picture = band.top ? across : band.from.far ? band.to.at(place[e].width) - across + 0.0 : across - band.from.off;
                        v[c] = out.vertex({edge.x, place[e].top(across), edge.y}, n, {picture, s[e]}, worn(s[e], across));
                    }
                    out.quad(band.stuff, band.top ? own : 0, v[0], v[1], v[2], v[3]);
                }
            }
            // Under both its edges.
            for (const bool far : {false, true}) {
                const auto n2 = (place[0].back + place[1].back) * (far ? 0.5 : -0.5);
                const glm::dvec3 towards{n2.x, 0.0, n2.y};
                const bool coped = !far || platform.island;
                const auto edge = [&](const std::size_t e, const double in) { return far ? place[e].width - in : in; };
                const std::array<double, 2> top{place[0].top(edge(0, 0.0)), place[1].top(edge(1, 0.0))};
                const std::array<double, 2> low{place[0].ground - foot, place[1].ground - foot};
                if (!coped && !on_posts) {
                    wall(out, Stuff::wall, point(0, edge(0, 0.0), top[0]), point(1, edge(1, 0.0), top[1]), low[0], low[1], s[0], s[1], towards);
                    continue;
                }
                // The coping's face and its underside.
                face(out, Stuff::edging, 0,
                     {point(0, edge(0, 0.0), top[0]), point(1, edge(1, 0.0), top[1]), point(1, edge(1, 0.0), top[1] - thick), point(0, edge(0, 0.0), top[0] - thick)},
                     {{{0.0, s[0]}, {0.0, s[1]}, {thick, s[1]}, {thick, s[0]}}}, {{{0.02, s[0] / 64.0}, {0.02, s[1] / 64.0}, {0.02, s[1] / 64.0}, {0.02, s[0] / 64.0}}}, towards);
                if (on_posts) continue;
                face(out, Stuff::edging, 0,
                     {point(0, edge(0, 0.0), top[0] - thick), point(1, edge(1, 0.0), top[1] - thick), point(1, edge(1, overhang), top[1] - thick),
                      point(0, edge(0, overhang), top[0] - thick)},
                     {{{0.0, s[0]}, {0.0, s[1]}, {overhang, s[1]}, {overhang, s[0]}}}, {{{0.02, 0.0}, {0.02, 0.0}, {0.02, 0.0}, {0.02, 0.0}}}, -up);
                wall(out, Stuff::wall, point(0, edge(0, overhang), top[0] - thick), point(1, edge(1, overhang), top[1] - thick), low[0], low[1], s[0], s[1], towards);
            }
            if (on_posts)
                face(out, Stuff::wall, 0,
                     {point(0, 0.0, place[0].top(0.0) - slab), point(1, 0.0, place[1].top(0.0) - slab), point(1, place[1].width, place[1].far_height - slab),
                      point(0, place[0].width, place[0].far_height - slab)},
                     {{{0.0, s[0]}, {0.0, s[1]}, {place[1].width, s[1]}, {place[0].width, s[0]}}}, {{{0.5, 0.0}, {0.5, 0.0}, {0.5, 0.0}, {0.5, 0.0}}}, -up);
        }
        if (on_posts) add_supports(out, from, to, level);
        if (platform.railing && !platform.island) {
            std::vector<glm::dvec3> at_back;
            for (const double stand : post_places(from, to)) {
                // (The end's own railing meets it there.)
                const double s = std::clamp(stand, rail_in, (std::max)(line->length() - rail_in, rail_in));
                const auto place = line->at(s);
                at_back.push_back(at(s, place.width - rail_in, place.top(place.width - rail_in)));
            }
            railing(out, at_back, level);
        }
    }

    // Frames under a deck: a beam across on two posts, three under a wide one.
    void add_supports(Builder& out, const double from, const double to, const int level) const {
        const double length = line->length();
        const int parts = (std::max)(1, static_cast<int>(std::lround((length - 1.6) / support_step)));
        for (int i = 0; i <= parts; ++i) {
            const double s = length < 3.0 ? length * 0.5 : 0.8 + (length - 1.6) * i / parts;
            if (s < from || s >= to + (to >= length ? 1.0 : 0.0) || (length < 3.0 && i > 0)) continue;
            const auto place = line->at(s);
            const glm::dvec3 back{place.back.x, 0.0, place.back.y}, way{ahead(place.heading).x, 0.0, ahead(place.heading).y};
            const double head = (std::min)(place.edge.y, place.far_height) - slab, half = (place.width - 0.5) * 0.5;
            if (half < 0.2) continue;
            if (level < 2) box(out, Stuff::wall, at(s, place.width * 0.5, head - 0.14), back * half, up * 0.16, way * 0.16, 0b111011);
            const int posts = place.width > 5.0 ? 3 : 2;
            const double low = place.ground - foot;
            for (int k = 0; k < posts; ++k) {
                const double a = 0.55 + (place.width - 1.10) * k / (posts - 1);
                box(out, Stuff::wall, at(s, a, (head - 0.2 + low) * 0.5), back * 0.15, up * ((head - 0.2 - low) * 0.5), way * 0.15, 0b110011);
            }
        }
    }

    void add_end(Builder& out, const Way& way, const int level) const {
        const auto place = line->at(way.at);
        const glm::dvec3 out_of{ahead(place.heading).x * way.sign, 0.0, ahead(place.heading).y * way.sign};
        const double low = place.ground - foot;
        const bool on_posts = platform.wall == PlatformWall::posts;
        // Its cross section.
        std::vector<double> across{0.0, place.width};
        if (platform.island) across.insert(across.begin() + 1, place.width * 0.5);
        for (std::size_t k = 0; k + 1 < across.size(); ++k) {
            const double a = across[k], b = across[k + 1];
            const auto pa = at(way.at, a, place.top(a)), pb = at(way.at, b, place.top(b));
            if (on_posts) wall(out, Stuff::edging, pa, pb, pa.y - slab, pb.y - slab, a, b, out_of);
            else {
                // (Its wall stands back under the copings.)
                const double wa = a <= 0.0 ? overhang : a, wb = b >= place.width && platform.island ? b - overhang : b;
                wall(out, Stuff::edging, pa, pb, pa.y - nose, pb.y - nose, a, b, out_of);
                const auto qa = at(way.at, wa, place.top(wa) - nose), qb = at(way.at, wb, place.top(wb) - nose);
                wall(out, Stuff::wall, qa, qb, low, low, wa, wb, out_of);
            }
        }
        const int own = platform.material.path.empty() ? 0 : 1;
        const auto stuff = top_of(platform.surface);
        const bool stairs = way.kind == PlatformEnd::stairs;
        if (way.kind != PlatformEnd::wall) {
            const bool stepped = stairs && level < 2;
            const auto side_wall = [&](const double s0, const double s1, const double a0, const double a1, const double y0, const double y1, const double sign) {
                const auto here = line->at(s0);
                wall(out, Stuff::wall, at(s0, a0, y0), at(s1, a1, y1), ground(s0) - foot, ground(s1) - foot, s0, s1, glm::dvec3{here.back.x, 0.0, here.back.y} * sign);
            };
            if (stepped) {
                const auto drop_at = [&](const double a, const int k) { return place.top(a) - (place.top(a) - ground(way.at + way.sign * way.run)) * k / way.steps; };
                for (int k = 0; k < way.steps; ++k) {
                    const double s0 = way.at + way.sign * step_run * k, s1 = way.at + way.sign * step_run * (k + 1);
                    const auto [a0, b0] = way_across(way, s0);
                    // The riser down to this step, then its tread.
                    // (The last one goes on into the ground.)
                    const double under = k + 1 == way.steps ? foot : 0.0, deep = 0.15 + under;
                    face(out, Stuff::edging, 0, {at(s0, a0, drop_at(way.from, k)), at(s0, b0, drop_at(way.to, k)), at(s0, b0, drop_at(way.to, k + 1) - under), at(s0, a0, drop_at(way.from, k + 1) - under)},
                         {{{0.0, a0}, {0.0, b0}, {deep, b0}, {deep, a0}}}, {{{0.02, 0.0}, {0.02, 0.0}, {0.02, 0.0}, {0.02, 0.0}}}, out_of);
                    if (k + 1 == way.steps) break; // the last one: the ground
                    const auto [a1, b1] = way_across(way, s1);
                    const double ya = drop_at(way.from, k + 1), yb = drop_at(way.to, k + 1);
                    face(out, Stuff::edging, 0, {at(s0, a0, ya), at(s1, a1, ya), at(s1, b1, yb), at(s0, b0, yb)},
                         {{{0.0, a0}, {step_run, a1}, {step_run, b1}, {0.0, b0}}}, {{{0.02, 0.0}, {0.02, 0.0}, {0.02, 0.0}, {0.02, 0.0}}}, up);
                    side_wall(s0, s1, a0, a1, ya, ya, -1.0);
                    side_wall(s0, s1, b0, b1, yb, yb, 1.0);
                }
            } else {
                const double run = (std::max)(way.run, 0.3);
                const int parts = (std::max)(1, static_cast<int>(std::ceil(run / (level == 0 ? 2.5 : 5.0))));
                for (int i = 0; i < parts; ++i) {
                    const std::array<double, 2> past{run * i / parts, run * (i + 1) / parts};
                    const std::array<double, 2> s{way.at + way.sign * past[0], way.at + way.sign * past[1]};
                    const std::array<std::pair<double, double>, 2> a{way_across(way, s[0]), way_across(way, s[1])};
                    std::array<glm::dvec3, 4> p{};
                    const std::array<std::pair<std::size_t, bool>, 4> corner{{{0, false}, {1, false}, {1, true}, {0, true}}};
                    std::array<glm::dvec2, 4> uv{}, across_uv{};
                    for (std::size_t c = 0; c < 4; ++c) {
                        const auto [e, right_side] = corner[c];
                        const double x = right_side ? a[e].second : a[e].first;
                        p[c] = at(s[e], x, way_height(way, past[e], right_side ? way.to : way.from));
                        uv[c] = {x, s[e]};
                        across_uv[c] = worn(s[e], x);
                    }
                    face(out, stairs ? Stuff::edging : stuff, stairs ? 0 : own, p, uv, across_uv, up);
                    side_wall(s[0], s[1], a[0].first, a[1].first, p[0].y, p[1].y, -1.0);
                    side_wall(s[0], s[1], a[0].second, a[1].second, p[3].y, p[2].y, 1.0);
                }
            }
        }
        if (!platform.railing) return;
        // Across the end beside the way down, then down both its sides.
        const auto across_end = [&](const double from, const double to) {
            if (to - from < 0.25) return;
            std::vector<glm::dvec3> p;
            for (const double a : post_places(from, to)) p.push_back(at(way.at - way.sign * rail_in, a, place.top(a)));
            railing(out, p, level);
        };
        const double near = 0.35, far = platform.island ? place.width - 0.35 : place.width - rail_in;
        if (way.kind == PlatformEnd::wall) {
            across_end(near, far);
            return;
        }
        across_end(near, way.from + rail_in);
        across_end(way.to - rail_in, far);
        if (way.drop <= low_drop) return;
        for (const bool right_side : {false, true}) {
            std::vector<glm::dvec3> p;
            for (const double past : post_places(0.0, way.run)) {
                const double s = way.at + way.sign * past;
                const auto [a, b] = way_across(way, s);
                const double x = right_side ? b - rail_in : a + rail_in;
                double height = way_height(way, past, right_side ? way.to : way.from);
                if (stairs) height = (std::min)(height, place.top(x)); // on the steps' line
                p.push_back(at(past == 0.0 ? s - way.sign * rail_in : s, x, height));
            }
            railing(out, p, level);
        }
    }

    [[nodiscard]] StructureShape piece(const std::size_t index, const glm::dvec3& origin) const {
        StructureShape shape;
        if (!line->ok() || index >= count) return shape;
        Builder out(shape, origin);
        if (!platform.material.path.empty())
            shape.materials.push_back({platform.material.path, static_cast<float>(std::clamp(platform.material_size, 0.1, 100.0))});
        const double from = piece_start(index), to = piece_start(index + 1);
        for (int level = 0; level < levels; ++level) {
            add_body(out, from, to, level);
            if (index == 0) add_end(out, ways[0], level);
            if (index + 1 == count) add_end(out, ways[1], level);
            out.end_level(level);
        }
        shape.level_distances.assign(level_far.begin(), level_far.end());
        // What it covers, in boxes along it.
        const auto cover = [&](const double s0, const double s1, const std::pair<double, double> a, const std::pair<double, double> b) {
            const auto p = plan_of(at(s0, (a.first + a.second) * 0.5, 0.0)) - plan_of(origin), q = plan_of(at(s1, (b.first + b.second) * 0.5, 0.0)) - plan_of(origin);
            const auto d = q - p;
            const double length = glm::length(d);
            if (length < 1e-6) return;
            const auto middle = (p + q) * 0.5;
            shape.footprint.push_back({{static_cast<float>(middle.x), static_cast<float>(middle.y)},
                                       {static_cast<float>(d.x / length), static_cast<float>(d.y / length)},
                                       static_cast<float>(length * 0.5 + 0.3),
                                       static_cast<float>((std::max)(a.second - a.first, b.second - b.first) * 0.5 + 0.1)});
        };
        const auto along = rows(from, to, 1);
        for (std::size_t i = 0; i + 1 < along.size(); ++i)
            cover(along[i], along[i + 1], {0.0, line->at(along[i]).width}, {0.0, line->at(along[i + 1]).width});
        for (const auto& way : ways) {
            if (way.kind == PlatformEnd::wall || (way.sign < 0.0 ? index != 0 : index + 1 != count)) continue;
            const double s = way.at + way.sign * way.run;
            cover(way.at, s, way_across(way, way.at), way_across(way, s));
        }
        shape.hash = shape_hash(shape);
        return shape;
    }
};

PlatformShape::PlatformShape(const PlatformFields& platform, std::shared_ptr<const PlatformLine> line) : impl_(std::make_unique<Impl>()) {
    auto& impl = *impl_;
    impl.platform = platform;
    impl.line = line ? std::move(line) : std::make_shared<const PlatformLine>();
    if (!impl.line->ok()) return;
    impl.count = platform_piece_count(impl.line->length());
    impl.lay_out();
}
PlatformShape::~PlatformShape() = default;
PlatformShape::PlatformShape(PlatformShape&&) noexcept = default;
PlatformShape& PlatformShape::operator=(PlatformShape&&) noexcept = default;

const PlatformLine& PlatformShape::line() const noexcept { return *impl_->line; }
std::size_t PlatformShape::pieces() const noexcept { return impl_->line->ok() ? impl_->count : 0; }
glm::dvec3 PlatformShape::piece_origin(const std::size_t piece) const { return platform_piece_origin(*impl_->line, piece); }
StructureShape PlatformShape::piece(const std::size_t piece) const { return impl_->piece(piece, piece_origin(piece)); }
double PlatformShape::first() const noexcept { return -impl_->ways[0].run; }
double PlatformShape::last() const noexcept { return impl_->line->length() + impl_->ways[1].run; }

std::optional<double> PlatformShape::surface(const double along, const double back) const {
    const auto& impl = *impl_;
    if (!impl.line->ok()) return std::nullopt;
    if (along >= 0.0 && along <= impl.line->length()) {
        const auto place = impl.line->at(along);
        if (back < 0.0 || back > place.width) return std::nullopt;
        return place.top(back);
    }
    const auto& way = impl.ways[along < 0.0 ? 0 : 1];
    const double past = (along - way.at) * way.sign;
    if (way.kind == PlatformEnd::wall || past > way.run) return std::nullopt;
    const auto [a, b] = impl.way_across(way, along);
    if (back < a || back > b) return std::nullopt;
    return impl.way_height(way, past, way.from + (way.to - way.from) * (b > a ? (back - a) / (b - a) : 0.0));
}

std::optional<double> PlatformShape::surface_at(const glm::dvec2& place) const {
    const auto& line = *impl_->line;
    if (!line.ok()) return std::nullopt;
    // The nearest place of its edge, then square to it.
    const double from = first(), to = last();
    const int parts = (std::max)(1, static_cast<int>(std::ceil((to - from) / 8.0)));
    double best = 1e300, s = from;
    for (int i = 0; i <= parts; ++i) {
        const double at = from + (to - from) * i / parts;
        if (const double d = glm::length(plan_of(line.at(at).edge) - place); d < best) best = d, s = at;
    }
    if (best > platform_island_reach + 8.0) return std::nullopt;
    PlatformPlace there;
    for (int k = 0; k < 8; ++k) {
        there = line.at(s);
        const double off = glm::dot(place - plan_of(there.edge), ahead(there.heading));
        const double next = std::clamp(s + off, from, to);
        if (std::abs(next - s) < 1e-5) break;
        s = next;
    }
    if (std::abs(glm::dot(place - plan_of(there.edge), ahead(there.heading))) > 0.05) return std::nullopt; // past an end
    return surface(s, glm::dot(place - plan_of(there.edge), there.back));
}

} // namespace openrts::track
