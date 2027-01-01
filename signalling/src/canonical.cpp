// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The canonical form (include/openrts/signalling/canonical.hpp): the state
// and the commands as JSON5 values and back, the text and its hash.

#include <openrts/signalling/canonical.hpp>
#include <openrts/signalling/case_file.hpp>
#include <openrts/signalling/history.hpp>
#include <openrts/signalling/wire.hpp>

#include "model.hpp"

#include <openrts/core/hash.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>
#include <concepts>
#include <limits>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <sstream>
#include <type_traits>

namespace openrts::signalling {

using core::json5::Kind;
using core::json5::Value;
using ui::trf;

namespace canon {

Value number(double value) {
    Value v;
    v.kind = Kind::number;
    v.number = value;
    return v;
}
Value text(std::string value) {
    Value v;
    v.kind = Kind::string;
    v.string = std::move(value);
    return v;
}
Value boolean(bool value) {
    Value v;
    v.kind = Kind::boolean;
    v.boolean = value;
    return v;
}
Value object() {
    Value v;
    v.kind = Kind::object;
    return v;
}
Value array() {
    Value v;
    v.kind = Kind::array;
    return v;
}
Value hex(std::uint64_t value) {
    char buffer[24];
    std::snprintf(buffer, sizeof buffer, "%016llx", static_cast<unsigned long long>(value));
    return text(buffer);
}
bool read_hex(const Value* value, std::uint64_t& out) {
    if (!value || !value->is_string() || value->string.empty() || value->string.size() > 16) return false;
    std::uint64_t v = 0;
    for (const char ch : value->string) {
        int digit = 0;
        if (ch >= '0' && ch <= '9') digit = ch - '0';
        else if (ch >= 'a' && ch <= 'f') digit = ch - 'a' + 10;
        else if (ch >= 'A' && ch <= 'F') digit = ch - 'A' + 10;
        else return false;
        v = v * 16 + static_cast<std::uint64_t>(digit);
    }
    out = v;
    return true;
}
void put(Value& object, std::string_view key, Value value) {
    object.members.emplace_back(std::string(key), std::move(value));
}
std::int64_t integer(const Value* value, std::int64_t fallback) {
    if (!value || !value->is_number()) return fallback;
    // Out of the type's range (a text off a wire): its nearest end.
    const double n = value->number;
    if (!(n == n)) return fallback;
    if (n <= -9223372036854775808.0) return std::numeric_limits<std::int64_t>::min();
    if (n >= 9223372036854775808.0) return std::numeric_limits<std::int64_t>::max();
    return static_cast<std::int64_t>(n);
}
std::string string(const Value* value, std::string_view fallback) {
    return value && value->is_string() ? value->string : std::string(fallback);
}
bool flag(const Value* value, bool fallback) {
    return value && value->is_boolean() ? value->boolean : fallback;
}

} // namespace canon

namespace {

template <std::size_t N> using Names = std::array<std::string_view, N>;
constexpr Names<3> occupancy_names{"free", "occupied", "unknown"};
constexpr Names<4> position_names{"plus", "minus", "moving", "lost"};
constexpr Names<aspect_count> aspect_names{"red",   "yellow",     "two_yellow", "two_yellow_flashing", "green",        "white",       "blue",
                                 "invitation", "off", "yellow_flashing", "yellow_white", "green_white", "two_yellow_white", "two_yellow_flashing_white",
                                 "three_yellow", "yellow_green"};
constexpr Names<3> lamp_names{"none", "permissive", "red"};
constexpr Names<3> seen_names{"closed", "reduced", "open"};
constexpr Names<3> control_names{"nobody", "dc", "dsp"};
constexpr Names<12> phase_names{"requested", "waiting", "locked_preliminary", "locked_full", "throwing", "open",
                                "closed_by_train", "releasing", "cancelling", "ended", "refused", "beyond"};
constexpr Names<6> role_names{"dsp", "dnc", "admin", "automation", "server", "hump"};

constexpr Names<3> road_names{"open", "closing", "closed"};
constexpr Names<5> line_block_names{"neutral", "consent", "sent", "running", "arrived"};
constexpr Names<5> block_signal_names{"ask", "consent", "withdraw", "arrival", "artificial_arrival"};

constexpr const Names<3>& names_of(RoadState) { return road_names; }
constexpr const Names<5>& names_of(LineBlock) { return line_block_names; }
constexpr const Names<5>& names_of(BlockSignal) { return block_signal_names; }
constexpr const Names<3>& names_of(Occupancy) { return occupancy_names; }
constexpr const Names<4>& names_of(Position) { return position_names; }
constexpr const Names<aspect_count>& names_of(Aspect) { return aspect_names; }
constexpr const Names<3>& names_of(LampFault) { return lamp_names; }
constexpr const Names<3>& names_of(Seen) { return seen_names; }
constexpr const Names<3>& names_of(Control) { return control_names; }
constexpr const Names<12>& names_of(Phase) { return phase_names; }
constexpr const Names<6>& names_of(Role) { return role_names; }
// The session's own words (wire.hpp).
constexpr Names<5> outcome_names{"done", "queued", "waiting", "refused", "needs_confirmation"};
constexpr Names<6> journal_names{"event", "command", "refusal", "alarm", "responsible", "bell"};
constexpr Names<5> graph_names{"appeared", "arrived", "departed", "passed", "left"};
constexpr Names<6> graph_mark_names{"text", "held", "overtime", "possession", "warning", "hand"};
constexpr Names<3> call_names{"none", "ringing", "talking"};
constexpr Names<3> document_names{"sent", "delivered", "confirmed"};
constexpr Names<9> voice_names{"join_channel", "leave_channel", "call", "call_all", "cancel", "answer", "decline", "hang_up", "talk"};
constexpr const Names<5>& names_of(Outcome) { return outcome_names; }
constexpr const Names<6>& names_of(JournalKind) { return journal_names; }
constexpr const Names<5>& names_of(GraphEvent::Kind) { return graph_names; }
constexpr const Names<6>& names_of(GraphMark::Kind) { return graph_mark_names; }
constexpr const Names<3>& names_of(CallState) { return call_names; }
constexpr const Names<3>& names_of(DocumentStatus) { return document_names; }
constexpr const Names<9>& names_of(VoiceAction::Kind) { return voice_names; }

template <class E>
concept Named = std::is_enum_v<E> && requires(E e) { names_of(e); };

struct Ctx {
    const Infrastructure& in;
    std::string error;
    void fail(std::string text) {
        if (error.empty()) error = std::move(text);
    }
};

std::string stretch_key(const Infrastructure& in, StretchId id, std::uint8_t track) {
    if (id == StretchId::none || ix(id) >= in.stretches.size()) return {};
    const auto& s = in.at(id);
    return s.name + "#" + (track < s.tracks.size() ? s.tracks[track].name : std::string("?"));
}

// An id that names nothing on this line is written as no object at all: what came off a wire
// (a reason about a command that named nothing) must not take the writer out of its tables.
template <class Id, class Items> [[nodiscard]] bool known(const Id id, const Items& items) {
    return id != Id::none && ix(id) < items.size();
}

// A number of a text into a whole type: one out of the type's range goes to its nearest end.
template <class T> [[nodiscard]] T whole(const double n) {
    if (!(n == n)) return T{};
    const auto low = static_cast<double>(std::numeric_limits<T>::min());
    const auto high = static_cast<double>(std::numeric_limits<T>::max()); // of 64 bits: rounds up, hence >=
    if (n <= low) return std::numeric_limits<T>::min();
    if (n >= high) return std::numeric_limits<T>::max();
    return static_cast<T>(n);
}

bool stretch_from(Ctx& c, std::string_view key, StretchId& id, std::uint8_t& track) {
    const auto hash = key.rfind('#');
    if (hash != std::string_view::npos) {
        id = c.in.stretch(key.substr(0, hash));
        if (id != StretchId::none) {
            const auto& tracks = c.in.at(id).tracks;
            for (std::size_t i = 0; i < tracks.size(); ++i)
                if (tracks[i].name == key.substr(hash + 1)) {
                    track = static_cast<std::uint8_t>(i);
                    return true;
                }
        }
    }
    c.fail(trf("the stretch's track «%s» is not on this line", std::string(key).c_str()));
    return false;
}

// --- To values

Value enc(Ctx&, bool v) {
    return canon::boolean(v);
}
template <class T>
    requires std::is_integral_v<T> && (!std::same_as<T, bool>)
Value enc(Ctx&, T v) {
    return canon::number(static_cast<double>(v));
}
template <Named E> Value enc(Ctx&, E e) {
    return canon::text(std::string(names_of(e)[static_cast<std::size_t>(e)]));
}
Value enc(Ctx&, const std::string& v) {
    return canon::text(v);
}
Value enc(Ctx& c, SectionId id) {
    return canon::text(known(id, c.in.sections) ? c.in.at(id).key : std::string());
}
Value enc(Ctx& c, SwitchId id) {
    return canon::text(known(id, c.in.switches) ? c.in.at(id).key : std::string());
}
Value enc(Ctx& c, SignalId id) {
    return canon::text(known(id, c.in.signals) ? c.in.at(id).key : std::string());
}
Value enc(Ctx& c, RouteId id) {
    return canon::text(known(id, c.in.routes) ? c.in.at(id).key : std::string());
}
Value enc(Ctx& c, StationId id) {
    return canon::text(known(id, c.in.stations) ? c.in.at(id).name : std::string());
}
// A level crossing has no key of its own: its number on the line, as the diagrams have it.
Value enc(Ctx&, RoadId id) {
    return canon::number(id == RoadId::none ? -1.0 : static_cast<double>(ix(id)));
}
Value enc(Ctx&, RouteInstanceId id) {
    return canon::number(static_cast<double>(id));
}
Value enc(Ctx&, TrainId id) {
    return canon::number(static_cast<double>(id));
}
Value enc(Ctx&, ReasonCode code) {
    return canon::number(static_cast<double>(code));
}
Value enc(Ctx& c, const ObjectRef& r) {
    switch (r.kind) {
    case ObjectRef::section: return canon::text(r.id < c.in.sections.size() ? "section:" + c.in.sections[r.id].key : std::string());
    case ObjectRef::sw: return canon::text(r.id < c.in.switches.size() ? "switch:" + c.in.switches[r.id].key : std::string());
    case ObjectRef::signal: return canon::text(r.id < c.in.signals.size() ? "signal:" + c.in.signals[r.id].key : std::string());
    case ObjectRef::route: return canon::text(r.id < c.in.routes.size() ? "route:" + c.in.routes[r.id].key : std::string());
    case ObjectRef::station: return canon::text(r.id < c.in.stations.size() ? "station:" + c.in.stations[r.id].name : std::string());
    case ObjectRef::stretch:
        return canon::text(r.id < c.in.stretches.size() ? "stretch:" + stretch_key(c.in, static_cast<StretchId>(r.id), r.track) : std::string());
    case ObjectRef::train: return canon::text("train:" + std::to_string(r.id));
    case ObjectRef::instance: return canon::text("instance:" + std::to_string(r.id));
    case ObjectRef::road: return canon::text(r.id < c.in.road_crossings.size() ? "road:" + std::to_string(r.id) : std::string());
    case ObjectRef::ban: return canon::text(r.id < c.in.author.bans.size() ? "ban:" + std::to_string(r.id) : std::string());
    default: return canon::text({});
    }
}
Value enc(Ctx&, const std::vector<std::uint8_t>& progress) {
    std::string digits;
    for (const auto p : progress) digits += static_cast<char>('0' + p);
    return canon::text(digits);
}

struct Out {
    Ctx& c;
    Value v = canon::object();
    template <class T> void operator()(const char* key, T& value, const T& def = T{});
};

template <class T>
concept Described = requires(Out& o, T& t) { fields(o, t); };

template <class T> Value enc(Ctx& c, const std::vector<T>& list);
template <Described T> Value enc(Ctx& c, const T& value);

template <class T> void Out::operator()(const char* key, T& value, const T& def) {
    if (!(value == def)) canon::put(v, key, enc(c, value));
}

// --- From values

void dec(Ctx&, const Value& v, bool& out) {
    out = v.is_boolean() && v.boolean;
}
template <class T>
    requires std::is_integral_v<T> && (!std::same_as<T, bool>)
void dec(Ctx&, const Value& v, T& out) {
    out = v.is_number() ? whole<T>(v.number) : T{};
}
template <Named E> void dec(Ctx& c, const Value& v, E& out) {
    const auto& names = names_of(out);
    for (std::size_t i = 0; i < names.size(); ++i)
        if (v.is_string() && names[i] == v.string) {
            out = static_cast<E>(i);
            return;
        }
    c.fail(trf("an unknown word «%s» (%s)", v.string.c_str(), v.where().c_str()));
}
void dec(Ctx&, const Value& v, std::string& out) {
    out = v.is_string() ? v.string : std::string();
}
template <class Id, class Find> void dec_key(Ctx& c, const Value& v, Id& out, Find find) {
    out = Id::none;
    if (!v.is_string() || v.string.empty()) return;
    out = find(v.string);
    if (out == Id::none) c.fail(trf("«%s» is not on this line (%s)", v.string.c_str(), v.where().c_str()));
}
void dec(Ctx& c, const Value& v, SectionId& out) {
    dec_key(c, v, out, [&](const std::string& k) { return c.in.section(k); });
}
void dec(Ctx& c, const Value& v, SwitchId& out) {
    dec_key(c, v, out, [&](const std::string& k) { return c.in.sw(k); });
}
void dec(Ctx& c, const Value& v, SignalId& out) {
    dec_key(c, v, out, [&](const std::string& k) { return c.in.signal(k); });
}
void dec(Ctx& c, const Value& v, RouteId& out) {
    dec_key(c, v, out, [&](const std::string& k) { return c.in.route(k); });
}
void dec(Ctx& c, const Value& v, StationId& out) {
    dec_key(c, v, out, [&](const std::string& k) { return c.in.station(k); });
}
void dec(Ctx& c, const Value& v, RoadId& out) {
    const double n = v.is_number() ? v.number : -1.0;
    out = n >= 0.0 && n < static_cast<double>(c.in.road_crossings.size()) ? static_cast<RoadId>(static_cast<std::uint32_t>(n)) : RoadId::none;
}
void dec(Ctx&, const Value& v, RouteInstanceId& out) {
    out = static_cast<RouteInstanceId>(v.is_number() ? whole<std::underlying_type_t<RouteInstanceId>>(v.number) : 0);
}
void dec(Ctx&, const Value& v, TrainId& out) {
    out = static_cast<TrainId>(v.is_number() ? whole<std::underlying_type_t<TrainId>>(v.number) : 0);
}
void dec(Ctx&, const Value& v, ReasonCode& out) {
    out = static_cast<ReasonCode>(v.is_number() ? whole<std::underlying_type_t<ReasonCode>>(v.number) : 0);
}
// A hump's place in Infrastructure::humps, by its number written; past them: there is none.
std::size_t hump_place(const std::string& key, const Infrastructure& in) {
    return key.size() == 1 && key[0] >= '0' && key[0] <= '9' ? static_cast<std::size_t>(key[0] - '0') : in.humps.size();
}
RoadId road_of(const std::string& key, const Infrastructure& in) {
    const bool number = !key.empty() && key.size() < 9 && std::all_of(key.begin(), key.end(), [](const char ch) { return ch >= '0' && ch <= '9'; });
    const auto n = number ? std::strtoul(key.c_str(), nullptr, 10) : in.road_crossings.size();
    return n < in.road_crossings.size() ? static_cast<RoadId>(n) : RoadId::none;
}
void dec(Ctx& c, const Value& v, ObjectRef& out) {
    out = {};
    if (!v.is_string() || v.string.empty()) return;
    const auto colon = v.string.find(':');
    const auto kind = v.string.substr(0, colon);
    const auto key = colon == std::string::npos ? std::string() : v.string.substr(colon + 1);
    bool found = false;
    if (kind == "section") {
        const auto id = c.in.section(key);
        found = id != SectionId::none;
        if (found) out = ref(id);
    } else if (kind == "switch") {
        const auto id = c.in.sw(key);
        found = id != SwitchId::none;
        if (found) out = ref(id);
    } else if (kind == "signal") {
        const auto id = c.in.signal(key);
        found = id != SignalId::none;
        if (found) out = ref(id);
    } else if (kind == "route") {
        const auto id = c.in.route(key);
        found = id != RouteId::none;
        if (found) out = ref(id);
    } else if (kind == "station") {
        const auto id = c.in.station(key);
        found = id != StationId::none;
        if (found) out = ref(id);
    } else if (kind == "stretch") {
        StretchId id = StretchId::none;
        std::uint8_t track = 0;
        if (stretch_from(c, key, id, track)) out = ref(id, track);
        return;
    } else if (kind == "road") {
        const auto id = road_of(key, c.in);
        found = id != RoadId::none;
        if (found) out = ref(id);
    } else if (kind == "ban") {
        const auto n = !key.empty() && key.size() < 9 && key.find_first_not_of("0123456789") == std::string::npos ? std::strtoul(key.c_str(), nullptr, 10) : c.in.author.bans.size();
        found = n < c.in.author.bans.size();
        if (found) out = ref(static_cast<BanId>(n));
    } else if (kind == "train" || kind == "instance") {
        out.kind = kind == "train" ? ObjectRef::train : ObjectRef::instance;
        out.id = std::strtoull(key.c_str(), nullptr, 10);
        return;
    }
    if (!found) c.fail(trf("«%s» is not on this line (%s)", v.string.c_str(), v.where().c_str()));
}
void dec(Ctx&, const Value& v, std::vector<std::uint8_t>& out) {
    out.clear();
    if (v.is_string())
        for (const char ch : v.string) out.push_back(static_cast<std::uint8_t>(ch - '0'));
}

struct In {
    Ctx& c;
    const Value& v;
    template <class T> void operator()(const char* key, T& value, const T& def = T{});
};

template <class T> void dec(Ctx& c, const Value& v, std::vector<T>& out);
template <Described T> void dec(Ctx& c, const Value& v, T& out);

template <class T> void In::operator()(const char* key, T& value, const T& def) {
    const Value* m = v.is_object() ? v.find(key) : nullptr;
    if (m) dec(c, *m, value);
    else value = def;
}

// --- What each object is made of

template <class Ar> void fields(Ar& ar, Actor& a) {
    ar("user", a.user);
    ar("session", a.session);
    ar("role", a.role);
    ar("districts", a.districts);
}
template <class Ar> void fields(Ar& ar, Reason& r) {
    ar("code", r.code);
    ar("subject", r.subject);
    ar("by", r.by);
    ar("eta", r.eta_ticks, std::int64_t{-1});
    ar("waits", r.waits);
    ar("route", r.route, RouteId::none);
}
template <class Ar> void fields(Ar& ar, SectionState& s) {
    ar("rev", s.rev);
    ar("occ", s.occupancy);
    ar("locked_by", s.locked_by);
    ar("release_at", s.release_at);
    ar("blocked", s.blocked);
    ar("closed", s.closed);
}
template <class Ar> void fields(Ar& ar, SwitchState& s) {
    ar("rev", s.rev);
    ar("pos", s.position);
    ar("minus", s.minus);
    ar("moving_until", s.moving_until);
    ar("locked_by", s.locked_by);
    ar("blocked", s.blocked);
    ar("local", s.local);
    ar("run_through", s.run_through);
    ar("return_at", s.return_at);
}
template <class Ar> void fields(Ar& ar, SignalState& s) {
    ar("rev", s.rev);
    ar("shown", s.shown);
    ar("blocked", s.blocked);
    ar("fault", s.fault);
    ar("hump", s.hump);
}
template <class Ar> void fields(Ar& ar, HumpState& s) {
    ar("rev", s.rev);
    ar("user", s.user);
    ar("consent", s.consent);
    ar("held", s.held);
}
template <class Ar> void fields(Ar& ar, StretchTrackState& s) {
    ar("rev", s.rev);
    ar("dir", s.dir, std::int8_t{+1});
    ar("asked", s.asked);
    ar("changing_until", s.changing_until);
    ar("block", s.block);
}
template <class Ar> void fields(Ar& ar, RoadCrossingState& s) {
    ar("rev", s.rev);
    ar("state", s.state);
    ar("held", s.held);
    ar("closed_at", s.closed_at);
    ar("opens_at", s.opens_at);
}
template <class Ar> void fields(Ar& ar, StationState& s) {
    ar("rev", s.rev);
    ar("control", s.control);
    ar("user", s.user);
    ar("request_user", s.request_user);
    ar("directive", s.directive);
    ar("directive_to", s.directive_to);
    ar("directive_user", s.directive_user);
    ar("by_server", s.directive_by_server);
    ar("dnc", s.dnc, true);
    ar("compound", s.compound);
}
template <class Ar> void fields(Ar& ar, RouteInstance& r) {
    ar("id", r.id);
    ar("route", r.route);
    ar("series", r.series);
    ar("rev", r.rev);
    ar("phase", r.phase);
    ar("why", r.why);
    ar("by", r.by);
    ar("source", r.source);
    ar("command", r.command);
    ar("timer_until", r.timer_until);
    ar("auto", r.auto_working);
    ar("invitation", r.invitation);
    ar("opened", r.opened);
    ar("signal_open", r.signal_open);
    ar("needs_reopen", r.needs_reopen);
    ar("beat_at", r.beat_at);
    ar("lit", r.lit);
    ar("progress", r.progress);
    ar("beyond_entered", r.beyond_entered);
    ar("consent_wanted", r.consent_wanted);
    ar("consent_missing", r.consent_missing);
    ar("permitted_at", r.permitted_at);
    ar("next", r.next);
    ar("from", r.from, SectionId::none);
    ar("lead", r.lead);
}
// The way from a picked track (RouteInstance::from) is one of this line's too.
bool fits(const Infrastructure& in, const RouteInstance& r) {
    if (r.route == RouteId::none || r.progress.size() != in.at(r.route).sections.size()) return false;
    return r.from == SectionId::none ? r.lead.empty() : lead_of(in, r) != nullptr;
}
template <class Ar> void fields(Ar& ar, TrainMark& t) {
    ar("id", t.id);
    ar("number", t.number);
    ar("kind", t.kind);
    ar("dir", t.dir);
    ar("sections", t.sections);
    ar("standing", t.standing);
}
template <class Ar> void fields(Ar& ar, Settings& s) {
    const Settings d;
    ar("switch_throw", s.switch_throw, d.switch_throw);
    ar("cancel_free", s.cancel_free, d.cancel_free);
    ar("cancel_train", s.cancel_train, d.cancel_train);
    ar("cancel_shunting", s.cancel_shunting, d.cancel_shunting);
    ar("release_train", s.release_train, d.release_train);
    ar("release_shunting", s.release_shunting, d.release_shunting);
    ar("invitation_beat", s.invitation_beat, d.invitation_beat);
    ar("direction_change", s.direction_change, d.direction_change);
    ar("confirm", s.confirm, d.confirm);
    ar("beyond_consent", s.beyond_consent, d.beyond_consent);
    ar("crossing_notice", s.crossing_notice, d.crossing_notice);
    ar("crossing_release", s.crossing_release, d.crossing_release);
    ar("trap_return", s.trap_return, d.trap_return);
    ar("hump_throw", s.hump_throw, d.hump_throw);
    ar("hump_return", s.hump_return, d.hump_return);
}

template <class T> Value enc(Ctx& c, const std::vector<T>& list) {
    Value v = canon::array();
    for (const auto& item : list) v.items.push_back(enc(c, item));
    return v;
}
template <Described T> Value enc(Ctx& c, const T& value) {
    Out o{c};
    fields(o, const_cast<T&>(value));
    return std::move(o.v);
}
template <class T> void dec(Ctx& c, const Value& v, std::vector<T>& out) {
    out.clear();
    if (!v.is_array()) return;
    for (const auto& item : v.items) {
        T value{};
        dec(c, item, value);
        out.push_back(std::move(value));
    }
}
template <Described T> void dec(Ctx& c, const Value& v, T& out) {
    In in{c, v};
    fields(in, out);
}

// The objects of one kind that differ from a fresh one, by key.
template <class T, class KeyOf> void put_changed(Ctx& c, Value& root, const char* name, const std::vector<T>& list, KeyOf key_of) {
    Value m = canon::object();
    for (std::size_t i = 0; i < list.size(); ++i)
        if (!(list[i] == T{})) canon::put(m, key_of(i), enc(c, list[i]));
    if (!m.members.empty()) canon::put(root, name, std::move(m));
}

template <class T, class Find> void read_changed(Ctx& c, const Value& root, const char* name, std::vector<T>& list, Find find) {
    const Value* m = root.find(name);
    if (!m || !m->is_object()) return;
    for (const auto& [key, value] : m->members) {
        const auto index = find(key);
        if (index >= list.size()) {
            c.fail(trf("«%s» is not on this line (%s)", key.c_str(), value.where().c_str()));
            continue;
        }
        dec(c, value, list[index]);
    }
}

void print(const Value& value, int indent, std::string& out) {
    const auto container = [](const Value& v) { return v.is_object() || v.is_array(); };
    const std::string pad(static_cast<std::size_t>(indent) * 2, ' ');
    if (value.is_object() && std::any_of(value.members.begin(), value.members.end(), [&](const auto& m) { return container(m.second); })) {
        out += "{\n";
        for (const auto& [key, member] : value.members) {
            out += pad + "  " + core::json5::key(key) + ": ";
            print(member, indent + 1, out);
            out += ",\n";
        }
        out += pad + "}";
    } else if (value.is_array() && std::any_of(value.items.begin(), value.items.end(), container)) {
        out += "[\n";
        for (const auto& item : value.items) out += pad + "  " + core::json5::write(item) + ",\n";
        out += pad + "]";
    } else {
        out += core::json5::write(value);
    }
}

} // namespace

std::string canonical_text(const Value& value) {
    std::string out;
    print(value, 0, out);
    out += "\n";
    return out;
}

std::string hash_text(std::string_view text) {
    const auto h = core::hash128(text);
    char buffer[40];
    std::snprintf(buffer, sizeof buffer, "%016llx%016llx", static_cast<unsigned long long>(h[1]), static_cast<unsigned long long>(h[0]));
    return buffer;
}

Value state_value(const State& state, const Infrastructure& in) {
    Ctx c{in, {}};
    Value v = canon::object();
    canon::put(v, "epoch", canon::hex(state.epoch));
    canon::put(v, "tick", canon::number(static_cast<double>(state.tick)));
    if (state.professional) canon::put(v, "professional", canon::boolean(true));
    // For which stations a ДНЦ answers is each station's own (`dnc: false` where nobody does). A line
    // with no ДНЦ at all is written as it was before the dispatch sections, by one flag for the line:
    // the hash of a state of those days stays what it was.
    const bool no_dnc = !state.stations.empty() && std::none_of(state.stations.begin(), state.stations.end(), [](const StationState& s) { return s.dnc; });
    if (no_dnc) canon::put(v, "dnc_present", canon::boolean(false));
    put_changed(c, v, "sections", state.sections, [&](std::size_t i) -> const std::string& { return in.sections[i].key; });
    put_changed(c, v, "switches", state.switches, [&](std::size_t i) -> const std::string& { return in.switches[i].key; });
    put_changed(c, v, "signals", state.signals, [&](std::size_t i) -> const std::string& { return in.signals[i].key; });
    Value stretches = canon::object();
    for (std::size_t i = 0; i < state.stretches.size(); ++i)
        for (std::size_t t = 0; t < state.stretches[i].size(); ++t)
            if (!(state.stretches[i][t] == StretchTrackState{}))
                canon::put(stretches, stretch_key(in, static_cast<StretchId>(i), static_cast<std::uint8_t>(t)), enc(c, state.stretches[i][t]));
    if (!stretches.members.empty()) canon::put(v, "stretches", std::move(stretches));
    if (no_dnc) {
        auto stations = state.stations;
        for (auto& s : stations) s.dnc = true;
        put_changed(c, v, "stations", stations, [&](std::size_t i) -> const std::string& { return in.stations[i].name; });
    } else {
        put_changed(c, v, "stations", state.stations, [&](std::size_t i) -> const std::string& { return in.stations[i].name; });
    }
    put_changed(c, v, "road_crossings", state.road_crossings, [](std::size_t i) { return std::to_string(i); });
    put_changed(c, v, "humps", state.humps, [](std::size_t i) { return std::to_string(i); });
    if (!state.routes.empty()) canon::put(v, "routes", enc(c, state.routes));
    if (!state.trains.empty()) canon::put(v, "trains", enc(c, state.trains));
    if (!state.responsible.empty()) {
        Value counters = canon::array();
        for (const auto& [key, count] : state.responsible) {
            Value one = canon::array();
            one.items.push_back(canon::text(in.stations[key.first].name));
            one.items.push_back(canon::number(key.second));
            one.items.push_back(canon::number(count));
            counters.items.push_back(std::move(one));
        }
        canon::put(v, "responsible", std::move(counters));
    }
    return v;
}

std::string state_from(const Value& v, const Infrastructure& in, State& state) {
    Ctx c{in, {}};
    if (!v.is_object()) return trf("the state is not an object (%s)", v.where().c_str());
    State st;
    st.sections.resize(in.sections.size());
    st.switches.resize(in.switches.size());
    st.signals.resize(in.signals.size());
    st.stations.resize(in.stations.size());
    st.stretches.resize(in.stretches.size());
    for (std::size_t i = 0; i < in.stretches.size(); ++i) st.stretches[i].resize(in.stretches[i].tracks.size());
    st.road_crossings.resize(in.road_crossings.size());
    st.humps.resize(in.humps.size());
    if (!canon::read_hex(v.find("epoch"), st.epoch)) return trf("the state has no epoch (%s)", v.where().c_str());
    st.tick = static_cast<Tick>(canon::integer(v.find("tick")));
    st.professional = canon::flag(v.find("professional"));
    read_changed(c, v, "sections", st.sections, [&](const std::string& k) { return ix(in.section(k)); });
    read_changed(c, v, "switches", st.switches, [&](const std::string& k) { return ix(in.sw(k)); });
    read_changed(c, v, "signals", st.signals, [&](const std::string& k) { return ix(in.signal(k)); });
    read_changed(c, v, "stations", st.stations, [&](const std::string& k) { return ix(in.station(k)); });
    read_changed(c, v, "road_crossings", st.road_crossings, [&](const std::string& k) { return ix(road_of(k, in)); });
    read_changed(c, v, "humps", st.humps, [&](const std::string& k) { return hump_place(k, in); });
    if (!canon::flag(v.find("dnc_present"), true))
        for (auto& s : st.stations) s.dnc = false;
    if (const Value* m = v.find("stretches"); m && m->is_object())
        for (const auto& [key, value] : m->members) {
            StretchId id = StretchId::none;
            std::uint8_t track = 0;
            if (stretch_from(c, key, id, track)) dec(c, value, st.stretches[ix(id)][track]);
        }
    if (const Value* m = v.find("routes")) dec(c, *m, st.routes);
    if (const Value* m = v.find("trains")) dec(c, *m, st.trains);
    for (const auto& r : st.routes)
        if (!fits(in, r))
            c.fail(trf("a route of the state does not fit this line (%s)", v.where().c_str()));
    if (const Value* m = v.find("responsible"); m && m->is_array())
        for (const auto& one : m->items) {
            if (!one.is_array() || one.items.size() != 3) continue;
            const auto station = in.station(one.items[0].string);
            if (station == StationId::none) {
                c.fail(trf("«%s» is not on this line (%s)", one.items[0].string.c_str(), one.where().c_str()));
                continue;
            }
            st.responsible[{static_cast<std::uint16_t>(station), static_cast<std::uint8_t>(one.items[1].number)}] =
                static_cast<std::uint32_t>(one.items[2].number);
        }
    if (!c.error.empty()) return c.error;
    state = std::move(st);
    return {};
}

std::string state_hash(const State& state, const Infrastructure& infra) {
    return hash_text(canonical_text(state_value(state, infra)));
}

std::vector<std::string> text_difference(const std::string& before, const std::string& after, std::size_t limit) {
    const auto lines = [](const std::string& text) {
        std::vector<std::string> out;
        std::istringstream in(text);
        for (std::string line; std::getline(in, line);) {
            const auto first = line.find_first_not_of(' ');
            if (first != std::string::npos) out.push_back(line.substr(first));
        }
        return out;
    };
    const auto a = lines(before), b = lines(after);
    std::map<std::string, int> count;
    for (const auto& line : a) ++count[line];
    for (const auto& line : b) --count[line];
    std::vector<std::string> out;
    for (const auto& line : a)
        if (count[line] > 0) {
            --count[line];
            out.push_back("- " + line);
        }
    for (const auto& line : b)
        if (count[line] < 0) {
            ++count[line];
            out.push_back("+ " + line);
        }
    if (out.size() > limit) {
        const auto more = out.size() - limit;
        out.resize(limit);
        out.push_back(trf("… and %d more lines", static_cast<int>(more)));
    }
    return out;
}

Value settings_value(const Settings& settings) {
    static const Infrastructure none;
    Ctx c{none, {}};
    return enc(c, settings);
}

std::string settings_from(const Value& value, Settings& settings) {
    static const Infrastructure none;
    Ctx c{none, {}};
    dec(c, value, settings);
    return c.error;
}

// --- Commands

Value command_value(const Command& command, const Infrastructure& in) {
    Ctx c{in, {}};
    Value v = canon::object();
    const auto end = [&](const RouteEnd& e) {
        if (e.signal != SignalId::none) canon::put(v, "end", enc(c, e.signal));
        else if (e.section != SectionId::none) canon::put(v, "to", enc(c, e.section));
    };
    const auto stretch = [&](StretchId id, std::uint8_t track) {
        canon::put(v, "stretch", canon::text(stretch_key(in, id, track)));
    };
    struct Visitor {
        Ctx& c;
        Value& v;
        const decltype(end)& put_end;
        const decltype(stretch)& put_stretch;
        void operator()(const SetRoute& b) const {
            canon::put(v, "cmd", canon::text("set_route"));
            canon::put(v, "start", enc(c, b.start));
            put_end(b.end);
            if (b.kind == RouteKind::shunting) canon::put(v, "kind", canon::text("shunting"));
            if (!b.queue_if_waiting) canon::put(v, "queue", canon::boolean(false));
            if (b.auto_working) canon::put(v, "auto", canon::boolean(true));
            if (b.route != RouteId::none) canon::put(v, "route", enc(c, b.route));
            if (!b.source.empty()) canon::put(v, "source", canon::text(b.source));
            if (b.compound) canon::put(v, "compound", canon::boolean(true));
            if (!b.chain.empty()) canon::put(v, "chain", enc(c, b.chain));
            if (b.from != SectionId::none) canon::put(v, "from", enc(c, b.from));
        }
        void operator()(const CancelRoute& b) const {
            canon::put(v, "cmd", canon::text("cancel_route"));
            canon::put(v, "instance", enc(c, b.instance));
        }
        void operator()(const ArtificialRelease& b) const {
            canon::put(v, "cmd", canon::text("release"));
            canon::put(v, "sections", enc(c, b.sections));
        }
        void operator()(const ThrowSwitch& b) const {
            canon::put(v, "cmd", canon::text("throw"));
            canon::put(v, "switch", enc(c, b.sw));
            canon::put(v, "minus", canon::boolean(b.minus));
            if (b.auxiliary) canon::put(v, "auxiliary", canon::boolean(true));
        }
        void operator()(const Block& b) const {
            canon::put(v, "cmd", canon::text("block"));
            canon::put(v, "object", enc(c, b.object));
            canon::put(v, "on", canon::boolean(b.on));
        }
        void operator()(const Invitation& b) const {
            canon::put(v, "cmd", canon::text("invitation"));
            canon::put(v, "signal", enc(c, b.signal));
            put_end(b.end);
            if (b.held) canon::put(v, "held", canon::boolean(true));
        }
        void operator()(const ChangeDirection& b) const {
            canon::put(v, "cmd", canon::text("direction"));
            put_stretch(b.stretch, b.track);
        }
        void operator()(const GiveConsent& b) const {
            canon::put(v, "cmd", canon::text("consent"));
            put_stretch(b.stretch, b.track);
            canon::put(v, "on", canon::boolean(b.on));
        }
        void operator()(const SendBlockSignal& b) const {
            canon::put(v, "cmd", canon::text("block_signal"));
            put_stretch(b.stretch, b.track);
            canon::put(v, "station", enc(c, b.station));
            canon::put(v, "signal", enc(c, b.signal));
        }
        void operator()(const CloseTrack& b) const {
            canon::put(v, "cmd", canon::text("close_track"));
            canon::put(v, "section", enc(c, b.section));
            canon::put(v, "closed", canon::boolean(b.closed));
        }
        void operator()(const SetAutoWorking& b) const {
            canon::put(v, "cmd", canon::text("auto_working"));
            canon::put(v, "instance", enc(c, b.instance));
            canon::put(v, "on", canon::boolean(b.on));
        }
        void operator()(const Handover& b) const {
            canon::put(v, "cmd", canon::text("handover"));
            canon::put(v, "station", enc(c, b.station));
            canon::put(v, "to_user", canon::number(b.to_user));
            canon::put(v, "to_role", enc(c, b.to_role));
        }
        void operator()(const RequestControl& b) const {
            canon::put(v, "cmd", canon::text("request_control"));
            canon::put(v, "station", enc(c, b.station));
            canon::put(v, "on", canon::boolean(b.on));
        }
        void operator()(const AcceptControl& b) const {
            canon::put(v, "cmd", canon::text("accept_control"));
            canon::put(v, "station", enc(c, b.station));
            canon::put(v, "accept", canon::boolean(b.accept));
        }
        void operator()(const Reopen& b) const {
            canon::put(v, "cmd", canon::text("reopen"));
            canon::put(v, "signal", enc(c, b.signal));
        }
        void operator()(const ShuntBeyond& b) const {
            canon::put(v, "cmd", canon::text("shunt_beyond"));
            canon::put(v, "start", enc(c, b.start));
            canon::put(v, "entry", enc(c, b.entry));
        }
        void operator()(const ConsentBeyond& b) const {
            canon::put(v, "cmd", canon::text("consent_beyond"));
            canon::put(v, "instance", enc(c, b.instance));
            canon::put(v, "on", canon::boolean(b.on));
        }
        void operator()(const LightHump& b) const {
            canon::put(v, "cmd", canon::text("hump_light"));
            canon::put(v, "signal", enc(c, b.signal));
            canon::put(v, "aspect", enc(c, b.aspect));
        }
        void operator()(const HumpButton& b) const {
            canon::put(v, "cmd", canon::text("hump_button"));
            canon::put(v, "signal", enc(c, b.signal));
            if (b.pull_up) canon::put(v, "pull_up", canon::boolean(true));
            canon::put(v, "on", canon::boolean(b.on));
        }
        void operator()(const CloseCrossing& b) const {
            canon::put(v, "cmd", canon::text("crossing"));
            canon::put(v, "road", enc(c, b.road));
            canon::put(v, "closed", canon::boolean(b.closed));
        }
    };
    canon::put(v, "as", enc(c, command.actor.role));
    if (command.actor.user != 0) canon::put(v, "user", canon::number(command.actor.user));
    if (command.actor.session != 0) canon::put(v, "session", canon::number(static_cast<double>(command.actor.session)));
    if (!command.actor.districts.empty()) canon::put(v, "districts", enc(c, command.actor.districts));
    std::visit(Visitor{c, v, end, stretch}, command.body);
    if (!command.reason.empty()) canon::put(v, "reason", canon::text(command.reason));
    if (command.confirm != 0) canon::put(v, "confirm", canon::hex(command.confirm));
    return v;
}

std::string command_from(const Value& v, const Infrastructure& in, Command& command) {
    Ctx c{in, {}};
    if (!v.is_object()) return trf("a command is not an object (%s)", v.where().c_str());
    command = {};
    if (const Value* m = v.find("as")) dec(c, *m, command.actor.role);
    command.actor.user = static_cast<std::uint32_t>(canon::integer(v.find("user")));
    command.actor.session = static_cast<std::uint64_t>(canon::integer(v.find("session")));
    if (const Value* m = v.find("districts")) dec(c, *m, command.actor.districts);
    command.reason = canon::string(v.find("reason"));
    if (const Value* m = v.find("confirm"); m && !canon::read_hex(m, command.confirm))
        c.fail(trf("a confirmation's token is not a number (%s)", m->where().c_str()));
    const auto get = [&](const char* key, auto& out) {
        if (const Value* m = v.find(key)) dec(c, *m, out);
    };
    const auto end = [&](RouteEnd& e) {
        get("end", e.signal);
        get("to", e.section);
    };
    const auto stretch = [&](StretchId& id, std::uint8_t& track) {
        (void)stretch_from(c, canon::string(v.find("stretch")), id, track);
    };
    const auto cmd = canon::string(v.find("cmd"));
    if (cmd == "set_route") {
        SetRoute b;
        get("start", b.start);
        end(b.end);
        b.kind = canon::string(v.find("kind")) == "shunting" ? RouteKind::shunting : RouteKind::train;
        b.queue_if_waiting = canon::flag(v.find("queue"), true);
        b.auto_working = canon::flag(v.find("auto"));
        get("route", b.route);
        b.source = canon::string(v.find("source"));
        b.compound = canon::flag(v.find("compound"));
        get("chain", b.chain);
        get("from", b.from);
        command.body = b;
    } else if (cmd == "cancel_route") {
        CancelRoute b;
        get("instance", b.instance);
        command.body = b;
    } else if (cmd == "release") {
        ArtificialRelease b;
        get("sections", b.sections);
        command.body = b;
    } else if (cmd == "throw") {
        ThrowSwitch b;
        get("switch", b.sw);
        b.minus = canon::flag(v.find("minus"));
        b.auxiliary = canon::flag(v.find("auxiliary"));
        command.body = b;
    } else if (cmd == "block") {
        Block b;
        get("object", b.object);
        b.on = canon::flag(v.find("on"), true);
        command.body = b;
    } else if (cmd == "invitation") {
        Invitation b;
        get("signal", b.signal);
        end(b.end);
        b.held = canon::flag(v.find("held"));
        command.body = b;
    } else if (cmd == "direction") {
        ChangeDirection b;
        stretch(b.stretch, b.track);
        command.body = b;
    } else if (cmd == "consent") {
        GiveConsent b;
        stretch(b.stretch, b.track);
        b.on = canon::flag(v.find("on"), true);
        command.body = b;
    } else if (cmd == "block_signal") {
        SendBlockSignal b;
        stretch(b.stretch, b.track);
        get("station", b.station);
        get("signal", b.signal);
        command.body = b;
    } else if (cmd == "close_track") {
        CloseTrack b;
        get("section", b.section);
        b.closed = canon::flag(v.find("closed"), true);
        command.body = b;
    } else if (cmd == "auto_working") {
        SetAutoWorking b;
        get("instance", b.instance);
        b.on = canon::flag(v.find("on"), true);
        command.body = b;
    } else if (cmd == "handover") {
        Handover b;
        get("station", b.station);
        b.to_user = static_cast<std::uint32_t>(canon::integer(v.find("to_user")));
        get("to_role", b.to_role);
        command.body = b;
    } else if (cmd == "request_control") {
        RequestControl b;
        get("station", b.station);
        b.on = canon::flag(v.find("on"), true);
        command.body = b;
    } else if (cmd == "accept_control") {
        AcceptControl b;
        get("station", b.station);
        b.accept = canon::flag(v.find("accept"), true);
        command.body = b;
    } else if (cmd == "reopen") {
        Reopen b;
        get("signal", b.signal);
        command.body = b;
    } else if (cmd == "shunt_beyond") {
        ShuntBeyond b;
        get("start", b.start);
        get("entry", b.entry);
        command.body = b;
    } else if (cmd == "consent_beyond") {
        ConsentBeyond b;
        get("instance", b.instance);
        b.on = canon::flag(v.find("on"), true);
        command.body = b;
    } else if (cmd == "hump_light") {
        LightHump b;
        get("signal", b.signal);
        get("aspect", b.aspect);
        command.body = b;
    } else if (cmd == "hump_button") {
        HumpButton b;
        get("signal", b.signal);
        b.pull_up = canon::flag(v.find("pull_up"));
        b.on = canon::flag(v.find("on"), true);
        command.body = b;
    } else if (cmd == "crossing") {
        CloseCrossing b;
        get("road", b.road);
        b.closed = canon::flag(v.find("closed"), true);
        command.body = b;
    } else {
        return trf("an unknown command «%s» (%s)", cmd.c_str(), v.where().c_str());
    }
    return c.error;
}

// --- The world as a whole

namespace {

// Of a WorldCopy and of a world's own inside alike.
template <class Whole> Value whole_value(const Whole& m, const Infrastructure& in) {
    Ctx c{in, {}};
    Value v = canon::object();
    canon::put(v, "settings", settings_value(m.settings));
    canon::put(v, "rng", canon::hex(m.rng));
    canon::put(v, "next_instance", canon::number(static_cast<double>(m.next_instance)));
    canon::put(v, "state", state_value(m.st, in));
    if (!m.confirmations.empty()) {
        // By token: the order they were asked in is not the state's.
        auto sorted = m.confirmations;
        std::sort(sorted.begin(), sorted.end(), [](const Confirmation& a, const Confirmation& b) { return a.token < b.token; });
        Value list = canon::array();
        for (const auto& one : sorted) {
            Value o = canon::object();
            canon::put(o, "token", canon::hex(one.token));
            canon::put(o, "actor", enc(c, one.actor));
            canon::put(o, "body", canon::hex(one.body));
            Value revs = canon::array();
            for (const auto& [object, rev] : one.revs) {
                Value pair = canon::array();
                pair.items.push_back(enc(c, object));
                pair.items.push_back(canon::number(rev));
                revs.items.push_back(std::move(pair));
            }
            canon::put(o, "revs", std::move(revs));
            canon::put(o, "expires", canon::number(static_cast<double>(one.expires)));
            list.items.push_back(std::move(o));
        }
        canon::put(v, "confirmations", std::move(list));
    }
    return v;
}

std::string whole_from(const Value& v, const Infrastructure& in, WorldCopy& m) {
    Ctx c{in, {}};
    if (!v.is_object()) return trf("the world is not an object (%s)", v.where().c_str());
    Settings settings;
    if (const Value* s = v.find("settings")) {
        if (auto error = settings_from(*s, settings); !error.empty()) return error;
    }
    std::uint64_t rng = 0;
    if (!canon::read_hex(v.find("rng"), rng)) return trf("the world has no random state (%s)", v.where().c_str());
    const Value* sv = v.find("state");
    if (!sv) return trf("the world has no state (%s)", v.where().c_str());
    State st;
    if (auto error = state_from(*sv, in, st); !error.empty()) return error;
    std::vector<Confirmation> confirmations;
    if (const Value* list = v.find("confirmations"); list && list->is_array())
        for (const auto& o : list->items) {
            Confirmation one;
            if (!canon::read_hex(o.find("token"), one.token) || !canon::read_hex(o.find("body"), one.body)) {
                c.fail(trf("a confirmation's token is not a number (%s)", o.where().c_str()));
                continue;
            }
            if (const Value* a = o.find("actor")) dec(c, *a, one.actor);
            if (const Value* revs = o.find("revs"); revs && revs->is_array())
                for (const auto& pair : revs->items) {
                    if (!pair.is_array() || pair.items.size() != 2) continue;
                    ObjectRef object;
                    dec(c, pair.items[0], object);
                    one.revs.emplace_back(object, static_cast<std::uint32_t>(pair.items[1].number));
                }
            one.expires = static_cast<Tick>(canon::integer(o.find("expires")));
            confirmations.push_back(std::move(one));
        }
    if (!c.error.empty()) return c.error;
    m.settings = settings;
    m.rng = rng;
    m.next_instance = static_cast<std::uint64_t>(canon::integer(v.find("next_instance"), 1));
    m.st = std::move(st);
    m.confirmations = std::move(confirmations);
    return {};
}

} // namespace

Value World::save() const {
    return whole_value(*impl_, impl_->in);
}

std::string World::load(const Value& v) {
    WorldCopy whole;
    if (auto error = whole_from(v, impl_->in, whole); !error.empty()) return error;
    assign(whole);
    return {};
}

Value world_value(const WorldCopy& copy, const Infrastructure& infra) {
    return whole_value(copy, infra);
}

std::shared_ptr<const WorldCopy> world_from(const Value& value, const Infrastructure& infra, std::string& error) {
    auto whole = std::make_shared<WorldCopy>();
    error = whole_from(value, infra, *whole);
    return error.empty() ? whole : nullptr;
}

std::optional<Aspect> aspect_from(const std::string_view key) {
    const auto it = std::find(aspect_names.begin(), aspect_names.end(), key);
    if (it == aspect_names.end()) return std::nullopt;
    return static_cast<Aspect>(it - aspect_names.begin());
}

// --- A history (include/openrts/signalling/history.hpp)

namespace {

template <class Ar> void fields(Ar& ar, GameSignal& g) {
    ar("aspect", g.aspect);
    ar("next", g.next, GameSignal::no_next);
    ar("mode", g.mode);
    ar("route_set", g.route_set, std::int8_t{-1});
    ar("block_state", g.block_state, std::int8_t{-1});
}

// What a train is, as a line of its own says it: only what is not as it was.
struct HistoryWho {
    std::string number;
    std::uint8_t kind = 0;
    std::int8_t dir = 0;
    bool standing = false;
    bool certain = true;
};
using HistoryPeople = std::map<std::pair<std::uint64_t, std::uint16_t>, HistoryWho>;

Value numbers_value(const std::vector<std::uint32_t>& list) {
    Value v = canon::array();
    for (const auto n : list) v.items.push_back(canon::number(n));
    return v;
}
std::vector<std::uint32_t> numbers_from(const Value* v) {
    std::vector<std::uint32_t> list;
    if (v && v->is_array())
        for (const auto& item : v->items) list.push_back(item.is_number() ? whole<std::uint32_t>(item.number) : 0u);
    return list;
}
Value covers_value(const std::vector<HistoryTrain::Cover>& covers) {
    Value v = canon::array();
    for (const auto& c : covers)
        for (const double n : {static_cast<double>(c.at), static_cast<double>(c.low_mm), static_cast<double>(c.high_mm)}) v.items.push_back(canon::number(n));
    return v;
}
std::vector<HistoryTrain::Cover> covers_from(const Value* v) {
    std::vector<HistoryTrain::Cover> covers;
    if (!v || !v->is_array()) return covers;
    const auto at = [&](const std::size_t i) { return v->items[i].is_number() ? v->items[i].number : 0.0; };
    for (std::size_t i = 0; i + 2 < v->items.size(); i += 3)
        covers.push_back({whole<std::uint16_t>(at(i)), whole<std::int32_t>(at(i + 1)), whole<std::int32_t>(at(i + 2))});
    return covers;
}

Value train_value(const HistoryTrain& t, HistoryPeople& people) {
    Value v = canon::object();
    canon::put(v, "train", canon::number(static_cast<double>(t.train)));
    if (t.part != 0) canon::put(v, "part", canon::number(t.part));
    const std::pair key{static_cast<std::uint64_t>(t.train), t.part};
    if (t.gone) {
        canon::put(v, "gone", canon::boolean(true));
        people.erase(key);
        return v;
    }
    auto& was = people[key];
    if (t.cut_head != 0) canon::put(v, "cut_head", canon::number(t.cut_head));
    if (!t.head.empty()) canon::put(v, "head", numbers_value(t.head));
    if (t.cut_tail != 0) canon::put(v, "cut_tail", canon::number(t.cut_tail));
    if (!t.tail.empty()) canon::put(v, "tail", numbers_value(t.tail));
    if (!t.covers.empty()) canon::put(v, "covers", covers_value(t.covers));
    if (t.number != was.number) canon::put(v, "number", canon::text(t.number));
    if (t.kind != was.kind) canon::put(v, "kind", canon::number(t.kind));
    if (t.dir != was.dir) canon::put(v, "dir", canon::number(t.dir));
    if (t.standing != was.standing) canon::put(v, "standing", canon::boolean(t.standing));
    if (t.certain != was.certain) canon::put(v, "certain", canon::boolean(t.certain));
    was = {t.number, t.kind, t.dir, t.standing, t.certain};
    return v;
}
HistoryTrain train_from(const Value& v, HistoryPeople& people) {
    HistoryTrain t;
    t.train = static_cast<TrainId>(canon::integer(v.find("train")));
    t.part = static_cast<std::uint16_t>(canon::integer(v.find("part")));
    const std::pair key{static_cast<std::uint64_t>(t.train), t.part};
    if (canon::flag(v.find("gone"))) {
        t.gone = true;
        people.erase(key);
        return t;
    }
    auto& was = people[key];
    t.cut_head = static_cast<std::uint16_t>(canon::integer(v.find("cut_head")));
    t.head = numbers_from(v.find("head"));
    t.cut_tail = static_cast<std::uint16_t>(canon::integer(v.find("cut_tail")));
    t.tail = numbers_from(v.find("tail"));
    t.covers = covers_from(v.find("covers"));
    t.number = canon::string(v.find("number"), was.number);
    t.kind = static_cast<std::uint8_t>(canon::integer(v.find("kind"), was.kind));
    t.dir = static_cast<std::int8_t>(canon::integer(v.find("dir"), was.dir));
    t.standing = canon::flag(v.find("standing"), was.standing);
    t.certain = canon::flag(v.find("certain"), was.certain);
    was = {t.number, t.kind, t.dir, t.standing, t.certain};
    return t;
}

void put_faults(Ctx& c, Value& v, const HistoryFaults& f) {
    if (!f.no_control.empty()) canon::put(v, "no_control", enc(c, f.no_control));
    if (!f.run_through.empty()) canon::put(v, "run_through", enc(c, f.run_through));
    if (!f.lamps.empty()) {
        Value lamps = canon::object();
        for (const auto& [signal, fault] : f.lamps) canon::put(lamps, c.in.at(signal).key, enc(c, fault));
        canon::put(v, "lamps", std::move(lamps));
    }
    if (f.seen.empty()) return;
    Value seen = canon::object();
    for (const auto& [signal, what] : f.seen) canon::put(seen, c.in.at(signal).key, enc(c, what));
    canon::put(v, "seen", std::move(seen));
}
HistoryFaults faults_from(Ctx& c, const Value& v) {
    HistoryFaults f;
    if (const Value* m = v.find("no_control")) dec(c, *m, f.no_control);
    if (const Value* m = v.find("run_through")) dec(c, *m, f.run_through);
    if (const Value* m = v.find("lamps"); m && m->is_object())
        for (const auto& [key, fault] : m->members) {
            const auto signal = c.in.signal(key);
            if (signal == SignalId::none) {
                c.fail(trf("«%s» is not on this line (%s)", key.c_str(), fault.where().c_str()));
                continue;
            }
            dec(c, fault, f.lamps.emplace_back(signal, LampFault::none).second);
        }
    if (const Value* m = v.find("seen"); m && m->is_object())
        for (const auto& [key, what] : m->members) {
            const auto signal = c.in.signal(key);
            if (signal == SignalId::none) {
                c.fail(trf("«%s» is not on this line (%s)", key.c_str(), what.where().c_str()));
                continue;
            }
            dec(c, what, f.seen.emplace_back(signal, Seen::closed).second);
        }
    return f;
}

constexpr Names<6> setting_names{"rules", "dnc", "control", "compound", "points", "hump"};

void put_setting(Ctx& c, Value& v, const WorldSetting& s) {
    using K = WorldSetting::Kind;
    canon::put(v, "set", canon::text(std::string(setting_names[static_cast<std::size_t>(s.kind)])));
    if (s.station != StationId::none) canon::put(v, "station", enc(c, s.station));
    if (s.kind == K::points) canon::put(v, "switch", enc(c, s.sw));
    if (s.kind == K::control) {
        canon::put(v, "control", enc(c, s.control));
        canon::put(v, "user", canon::number(s.user));
    } else if (s.kind == K::hump) {
        canon::put(v, "user", canon::number(s.user));
    } else {
        canon::put(v, "on", canon::boolean(s.on));
    }
}
WorldSetting setting_from(Ctx& c, const Value& v) {
    WorldSetting s;
    const auto name = canon::string(v.find("set"));
    const auto it = std::find(setting_names.begin(), setting_names.end(), name);
    if (it == setting_names.end()) c.fail(trf("an unknown word «%s» (%s)", name.c_str(), v.where().c_str()));
    else s.kind = static_cast<WorldSetting::Kind>(it - setting_names.begin());
    if (const Value* m = v.find("station")) dec(c, *m, s.station);
    if (const Value* m = v.find("switch")) dec(c, *m, s.sw);
    if (const Value* m = v.find("control")) dec(c, *m, s.control);
    s.user = static_cast<std::uint32_t>(canon::integer(v.find("user")));
    s.on = canon::flag(v.find("on"));
    using K = WorldSetting::Kind;
    if ((s.kind == K::dnc || s.kind == K::control || s.kind == K::compound || s.kind == K::hump) && s.station == StationId::none)
        c.fail(trf("a setting names no station (%s)", v.where().c_str()));
    return s;
}

void put_lights(Ctx& c, Value& v, const HistoryLights& l) {
    canon::put(v, "signal", enc(c, l.signal));
    canon::put(v, "lights", canon::text(lights_key(l.game.lights)));
    Out o{c};
    fields(o, const_cast<GameSignal&>(l.game));
    for (auto& member : o.v.members) v.members.push_back(std::move(member));
}
HistoryLights lights_from_value(Ctx& c, const Value& v) {
    HistoryLights l;
    if (const Value* m = v.find("signal")) dec(c, *m, l.signal);
    In in{c, v};
    fields(in, l.game);
    l.game.lights = lights_from(canon::string(v.find("lights")));
    return l;
}
void put_case(Ctx& c, Value& v, const HistoryCase& one) {
    canon::put(v, one.over ? "case_end" : "case", canon::number(one.number));
    canon::put(v, "signal", enc(c, one.signal));
    if (one.over) return;
    canon::put(v, "difference", canon::text(key_of(one.difference)));
    canon::put(v, "cause", canon::text(one.cause));
    canon::put(v, "game", canon::text(lights_key(one.game)));
    canon::put(v, "native", enc(c, one.native));
    if (one.by_code) canon::put(v, "by_code", canon::boolean(true));
}
HistoryCase case_from(Ctx& c, const Value& v) {
    HistoryCase one;
    one.over = v.find("case_end") != nullptr;
    one.number = static_cast<std::uint32_t>(canon::integer(v.find(one.over ? "case_end" : "case")));
    if (const Value* m = v.find("signal")) dec(c, *m, one.signal);
    if (one.over) return one;
    one.difference = difference_from(canon::string(v.find("difference")));
    one.cause = canon::string(v.find("cause"));
    one.game = lights_from(canon::string(v.find("game")));
    if (const Value* m = v.find("native")) dec(c, *m, one.native);
    one.by_code = canon::flag(v.find("by_code"));
    return one;
}

} // namespace

Value history_value(const HistoryRecord& r) {
    const auto& in = *r.infra;
    Ctx c{in, {}};
    Value v = canon::object();
    canon::put(v, "rules", canon::number(r.rules));
    canon::put(v, "infra", canon::text(in.hash));
    if (r.cut_short) canon::put(v, "cut_short", canon::boolean(true));
    HistoryPeople people;
    Value base = canon::object();
    canon::put(base, "tick", canon::number(static_cast<double>(r.base.tick())));
    canon::put(base, "start_s", canon::number(static_cast<double>(r.base.start_s)));
    canon::put(base, "world", world_value(*r.base.world, in));
    Value trains = canon::array();
    for (const auto& t : r.base.field.trains) {
        // A train that comes, all of it.
        HistoryTrain whole_one{.train = t.extent.train, .part = t.part, .head = t.extent.edges, .number = t.extent.number, .kind = t.extent.kind,
                               .dir = t.extent.dir, .standing = t.extent.standing, .certain = t.extent.certain};
        for (std::size_t i = 0; i < t.extent.covers.size(); ++i) {
            const auto& cover = t.extent.covers[i];
            if (cover[0] == 0 && t.extent.edges[i] < in.edges.size() && cover[1] == in.edges[t.extent.edges[i]].length_mm) continue;
            whole_one.covers.push_back({static_cast<std::uint16_t>(i), cover[0], cover[1]});
        }
        trains.items.push_back(train_value(whole_one, people));
    }
    canon::put(base, "trains", std::move(trains));
    Value faults = canon::object();
    put_faults(c, faults, r.base.field.faults);
    if (!faults.members.empty()) canon::put(base, "faults", std::move(faults));
    Value lights = canon::array();
    for (const auto& l : r.base.lights) {
        Value one = canon::object();
        put_lights(c, one, l);
        lights.items.push_back(std::move(one));
    }
    canon::put(base, "lights", std::move(lights));
    if (!r.base.cases.empty()) {
        Value cases = canon::array();
        for (const auto& one : r.base.cases) {
            Value o = canon::object();
            put_case(c, o, one);
            cases.items.push_back(std::move(o));
        }
        canon::put(base, "cases", std::move(cases));
    }
    canon::put(v, "base", std::move(base));
    Value inputs = canon::array();
    for (const auto& input : r.inputs) {
        Value one = canon::object();
        canon::put(one, "tick", canon::number(static_cast<double>(input.tick)));
        Value what;
        if (const auto* command = std::get_if<Command>(&input.what)) {
            canon::put(one, "id", canon::number(static_cast<double>(command->id)));
            what = command_value(*command, in);
        } else if (const auto* t = std::get_if<HistoryTrain>(&input.what)) {
            what = train_value(*t, people);
        } else if (const auto* f = std::get_if<HistoryFaults>(&input.what)) {
            what = canon::object();
            canon::put(what, "faults", canon::boolean(true));
            put_faults(c, what, *f);
        } else if (const auto* p = std::get_if<HistoryThrown>(&input.what)) {
            what = canon::object();
            Value plus = canon::array(), minus = canon::array();
            for (const auto& [sw, to_minus] : p->points) (to_minus ? minus : plus).items.push_back(enc(c, sw));
            canon::put(what, "thrown_plus", std::move(plus));
            canon::put(what, "thrown_minus", std::move(minus));
        } else {
            what = canon::object();
            put_setting(c, what, std::get<WorldSetting>(input.what));
        }
        for (auto& member : what.members) one.members.push_back(std::move(member));
        inputs.items.push_back(std::move(one));
    }
    canon::put(v, "inputs", std::move(inputs));
    Value seen = canon::array();
    for (const auto& s : r.seen) {
        Value one = canon::object();
        canon::put(one, "tick", canon::number(static_cast<double>(s.tick)));
        if (const auto* l = std::get_if<HistoryLights>(&s.what)) put_lights(c, one, *l);
        else if (const auto* k = std::get_if<HistoryCase>(&s.what)) put_case(c, one, *k);
        else canon::put(one, "clock", canon::number(static_cast<double>(std::get<HistoryClock>(s.what).start_s)));
        seen.items.push_back(std::move(one));
    }
    canon::put(v, "seen", std::move(seen));
    Value end = canon::object();
    canon::put(end, "tick", canon::number(static_cast<double>(r.end)));
    if (r.end_world) canon::put(end, "world", world_value(*r.end_world, in));
    canon::put(v, "end", std::move(end));
    return v;
}

std::string history_from(const Value& v, std::shared_ptr<const Infrastructure> infra, HistoryRecord& out) {
    const auto& in = *infra;
    Ctx c{in, {}};
    if (!v.is_object()) return trf("the history is not an object (%s)", v.where().c_str());
    HistoryRecord r;
    r.rules = static_cast<int>(canon::integer(v.find("rules")));
    if (const auto hash = canon::string(v.find("infra")); hash != in.hash)
        return trf("the history is of another line (its track differs: %s, here %s)", hash.c_str(), in.hash.c_str());
    r.cut_short = canon::flag(v.find("cut_short"));
    const Value* base = v.find("base");
    const Value* world = base ? base->find("world") : nullptr;
    const Value* end = v.find("end");
    if (!world || !end) return trf("the history has no beginning or no end (%s)", v.where().c_str());
    std::string error;
    r.base.world = world_from(*world, in, error);
    if (!error.empty()) return error;
    r.base.start_s = canon::integer(base->find("start_s"));
    HistoryPeople people;
    if (const Value* trains = base->find("trains"); trains && trains->is_array())
        for (const auto& one : trains->items) {
            const auto t = train_from(one, people);
            HistoryField::Train train{t.part, {}};
            auto& e = train.extent;
            e.train = t.train;
            e.number = t.number;
            e.kind = t.kind;
            e.dir = t.dir;
            e.standing = t.standing;
            e.certain = t.certain;
            e.edges = t.head;
            if (!t.covers.empty()) {
                for (const auto edge : e.edges) e.covers.push_back({0, edge < in.edges.size() ? in.edges[edge].length_mm : 0});
                for (const auto& cover : t.covers)
                    if (cover.at < e.covers.size()) e.covers[cover.at] = {cover.low_mm, cover.high_mm};
            }
            r.base.field.trains.push_back(std::move(train));
        }
    if (const Value* faults = base->find("faults")) r.base.field.faults = faults_from(c, *faults);
    if (const Value* lights = base->find("lights"); lights && lights->is_array())
        for (const auto& one : lights->items) r.base.lights.push_back(lights_from_value(c, one));
    if (const Value* cases = base->find("cases"); cases && cases->is_array())
        for (const auto& one : cases->items) r.base.cases.push_back(case_from(c, one));
    if (const Value* inputs = v.find("inputs"); inputs && inputs->is_array())
        for (const auto& one : inputs->items) {
            HistoryInput input;
            input.tick = static_cast<Tick>(canon::integer(one.find("tick")));
            if (one.find("cmd")) {
                Command command;
                if (auto wrong = command_from(one, in, command); !wrong.empty()) return wrong;
                command.id = static_cast<std::uint64_t>(canon::integer(one.find("id")));
                input.what = std::move(command);
            } else if (one.find("train")) {
                input.what = train_from(one, people);
            } else if (one.find("faults")) {
                input.what = faults_from(c, one);
            } else if (one.find("thrown_plus")) {
                HistoryThrown thrown;
                std::vector<SwitchId> list;
                for (const bool minus : {false, true}) {
                    if (const Value* m = one.find(minus ? "thrown_minus" : "thrown_plus")) dec(c, *m, list);
                    for (const auto sw : list) thrown.points.emplace_back(sw, minus);
                    list.clear();
                }
                input.what = std::move(thrown);
            } else if (one.find("set")) {
                input.what = setting_from(c, one);
            } else {
                return trf("a line of the history is not known (%s)", one.where().c_str());
            }
            r.inputs.push_back(std::move(input));
        }
    if (const Value* seen = v.find("seen"); seen && seen->is_array())
        for (const auto& one : seen->items) {
            HistorySeen s;
            s.tick = static_cast<Tick>(canon::integer(one.find("tick")));
            if (one.find("lights")) s.what = lights_from_value(c, one);
            else if (one.find("case") || one.find("case_end")) s.what = case_from(c, one);
            else if (const Value* clock = one.find("clock")) s.what = HistoryClock{canon::integer(clock)};
            else continue; // of a newer program: only seen, the state does not depend on it
            r.seen.push_back(std::move(s));
        }
    if (!c.error.empty()) return c.error;
    r.end = static_cast<Tick>(canon::integer(end->find("tick")));
    if (const Value* m = end->find("world")) {
        r.end_world = world_from(*m, in, error);
        if (!error.empty()) return error;
    }
    if (r.end < r.base.tick()) return trf("the history has no beginning or no end (%s)", v.where().c_str());
    const auto by_tick = [](const auto& a, const auto& b) { return a.tick < b.tick; };
    std::stable_sort(r.inputs.begin(), r.inputs.end(), by_tick);
    std::stable_sort(r.seen.begin(), r.seen.end(), by_tick);
    r.infra = std::move(infra);
    out = std::move(r);
    return {};
}

// --- The session on a wire (include/openrts/signalling/wire.hpp)

namespace {

template <class Ar> void fields(Ar& ar, JournalEntry& e) {
    ar("tick", e.tick);
    ar("kind", e.kind);
    ar("station", e.station);
    ar("role", e.role, Role::server);
    ar("user", e.user);
    ar("text", e.text);
}
template <class Ar> void fields(Ar& ar, GraphEvent& e) {
    ar("kind", e.kind, GraphEvent::Kind::passed);
    ar("tick", e.tick);
    ar("train", e.train);
    ar("number", e.number);
    ar("train_kind", e.train_kind);
    ar("dir", e.dir);
    ar("station", e.station);
    ar("track", e.track);
    ar("at_mm", e.at_mm);
}
template <class Ar> void fields(Ar& ar, GraphMark& m) {
    ar("id", m.id);
    ar("kind", m.kind, GraphMark::Kind::text);
    ar("tick", m.tick);
    ar("until", m.until);
    ar("train", m.train);
    ar("number", m.number);
    ar("station", m.station);
    ar("track", m.track);
    ar("at_mm", m.at_mm);
    ar("text", m.text);
    ar("seconds", m.seconds);
    ar("norm", m.norm);
    ar("from", m.from);
    ar("author", m.author);
    ar("written", m.written);
    ar("removed", m.removed);
    ar("where", m.where);
    ar("tracks", m.tracks);
    ar("planned", m.planned);
    ar("to_mm", m.to_mm);
    ar("speed_kmh", m.speed_kmh);
    ar("event", m.event, GraphEvent::Kind::passed);
}
template <class Ar> void fields(Ar& ar, VoiceParty& p) {
    ar("station", p.station);
    ar("user", p.user);
    ar("name", p.name);
    ar("bot", p.bot);
}
template <class Ar> void fields(Ar& ar, VoiceChannel& ch) {
    ar("exists", ch.exists);
    ar("dnc", ch.dnc);
    ar("members", ch.members);
    ar("joined", ch.joined);
    ar("ringing", ch.ringing);
    ar("incoming", ch.incoming);
    ar("circular", ch.circular);
    ar("speaking", ch.speaking);
}
template <class Ar> void fields(Ar& ar, VoiceNeighbour& n) {
    ar("station", n.station);
    ar("who", n.who);
    ar("call", n.call);
    ar("incoming", n.incoming);
    ar("speaking", n.speaking);
}
template <class Ar> void fields(Ar& ar, VoiceState& s) {
    ar("available", s.available);
    ar("channel", s.channel);
    ar("neighbours", s.neighbours);
}
template <class Ar> void fields(Ar& ar, VoiceNote& n) {
    ar("tick", n.tick);
    ar("who", n.who);
    ar("text", n.text);
    ar("lasted", n.lasted);
}
template <class Ar> void fields(Ar& ar, VoiceAction& a) {
    ar("kind", a.kind, VoiceAction::Kind::talk);
    ar("station", a.station);
    ar("on", a.on, true);
}
template <class Ar> void fields(Ar& ar, Digest& d) {
    ar("seq", d.seq);
    ar("hash", d.hash);
}
template <class Ar> void fields(Ar& ar, Clock& k) {
    ar("tick", k.tick);
    ar("speed", k.speed, 1);
    ar("paused", k.paused);
    ar("start_s", k.start_s, std::int64_t{-1});
}
template <class Ar> void fields(Ar& ar, wire::Person& p) {
    ar("user", p.user);
    ar("name", p.name);
    ar("seated", p.seated);
    ar("role", p.role);
    ar("station", p.station);
    ar("sections", p.sections);
}

Value parse_object(Ctx& c, const std::string_view text, const char* what) {
    auto parsed = core::json5::parse(text);
    if (!parsed.ok() || !parsed.value->is_object()) {
        c.fail(trf("a «%s» message does not read (%s)", what, parsed.ok() ? ui::tr("not an object") : parsed.error.c_str()));
        return canon::object();
    }
    return std::move(*parsed.value);
}

// The changed objects of one kind, each whole, by key.
template <class Id, class S, class KeyOf> void put_pairs(Ctx& c, Value& root, const char* name, const std::vector<std::pair<Id, S>>& list, KeyOf key_of) {
    if (list.empty()) return;
    Value m = canon::object();
    for (const auto& [id, state] : list) canon::put(m, key_of(id), enc(c, state));
    canon::put(root, name, std::move(m));
}

template <class Id, class S, class Find> void read_pairs(Ctx& c, const Value& root, const char* name, std::vector<std::pair<Id, S>>& list, Find find) {
    const Value* m = root.find(name);
    if (!m || !m->is_object()) return;
    for (const auto& [key, value] : m->members) {
        const Id id = find(key);
        if (id == Id::none) {
            c.fail(trf("«%s» is not on this line (%s)", key.c_str(), value.where().c_str()));
            continue;
        }
        S state{};
        dec(c, value, state);
        list.emplace_back(id, std::move(state));
    }
}

Value changes_value(Ctx& c, const Changes& ch) {
    const auto& in = c.in;
    Value v = canon::object();
    canon::put(v, "epoch", canon::hex(ch.epoch));
    canon::put(v, "prev", canon::number(static_cast<double>(ch.prev)));
    canon::put(v, "seq", canon::number(static_cast<double>(ch.seq)));
    put_pairs(c, v, "sections", ch.sections, [&](SectionId id) -> const std::string& { return in.at(id).key; });
    put_pairs(c, v, "switches", ch.switches, [&](SwitchId id) -> const std::string& { return in.at(id).key; });
    put_pairs(c, v, "signals", ch.signals, [&](SignalId id) -> const std::string& { return in.at(id).key; });
    put_pairs(c, v, "stations", ch.stations, [&](StationId id) -> const std::string& { return in.at(id).name; });
    put_pairs(c, v, "road_crossings", ch.road_crossings, [](RoadId id) { return std::to_string(ix(id)); });
    if (!ch.humps.empty()) {
        Value m = canon::object();
        for (const auto& [place, state] : ch.humps) canon::put(m, std::to_string(place), enc(c, state));
        canon::put(v, "humps", std::move(m));
    }
    if (!ch.stretches.empty()) {
        Value m = canon::object();
        for (const auto& [id, state] : ch.stretches) canon::put(m, stretch_key(in, id.first, id.second), enc(c, state));
        canon::put(v, "stretches", std::move(m));
    }
    if (!ch.routes.empty()) canon::put(v, "routes", enc(c, ch.routes));
    if (!ch.ended.empty()) canon::put(v, "ended", enc(c, ch.ended));
    if (ch.trains) canon::put(v, "trains", enc(c, *ch.trains));
    if (ch.responsible) {
        Value counters = canon::array();
        for (const auto& [key, count] : *ch.responsible) {
            Value one = canon::array();
            one.items.push_back(canon::text(in.stations[key.first].name));
            one.items.push_back(canon::number(key.second));
            one.items.push_back(canon::number(count));
            counters.items.push_back(std::move(one));
        }
        canon::put(v, "responsible", std::move(counters));
    }
    if (ch.professional) canon::put(v, "professional", canon::boolean(*ch.professional));
    return v;
}

void changes_from(Ctx& c, const Value& v, Changes& ch) {
    const auto& in = c.in;
    if (!canon::read_hex(v.find("epoch"), ch.epoch)) c.fail(trf("the changes have no epoch (%s)", v.where().c_str()));
    ch.prev = static_cast<Tick>(canon::integer(v.find("prev")));
    ch.seq = static_cast<Tick>(canon::integer(v.find("seq")));
    read_pairs(c, v, "sections", ch.sections, [&](const std::string& k) { return in.section(k); });
    read_pairs(c, v, "switches", ch.switches, [&](const std::string& k) { return in.sw(k); });
    read_pairs(c, v, "signals", ch.signals, [&](const std::string& k) { return in.signal(k); });
    read_pairs(c, v, "stations", ch.stations, [&](const std::string& k) { return in.station(k); });
    read_pairs(c, v, "road_crossings", ch.road_crossings, [&](const std::string& k) { return road_of(k, in); });
    if (const Value* m = v.find("humps"); m && m->is_object())
        for (const auto& [key, value] : m->members) {
            const auto place = hump_place(key, in);
            if (place >= in.humps.size()) {
                c.fail(trf("«%s» is not on this line (%s)", key.c_str(), value.where().c_str()));
                continue;
            }
            HumpState state{};
            dec(c, value, state);
            ch.humps.emplace_back(static_cast<std::uint16_t>(place), state);
        }
    if (const Value* m = v.find("stretches"); m && m->is_object())
        for (const auto& [key, value] : m->members) {
            StretchId id = StretchId::none;
            std::uint8_t track = 0;
            if (!stretch_from(c, key, id, track)) continue;
            StretchTrackState state{};
            dec(c, value, state);
            ch.stretches.emplace_back(std::pair{id, track}, state);
        }
    if (const Value* m = v.find("routes")) dec(c, *m, ch.routes);
    if (const Value* m = v.find("ended")) dec(c, *m, ch.ended);
    for (const auto& r : ch.routes)
        if (!fits(in, r))
            c.fail(trf("a route of the state does not fit this line (%s)", v.where().c_str()));
    if (const Value* m = v.find("trains")) {
        ch.trains.emplace();
        dec(c, *m, *ch.trains);
    }
    if (const Value* m = v.find("responsible"); m && m->is_array()) {
        ch.responsible.emplace();
        for (const auto& one : m->items) {
            if (!one.is_array() || one.items.size() != 3) continue;
            const auto station = in.station(one.items[0].string);
            if (station == StationId::none) {
                c.fail(trf("«%s» is not on this line (%s)", one.items[0].string.c_str(), one.where().c_str()));
                continue;
            }
            (*ch.responsible)[{static_cast<std::uint16_t>(station), static_cast<std::uint8_t>(one.items[1].number)}] =
                static_cast<std::uint32_t>(one.items[2].number);
        }
    }
    if (const Value* m = v.find("professional"); m && m->is_boolean()) ch.professional = m->boolean;
}

Value reply_value(Ctx& c, const Reply& r) {
    Value v = canon::object();
    canon::put(v, "command", canon::number(static_cast<double>(r.command)));
    canon::put(v, "actor", enc(c, r.actor));
    canon::put(v, "outcome", enc(c, r.outcome));
    if (!r.reasons.empty()) canon::put(v, "reasons", enc(c, r.reasons));
    if (r.confirm_token != 0) canon::put(v, "confirm_token", canon::hex(r.confirm_token));
    if (r.instance != RouteInstanceId::none) canon::put(v, "instance", enc(c, r.instance));
    return v;
}

void reply_from(Ctx& c, const Value& v, Reply& r) {
    r.command = static_cast<std::uint64_t>(canon::integer(v.find("command")));
    if (const Value* m = v.find("actor")) dec(c, *m, r.actor);
    if (const Value* m = v.find("outcome")) dec(c, *m, r.outcome);
    if (const Value* m = v.find("reasons")) dec(c, *m, r.reasons);
    if (const Value* m = v.find("confirm_token")) (void)canon::read_hex(m, r.confirm_token);
    if (const Value* m = v.find("instance")) dec(c, *m, r.instance);
}

Value document_value(Ctx& c, const Document& d) {
    Value v = canon::object();
    canon::put(v, "id", canon::number(static_cast<double>(d.id)));
    canon::put(v, "form", canon::text(d.form));
    canon::put(v, "title", canon::text(d.title));
    Value list = canon::array();
    for (const auto& [name, data] : d.fields) {
        Value one = canon::array();
        one.items.push_back(canon::text(name));
        one.items.push_back(canon::text(data));
        list.items.push_back(std::move(one));
    }
    canon::put(v, "fields", std::move(list));
    canon::put(v, "text", canon::text(d.text));
    canon::put(v, "train", enc(c, d.train));
    canon::put(v, "train_number", canon::text(d.train_number));
    canon::put(v, "status", enc(c, d.status));
    canon::put(v, "sent_at", canon::number(static_cast<double>(d.sent_at)));
    canon::put(v, "delivered_at", canon::number(static_cast<double>(d.delivered_at)));
    canon::put(v, "confirmed_at", canon::number(static_cast<double>(d.confirmed_at)));
    canon::put(v, "from", enc(c, d.from));
    return v;
}

void document_from(Ctx& c, const Value& v, Document& d) {
    d.id = static_cast<std::uint64_t>(canon::integer(v.find("id")));
    d.form = canon::string(v.find("form"));
    d.title = canon::string(v.find("title"));
    if (const Value* list = v.find("fields"); list && list->is_array())
        for (const auto& one : list->items)
            if (one.is_array() && one.items.size() == 2) d.fields.emplace_back(canon::string(&one.items[0]), canon::string(&one.items[1]));
    d.text = canon::string(v.find("text"));
    if (const Value* m = v.find("train")) dec(c, *m, d.train);
    d.train_number = canon::string(v.find("train_number"));
    if (const Value* m = v.find("status")) dec(c, *m, d.status);
    d.sent_at = static_cast<Tick>(canon::integer(v.find("sent_at")));
    d.delivered_at = static_cast<Tick>(canon::integer(v.find("delivered_at")));
    d.confirmed_at = static_cast<Tick>(canon::integer(v.find("confirmed_at")));
    if (const Value* m = v.find("from")) dec(c, *m, d.from);
}

void put_names(Value& v, const char* key, const std::vector<std::string>& names) {
    if (names.empty()) return;
    Value list = canon::array();
    for (const auto& name : names) list.items.push_back(canon::text(name));
    canon::put(v, key, std::move(list));
}

void read_names(const Value& v, const char* key, std::vector<std::string>& names) {
    names.clear();
    if (const Value* list = v.find(key); list && list->is_array())
        for (const auto& name : list->items)
            if (name.is_string()) names.push_back(name.string);
}

} // namespace

namespace wire {

std::string_view type_name(const std::uint32_t type) noexcept {
    constexpr std::array<std::string_view, 32> names{
        "sig_line", "sig_people", "sig_seated", "sig_snapshot", "sig_changes", "sig_digest", "sig_reply", "sig_journal", "sig_clock",
        "sig_preview", "sig_graph", "sig_voice", "sig_voice_note", "sig_document", "sig_trainer", "sig_saved", "sig_join", "sig_seat",
        "sig_command", "sig_preview_ask", "sig_resync", "sig_voice_action", "sig_send_document", "sig_act", "sig_set_clock", "sig_save",
        "sig_trains", "sig_train_number", "sig_mark", "sig_mark_ask", "sig_destinations", "sig_papers"};
    if (type < first_type || type - first_type >= names.size()) return "sig_unknown";
    return names[type - first_type];
}

bool encode(const Message& message, const Infrastructure& infra, Type& type, std::string& text) {
    Ctx c{infra, {}};
    Value v = canon::object();
    struct Visitor {
        Ctx& c;
        Value& v;
        Type& type;
        bool operator()(const Snapshot& m) const {
            type = Type::snapshot;
            canon::put(v, "state", state_value(m.state, c.in));
            return true;
        }
        bool operator()(const Changes& m) const {
            type = Type::changes;
            v = changes_value(c, m);
            return true;
        }
        bool operator()(const Digest& m) const {
            type = Type::digest;
            v = enc(c, m);
            return true;
        }
        bool operator()(const Reply& m) const {
            type = Type::reply;
            v = reply_value(c, m);
            return true;
        }
        bool operator()(const JournalEntry& m) const {
            type = Type::journal;
            v = enc(c, m);
            return true;
        }
        bool operator()(const Clock& m) const {
            type = Type::clock;
            v = enc(c, m);
            return true;
        }
        bool operator()(const Link&) const { return false; }
        bool operator()(const PreviewAnswer& m) const {
            type = Type::preview;
            canon::put(v, "id", canon::number(static_cast<double>(m.id)));
            canon::put(v, "route", enc(c, m.route));
            if (!m.reasons.empty()) canon::put(v, "reasons", enc(c, m.reasons));
            if (!m.chain.empty()) canon::put(v, "chain", enc(c, m.chain));
            return true;
        }
        bool operator()(const GraphEvent& m) const {
            type = Type::graph;
            v = enc(c, m);
            return true;
        }
        bool operator()(const VoiceState& m) const {
            type = Type::voice;
            v = enc(c, m);
            return true;
        }
        bool operator()(const VoiceNote& m) const {
            type = Type::voice_note;
            v = enc(c, m);
            return true;
        }
        bool operator()(const Document& m) const {
            type = Type::document;
            v = document_value(c, m);
            return true;
        }
        bool operator()(const GraphMark& m) const {
            type = Type::mark;
            v = enc(c, m);
            return true;
        }
    };
    if (!std::visit(Visitor{c, v, type}, message)) return false;
    text = core::json5::write(v);
    return true;
}

std::string decode(const Type type, const std::string_view text, const Infrastructure& infra, Message& out) {
    Ctx c{infra, {}};
    const std::string name(type_name(static_cast<std::uint32_t>(type)));
    const Value v = parse_object(c, text, name.c_str());
    if (!c.error.empty()) return c.error;
    switch (type) {
    case Type::snapshot: {
        Snapshot m;
        const Value* state = v.find("state");
        if (!state) return trf("a «%s» message does not read (%s)", name.c_str(), ui::tr("no state"));
        if (auto error = state_from(*state, infra, m.state); !error.empty()) return error;
        out = std::move(m);
        break;
    }
    case Type::changes: {
        Changes m;
        changes_from(c, v, m);
        out = std::move(m);
        break;
    }
    case Type::digest: {
        Digest m;
        dec(c, v, m);
        out = std::move(m);
        break;
    }
    case Type::reply: {
        Reply m;
        reply_from(c, v, m);
        out = std::move(m);
        break;
    }
    case Type::journal: {
        JournalEntry m;
        dec(c, v, m);
        out = std::move(m);
        break;
    }
    case Type::clock: {
        Clock m;
        dec(c, v, m);
        out = m;
        break;
    }
    case Type::preview: {
        PreviewAnswer m;
        m.id = static_cast<std::uint64_t>(canon::integer(v.find("id")));
        if (const Value* r = v.find("route")) dec(c, *r, m.route);
        if (const Value* r = v.find("reasons")) dec(c, *r, m.reasons);
        if (const Value* r = v.find("chain")) dec(c, *r, m.chain);
        out = std::move(m);
        break;
    }
    case Type::graph: {
        GraphEvent m;
        dec(c, v, m);
        out = std::move(m);
        break;
    }
    case Type::voice: {
        VoiceState m;
        dec(c, v, m);
        out = std::move(m);
        break;
    }
    case Type::voice_note: {
        VoiceNote m;
        dec(c, v, m);
        out = std::move(m);
        break;
    }
    case Type::document: {
        Document m;
        document_from(c, v, m);
        out = std::move(m);
        break;
    }
    case Type::mark: {
        GraphMark m;
        dec(c, v, m);
        out = std::move(m);
        break;
    }
    default: return trf("a «%s» message is not a session's", name.c_str());
    }
    return c.error;
}

void encode(const Ask& ask, const Infrastructure& infra, Type& type, std::string& text) {
    Ctx c{infra, {}};
    Value v = canon::object();
    struct Visitor {
        Ctx& c;
        Value& v;
        Type& type;
        void operator()(const CommandAsk& a) const {
            type = Type::command;
            Command command;
            command.body = a.body;
            command.reason = a.reason;
            command.confirm = a.confirm;
            v = command_value(command, c.in);
            canon::put(v, "ask", canon::number(static_cast<double>(a.id)));
            if (a.seen != 0) canon::put(v, "seen", canon::number(static_cast<double>(a.seen)));
        }
        void operator()(const PreviewAsk& a) const {
            type = Type::preview_ask;
            Command command;
            command.body = a.route;
            v = command_value(command, c.in);
            canon::put(v, "ask", canon::number(static_cast<double>(a.id)));
        }
        void operator()(const Resync&) const { type = Type::resync; }
        void operator()(const VoiceAction& a) const {
            type = Type::voice_action;
            v = enc(c, a);
        }
        void operator()(const Document& d) const {
            type = Type::send_document;
            v = document_value(c, d);
        }
        void operator()(const GraphMark& m) const {
            type = Type::mark_ask;
            v = enc(c, m);
        }
    };
    std::visit(Visitor{c, v, type}, ask);
    text = core::json5::write(v);
}

std::string decode(const Type type, const std::string_view text, const Infrastructure& infra, Ask& out) {
    Ctx c{infra, {}};
    const std::string name(type_name(static_cast<std::uint32_t>(type)));
    const Value v = parse_object(c, text, name.c_str());
    if (!c.error.empty()) return c.error;
    switch (type) {
    case Type::command: {
        Command command;
        if (auto error = command_from(v, infra, command); !error.empty()) return error;
        CommandAsk a;
        a.id = static_cast<std::uint64_t>(canon::integer(v.find("ask")));
        a.body = std::move(command.body);
        a.reason = std::move(command.reason);
        a.confirm = command.confirm;
        a.seen = static_cast<Tick>(canon::integer(v.find("seen")));
        out = std::move(a);
        break;
    }
    case Type::preview_ask: {
        Command command;
        if (auto error = command_from(v, infra, command); !error.empty()) return error;
        const auto* route = std::get_if<SetRoute>(&command.body);
        if (!route) return trf("a «%s» message does not read (%s)", name.c_str(), ui::tr("not a route"));
        out = PreviewAsk{static_cast<std::uint64_t>(canon::integer(v.find("ask"))), *route};
        break;
    }
    case Type::resync: out = Resync{}; break;
    case Type::voice_action: {
        VoiceAction a;
        dec(c, v, a);
        out = a;
        break;
    }
    case Type::send_document: {
        Document d;
        document_from(c, v, d);
        out = std::move(d);
        break;
    }
    case Type::mark_ask: {
        GraphMark m;
        dec(c, v, m);
        out = std::move(m);
        break;
    }
    default: return trf("a «%s» message is not a console's", name.c_str());
    }
    return c.error;
}

std::string join_text(const int level) {
    Value v = canon::object();
    canon::put(v, "level", canon::number(level));
    return core::json5::write(v);
}

int join_level(const std::string_view text) {
    const auto parsed = core::json5::parse(text);
    if (!parsed.ok() || !parsed.value->is_object()) return 1;
    const Value* level = parsed.value->find("level");
    if (!level || !level->is_number()) return 1;
    return static_cast<int>(std::clamp<std::int64_t>(canon::integer(level), 1, console_level));
}

std::string seat_text(const SeatAsk& ask, const Infrastructure& infra) {
    Ctx c{infra, {}};
    Value v = canon::object();
    if (ask.leave) canon::put(v, "leave", canon::boolean(true));
    canon::put(v, "role", enc(c, ask.role));
    if (ask.station != StationId::none) canon::put(v, "station", enc(c, ask.station));
    put_names(v, "sections", ask.sections);
    return core::json5::write(v);
}

std::string seat_from(const std::string_view text, const Infrastructure& infra, SeatAsk& out) {
    Ctx c{infra, {}};
    const Value v = parse_object(c, text, "sig_seat");
    if (!c.error.empty()) return c.error;
    out = {};
    out.leave = canon::flag(v.find("leave"));
    if (const Value* m = v.find("role")) dec(c, *m, out.role);
    if (const Value* m = v.find("station")) dec(c, *m, out.station);
    read_names(v, "sections", out.sections);
    return c.error;
}

std::string seated_text(const Seated& s, const Infrastructure& infra) {
    Ctx c{infra, {}};
    Value v = canon::object();
    canon::put(v, "ok", canon::boolean(s.ok));
    if (!s.why.empty()) canon::put(v, "why", canon::text(s.why));
    if (s.ok) {
        canon::put(v, "you", enc(c, s.you));
        canon::put(v, "name", canon::text(s.name));
        if (s.station != StationId::none) canon::put(v, "station", enc(c, s.station));
        put_names(v, "sections", s.sections);
        canon::put(v, "settings", settings_value(s.settings));
        canon::put(v, "start_s", canon::number(static_cast<double>(s.start_s)));
        canon::put(v, "simulator", canon::boolean(s.simulator));
        canon::put(v, "voice", canon::boolean(s.voice));
        canon::put(v, "level", canon::number(static_cast<double>(s.level)));
    }
    return core::json5::write(v);
}

std::string seated_from(const std::string_view text, const Infrastructure& infra, Seated& out) {
    Ctx c{infra, {}};
    const Value v = parse_object(c, text, "sig_seated");
    if (!c.error.empty()) return c.error;
    out = {};
    out.ok = canon::flag(v.find("ok"));
    out.why = canon::string(v.find("why"));
    if (const Value* m = v.find("you")) dec(c, *m, out.you);
    out.name = canon::string(v.find("name"));
    if (const Value* m = v.find("station")) dec(c, *m, out.station);
    read_names(v, "sections", out.sections);
    if (const Value* m = v.find("settings"))
        if (auto error = settings_from(*m, out.settings); !error.empty()) return error;
    out.start_s = canon::integer(v.find("start_s"));
    out.simulator = canon::flag(v.find("simulator"));
    out.voice = canon::flag(v.find("voice"));
    // A server that does not say it is of the builds before level 5.
    out.level = static_cast<int>(std::clamp<std::int64_t>(canon::integer(v.find("level"), 4), 1, 1000));
    return c.error;
}

std::string people_text(const std::vector<Person>& people, const Infrastructure& infra) {
    Ctx c{infra, {}};
    Value v = canon::object();
    canon::put(v, "people", enc(c, people));
    return core::json5::write(v);
}

std::string people_from(const std::string_view text, const Infrastructure& infra, std::vector<Person>& out) {
    Ctx c{infra, {}};
    const Value v = parse_object(c, text, "sig_people");
    if (!c.error.empty()) return c.error;
    out.clear();
    if (const Value* m = v.find("people")) dec(c, *m, out);
    return c.error;
}

std::string clock_ask_text(const ClockAsk& ask) {
    Value v = canon::object();
    canon::put(v, "speed", canon::number(ask.speed));
    canon::put(v, "paused", canon::boolean(ask.paused));
    if (ask.steps != 0) canon::put(v, "steps", canon::number(ask.steps));
    return core::json5::write(v);
}

std::string clock_ask_from(const std::string_view text, ClockAsk& out) {
    auto parsed = core::json5::parse(text);
    if (!parsed.ok() || !parsed.value->is_object()) return trf("a «%s» message does not read (%s)", "sig_set_clock", parsed.ok() ? ui::tr("not an object") : parsed.error.c_str());
    out.speed = static_cast<int>(canon::integer(parsed.value->find("speed"), 1));
    out.paused = canon::flag(parsed.value->find("paused"));
    out.steps = static_cast<int>(canon::integer(parsed.value->find("steps")));
    return {};
}

} // namespace wire

} // namespace openrts::signalling
