// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/catenary.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>

#include <openrts/track/train_paths.hpp>

namespace openrts::track {

namespace {

constexpr double pi = std::numbers::pi;
constexpr double gravity_tension = 18000.0;                      // N: the messenger's pull
constexpr double load_alternating = 15.5, load_direct = 29.4;    // N/m: the messenger, the contact wires, the droppers
constexpr double contact_radius = 0.0059;                        // m: a 100 mm2 contact wire
constexpr double messenger_radius_alternating = 0.00625, messenger_radius_direct = 0.007;
constexpr double dropper_radius = 0.002;
constexpr double pair_apart = 0.04;     // m between two contact wires
constexpr double dropper_first = 5.0;   // m from a mast to its first dropper
constexpr double dropper_step = 8.5;    // m between two droppers at most
constexpr double mast_top_radius = 0.145, mast_taper = 0.0075; // a spun concrete pole's: m, m a metre down
constexpr double mast_least_top = 9.6;  // m over the rail heads
constexpr double mast_foot = -4.0;      // m: under any ground beside a track
constexpr double anchor_contact_rise = 0.6; // m: the contact wire's end over its height

glm::dvec3 forward_of(const double heading) { return {std::sin(heading), 0.0, std::cos(heading)}; }
glm::dvec3 right_of(const double heading) { return {std::cos(heading), 0.0, -std::sin(heading)}; }
constexpr glm::dvec3 up{0.0, 1.0, 0.0};

double sign_of(const double v) { return v < 0.0 ? -1.0 : 1.0; }

// The track's tilt: + its left rail up (a right-hand curve's), as the
// drawn track's (sampled_curve).
double roll_of(const TrackPose& pose) {
    if (pose.curvature == 0.0) return 0.0;
    return sign_of(pose.curvature) * std::atan(std::abs(pose.cant) / 1000.0 / 1.5);
}

struct Tilted {
    glm::dvec3 right, up;
};
Tilted tilted(const TrackPose& pose) {
    const double r = roll_of(pose);
    const auto right = right_of(pose.heading);
    return {right * std::cos(r) - up * std::sin(r), up * std::cos(r) + right * std::sin(r)};
}

double mast_top(const CatenaryForm& form) { return (std::max)(mast_least_top, form.height + form.drop + 0.9); }
double mast_radius(const CatenaryForm& form, const double height) { return mast_top_radius + mast_taper * (std::max)(mast_top(form) - height, 0.0); }

bool in_curve(const double curvature) { return std::abs(curvature) * catenary_curve_radius > 1.0; }

// Where the wires are at a mast.
glm::dvec3 contact_at(const CatenaryPost& post, const CatenaryForm& form) {
    if (post.contact_at.y > 0.0) return post.anchor ? mast_place(post, form) + up * (post.contact_at.y + anchor_contact_rise) : from_mast(post, form, post.contact_at);
    if (post.anchor) return mast_place(post, form) + up * (form.height + anchor_contact_rise);
    return over_track(post.pose, post.stagger, form.height);
}
glm::dvec3 messenger_at(const CatenaryPost& post, const CatenaryForm& form) {
    if (post.messenger_at.y > 0.0) return post.anchor ? mast_place(post, form) + up * post.messenger_at.y : from_mast(post, form, post.messenger_at);
    if (post.anchor) return mast_place(post, form) + up * (form.height + form.drop);
    const bool over_wire = form.messenger_over_wire || in_curve(post.pose.curvature);
    return over_track(post.pose, over_wire ? post.stagger : 0.0, form.height + form.drop);
}

class ShapeBuilder {
public:
    explicit ShapeBuilder(const glm::dvec3& origin) : origin_(origin) {}
    void bar(const formats::CatenaryStuff stuff, const double from, const double to, const std::span<const glm::dvec3> points) {
        if (points.size() < 2) return;
        shape_.bars.push_back({.stuff = stuff,
                               .radius_from = static_cast<float>(from),
                               .radius_to = static_cast<float>(to),
                               .first = static_cast<std::uint32_t>(shape_.points.size()),
                               .count = static_cast<std::uint32_t>(points.size())});
        for (const auto& p : points) {
            const auto d = p - origin_;
            shape_.points.push_back({static_cast<float>(d.x), static_cast<float>(d.y), static_cast<float>(d.z)});
        }
    }
    void bar(const formats::CatenaryStuff stuff, const double radius, const glm::dvec3& a, const glm::dvec3& b) {
        const std::array points{a, b};
        bar(stuff, radius, radius, points);
    }
    [[nodiscard]] formats::CatenaryShape done() {
        std::uint64_t hash = 1469598103934665603ull;
        const auto mix = [&hash](const void* data, const std::size_t bytes) {
            const auto* b = static_cast<const unsigned char*>(data);
            for (std::size_t i = 0; i < bytes; ++i) {
                hash ^= b[i];
                hash *= 1099511628211ull;
            }
        };
        for (const auto& b : shape_.bars) {
            mix(&b.stuff, sizeof(b.stuff));
            mix(&b.radius_from, sizeof(float));
            mix(&b.radius_to, sizeof(float));
            mix(&b.count, sizeof(b.count));
        }
        for (const auto& p : shape_.points) mix(p.data(), sizeof(float) * 3);
        shape_.hash = hash;
        return std::move(shape_);
    }

private:
    glm::dvec3 origin_;
    formats::CatenaryShape shape_;
};

using Stuff = formats::CatenaryStuff;

// A mast's bracket: a level tube to the messenger, a strut under it, both
// on insulators, and the arm that holds the contact wire aside. `u` is
// from the track's axis towards the mast, `v` over the rail heads.
void add_bracket(ShapeBuilder& out, const CatenaryPost& post, const CatenaryForm& form) {
    const auto across = right_of(post.pose.heading) * static_cast<double>(post.side);
    const auto base = post.pose.position + up * catenary_rail_top;
    const auto at = [&](const glm::dvec2& p) { return base + across * p.x + up * p.y; };
    const auto flat = [&](const glm::dvec3& p) { return glm::dvec2{glm::dot(p - base, across), p.y - base.y}; };
    const auto c = flat(contact_at(post, form)), m = flat(messenger_at(post, form));
    const double middle = post.away + mast_radius(form, 0.0);
    const auto face = [&](const double v) { return middle - mast_radius(form, v); };

    constexpr double insulator = 0.65, insulator_radius = 0.055;
    const auto on_insulator = [&](const glm::dvec2& from, const glm::dvec2& to, const double radius) {
        const auto d = to - from;
        const double length = glm::length(d);
        const auto split = from + d * (std::min)(insulator / (std::max)(length, 1e-6), 0.5);
        out.bar(Stuff::insulator, insulator_radius, at(from), at(split));
        out.bar(Stuff::steel, radius, at(split), at(to));
    };
    const double level = m.y + 0.12;
    on_insulator({face(level), level}, {m.x - 0.35, level}, 0.028);
    out.bar(Stuff::steel, 0.02, at({m.x, level}), at(m));
    const double foot = level - (std::max)(form.drop - 0.15, 0.6);
    const glm::dvec2 strut_from{face(foot), foot}, strut_to{m.x + 0.25, level - 0.02};
    on_insulator(strut_from, strut_to, 0.032);

    // The arm pulls the wire outwards: its root is past the wire on the side
    // it is pulled to, between it and the mast or beyond it.
    const auto strut = strut_to - strut_from;
    const double along = std::clamp((std::max)((c.y + 0.55 - strut_from.y) / (std::max)(strut.y, 1e-6), 0.8 / (std::max)(glm::length(strut), 1e-6)), 0.0, 0.9);
    const auto held = strut_from + strut * along;
    const double out_side = c.x < -0.05 ? -1.0 : 1.0;
    const glm::dvec2 root{c.x + out_side * 1.15, c.y + 0.42};
    out.bar(Stuff::steel, 0.02, at(held), at(root));
    const std::array arm{at(root), at({c.x + out_side * 0.55, c.y + 0.28}), at({c.x, c.y + contact_radius})};
    out.bar(Stuff::steel, 0.012, 0.010, arm);
}

// An anchor mast's stay to the ground, against the wires' pull, and the
// weights that keep them tight. `out_way`: +1 the wires come from behind
// (the last mast), -1 from ahead.
void add_anchor(ShapeBuilder& out, const CatenaryPost& post, const CatenaryForm& form, const double out_way) {
    const auto mast = mast_place(post, form);
    const auto way = forward_of(post.pose.heading) * out_way;
    const auto ground = mast + way * 6.0 - up * 0.3; // the block's head: over the ground, 0.5 to 1 m under the rails' heads
    out.bar(Stuff::steel, 0.014, mast + up * (form.height + form.drop), ground);
    out.bar(Stuff::steel, 0.014, mast + up * (form.height + anchor_contact_rise), ground);
    out.bar(Stuff::concrete, 0.24, ground - up * 2.7, ground + up * 0.05);
    const auto weights = mast - way * 0.48;
    out.bar(Stuff::concrete, 0.17, weights + up * 1.6, weights + up * 3.4);
    out.bar(Stuff::steel, 0.01, weights + up * 3.4, weights + up * (form.height + form.drop));
}

// The insulators in a wire near its anchor mast (its first point, or its last).
void add_wire_insulator(ShapeBuilder& out, const std::span<const glm::dvec3> wire, const bool last) {
    if (wire.empty()) return;
    const auto mast = last ? wire.back() : wire.front();
    glm::dvec3 d{0.0};
    double length = 0.0;
    for (std::size_t i = 1; i < wire.size() && length < 3.0; ++i) { // its first points lie close together
        d = (last ? wire[wire.size() - 1 - i] : wire[i]) - mast;
        length = glm::length(d);
    }
    if (length < 3.0) return;
    out.bar(Stuff::insulator, 0.06, mast + d * (0.5 / length), mast + d * (1.4 / length));
}

TrackPose turned(TrackPose pose) {
    pose.heading += pose.heading > 0.0 ? -pi : pi;
    pose.grade = -pose.grade;
    pose.curvature = -pose.curvature;
    return pose;
}

glm::dvec3 rounded(const glm::dvec3& p) {
    return {std::round(p.x * 1000.0) / 1000.0, std::round(p.y * 1000.0) / 1000.0, std::round(p.z * 1000.0) / 1000.0};
}

} // namespace

// ---- The components ----

void describe(reflect::Type<CatenarySupport>& type) {
    type.name("CatenarySupport");
    type.field("track", &CatenarySupport::track, {.label = "On the track object"});
    type.field("path", &CatenarySupport::path, {.label = "Its path (a line's track from the left)"});
    type.field("distance", &CatenarySupport::distance, {.label = "Distance along the path", .unit = "m", .min = 0.0});
    type.field("place", &CatenarySupport::place, {.label = "Where it was last (the route's metres)", .unit = "m"});
    type.choice("side", &CatenarySupport::side, {{TrackSide::right, "right"}, {TrackSide::left, "left"}}, {.label = "Side of the way"});
    type.field("away", &CatenarySupport::away, {.label = "From the track's axis", .unit = "m", .min = 0.0});
    type.field("held", &CatenarySupport::held, {.label = "Put by hand"});
    type.field("own", &CatenarySupport::own, {.label = "Its own look, not the line's", .sparse = true});
    type.field("mast", &CatenarySupport::mast, {.label = "The masts' model", .asset = "model", .sparse = true});
    type.field("mast_turn", &CatenarySupport::mast_turn, {.label = "The model turned", .unit = "deg", .sparse = true});
    type.field("brackets", &CatenarySupport::brackets, {.label = "openRTS's brackets on the model", .sparse = true});
    type.field("messenger_at", &CatenarySupport::messenger_at, {.label = "The messenger on the mast", .unit = "m", .sparse = true});
    type.field("contact_at", &CatenarySupport::contact_at, {.label = "The contact wire on the mast", .unit = "m", .sparse = true});
    type.field("on_bracket", &CatenarySupport::on_bracket, {.label = "The wires end on its bracket", .sparse = true});
}

void describe(reflect::Type<TrackCatenary>& type) {
    type.name("TrackCatenary");
    type.field("mast", &TrackCatenary::mast, {.label = "The masts' model", .asset = "model"});
    type.field("mast_turn", &TrackCatenary::mast_turn, {.label = "The model turned", .unit = "deg"});
    type.field("brackets", &TrackCatenary::brackets, {.label = "openRTS's brackets on the model"});
    type.choice("side", &TrackCatenary::side,
                {{CatenarySide::automatic, "automatic"}, {CatenarySide::right, "right"}, {CatenarySide::left, "left"}}, {.label = "The masts' side"});
    type.field("span", &TrackCatenary::span, {.label = "Longest span (0: by the radius)", .unit = "m", .min = 0.0, .max = catenary_span_most});
    type.field("height", &TrackCatenary::height,
               {.label = "The wire over the rails", .unit = "m", .min = catenary_height_least, .max = catenary_height_most});
    type.field("away", &TrackCatenary::away, {.label = "Masts from the track's axis", .unit = "m", .min = catenary_away_least, .max = catenary_away_most});
    type.field("drop", &TrackCatenary::drop, {.label = "The messenger over the wire", .unit = "m", .min = 0.8, .max = 3.0});
    type.choice("current", &TrackCatenary::current,
                {{CatenaryCurrent::none, "none"}, {CatenaryCurrent::alternating, "alternating"}, {CatenaryCurrent::direct, "direct"}},
                {.label = "The current"});
    type.field("wires", &TrackCatenary::wires, {.label = "Contact wires (0: by the current)", .min = 0.0, .max = 2.0});
    type.field("messenger_at", &TrackCatenary::messenger_at, {.label = "The messenger on the mast", .unit = "m", .sparse = true});
    type.field("contact_at", &TrackCatenary::contact_at, {.label = "The contact wire on the mast", .unit = "m", .sparse = true});
    type.field("supports", &TrackCatenary::supports, {.label = "Masts in order: the first and the last anchor the wires"});
}

bool is_catenary_object(const scene::Object& object) noexcept { return object.get<TrackCatenary>() != nullptr; }

CatenaryMast catenary_mast(const TrackCatenary& line) {
    return {.model = line.mast.path, .turn = line.mast_turn, .brackets = line.brackets, .messenger_at = line.messenger_at, .contact_at = line.contact_at};
}

CatenaryMast catenary_mast(const TrackCatenary& line, const CatenarySupport& support) {
    if (!support.own) return catenary_mast(line);
    return {.model = support.mast.path, .turn = support.mast_turn, .brackets = support.brackets, .messenger_at = support.messenger_at, .contact_at = support.contact_at};
}

void set_catenary_mast(const TrackCatenary& line, CatenarySupport& support, const CatenaryMast& mast) {
    support.own = !(mast == catenary_mast(line));
    const auto kept = support.own ? mast : CatenaryMast{};
    support.mast.path = kept.model;
    support.mast_turn = kept.turn;
    support.brackets = kept.brackets;
    support.messenger_at = kept.messenger_at;
    support.contact_at = kept.contact_at;
}

bool draws_mast(const CatenaryPost& post, const CatenaryForm& form) noexcept {
    return post.look == CatenaryPost::Look::line ? form.masts : post.look == CatenaryPost::Look::openrts;
}

bool draws_bracket(const CatenaryPost& post, const CatenaryForm& form) noexcept {
    return post.look == CatenaryPost::Look::line ? form.brackets : post.look != CatenaryPost::Look::model;
}

// ---- The geometry ----

CatenaryForm catenary_form(const TrackCatenary& line) noexcept {
    CatenaryForm form;
    form.height = std::clamp(line.height, 3.0, 12.0);
    form.drop = std::clamp(line.drop, 0.5, 5.0);
    form.messenger_over_wire = line.current == CatenaryCurrent::direct;
    form.wires = line.wires > 0 ? (std::min)(line.wires, 2u) : line.current == CatenaryCurrent::direct ? 2u : 1u;
    form.masts = line.mast.path.empty();
    form.brackets = form.masts || line.brackets;
    return form;
}

glm::dvec3 over_track(const TrackPose& pose, const double aside, const double height) {
    const auto frame = tilted(pose);
    return pose.position + frame.right * aside + frame.up * (catenary_rail_top + height);
}

glm::dvec3 mast_place(const CatenaryPost& post, const CatenaryForm& form) {
    return post.pose.position + up * catenary_rail_top
        + right_of(post.pose.heading) * (static_cast<double>(post.side) * (post.away + mast_radius(form, 0.0)));
}

glm::dvec3 contact_place(const CatenaryPost& post, const CatenaryForm& form) { return contact_at(post, form); }
glm::dvec3 messenger_place(const CatenaryPost& post, const CatenaryForm& form) { return messenger_at(post, form); }

glm::dvec2 on_mast(const CatenaryPost& post, const CatenaryForm& form, const glm::dvec3& place) {
    const auto d = place - mast_place(post, form);
    return {-glm::dot(d, right_of(post.pose.heading)) * static_cast<double>(post.side), d.y};
}

glm::dvec3 from_mast(const CatenaryPost& post, const CatenaryForm& form, const glm::dvec2& point) {
    return mast_place(post, form) - right_of(post.pose.heading) * (static_cast<double>(post.side) * point.x) + up * point.y;
}

std::vector<double> catenary_staggers(const std::span<const double> curvatures) {
    std::vector<double> out;
    out.reserve(curvatures.size());
    double last = -1.0;
    for (const double c : curvatures) {
        // Past twice the curve's radius the wire's chord is off the axis by
        // less than the stagger: in turn, as on the straight.
        if (std::abs(c) * catenary_curve_radius * 2.0 > 1.0) {
            last = -sign_of(c);
            out.push_back(last * (in_curve(c) ? catenary_stagger_curve : catenary_stagger_straight));
        } else {
            last = -last;
            out.push_back(last * catenary_stagger_straight);
        }
    }
    return out;
}

double catenary_span_for(const double curvature) noexcept {
    // l = 2 sqrt(2 (b + a) / (w + 1/R)): b the wire's most from the axis
    // (0.45 m less 2 cm of the mast's bend), a the stagger, w the wind on
    // the wire over its pull, as a curvature.
    constexpr double wind = 8.09e-4;
    const double l = 2.0 * std::sqrt(2.0 * (catenary_aside_curve - 0.02 + catenary_stagger_curve) / (wind + std::abs(curvature)));
    return std::clamp(l, catenary_span_least, catenary_span_straight);
}

double wire_aside(const std::function<TrackPose(double)>& pose, const double from, const double from_stagger, const double to,
                  const double to_stagger, const double height) {
    if (!pose || !(to > from)) return 0.0;
    const auto a = over_track(pose(from), from_stagger, height), b = over_track(pose(to), to_stagger, height);
    const int steps = (std::max)(2, static_cast<int>(std::ceil((to - from) / 2.0)));
    double most = 0.0;
    for (int i = 0; i <= steps; ++i) {
        const auto p = pose(from + (to - from) * i / steps);
        const auto way = forward_of(p.heading);
        const double run = glm::dot(b - a, way);
        if (std::abs(run) < 1e-6) continue;
        const auto middle = over_track(p, 0.0, height);
        const auto x = a + (b - a) * std::clamp(glm::dot(middle - a, way) / run, 0.0, 1.0);
        most = (std::max)(most, std::abs(glm::dot(x - middle, tilted(p).right)));
    }
    return most;
}

CatenarySpan catenary_span(const CatenaryPost& a, const CatenaryPost& b, const CatenaryForm& form) {
    CatenarySpan out;
    const auto ca = contact_at(a, form), cb = contact_at(b, form);
    const auto ma = messenger_at(a, form), mb = messenger_at(b, form);
    const double length = glm::length(cb - ca);
    if (!(length > 0.1)) return out;
    const double sag = (form.wires > 1 ? load_direct : load_alternating) * length * length / (8.0 * gravity_tension);
    const auto messenger = [&](const double t) { return ma + (mb - ma) * t - up * (4.0 * sag * t * (1.0 - t)); };
    // The droppers' places: from the masts inwards, evenly between.
    std::vector<double> at{0.0};
    const double first = (std::min)(dropper_first, length / 4.0);
    const int gaps = (std::max)(1, static_cast<int>(std::ceil((length - 2.0 * first) / dropper_step - 1e-9)));
    for (int k = 0; k <= gaps; ++k) at.push_back((first + (length - 2.0 * first) * k / gaps) / length);
    at.push_back(1.0);
    const auto along = glm::normalize(glm::dvec3(cb.x - ca.x, 0.0, cb.z - ca.z));
    const glm::dvec3 across{along.z, 0.0, -along.x};
    for (std::uint32_t w = 0; w < form.wires; ++w) {
        const double aside = form.wires > 1 ? (w == 0 ? -0.5 : 0.5) * pair_apart : 0.0;
        std::vector<glm::dvec3> wire;
        for (const double t : at) wire.push_back(ca + (cb - ca) * t + across * aside);
        out.contact.push_back(std::move(wire));
    }
    for (std::size_t k = 0; k < at.size(); ++k) {
        out.messenger.push_back(messenger(at[k]));
        // Between two droppers once more: the parabola's.
        if (k + 1 < at.size()) out.messenger.push_back(messenger((at[k] + at[k + 1]) * 0.5));
    }
    for (std::size_t k = 1; k + 1 < at.size(); ++k) {
        // Where the wires come down to their mast, none.
        if ((a.anchor && at[k] * length < 9.0) || (b.anchor && (1.0 - at[k]) * length < 9.0)) continue;
        out.droppers.push_back({messenger(at[k]), ca + (cb - ca) * at[k]});
    }
    return out;
}

formats::CatenaryShape catenary_shape(const std::span<const CatenaryPost> posts, const std::size_t first, const std::size_t last,
                                      const CatenaryForm& form, const glm::dvec3& origin) {
    ShapeBuilder out(origin);
    if (posts.empty()) return out.done();
    const double messenger_radius = form.wires > 1 ? messenger_radius_direct : messenger_radius_alternating;
    const auto spans = (std::min)(last, posts.size() - 1);
    for (std::size_t i = first; i < spans; ++i) {
        const auto span = catenary_span(posts[i], posts[i + 1], form);
        for (const auto& wire : span.contact) out.bar(Stuff::contact, contact_radius, contact_radius, wire);
        out.bar(Stuff::messenger, messenger_radius, messenger_radius, span.messenger);
        for (const auto& d : span.droppers) out.bar(Stuff::dropper, dropper_radius, d[0], d[1]);
        if (span.contact.empty()) continue;
        for (const bool end : {false, true})
            if (posts[end ? i + 1 : i].anchor) {
                add_wire_insulator(out, span.contact.front(), end);
                add_wire_insulator(out, span.messenger, end);
            }
    }
    const auto masts = last >= posts.size() - 1 ? posts.size() : last;
    for (std::size_t i = first; i < masts; ++i) {
        const auto& post = posts[i];
        const auto at = mast_place(post, form);
        if (draws_mast(post, form)) {
            const std::array pole{at + up * mast_foot, at + up * mast_top(form)};
            out.bar(Stuff::concrete, mast_radius(form, mast_foot), mast_top_radius, pole);
        }
        if (post.anchor) {
            if (draws_mast(post, form)) add_anchor(out, post, form, i == 0 ? -1.0 : 1.0);
        } else if (draws_bracket(post, form)) {
            add_bracket(out, post, form);
        }
    }
    return out.done();
}

// ---- The masts' places ----

namespace {

constexpr double plan_step = 2.0;     // m: the places tried along the way
constexpr double plan_change = 0.15;  // of a span: what its neighbour may differ by
constexpr double plan_reach = 200.0;  // m: a span at most, where it may stand nowhere nearer

class Planner {
public:
    explicit Planner(const CatenaryPlanAsk& ask) : ask_(ask) {
        steps_ = (std::max)(1, static_cast<int>(std::floor(ask.length / plan_step + 1e-9)));
        step_ = ask.length / steps_;
        const double cap = ask.span > 0.0 ? std::clamp(ask.span, catenary_span_least, catenary_span_most) : catenary_span_straight;
        for (int k = 0; k <= steps_; ++k) allowed_.push_back((std::min)(cap, catenary_span_for(ask.pose(step_ * k).curvature)));
        longest_ = allowed_;
        soften();
        stands_.resize(static_cast<std::size_t>(steps_) + 1);
    }

    CatenaryPlan plan() {
        std::vector<double> fixed{0.0};
        for (const double h : held_inside()) fixed.push_back(h);
        fixed.push_back(ask_.length);
        std::vector<double> masts;
        for (int attempt = 0;; ++attempt) {
            masts = {0.0};
            for (std::size_t f = 0; f + 1 < fixed.size(); ++f) between(masts, fixed[f + 1]);
            if (!even(masts, fixed)) relax(masts, fixed);
            if (attempt == 8 || !shorten(masts)) break;
        }
        CatenaryPlan out;
        for (const double at : masts) {
            CatenaryPlanned mast{.at = at, .held = at > 0.0 && at < ask_.length && std::find(fixed.begin(), fixed.end(), at) != fixed.end()};
            if (const auto stand = stand_at(at)) mast.stand = *stand;
            else mast.blocked = true;
            out.masts.push_back(mast);
        }
        // One with nowhere to stand: on its neighbours' side.
        for (std::size_t i = 0; i < out.masts.size(); ++i) {
            if (!out.masts[i].blocked) continue;
            for (std::size_t d = 1; d < out.masts.size(); ++d) {
                const auto* near = i >= d && !out.masts[i - d].blocked                       ? &out.masts[i - d]
                                   : i + d < out.masts.size() && !out.masts[i + d].blocked ? &out.masts[i + d]
                                                                                             : nullptr;
                if (!near) continue;
                out.masts[i].stand = near->stand;
                break;
            }
        }
        const auto staggers = staggers_of(masts);
        for (std::size_t i = 0; i + 1 < masts.size(); ++i)
            if (masts[i + 1] - masts[i] > least(longest_, masts[i], masts[i + 1]) * 1.02
                || (i > 0 && i + 2 < masts.size() && aside(masts, staggers, i) > limit(masts[i], masts[i + 1]) + 0.005))
                out.too_long.push_back(i);
        return out;
    }

private:
    // A span changes from its neighbour's by plan_change at most.
    void soften() {
        const double rise = plan_change * step_;
        for (std::size_t k = 1; k < allowed_.size(); ++k) allowed_[k] = (std::min)(allowed_[k], allowed_[k - 1] + rise);
        for (std::size_t k = allowed_.size() - 1; k-- > 0;) allowed_[k] = (std::min)(allowed_[k], allowed_[k + 1] + rise);
    }
    std::vector<double> held_inside() const {
        std::vector<double> held;
        for (const double h : ask_.held)
            if (h > 1.0 && h < ask_.length - 1.0) held.push_back(h);
        std::sort(held.begin(), held.end());
        held.erase(std::unique(held.begin(), held.end(), [](const double a, const double b) { return b - a < 1.0; }), held.end());
        return held;
    }
    std::optional<CatenaryStand> stand_at(const double at) const { return ask_.stand ? ask_.stand(at) : std::optional(CatenaryStand{}); }
    bool may_stand(const int k) {
        auto& known = stands_[static_cast<std::size_t>(k)];
        if (!known) known = stand_at(step_ * k).has_value();
        return *known;
    }
    int index(const double at) const { return std::clamp(static_cast<int>(std::lround(at / step_)), 0, steps_); }
    double least(const std::vector<double>& of, const double from, const double to) const {
        double out = std::numeric_limits<double>::max();
        const int b = std::clamp(static_cast<int>(std::ceil(to / step_ - 1e-9)), 0, steps_);
        for (int k = std::clamp(static_cast<int>(std::floor(from / step_ + 1e-9)), 0, steps_); k <= b; ++k) out = (std::min)(out, of[static_cast<std::size_t>(k)]);
        return out;
    }

    // From the last mast to a fixed place: the fewest, the evenest spans.
    void between(std::vector<double>& masts, const double to) const {
        auto& self = const_cast<Planner&>(*this);
        const double from = masts.back();
        std::vector<int> at;
        for (int k = index(from) + 1; k < index(to); ++k)
            if (step_ * k > from + 1.0 && step_ * k < to - 1.0 && self.may_stand(k)) at.push_back(k);
        const auto count = at.size() + 2;
        const auto place = [&](const std::size_t i) { return i == 0 ? from : i + 1 == count ? to : step_ * at[i - 1]; };
        std::vector<double> cost(count, std::numeric_limits<double>::max());
        std::vector<std::size_t> before(count, 0);
        cost[0] = 0.0;
        for (std::size_t i = 1; i < count; ++i) {
            const double here = place(i);
            double allowed = std::numeric_limits<double>::max();
            int seen = index(here) + 1;
            for (std::size_t j = i; j-- > 0;) {
                const double there = place(j);
                const double length = here - there;
                if (length > plan_reach && cost[i] < std::numeric_limits<double>::max()) break;
                for (const int b = index(there); seen > b;) allowed = (std::min)(allowed, allowed_[static_cast<std::size_t>(--seen)]);
                const double share = length / allowed;
                const double step_cost = share <= 1.0 + 1e-9 ? 1.0 + 4.0 * (1.0 - share) * (1.0 - share) : 100.0 + 1000.0 * (share - 1.0);
                if (cost[j] + step_cost < cost[i]) {
                    cost[i] = cost[j] + step_cost;
                    before[i] = j;
                }
            }
        }
        std::vector<double> found;
        for (auto i = count - 1; i != 0; i = before[i]) found.push_back(place(i));
        masts.insert(masts.end(), found.rbegin(), found.rend());
    }

    // As many masts as found, each span the same share of what it may be
    // there. False: one of them has no room, or a span would be longer.
    bool even(std::vector<double>& masts, const std::vector<double>& fixed) const {
        std::vector<double> share{0.0}; // up to each step: the way's length in spans that may be
        for (std::size_t k = 1; k < allowed_.size(); ++k) share.push_back(share.back() + step_ * 0.5 * (1.0 / allowed_[k - 1] + 1.0 / allowed_[k]));
        const auto share_at = [&](const double at) {
            const auto k = std::clamp(static_cast<std::size_t>(at / step_), std::size_t{0}, share.size() - 2);
            return share[k] + (share[k + 1] - share[k]) * (at / step_ - static_cast<double>(k));
        };
        auto out = masts;
        for (std::size_t first = 0; first + 1 < masts.size();) {
            auto last = first + 1;
            while (last + 1 < masts.size() && std::find(fixed.begin(), fixed.end(), masts[last]) == fixed.end()) ++last;
            const double a = share_at(masts[first]), b = share_at(masts[last]);
            for (auto i = first + 1; i < last; ++i) {
                const double wanted = a + (b - a) * static_cast<double>(i - first) / static_cast<double>(last - first);
                const auto k = std::clamp(static_cast<std::size_t>(std::upper_bound(share.begin(), share.end(), wanted) - share.begin()), std::size_t{1}, share.size() - 1);
                out[i] = std::round(step_ * (static_cast<double>(k - 1) + (wanted - share[k - 1]) / (share[k] - share[k - 1])) * 100.0) / 100.0;
                if (!stand_at(out[i])) return false;
            }
            for (auto i = first; i < last; ++i)
                if (out[i + 1] - out[i] > (std::max)(least(allowed_, out[i], out[i + 1]) * 1.0001, masts[i + 1] - masts[i]) + 0.02) return false;
            first = last;
        }
        masts = std::move(out);
        return true;
    }

    // The grid's steps evened out: each free mast to where its two spans
    // take the same share of what they may.
    void relax(std::vector<double>& masts, const std::vector<double>& fixed) const {
        for (int round = 0; round < 12; ++round) {
            for (std::size_t i = 1; i + 1 < masts.size(); ++i) {
                if (std::find(fixed.begin(), fixed.end(), masts[i]) != fixed.end()) continue;
                const double a = masts[i - 1], b = masts[i + 1];
                const double la = least(allowed_, a, masts[i]), lb = least(allowed_, masts[i], b);
                const double wanted = std::round((a + (b - a) * la / (la + lb)) * 100.0) / 100.0;
                if (std::abs(wanted - masts[i]) < 0.005 || wanted - a < 1.0 || b - wanted < 1.0) continue;
                const double worst = (std::max)({1.0 + 1e-9, (masts[i] - a) / la, (b - masts[i]) / lb});
                if ((wanted - a) / least(allowed_, a, wanted) > worst || (b - wanted) / least(allowed_, wanted, b) > worst) continue;
                if (!stand_at(wanted)) continue;
                masts[i] = wanted;
            }
        }
    }

    std::vector<double> staggers_of(const std::vector<double>& masts) const {
        std::vector<double> curvature;
        for (const double at : masts) curvature.push_back(ask_.pose(at).curvature);
        return catenary_staggers(curvature);
    }
    double aside(const std::vector<double>& masts, const std::vector<double>& staggers, const std::size_t i) const {
        return wire_aside(ask_.pose, masts[i], staggers[i], masts[i + 1], staggers[i + 1], ask_.height);
    }
    double limit(const double from, const double to) const {
        const int b = index(to);
        for (int k = index(from); k <= b; ++k)
            if (in_curve(ask_.pose(step_ * k).curvature)) return catenary_aside_curve;
        return catenary_aside_straight;
    }
    // The wire off the pantograph in a span (not an anchor's: it leaves the
    // track there): shorter spans here. True: to be planned again.
    bool shorten(const std::vector<double>& masts) {
        const auto staggers = staggers_of(masts);
        bool again = false;
        for (std::size_t i = 1; i + 2 < masts.size(); ++i) {
            const double length = masts[i + 1] - masts[i];
            if (length <= catenary_span_least || aside(masts, staggers, i) <= limit(masts[i], masts[i + 1])) continue;
            for (int k = index(masts[i]); k <= index(masts[i + 1]); ++k)
                allowed_[static_cast<std::size_t>(k)] = (std::min)(allowed_[static_cast<std::size_t>(k)], (std::max)(length * 0.93, catenary_span_least));
            again = true;
        }
        if (again) soften();
        return again;
    }

    const CatenaryPlanAsk& ask_;
    int steps_ = 1;
    double step_ = plan_step;
    std::vector<double> allowed_, longest_; // a span about each place at most: softened and shortened, as the radius has it
    std::vector<std::optional<bool>> stands_;
};

} // namespace

CatenaryPlan plan_catenary(const CatenaryPlanAsk& ask) {
    if (!ask.pose || !(ask.length >= catenary_least_length)) return {};
    return Planner(ask).plan();
}

// ---- On the scene's track ----

namespace {

std::optional<TrainPathSpot> support_spot(const scene::Scene& scene, const CatenarySupport& support, const PieceSource& pieces) {
    TrainPathPoint point;
    point.track = support.track;
    point.path = support.path;
    point.distance = support.distance;
    point.place = support.place;
    return train_path_spot(scene, point, pieces);
}

} // namespace

CatenaryPosts catenary_posts(const scene::Object& object, const PieceSource& pieces) {
    const auto* line = object.get<TrackCatenary>();
    return line ? catenary_posts(object.scene(), line->supports, pieces, line) : CatenaryPosts{};
}

CatenaryPosts catenary_posts(const scene::Scene& scene, const std::span<const CatenarySupport> supports, const PieceSource& pieces,
                             const TrackCatenary* line) {
    using Look = CatenaryPost::Look;
    const TrackCatenary plain;
    CatenaryPosts out;
    for (std::size_t i = 0; i < supports.size(); ++i) {
        const auto& support = supports[i];
        const auto spot = support_spot(scene, support, pieces);
        if (!spot) continue;
        const auto mast = catenary_mast(line ? *line : plain, support);
        CatenaryPost post{.pose = spot->pose, .side = support.side == TrackSide::left ? -1 : 1, .away = support.away};
        if (support.own) post.look = mast.model.empty() ? Look::openrts : mast.brackets ? Look::bracketed : Look::model;
        if (!mast.model.empty() && mast.points()) {
            post.messenger_at = mast.messenger_at;
            post.contact_at = mast.contact_at;
        }
        out.posts.push_back(post);
        out.of.push_back(i);
    }
    auto& posts = out.posts;
    const auto form = catenary_form(line ? *line : plain);
    // Where its own points have the wire, from the axis.
    const auto by_points = [&](CatenaryPost& post) {
        if (post.contact_at.y > 0.0) post.stagger = static_cast<double>(post.side) * (post.away + mast_radius(form, 0.0) - post.contact_at.x);
    };
    if (supports.size() == 1 && posts.size() == 1) { // alone, by the path's own way
        posts.front().stagger = catenary_staggers(std::array{posts.front().pose.curvature}).front();
        by_points(posts.front());
        return out;
    }
    if (posts.size() < 2) {
        posts.clear();
        out.of.clear();
        return out;
    }
    std::vector<glm::dvec3> at;
    for (const auto& p : posts) at.push_back(p.pose.position);
    for (std::size_t i = 0; i < posts.size(); ++i) {
        const auto d = at[(std::min)(i + 1, at.size() - 1)] - at[i == 0 ? 0 : i - 1];
        const auto way = forward_of(posts[i].pose.heading);
        if (way.x * d.x + way.z * d.z < 0.0) posts[i].pose = turned(posts[i].pose);
    }
    std::vector<double> curvature;
    for (const auto& p : posts) curvature.push_back(p.pose.curvature);
    const auto staggers = catenary_staggers(curvature);
    for (std::size_t i = 0; i < posts.size(); ++i) {
        posts[i].stagger = staggers[i];
        by_points(posts[i]);
    }
    posts.front().anchor = !supports[out.of.front()].on_bracket;
    posts.back().anchor = !supports[out.of.back()].on_bracket;
    return out;
}

bool keep_sides(const scene::Scene& scene, const std::span<CatenarySupport> supports, const std::span<const glm::dvec3> from, const PieceSource& pieces) {
    const auto now = catenary_posts(scene, supports, pieces).posts;
    if (now.size() != supports.size() || from.size() != supports.size()) return false;
    for (std::size_t i = 0; i < supports.size(); ++i)
        supports[i].side = glm::dot(right_of(now[i].pose.heading), from[i]) < 0.0 ? TrackSide::left : TrackSide::right;
    return true;
}

CatenarySupport catenary_support(const TrackPlaceFound& at, const CatenaryStand& stand) {
    CatenarySupport support;
    support.track = reflect::ObjectRef{at.track};
    support.path = at.path;
    support.distance = std::round(at.distance * 1000.0) / 1000.0;
    support.place = rounded(at.pose.position);
    support.side = stand.side < 0 ? TrackSide::left : TrackSide::right;
    support.away = stand.away;
    return support;
}

bool follow_catenary(scene::Object& object, const PieceSource& pieces) {
    auto* line = object.get<TrackCatenary>();
    if (!line) return false;
    bool changed = false;
    for (auto& support : line->supports) {
        const auto at = support_spot(object.scene(), support, pieces);
        if (!at) continue;
        if (TrackSpot{support.track.id, support.path, support.distance} != at->spot) {
            support.track = reflect::ObjectRef{at->spot.track};
            support.path = at->spot.path;
            support.distance = at->spot.distance;
            changed = true;
        }
        if (const auto place = rounded(at->pose.position); place != support.place) {
            support.place = place;
            changed = true;
        }
    }
    if (line->supports.empty()) return changed;
    auto& t = object.transform();
    if (t.position != line->supports.front().place || t.rotation != glm::identity<glm::quat>() || t.scale != glm::vec3(1.0f)) {
        t.position = line->supports.front().place;
        t.rotation = glm::identity<glm::quat>();
        t.scale = glm::vec3(1.0f);
        changed = true;
    }
    return changed;
}

void register_catenary_components(scene::Registry& registry) { registry.add<TrackCatenary>(); }

} // namespace openrts::track
