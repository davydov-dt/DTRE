// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The route's own signals beside the interlocking's (include/openrts/server/signalling_compare.hpp).

#include <openrts/server/signalling_compare.hpp>

#include "signalling_files.hpp"
#include "signalling_masts.hpp"

#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/signal_config.hpp>
#include <openrts/signalling/case_file.hpp>
#include <openrts/signalling/canonical.hpp>
#include <openrts/signalling/reasons.hpp>
#include <openrts/signalling/route_infrastructure.hpp>
#include <openrts/signalling/world.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <ctime>
#include <deque>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace openrts::server {

namespace sg = signalling;
namespace canon = signalling::canon;
using core::json5::Value;
using signalling::MastPermit;
using ui::tr;
using ui::trf;

namespace {

constexpr double tick_s = 0.1; // the World's tick, of game time

[[nodiscard]] double ms_since(const std::chrono::steady_clock::time_point from) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
}

[[nodiscard]] const char* words_of(const sg::SignalKind kind) {
    switch (kind) {
    case sg::SignalKind::entry: return tr("entry signals");
    case sg::SignalKind::exit: return tr("exit signals");
    case sg::SignalKind::route: return tr("route signals");
    case sg::SignalKind::shunt: return tr("shunting signals");
    case sg::SignalKind::block: return tr("block signals");
    }
    return "?";
}
[[nodiscard]] const char* words_of(const Cause c) {
    switch (c) {
    case Cause::hand: return tr("the dispatcher's own pick in the game");
    case Cause::off_stretch: return tr("openRTS has the block signal on no stretch");
    case Cause::automatic: return tr("the route leaves the signal automatic");
    case Cause::direction: return tr("the stretch runs the other way");
    case Cause::unit: return tr("the game's signal has not followed");
    case Cause::way: return tr("the switches lead another way for the game");
    case Cause::occupancy: return tr("one sees a train, the other does not");
    case Cause::no_lamp: return tr("the mast has no such lamps");
    case Cause::lamp_unknown: return tr("openRTS does not know a lamp of the mast");
    case Cause::no_next: return tr("openRTS knows no next signal");
    case Cause::next_other: return tr("each has its own next signal");
    case Cause::next: return tr("from the next signal");
    case Cause::rule: return tr("the same seen, another picture");
    }
    return "?";
}
} // namespace

const char* key_of(const Cause cause) {
    switch (cause) {
    case Cause::hand: return "hand";
    case Cause::off_stretch: return "off_stretch";
    case Cause::automatic: return "automatic";
    case Cause::direction: return "direction";
    case Cause::unit: return "unit";
    case Cause::way: return "way";
    case Cause::occupancy: return "occupancy";
    case Cause::no_lamp: return "no_lamp";
    case Cause::lamp_unknown: return "lamp_unknown";
    case Cause::no_next: return "no_next";
    case Cause::next_other: return "next_other";
    case Cause::next: return "next";
    case Cause::rule: return "rule";
    }
    return "?";
}

struct SignallingCompare::Impl {
    const sg::World& world;
    const simulation::SignalSystem& signals;
    std::filesystem::path folder;
    std::string route;
    Options opt;

    RouteMasts masts;
    struct Watch : RouteMasts::Mast {
        MastLights game;
        sg::Aspect native = sg::Aspect::off;
        sg::Tick since = 0;
        bool counted = false, first = true, seen = false;
        std::uint32_t open = 0; // its case that stands now; 0: none
    };
    std::vector<Watch> watches;
    std::map<sg::SignalId, std::size_t> watch_of;

    using GroupKey = std::tuple<Difference, Cause, sg::SignalKind, sg::Aspect, MastLights, bool>; // the last: by the code
    struct Group {
        std::uint32_t number = 0;
        std::uint64_t count = 0, at_start = 0;
        std::map<sg::SignalId, std::uint32_t> recorded; // by signal: its full records
        double seconds = 0.0, longest = 0.0;            // of the cases that ended
        std::string example;
        std::uint32_t example_case = 0;
        bool snapshot = false;
    };
    std::map<GroupKey, Group> groups;
    struct Case {
        GroupKey key;
        sg::Tick from = 0;
        bool written = false;
    };
    std::map<std::uint32_t, Case> cases; // the ones that stand

    Totals sum;
    double look_sum = 0.0;
    std::uint32_t last_case = 0;
    std::function<void(const sg::HistoryCase&)> listener;
    sg::Tick next_look = 0;
    std::int64_t start_s = 0;
    std::filesystem::path file;
    FileWriter writer;
    bool finished = false, begun = false;
    double latest_snapshot_ms = 0.0;

    Impl(const sg::World& w, const sg::RouteBinding& b, const simulation::SignalSystem& s, std::filesystem::path f, std::string r, const Options& o)
        : world(w), signals(s), folder(std::move(f)), route(std::move(r)), opt(o), masts(w, b, s) {
        file = folder / ("compare-" + file_time() + ".jsonl");
        for (const auto& mast : masts.masts()) {
            Watch watch;
            static_cast<RouteMasts::Mast&>(watch) = mast;
            watch_of.emplace(mast.id, watches.size());
            watches.push_back(std::move(watch));
            ++sum.by_kind[static_cast<std::size_t>(in().at(mast.id).kind)];
            if (mast.code) ++sum.by_code;
        }
        sum.signals = watches.size();
        sum.no_mast = masts.no_mast();
        sum.no_border = masts.no_border();
        sum.no_lights = masts.no_lights();
    }

    [[nodiscard]] const sg::Infrastructure& in() const { return world.infrastructure(); }

    [[nodiscard]] MastLights native_of(const Watch& w) const { return masts.native_lights(w.native, w.code); }

    // --- What each of them saw

    [[nodiscard]] std::string full_name(const sg::SignalId id) const { return masts.full_name(id); }

    [[nodiscard]] Cause cause_of(const Watch& w, const Difference d) const {
        const auto& s = in().at(w.id);
        const auto& st = world.state();
        const auto native = native_of(w);
        const auto any = [&](const auto& test) { return std::any_of(w.units.begin(), w.units.end(), test); };
        if (any([&](const std::uint32_t u) { return signals.unit_pinned(u); })) return Cause::hand;
        if (s.kind == sg::SignalKind::block) {
            if (s.stretch == sg::StretchId::none) return Cause::off_stretch;
            {
                const auto& t = st.stretches[ix(s.stretch)][s.stretch_track];
                if (!in().at(s.stretch).tracks[s.stretch_track].semi_automatic && (t.changing_until != 0 || t.dir != s.dir)) return Cause::direction;
            }
        } else {
            const bool automatic = any([&](const std::uint32_t u) { return signals.unit_mode(u) == simulation::UnitMode::automatic; });
            if (automatic && permit_of(native) != MastPermit::train) return Cause::automatic;
            const bool open = automatic || any([&](const std::uint32_t u) { return signals.unit_mode(u) == simulation::UnitMode::open || signals.unit_held(u); });
            if (open != (permit_of(native) != MastPermit::closed)) return Cause::unit;
        }
        const auto head = leading_head(signals, w.units);
        if (!head) {
            if (permit_of(native) != MastPermit::closed || w.game.dark()) return Cause::way;
        } else if (s.kind == sg::SignalKind::block || permit_of(native) == MastPermit::train) {
            const auto ahead = masts.native_ahead(w.id);
            const bool free = std::all_of(ahead.begin(), ahead.end(), [&](const sg::SectionId sec) { return st.sections[ix(sec)].occupancy == sg::Occupancy::free; });
            if (free != (signals.block_state(*head) == 0)) return Cause::occupancy;
        }
        if (!w.code) {
            if (yellows(native) > w.has.yellow || (native.green + native.green_flashing > 0 && w.has.green == 0) || (native.red > 0 && w.has.red == 0) || (native.white + native.white_flashing > 0 && w.has.white == 0))
                return Cause::no_lamp;
            if (w.unknown && d != Difference::lamps) return Cause::lamp_unknown;
        }
        if (d == Difference::lamps || permit_of(native) == MastPermit::shunting) return Cause::rule;
        const auto next = masts.native_next(w.id);
        const auto game_next = w.units.empty() ? std::nullopt : signals.unit_next(w.units.front());
        if (next == sg::SignalId::none && !game_next) return Cause::no_next;
        if (next == sg::SignalId::none) return Cause::no_next;
        if (!game_next) return Cause::next_other;
        if (masts.signal_of(*game_next) != next) return Cause::next_other;
        if (const auto it = watch_of.find(next); it != watch_of.end() && difference(watches[it->second].game, native_of(watches[it->second])) != Difference::none)
            return Cause::next;
        return Cause::rule;
    }

    // --- The journal

    static Value array(std::vector<Value> items) {
        Value v;
        v.kind = core::json5::Kind::array;
        v.items = std::move(items);
        return v;
    }
    bool line(const Value& value) {
        if (writer.failed() || sum.written >= opt.journal_bytes) return false;
        if (!begun) {
            begun = true;
            auto head = canon::object();
            canon::put(head, "journal", canon::text("openrts.signalling_compare"));
            canon::put(head, "version", canon::number(1));
            canon::put(head, "route", canon::text(route));
            canon::put(head, "infra", canon::text(in().hash));
            canon::put(head, "rules", canon::number(sg::rules_version));
            canon::put(head, "signals", canon::number(static_cast<double>(watches.size())));
            canon::put(head, "no_mast", canon::number(static_cast<double>(sum.no_mast)));
            canon::put(head, "no_border", canon::number(static_cast<double>(sum.no_border)));
            canon::put(head, "no_lights", canon::number(static_cast<double>(sum.no_lights)));
            write(head);
        }
        write(value);
        return true;
    }
    void write(const Value& value) {
        auto text = core::json5::write(value, {.strict = true}) + "\n";
        sum.written += text.size();
        writer.write(file, std::move(text), true);
    }

    void record(const Watch& w, const std::uint32_t number, const Group& group, const Difference d, const Cause cause) {
        auto v = canon::object();
        canon::put(v, "case", canon::number(number));
        canon::put(v, "group", canon::number(group.number));
        canon::put(v, "time", canon::text(sg::clock_text(w.since, start_s)));
        canon::put(v, "tick", canon::number(static_cast<double>(w.since)));
        if (w.first) canon::put(v, "at_start", canon::boolean(true));
        masts.put_place(v, w);
        canon::put(v, "difference", canon::text(key_of(d)));
        canon::put(v, "cause", canon::text(key_of(cause)));
        masts.put_sides(v, w, w.game, w.native);
        if (!line(v)) ++sum.left_out;
    }

    void snapshot(const std::uint32_t group) {
        const auto began = std::chrono::steady_clock::now();
        auto text = sg::world_snapshot(world, start_s);
        auto name = file.stem();
        name += "-group" + std::to_string(group) + ".json5";
        ++sum.snapshots;
        sum.snapshot_bytes += text.size();
        writer.write(folder / name, std::move(text), false);
        sum.snapshot_ms_max = (std::max)(sum.snapshot_ms_max, ms_since(began));
    }

    // --- The look

    void open_case(Watch& w, const Difference d) {
        const auto cause = cause_of(w, d);
        const GroupKey key{d, cause, in().at(w.id).kind, w.native, w.game, w.code};
        auto& group = groups[key];
        if (group.number == 0) group.number = static_cast<std::uint32_t>(groups.size());
        const auto number = ++last_case;
        ++group.count;
        if (w.first) ++group.at_start;
        ++sum.cases;
        if (group.example.empty()) {
            group.example = full_name(w.id);
            group.example_case = number;
        }
        Case c{.key = key, .from = w.since};
        auto& recorded = group.recorded[w.id];
        if (recorded < opt.records_a_group) {
            ++recorded;
            record(w, number, group, d, cause);
            c.written = true;
            // Of a difference that says something else to a driver, one of a kind; not as the comparison begins.
            if (!group.snapshot && !w.first && d != Difference::lamps && sum.snapshots < opt.snapshots) {
                group.snapshot = true;
                snapshot(group.number);
            }
        } else {
            ++sum.left_out;
        }
        cases.emplace(number, std::move(c));
        w.open = number;
        if (listener)
            listener({.number = number, .signal = w.id, .difference = d, .cause = key_of(cause), .game = w.game, .native = w.native, .by_code = w.code});
    }
    void close_case(Watch& w, const sg::Tick now, const char* how) {
        if (listener) listener({.number = w.open, .over = true, .signal = w.id});
        const auto it = cases.find(w.open);
        w.open = 0;
        if (it == cases.end()) return;
        const double seconds = static_cast<double>(now - it->second.from) * tick_s;
        auto& group = groups[it->second.key];
        group.seconds += seconds;
        group.longest = (std::max)(group.longest, seconds);
        if (it->second.written) {
            auto v = canon::object();
            canon::put(v, "end", canon::number(it->first));
            canon::put(v, "time", canon::text(sg::clock_text(now, start_s)));
            canon::put(v, "seconds", canon::number(std::round(seconds * 10.0) / 10.0));
            canon::put(v, "how", canon::text(how));
            (void)line(v);
        }
        cases.erase(it);
    }

    void look(const std::int64_t clock_start) {
        const auto& st = world.state();
        if (finished || st.tick < next_look) return;
        const auto began = std::chrono::steady_clock::now();
        start_s = clock_start;
        next_look = st.tick + opt.period;
        for (auto& w : watches) {
            masts.follow(w);
            const auto game = masts.picture(w);
            const auto native = st.signals[ix(w.id)].shown;
            if (!w.seen || game != w.game || native != w.native) {
                if (w.open != 0) close_case(w, st.tick, difference(game, masts.native_lights(native, w.code)) == Difference::none ? "same" : "changed");
                if (w.seen && w.counted) w.first = false;
                w.seen = true;
                w.game = game;
                w.native = native;
                w.since = st.tick;
                w.counted = false;
                continue;
            }
        }
        // Every signal's picture of this moment is known: the causes may look at the next ones'.
        for (auto& w : watches) {
            if (w.counted || st.tick - w.since < opt.settle) continue;
            w.counted = true;
            const auto d = difference(w.game, native_of(w));
            ++(w.first ? sum.first : sum.pairs);
            if (d == Difference::none) ++(w.first ? sum.first_agreed : sum.agreed);
            else open_case(w, d);
        }
        ++sum.looks;
        const double ms = ms_since(began);
        look_sum += ms;
        sum.look_ms_max = (std::max)(sum.look_ms_max, ms);
    }

    void finish() {
        if (finished) return;
        finished = true;
        const auto now = world.state().tick;
        for (auto& w : watches)
            if (w.open != 0) close_case(w, now, "stopped");
        if (sum.looks > 0) {
            auto name = file.stem();
            name += "-summary.txt";
            auto text = status() + "\n\n" + report() + "\n";
            const auto& dark_types = masts.dark_types();
            if (!dark_types.empty()) text += "\n" + std::string(tr("Masts without lights, by their heads' types:")) + "\n";
            for (const auto& [names, of] : dark_types) text += "  " + names + ": " + std::to_string(of.first) + ", " + of.second + "\n";
            writer.write(folder / name, std::move(text), false);
        }
        writer.close();
    }

    [[nodiscard]] std::size_t memory() const {
        std::size_t bytes = watches.capacity() * sizeof(Watch);
        for (const auto& w : watches) bytes += w.heads.capacity() * sizeof(RouteMasts::Head) + w.units.capacity() * sizeof(std::uint32_t);
        bytes += masts.memory() + watch_of.size() * 48 + cases.size() * (sizeof(Case) + 48);
        for (const auto& [_, g] : groups) bytes += sizeof(Group) + sizeof(GroupKey) + 48 + g.example.capacity() + g.recorded.size() * 48;
        return bytes;
    }
    [[nodiscard]] Totals totals() const {
        auto t = sum;
        t.open = cases.size();
        t.look_ms = sum.looks ? look_sum / static_cast<double>(sum.looks) : 0.0;
        t.memory = memory();
        return t;
    }
    [[nodiscard]] std::string status() const {
        const auto t = totals();
        const auto whole = [](const std::uint64_t n) { return static_cast<unsigned long long>(n); };
        const auto kind = [&](const sg::SignalKind k) { return t.by_kind[static_cast<std::size_t>(k)]; };
        std::string text = trf("the route's signals beside the interlocking's: %zu compared (entry %zu, exit %zu, route %zu, shunting %zu, block %zu), of them by the code alone %zu; left out: "
                               "borders without a mast %zu, masts where no block ends %zu, without lights %zu",
                               t.signals, kind(sg::SignalKind::entry), kind(sg::SignalKind::exit), kind(sg::SignalKind::route), kind(sg::SignalKind::shunt),
                               kind(sg::SignalKind::block), t.by_code, t.no_mast, t.no_border, t.no_lights);
        text += '\n';
        text += trf("pictures that stood compared: %llu, the same %llu (%.1f %%); as it began: %llu, the same %llu", whole(t.pairs), whole(t.agreed),
                    t.pairs ? 100.0 * static_cast<double>(t.agreed) / static_cast<double>(t.pairs) : 0.0, whole(t.first), whole(t.first_agreed));
        text += '\n';
        text += trf("differences: %llu of %zu kinds, standing now %zu", whole(t.cases), groups.size(), t.open);
        text += '\n';
        text += trf("the journal: %s, %.1f kB, snapshots %u (%.1f kB), records left out %llu", core::path_text(file).c_str(), static_cast<double>(t.written) / 1000.0,
                    static_cast<unsigned>(t.snapshots), static_cast<double>(t.snapshot_bytes) / 1000.0, whole(t.left_out));
        text += '\n';
        text += trf("a look takes %.3f ms (the longest %.2f ms, a snapshot %.1f ms), memory about %.0f kB", t.look_ms, t.look_ms_max, t.snapshot_ms_max,
                    static_cast<double>(t.memory) / 1000.0);
        return text;
    }
    [[nodiscard]] std::string report() const {
        std::vector<std::pair<const GroupKey*, const Group*>> list;
        for (const auto& [key, group] : groups) list.emplace_back(&key, &group);
        std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) {
            const auto da = std::get<Difference>(*a.first), db = std::get<Difference>(*b.first);
            if (da != db) return da > db;
            return a.second->count != b.second->count ? a.second->count > b.second->count : a.second->number < b.second->number;
        });
        if (list.empty()) return tr("no differences so far");
        std::string text;
        for (const auto& [key, g] : list) {
            const auto& [d, cause, kind, native, game, code] = *key;
            if (!text.empty()) text += '\n';
            text += trf("%u. %s, %s: the route %s, openRTS %s; %s. Times %llu (as it began %llu), signals %zu, the longest %.0f s; e.g. %s (case %u)",
                        static_cast<unsigned>(g->number), words_of(d), code ? tr("borders without lamps (by the code)") : words_of(kind), lights_text(game).c_str(),
                        lights_text(masts.native_lights(native, code)).c_str(),
                        words_of(cause), static_cast<unsigned long long>(g->count), static_cast<unsigned long long>(g->at_start), g->recorded.size(), g->longest,
                        g->example.c_str(), static_cast<unsigned>(g->example_case));
        }
        return text;
    }
};

SignallingCompare::SignallingCompare(const sg::World& world, const sg::RouteBinding& binding, const simulation::SignalSystem& signals,
                                     std::filesystem::path folder, std::string route, const Options options)
    : impl_(std::make_unique<Impl>(world, binding, signals, std::move(folder), std::move(route), options)) {}
SignallingCompare::~SignallingCompare() { finish(); }
void SignallingCompare::look(const std::int64_t start_s) { impl_->look(start_s); }
void SignallingCompare::listen(std::function<void(const signalling::HistoryCase&)> listener) {
    impl_->listener = std::move(listener);
}

void SignallingCompare::finish() { impl_->finish(); }
SignallingCompare::Totals SignallingCompare::totals() const { return impl_->totals(); }
std::string SignallingCompare::status() const { return impl_->status(); }
std::string SignallingCompare::report() const { return impl_->report(); }
const std::filesystem::path& SignallingCompare::journal() const noexcept { return impl_->file; }

} // namespace openrts::server
