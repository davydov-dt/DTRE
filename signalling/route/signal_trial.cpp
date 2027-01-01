// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A signal of a line tried out (include/openrts/signalling/signal_trial.hpp).

#include <openrts/signalling/signal_trial.hpp>

#include <openrts/signalling/explain.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <map>
#include <set>
#include <tuple>

namespace openrts::signalling {

using ui::tr;
using ui::trf;

namespace {

// Nothing here waits for a machine: the points lie over at once, a crossing closes at once.
Settings at_once() {
    Settings s = game_settings();
    s.switch_throw = 1;
    s.direction_change = 1;
    s.crossing_notice = 1;
    s.crossing_release = 1;
    return s;
}

Actor hand() {
    Actor a;
    a.role = Role::admin;
    return a;
}

} // namespace

SignalTrial::SignalTrial(std::shared_ptr<const RouteLine> line) : line_(std::move(line)) {}

std::vector<SignalTrial::End> SignalTrial::ends(const SignalId start) const {
    const auto& in = *line_->infra;
    std::vector<End> out;
    if (start == SignalId::none || ix(start) >= in.signals.size()) return out;
    std::set<std::tuple<RouteKind, RouteClass, SectionId, SectionId, SignalId>> taken; // the main way comes first (routes.hpp)
    for (std::size_t i = 0; i < in.routes.size(); ++i) {
        const auto& r = in.routes[i];
        if (r.start != start || r.beyond_entry) continue;
        if (!taken.insert({r.kind, r.cls, r.destination, r.beyond, r.end_signal}).second) continue;
        End end;
        end.route = static_cast<RouteId>(i);
        end.kind = r.kind;
        end.section = r.destination != SectionId::none ? r.destination : r.beyond;
        const auto arrow = r.name.find(" → ");
        end.name = arrow == std::string::npos ? r.name : r.name.substr(arrow + std::string(" → ").size());
        out.push_back(std::move(end));
    }
    std::stable_sort(out.begin(), out.end(), [](const End& a, const End& b) { return a.kind < b.kind; });
    return out;
}

RouteId SignalTrial::route_to(const SignalId start, const std::uint32_t edge) const {
    const auto& in = *line_->infra;
    if (start == SignalId::none || edge >= in.edges.size()) return RouteId::none;
    const auto section = in.edges[edge].section;
    auto best = RouteId::none;
    std::tuple<int, int, std::int64_t> least{};
    for (std::size_t i = 0; i < in.routes.size(); ++i) {
        const auto& r = in.routes[i];
        if (r.start != start || r.beyond_entry) continue;
        const bool ends = r.destination == section || r.beyond == section ||
                          (r.stretch != StretchId::none && in.at(section).stretch == r.stretch && in.at(section).stretch_track == r.stretch_track);
        const bool over = std::find(r.path.begin(), r.path.end(), edge) != r.path.end();
        if (!ends && !over) continue;
        std::int64_t mm = 0;
        for (const auto e : r.path) mm += in.edges[e].length_mm;
        const std::tuple<int, int, std::int64_t> now{ends ? 0 : 1, r.kind == RouteKind::train ? 0 : 1, static_cast<std::int64_t>(in.diverging_of(r)) * 1000000 + mm};
        if (best == RouteId::none || now < least) {
            best = static_cast<RouteId>(i);
            least = now;
        }
    }
    return best;
}

void SignalTrial::look(const SignalId start) {
    start_ = start;
    route_ = RouteId::none;
    run();
}

bool SignalTrial::set(const RouteId route) {
    const auto& in = *line_->infra;
    if (route == RouteId::none || ix(route) >= in.routes.size()) return false;
    start_ = in.at(route).start;
    route_ = route;
    run();
    return error_.empty();
}

void SignalTrial::set_ahead(const int blocks) {
    const int now = std::clamp(blocks, 0, 3);
    if (now == ahead_) return;
    ahead_ = now;
    if (route_ != RouteId::none || (start_ != SignalId::none && line_->infra->at(start_).kind == SignalKind::block)) run();
}

void SignalTrial::clear() {
    start_ = SignalId::none;
    route_ = RouteId::none;
    most_ = 0;
    error_.clear();
    met_.clear();
    world_.reset();
    ++revision_;
}

// The way on from a station's signal: out of the station, else onto a track, with the fewest switches turned.
RouteId SignalTrial::onward(const SignalId from) const {
    const auto& in = *line_->infra;
    auto best = RouteId::none;
    std::tuple<int, bool, std::uint32_t, std::size_t> least{};
    for (std::size_t i = 0; i < in.routes.size(); ++i) {
        const auto& r = in.routes[i];
        if (r.start != from || r.kind != RouteKind::train) continue;
        const std::tuple<int, bool, std::uint32_t, std::size_t> now{r.cls == RouteClass::departure ? 0 : 1, r.wrong_track, in.diverging_of(r), i};
        if (best == RouteId::none || now < least) {
            best = static_cast<RouteId>(i);
            least = now;
        }
    }
    return best;
}

std::vector<SectionId> SignalTrial::block(const SignalId from, const RouteId route, SignalId& next) const {
    const auto& in = *line_->infra;
    next = SignalId::none;
    if (in.at(from).kind == SignalKind::block) {
        next = in.at(from).block_next;
        return in.at(from).block;
    }
    if (route == RouteId::none) return {};
    const auto& r = in.at(route);
    next = r.next_signal;
    std::vector<SectionId> out;
    for (const auto e : r.path)
        if (const auto s = in.edges[e].section; out.empty() || out.back() != s) out.push_back(s);
    if (r.cls != RouteClass::departure || r.beyond == SectionId::none) return out;
    // Out onto the stretch: up to its first signal.
    const auto& beyond = in.at(r.beyond);
    if (beyond.stretch == StretchId::none) return out;
    const auto& track = in.at(beyond.stretch).tracks[beyond.stretch_track];
    const int dir = r.end_dir();
    if (track.semi_automatic) {
        out.insert(out.end(), track.sections.begin(), track.sections.end());
        return out;
    }
    auto at = std::find(track.sections.begin(), track.sections.end(), r.beyond);
    while (at != track.sections.end()) {
        out.push_back(*at);
        const auto& edges = in.at(*at).edges;
        const auto node = in.far_node(edges.empty() ? 0 : dir > 0 ? edges.back() : edges.front(), dir);
        if (const auto there = in.signal_at(node, dir); there != SignalId::none && !in.at(there).through) {
            next = there;
            break;
        }
        if (dir > 0) ++at;
        else if (at == track.sections.begin()) break;
        else --at;
    }
    return out;
}

bool SignalTrial::settle(const int ticks, const Field& field, const SignalId until) {
    TickOutput out;
    for (int i = 0; i < ticks; ++i) {
        world_->tick(field, out);
        if (until == SignalId::none) continue;
        const auto* inst = world_->state().from_signal(*line_->infra, until);
        if (inst && inst->signal_open) return true;
    }
    return until == SignalId::none;
}

void SignalTrial::run() {
    const auto& in = *line_->infra;
    ++revision_;
    error_.clear();
    met_.clear();
    most_ = 0;
    world_ = std::make_unique<World>(line_->infra, at_once(), 1);
    Field field;
    if (start_ == SignalId::none) return;
    met_.push_back(start_);
    (void)settle(2, field, SignalId::none);
    std::uint64_t command = 0;
    std::string refusal;
    const auto send = [&](CommandBody body) {
        world_->submit({.id = ++command, .actor = hand(), .body = std::move(body)});
        TickOutput out;
        world_->tick(field, out);
        for (const auto& reply : out.replies)
            if (reply.command == command && reply.outcome == Outcome::refused) {
                refusal = reply.reasons.empty() ? std::string(tr("the route cannot be set")) : describe(reply.reasons.front(), in, &world_->state());
                return false;
            }
        return true;
    };
    // A route locked and its signal open, the stretch turned its way first.
    const auto lay = [&](const RouteId id) {
        const auto& r = in.at(id);
        if (r.cls == RouteClass::departure && r.stretch != StretchId::none) {
            const auto& track = in.at(r.stretch).tracks[r.stretch_track];
            const auto& now = world_->state().stretches[ix(r.stretch)][r.stretch_track];
            if (track.semi_automatic) (void)send(SendBlockSignal{.stretch = r.stretch, .track = r.stretch_track, .station = r.station, .signal = BlockSignal::ask});
            else if (now.dir != r.end_dir() && !track.one_way) {
                (void)send(ChangeDirection{.stretch = r.stretch, .track = r.stretch_track});
                (void)settle(3, field, SignalId::none);
            }
            refusal.clear();
        }
        SetRoute set;
        set.start = r.start;
        set.end = {.signal = r.end_signal, .section = r.destination};
        set.kind = r.kind;
        set.route = id;
        set.queue_if_waiting = false;
        return send(set) && settle(20, field, r.start);
    };
    const bool shunting = route_ != RouteId::none && in.at(route_).kind == RouteKind::shunting;
    if (route_ != RouteId::none && !lay(route_)) {
        error_ = !refusal.empty() ? refusal : why(start_);
        if (error_.empty()) error_ = tr("the route cannot be set");
        return;
    }
    if (shunting || (route_ == RouteId::none && in.at(start_).kind != SignalKind::block)) return;
    // The blocks ahead, signal by signal, the station's own signals on by their main routes.
    struct Run {
        SignalId from;
        RouteId route;
        std::vector<SectionId> sections;
    };
    std::vector<Run> runs;
    for (auto from = start_; from != SignalId::none && runs.size() < 4;) {
        const bool block_signal = in.at(from).kind == SignalKind::block;
        const auto route = block_signal ? RouteId::none : runs.empty() ? route_ : onward(from);
        auto next = SignalId::none;
        auto sections = block(from, route, next);
        if (sections.empty()) break;
        runs.push_back({from, route, std::move(sections)});
        from = next;
    }
    most_ = std::min<int>(3, static_cast<int>(runs.size()));
    for (int k = 1; k < ahead_ && k < static_cast<int>(runs.size()); ++k) {
        met_.push_back(runs[k].from);
        if (runs[k].route != RouteId::none && !lay(runs[k].route)) break;
    }
    // A train in the first one that is not to be free: at a station's signal nothing is needed, it stands closed.
    if (ahead_ < static_cast<int>(runs.size())) {
        const auto& busy = runs[ahead_];
        if (ahead_ > 0) met_.push_back(busy.from);
        if (ahead_ == 0 || busy.route == RouteId::none) {
            TrainExtent train;
            train.train = static_cast<TrainId>(1);
            train.standing = true;
            train.edges = in.at(ahead_ == 0 ? busy.sections.back() : busy.sections.front()).edges;
            field.extents.push_back(std::move(train));
        }
    }
    (void)settle(4, field, SignalId::none);
}

std::string SignalTrial::why(const SignalId signal) const {
    if (!world_ || signal == SignalId::none) return {};
    const auto e = world_->explain(signal, true);
    if (e.open) {
        // What it is by: the facts the aspect table asked for («приём, с отклонением, следующий светофор закрыт → два
        // жёлтых (правило)»), without what it shows, which stands above, and the rule's own name.
        for (const auto& line : e.lines)
            if (line.part == WhyPart::rule && !e.rule.empty())
                if (const auto arrow = line.text.find(" → "); arrow != std::string::npos) return line.text.substr(0, arrow);
        return e.summary;
    }
    // Closed by the train put there to be in the way: it has no number to tell.
    if (const auto* first = e.first_unmet(); first && ahead_ == 0 && (first->reason.code == ReasonCode::section_occupied || first->reason.code == ReasonCode::block_occupied) &&
                                             first->reason.subject.kind == ObjectRef::section)
        return trf("Closed: %s ahead is occupied", line_->infra->at(static_cast<SectionId>(first->reason.subject.id)).name.c_str());
    return e.summary;
}

} // namespace openrts::signalling
