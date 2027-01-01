// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/catenary_lay.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>

#include <glm/geometric.hpp>

#include <openrts/track/components.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/library.hpp>

namespace openrts::track {

namespace {

constexpr double crossing_room = 8.0;    // m along the track from a level crossing's middle
constexpr double crossing_reach = 40.0;  // m across it
constexpr double thing_room = 1.2;       // m from a signal's or a post's mast
constexpr double mast_room = 2.5;        // m from another stretch's mast
constexpr double platform_ends = 3.0;    // m past a platform's ends
constexpr double blades_apart = 0.4;     // m: a turnout's two tracks closer than this: its blades and their machine
constexpr double end_moves = 40.0;       // m
constexpr double clearance_slack = 0.02; // m

glm::dvec3 forward_of(const double heading) { return {std::sin(heading), 0.0, std::cos(heading)}; }

double plan_away(const TrackPathLine& line, const glm::dvec3& p) {
    const auto found = nearest_on_path(line, p);
    return found ? found->aside : 1e9;
}

std::string metres(const double v, const int decimals) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%.*f", decimals, v);
    return buffer;
}

} // namespace

CatenaryGround::CatenaryGround(const scene::Scene& scene, const PieceSource& pieces, std::shared_ptr<const TrackWays> ways, const scene::ObjectId but)
    : ways_(std::move(ways)) {
    for (const auto& entry : ways_->index().entries) {
        const auto* object = scene.find(entry.track);
        const auto* piece = object ? object->get<TrackPiece>() : nullptr;
        const auto count = piece ? track_path_count(*object, pieces) : 0;
        if (count < 2) continue;
        turnouts_[entry.track] = true;
        auto& others = branches_[key(entry.track, entry.path)];
        for (std::uint32_t p = 0; p < count; ++p)
            if (p != entry.path)
                if (auto line = track_path(*object, p, pieces)) others.push_back(std::move(*line));
    }
    for (const auto* object : scene.ordered()) {
        if (!object->active_in_hierarchy()) continue;
        if (const auto* line = object->get<TrackCatenary>()) {
            if (object->id() == but) continue;
            const auto form = catenary_form(*line);
            for (const auto& post : catenary_posts(*object, pieces).posts) masts_.push_back(mast_place(post, form));
            continue;
        }
        const auto* at = object->get<TrackAttachment>();
        if (const auto* crossing = object->get<TrackLevelCrossing>()) {
            crossings_.push_back(object->transform().position);
            for (const auto& item : crossing->items) {
                const auto* track = scene.find(item.track.id);
                const auto line = track ? track_path(*track, item.path, pieces) : std::nullopt;
                if (line) crossings_.push_back(line->pose(item.distance).position);
            }
            continue;
        }
        const auto* platform = object->get<TrackPlatform>();
        if (!at) continue;
        if (!platform) {
            if (!is_track_span_object(*object)) things_.push_back(object->transform().position);
            continue;
        }
        // Along the tracks it lies by: its side of the way it faces.
        const int side = platform->first_item ? 0 : at->side == TrackSide::left ? -1 : 1;
        const auto along = ways_->on_from(spot_of(*at), at->reversed, platform->length);
        for (const auto& leg : along.legs)
            platforms_[key(leg.track, leg.path)].push_back({(std::min)(leg.from, leg.to) - platform_ends, (std::max)(leg.from, leg.to) + platform_ends,
                                                            leg.reversed() ? -side : side});
    }
}

CatenaryGround::Room CatenaryGround::room(const TrackWay& way, const double s, const int side, double away, const bool by_turnout) const {
    const auto& leg = way.leg(s);
    const auto spot = way.spot(s);
    const auto pose = way.pose(s);
    if (turnouts_.contains(spot.track)) {
        if (!by_turnout) return {{}, Why::turnout};
        if (const auto others = branches_.find(key(spot.track, spot.path)); others != branches_.end())
            for (const auto& line : others->second)
                if (plan_away(line, pose.position) < blades_apart) return {{}, Why::turnout};
    }
    const auto ahead = forward_of(pose.heading);
    for (const auto& at : crossings_) {
        const auto d = at - pose.position;
        if (std::abs(d.x * ahead.x + d.z * ahead.z) < crossing_room && std::hypot(d.x, d.z) < crossing_reach && std::abs(d.y) < 5.0) return {{}, Why::crossing};
    }
    if (const auto platforms = platforms_.find(key(spot.track, spot.path)); platforms != platforms_.end())
        for (const auto& p : platforms->second)
            if (spot.distance >= p.from && spot.distance <= p.to && (p.side == 0 || p.side == (leg.reversed() ? -side : side)))
                away = (std::max)(away, catenary_behind_platform);
    // The nearest place from there on out, up to the farthest a bracket reaches.
    Why why = Why::free;
    for (;; away = (std::min)(away + 0.2, catenary_away_most)) {
        const CatenaryPost post{.pose = pose, .side = side, .away = away};
        const auto mast = mast_place(post, {});
        const double thick = std::hypot(mast.x - pose.position.x, mast.z - pose.position.z) - away;
        TrackPose there = pose;
        there.position = {mast.x, pose.position.y, mast.z};
        why = Why::free;
        for (const auto& track : ways_->beside(there, catenary_away_least + 1.0))
            if (std::abs(track.aside) < catenary_away_least + thick - clearance_slack) why = Why::track;
        const auto near = [&](const std::vector<glm::dvec3>& places, const double room) {
            return std::any_of(places.begin(), places.end(),
                               [&](const auto& p) { return std::hypot(p.x - mast.x, p.z - mast.z) < room && std::abs(p.y - pose.position.y) < 8.0; });
        };
        if (why == Why::free && (near(things_, thing_room) || near(masts_, mast_room))) why = Why::taken;
        if (why == Why::free) return {CatenaryStand{side, away}, Why::free};
        if (away >= catenary_away_most) return {{}, why};
    }
}

namespace {

class Layer {
public:
    Layer(const CatenaryGround& ground, const CatenaryLayAsk& ask, TrackWay way) : ground_(ground), ask_(ask), way_(std::move(way)) {}

    CatenaryLaid lay() {
        choose_side();
        double from = 0.0, to = way_.length;
        // An end put by hand stays where it is.
        std::array<const CatenarySupport*, 2> ends{};
        for (const auto& support : ask_.held)
            if (const auto at = way_.at({support.track.id, support.path, support.distance}); at && (*at < 0.005 || *at > way_.length - 0.005)) {
                const bool end = *at > way_.length * 0.5;
                ends[end ? 1 : 0] = &support;
                (end ? last_ : first_) = end ? way_.length : 0.0;
            }
        for (double d = 0.0; d <= (std::min)(end_moves, way_.length / 4.0); d += 1.0) {
            if (!first_ && stand(d)) first_ = d;
            if (!last_ && stand(way_.length - d)) last_ = way_.length - d;
        }
        from = first_.value_or(from);
        to = last_.value_or(to);
        CatenaryLaid out;
        out.length = to - from;
        if (out.length < catenary_least_length) {
            out.problem = CatenaryLaid::Problem::too_short;
            return out;
        }
        // How much of it has tracks on both sides.
        std::size_t tried = 0, without = 0;
        for (double s = from; s <= to; s += 10.0) {
            ++tried;
            if (stand(s)) continue;
            if (why(s) == CatenaryGround::Why::track) without += 1;
        }
        out.no_room = 10.0 * static_cast<double>(without);
        if (without * 2 > tried) {
            out.problem = CatenaryLaid::Problem::no_room;
            return out;
        }
        std::vector<std::pair<double, const CatenarySupport*>> held;
        CatenaryPlanAsk plan_ask{.length = to - from, .span = ask_.span, .height = ask_.height};
        for (const auto& support : ask_.held)
            if (const auto at = way_.at({support.track.id, support.path, support.distance}); at && *at > from + 1.0 && *at < to - 1.0) {
                held.emplace_back(*at, &support);
                plan_ask.held.push_back(*at - from);
            }
        plan_ask.pose = [&](const double s) { return way_.pose(from + s); };
        plan_ask.stand = [&](const double s) { return stand(from + s); };
        auto plan = plan_catenary(plan_ask);
        const auto faults = [](const CatenaryPlan& p) {
            return p.too_long.size() + static_cast<std::size_t>(std::count_if(p.masts.begin(), p.masts.end(), [](const auto& m) { return m.blocked && !m.held; }));
        };
        if (faults(plan)) {
            // By the turnouts too, where there is no other place.
            by_turnout_ = true;
            if (auto other = plan_catenary(plan_ask); faults(other) < faults(plan)) plan = std::move(other);
            else by_turnout_ = false;
        }
        for (std::size_t i = 0; i < plan.masts.size(); ++i) {
            const auto& mast = plan.masts[i];
            const double s = from + mast.at;
            const auto known = std::find_if(held.begin(), held.end(), [&](const auto& h) { return std::abs(h.first - s) < 0.005; });
            auto put = catenary_support(way_.place(s), mast.stand);
            const auto* by_hand = known != held.end() ? known->second : i == 0 ? ends[0] : i + 1 == plan.masts.size() ? ends[1] : nullptr;
            if (by_hand) {
                auto kept = *by_hand;
                kept.track = put.track;
                kept.path = put.path;
                kept.distance = put.distance;
                kept.place = put.place;
                kept.held = true;
                put = std::move(kept);
            } else if (mast.blocked) {
                out.blocked.push_back(i);
            }
            // An end's mast carries the wires' pull: a little farther off.
            if (!by_hand && (i == 0 || i + 1 == plan.masts.size()) && put.away < catenary_anchor_away)
                if (const auto room = ground_.room(way_, s, mast.stand.side, catenary_anchor_away, true); room.stand) put.away = room.stand->away;
            put.away = std::round(put.away * 100.0) / 100.0;
            out.supports.push_back(put);
        }
        out.too_long = std::move(plan.too_long);
        return out;
    }

private:
    const CatenaryGround& ground_;
    const CatenaryLayAsk& ask_;
    TrackWay way_;
    int side_ = 1;
    bool other_too_ = false, by_turnout_ = false;
    std::optional<double> first_, last_;

    double away() const { return std::clamp(ask_.away, catenary_away_least, catenary_away_most); }
    std::optional<CatenaryStand> stand(const double s) const {
        if (const auto room = ground_.room(way_, s, side_, away(), by_turnout_); room.stand) return room.stand;
        return other_too_ ? ground_.room(way_, s, -side_, away(), by_turnout_).stand : std::nullopt;
    }
    CatenaryGround::Why why(const double s) const { return ground_.room(way_, s, side_, away(), by_turnout_).why; }
    void choose_side() {
        if (ask_.side != CatenarySide::automatic) {
            side_ = ask_.side == CatenarySide::left ? -1 : 1;
            return;
        }
        // The side with more room, the masts behind a platform counting
        // for less; the right one of two alike.
        double right = 0.0, left = 0.0;
        const double step = std::clamp(way_.length / 200.0, 10.0, 100.0);
        for (double s = 0.0; s <= way_.length; s += step)
            for (const int side : {1, -1})
                if (const auto room = ground_.room(way_, s, side, away(), true); room.stand) (side > 0 ? right : left) += room.stand->away > away() + 0.5 ? 0.6 : 1.0;
        side_ = left > right ? -1 : 1;
        other_too_ = true;
    }
};

} // namespace

CatenaryLaid lay_catenary(const CatenaryGround& ground, const CatenaryLayAsk& ask) {
    CatenaryLaid none;

    auto way = ground.ways().find(ask.from, ask.to);
    if (!way) {
        none.problem = CatenaryLaid::Problem::no_way;
        return none;
    }
    if (way->length < catenary_least_length) {
        none.problem = CatenaryLaid::Problem::too_short;
        none.length = way->length;
        return none;
    }
    return Layer(ground, ask, std::move(*way)).lay();
}

// ---- What is wrong with a stretch ----

std::vector<CatenaryFault> catenary_faults(const scene::Object& object, const PieceSource& pieces, const TrackWays& ways) {
    using Kind = CatenaryFault::Kind;
    std::vector<CatenaryFault> out;
    const auto* line = object.get<TrackCatenary>();
    if (!line) return out;
    if (line->supports.empty()) {
        out.push_back({.kind = Kind::too_few, .position = object.transform().position});
        return out;
    }
    const auto found = catenary_posts(object, pieces);
    const auto form = catenary_form(*line);
    std::vector<const CatenaryPost*> posts(line->supports.size(), nullptr);
    for (std::size_t i = 0; i < found.posts.size(); ++i) posts[found.of[i]] = &found.posts[i];
    for (std::size_t i = 0; i < posts.size(); ++i) {
        const auto& support = line->supports[i];
        if (!posts[i]) {
            out.push_back({.kind = Kind::rails_gone, .mast = i, .position = support.place});
            continue;
        }
        const auto& post = *posts[i];
        const auto mast = mast_place(post, form);
        const double thick = std::hypot(mast.x - post.pose.position.x, mast.z - post.pose.position.z) - post.away;
        TrackPose there = post.pose;
        there.position = {mast.x, post.pose.position.y, mast.z};
        CatenaryFault near{.kind = Kind::too_near, .mast = i, .value = 1e9, .limit = catenary_away_least, .position = mast};
        for (const auto& track : ways.beside(there, catenary_away_least + 1.0))
            if (const double away = std::abs(track.aside) - thick; away < near.value) {
                near.value = away;
                near.track = ways.index().entries[track.entry].track;
            }
        if (near.value < catenary_away_least - 0.05) out.push_back(near);
        if (post.contact_at.y > 0.0 && !post.anchor && std::abs(post.stagger) > catenary_aside_straight + 0.05)
            out.push_back({.kind = Kind::wire_off, .mast = i, .value = std::abs(post.stagger), .limit = catenary_aside_straight, .position = mast});
        if (i + 1 == posts.size() || !posts[i + 1]) continue;
        const auto& next = line->supports[i + 1];
        const auto middle = (post.pose.position + posts[i + 1]->pose.position) * 0.5;
        const auto way = ways.find({support.track.id, support.path, support.distance}, {next.track.id, next.path, next.distance}, 1000.0);
        if (!way) {
            out.push_back({.kind = Kind::no_way, .mast = i, .position = middle});
            continue;
        }
        double most = catenary_span_most;
        for (double s = 0.0; s <= way->length; s += 5.0) most = (std::min)(most, (std::max)(catenary_span_for(way->pose(s).curvature), catenary_span_least));
        // By its own setting too, where that is the shorter.
        if (way->length > most * 1.05 + 0.5) out.push_back({.kind = Kind::too_long, .mast = i, .value = way->length, .limit = most, .position = middle});
    }
    return out;
}

CatenaryFaultText catenary_fault_text(const CatenaryFault& fault) {
    using Kind = CatenaryFault::Kind;
    const auto mast = std::to_string(fault.mast + 1), next = std::to_string(fault.mast + 2);
    switch (fault.kind) {
    case Kind::rails_gone: return {"no rails under its mast %s", {mast}};
    case Kind::no_way: return {"no rails between its masts %s and %s", {mast, next}};
    case Kind::too_near: return {"its mast %s is %s m from a track, %s m at least", {mast, metres((std::max)(fault.value, 0.0), 2), metres(fault.limit, 1)}};
    case Kind::too_long: return {"the span from its mast %s to %s is %s m, %s m at most there", {mast, next, metres(fault.value, 0), metres(fault.limit, 0)}};
    case Kind::too_few: return {"it has no masts", {}};
    case Kind::wire_off: return {"the contact wire at its mast %s is %s m from the track's middle, %s m at most", {mast, metres(fault.value, 2), metres(fault.limit, 1)}};
    }
    return {};
}

} // namespace openrts::track
