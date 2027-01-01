// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Stage 2 (docs/mods-api.md §6.3, §6.5 - §6.7): the trains, the track and
// the players as handles, the world's route, weather and ground; their
// events found by comparing the world with the last one seen; their
// commands, checked for the trains' control rights (§3.4) and staleness
// (§2.4) when their phase applies them. The world comes through WorldData
// (world_data.hpp), read once a slot or frame and kept for it (§2.3).

#include "host_internal.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <unordered_map>

#include <openrts/core/virtual_path.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::mods {

using ui::tr;
using ui::trf;

struct WorldState {
    // The handle kinds.
    int train = -1, car = -1, player = -1, switch_ = -1, signal = -1, segment = -1, platform = -1, station_route = -1;
    // The slot's world, read when first asked.
    std::optional<std::vector<TrainData>> trains;
    std::unordered_map<std::uint64_t, std::size_t> train_at;
    std::unordered_map<std::uint64_t, std::pair<std::size_t, std::size_t>> car_at;
    std::optional<std::vector<PlayerData>> players;
    std::unordered_map<std::uint64_t, std::size_t> player_at;
    std::optional<std::vector<SwitchData>> switches;
    std::unordered_map<std::uint64_t, std::size_t> switch_at;
    std::optional<std::vector<SignalData>> signals;
    std::unordered_map<std::uint64_t, std::size_t> signal_at;
    std::optional<std::vector<SegmentData>> segments;
    std::unordered_map<std::uint64_t, std::size_t> segment_at;
    std::optional<std::vector<PlatformData>> platforms;
    std::unordered_map<std::uint64_t, std::size_t> platform_at;
    std::optional<std::vector<StationRouteData>> routes;
    std::unordered_map<std::uint64_t, std::size_t> route_at;
    std::optional<WeatherData> weather;
    std::optional<RouteInfo> route;
    // What left since the last slot, readable through its handle in this
    // slot's events (trains.Removed, track.SegmentChanged "cancelled").
    std::unordered_map<std::uint64_t, TrainData> gone_trains;
    std::unordered_map<std::uint64_t, SegmentData> gone_segments;
    std::unordered_map<std::uint64_t, PlayerData> gone_players;
    // The events.
    std::uint64_t added{}, removed{}, coupled{}, parted{}, stopped{}, started{}, kind_changed{}, crew_changed{};
    std::uint64_t cargo_changed{}; // never fired yet: the cars' cargo events come later (connecting to it is fine)
    std::uint64_t spawning{};
    // The train being made now (trains.Spawning), null outside the event;
    // its count: a car's table of an earlier draft is not this one's.
    TrainDraft* draft = nullptr;
    double draft_serial = 0.0;
    std::uint64_t switch_changed{}, signal_changed{}, segment_changed{};
    std::uint64_t joined{}, left{}, role_changed{};
    std::uint64_t weather_changed{};
    // The world as the last comparison saw it.
    struct TrainSeen {
        TrainData data;
        bool moving = false;
    };
    bool seen_trains = false, seen_switches = false, seen_signals = false, seen_segments = false, seen_players = false;
    bool quiet = false; // world_baseline: what is not watched yet only noted
    std::map<std::uint64_t, TrainSeen> last_trains;
    std::map<std::uint64_t, std::pair<std::uint32_t, bool>> last_switches;
    std::map<std::uint64_t, std::string> last_signals;
    std::map<std::uint64_t, SegmentData> last_segments;
    std::map<std::uint64_t, PlayerData> last_players;
    std::optional<WeatherData> last_weather;
    // The trains now, for the rights of a phase's commands (read once a phase).
    std::uint64_t fresh_slot = ~0ull;
    int fresh_phase = 0;
    std::vector<TrainData> fresh;
};

namespace {

[[noreturn]] void raise(lua_State* l, const std::string& message) {
    luaL_error(l, "%s", message.c_str());
}

WorldState& ws_of(ModHost::Impl& impl) {
    return *impl.world;
}

const std::vector<TrainData>& trains_now(ModHost::Impl& impl);

} // namespace

int car_kind(ModHost::Impl& impl) {
    return impl.world ? impl.world->car : -1;
}

const std::vector<TrainData>& slot_trains(ModHost::Impl& impl) {
    return trains_now(impl);
}

bool slot_trains_read(const ModHost::Impl& impl) {
    return impl.world && impl.world->trains.has_value();
}

const CarData* slot_car(ModHost::Impl& impl, const std::uint64_t id, const TrainData** train) {
    auto& w = ws_of(impl);
    trains_now(impl);
    const auto it = w.car_at.find(id);
    if (it == w.car_at.end()) return nullptr;
    if (train) *train = &(*w.trains)[it->second.first];
    return &(*w.trains)[it->second.first].cars[it->second.second];
}

std::optional<std::pair<Point, Point>> car_frame(ModHost::Impl& impl, const std::uint64_t car) {
    const TrainData* train = nullptr;
    const auto* c = slot_car(impl, car, &train);
    if (!c || !train || !c->place || !c->place->position) return std::nullopt;
    const auto at = *c->place->position;
    // Towards the train's head: from the car behind it (or the rear) to the
    // one before it (or the head); the car turned round faces the other way.
    const auto k = static_cast<std::size_t>(c - train->cars.data());
    const auto place = [](const std::optional<TrackPlace>& p) -> std::optional<Point> { return p ? p->position : std::nullopt; };
    std::optional<Point> ahead = k > 0 ? place(train->cars[k - 1].place) : place(train->head);
    std::optional<Point> behind = k + 1 < train->cars.size() ? place(train->cars[k + 1].place) : place(train->rear);
    if (!ahead) ahead = at;
    if (!behind) behind = at;
    double dx = ahead->x - behind->x, dz = ahead->z - behind->z;
    const double length = std::sqrt(dx * dx + dz * dz);
    if (length < 1e-3) {
        dx = 0.0;
        dz = 1.0;
    } else {
        dx /= length;
        dz /= length;
    }
    if (c->flipped) {
        dx = -dx;
        dz = -dz;
    }
    return std::pair{at, Point{dx, 0.0, dz}};
}

int player_kind(ModHost::Impl& impl) {
    return impl.world ? impl.world->player : -1;
}

namespace {

// --- the slot's world, read once ---------------------------------------------

template <class T, class Id>
void index_by(const std::vector<T>& list, std::unordered_map<std::uint64_t, std::size_t>& at, Id id) {
    at.clear();
    for (std::size_t k = 0; k < list.size(); ++k) at[static_cast<std::uint64_t>(id(list[k]))] = k;
}

const std::vector<TrainData>& trains_now(ModHost::Impl& impl) {
    auto& w = ws_of(impl);
    if (!w.trains) {
        w.trains = impl.world_data ? impl.world_data->trains() : std::vector<TrainData>{};
        index_by(*w.trains, w.train_at, [](const TrainData& t) { return t.number; });
        w.car_at.clear();
        for (std::size_t t = 0; t < w.trains->size(); ++t) {
            for (std::size_t c = 0; c < (*w.trains)[t].cars.size(); ++c) w.car_at[(*w.trains)[t].cars[c].id] = {t, c};
        }
    }
    return *w.trains;
}

const std::vector<PlayerData>& players_now(ModHost::Impl& impl) {
    auto& w = ws_of(impl);
    if (!w.players) {
        w.players = impl.world_data ? impl.world_data->players() : std::vector<PlayerData>{};
        index_by(*w.players, w.player_at, [](const PlayerData& p) { return p.id; });
    }
    return *w.players;
}

const std::vector<SwitchData>& switches_now(ModHost::Impl& impl) {
    auto& w = ws_of(impl);
    if (!w.switches) {
        w.switches = impl.world_data ? impl.world_data->switches() : std::vector<SwitchData>{};
        index_by(*w.switches, w.switch_at, [](const SwitchData& s) { return s.id; });
    }
    return *w.switches;
}

const std::vector<SignalData>& signals_now(ModHost::Impl& impl) {
    auto& w = ws_of(impl);
    if (!w.signals) {
        w.signals = impl.world_data ? impl.world_data->signals() : std::vector<SignalData>{};
        index_by(*w.signals, w.signal_at, [](const SignalData& s) { return s.id; });
    }
    return *w.signals;
}

const std::vector<SegmentData>& segments_now(ModHost::Impl& impl) {
    auto& w = ws_of(impl);
    if (!w.segments) {
        w.segments = impl.world_data ? impl.world_data->segments() : std::vector<SegmentData>{};
        index_by(*w.segments, w.segment_at, [](const SegmentData& s) { return s.id; });
    }
    return *w.segments;
}

const std::vector<PlatformData>& platforms_now(ModHost::Impl& impl) {
    auto& w = ws_of(impl);
    if (!w.platforms) {
        w.platforms = impl.world_data ? impl.world_data->platforms() : std::vector<PlatformData>{};
        index_by(*w.platforms, w.platform_at, [](const PlatformData& p) { return p.id; });
    }
    return *w.platforms;
}

// Station routes change only with the route: read once for the host's life.
const std::vector<StationRouteData>& routes_now(ModHost::Impl& impl) {
    auto& w = ws_of(impl);
    if (!w.routes) {
        w.routes = impl.world_data ? impl.world_data->station_routes({}) : std::vector<StationRouteData>{};
        index_by(*w.routes, w.route_at, [](const StationRouteData& r) { return r.id; });
    }
    return *w.routes;
}

const WeatherData& weather_now(ModHost::Impl& impl) {
    auto& w = ws_of(impl);
    if (!w.weather) w.weather = impl.world_data ? impl.world_data->weather() : WeatherData{};
    return *w.weather;
}

template <class T>
const T* lookup(const std::vector<T>& list, const std::unordered_map<std::uint64_t, std::size_t>& at, const std::uint64_t id) {
    const auto it = at.find(id);
    return it == at.end() ? nullptr : &list[it->second];
}

const TrainData* train_data(ModHost::Impl& impl, const std::uint64_t number) {
    auto& w = ws_of(impl);
    if (const auto* t = lookup(trains_now(impl), w.train_at, number)) return t;
    const auto gone = w.gone_trains.find(number);
    return gone == w.gone_trains.end() ? nullptr : &gone->second;
}

const CarData* car_data(ModHost::Impl& impl, const std::uint64_t id) {
    auto& w = ws_of(impl);
    trains_now(impl);
    const auto it = w.car_at.find(id);
    if (it != w.car_at.end()) return &(*w.trains)[it->second.first].cars[it->second.second];
    for (const auto& [_, t] : w.gone_trains) {
        for (const auto& c : t.cars) {
            if (c.id == id) return &c;
        }
    }
    return nullptr;
}

const PlayerData* player_data(ModHost::Impl& impl, const std::uint64_t id) {
    auto& w = ws_of(impl);
    if (const auto* p = lookup(players_now(impl), w.player_at, id)) return p;
    const auto gone = w.gone_players.find(id);
    return gone == w.gone_players.end() ? nullptr : &gone->second;
}

const SegmentData* segment_data(ModHost::Impl& impl, const std::uint64_t id) {
    auto& w = ws_of(impl);
    if (const auto* s = lookup(segments_now(impl), w.segment_at, id)) return s;
    const auto gone = w.gone_segments.find(id);
    return gone == w.gone_segments.end() ? nullptr : &gone->second;
}

// --- values ---------------------------------------------------------------------

void push_string(lua_State* l, const char* key, const std::string_view text) {
    lua_pushlstring(l, text.data(), text.size());
    lua_setfield(l, -2, key);
}

void push_number(lua_State* l, const char* key, const double value) {
    lua_pushnumber(l, value);
    lua_setfield(l, -2, key);
}

void push_bool(lua_State* l, const char* key, const bool value) {
    lua_pushboolean(l, value);
    lua_setfield(l, -2, key);
}

void push_point(lua_State* l, const std::optional<Point>& p) {
    if (p) push_vector(l, p->x, p->y, p->z);
    else lua_pushnil(l);
}

// A TrackPlace (§6.6): { Track, Offset, Forward, Position }, frozen.
void push_place(lua_State* l, const std::optional<TrackPlace>& place) {
    if (!place) {
        lua_pushnil(l);
        return;
    }
    lua_createtable(l, 0, 4);
    push_number(l, "Track", static_cast<double>(place->track));
    push_number(l, "Offset", place->offset);
    push_bool(l, "Forward", place->forward);
    push_point(l, place->position);
    lua_setfield(l, -2, "Position");
    lua_setreadonly(l, -1, true);
}

TrackPlace to_place(lua_State* l, const int index) {
    if (!lua_istable(l, index)) luaL_typeerror(l, index, "TrackPlace");
    TrackPlace p;
    lua_getfield(l, index, "Track");
    p.track = static_cast<std::uint64_t>(luaL_checknumber(l, -1));
    lua_getfield(l, index, "Offset");
    p.offset = luaL_checknumber(l, -1);
    lua_getfield(l, index, "Forward");
    p.forward = lua_isnil(l, -1) || lua_toboolean(l, -1) != 0;
    lua_pop(l, 3);
    return p;
}

// A Vector, or Luau's native vector (a direction, say).
Point to_point(lua_State* l, const int index) {
    if (lua_isvector(l, index)) {
        const float* f = lua_tovector(l, index);
        return {f[0], f[1], f[2]};
    }
    double v[3];
    if (!to_vector(l, index, v)) luaL_typeerror(l, index, "Vector");
    return {v[0], v[1], v[2]};
}

double distance2(const Point& a, const Point& b) {
    const double dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return dx * dx + dy * dy + dz * dz;
}

// The id of a handle of `kind` at `index`, or of a number there.
std::uint64_t id_of(lua_State* l, const int index, const int kind, const char* type) {
    if (lua_isnumber(l, index)) return static_cast<std::uint64_t>(lua_tonumber(l, index));
    const auto* h = to_handle(l, index);
    if (!h || h->kind != kind) luaL_typeerror(l, index, type);
    return h->id;
}

void push_list_begin(lua_State* l, const std::size_t size) {
    lua_createtable(l, static_cast<int>(size), 0);
}

int key_index(const std::string_view key, const std::initializer_list<std::string_view> names) {
    int n = 0;
    for (const auto name : names) {
        if (name == key) return n;
        ++n;
    }
    return -1;
}

// --- commands ----------------------------------------------------------------

// A command's maker: the mod whose code runs (a handle's method has no
// upvalue), the server's side, the permission.
Mod& maker(lua_State* l, const char* what, const Permission permission) {
    auto& impl = impl_of(l);
    Mod* mod = impl.mod_of(l);
    if (!mod) raise(l, trf("%s: called outside a mod", what));
    if (impl.side != Side::server) raise(l, trf("%s is the server's: ask the server through net", what));
    if (!mod->source.manifest.has(permission)) raise(l, trf("the mod has no permission '%s' (mod.json5)", to_string(permission)));
    return *mod;
}

// A train's command (§6.5): the permission `trains`, the train's version for
// staleness, its rights checked when applied (check_rights).
int train_command(lua_State* l, const char* what, const int phase, std::string kind, const TrainData& t, const std::string& thing, std::string label,
                  std::vector<Argument> arguments, const std::string& equipment, const std::uint32_t second = 0,
                  const Permission permission = Permission::trains) {
    auto& impl = impl_of(l);
    auto& mod = maker(l, what, permission);
    Command command{.phase = phase,
                    .kind = std::move(kind),
                    .target = "train " + std::to_string(t.number) + " " + thing,
                    .label = std::move(label),
                    .arguments = std::move(arguments),
                    .version = t.version};
    CommandRecord extra;
    extra.train = t.number;
    extra.second = second;
    extra.equipment = equipment;
    if (second != 0) {
        if (const auto* other = train_data(impl, second)) extra.second_version = other->version;
    }
    impl.push_command(l, mod, std::move(command), std::move(extra));
    return 1;
}

// The track's (§6.6): the permission `track`; any train's, as a dispatcher's.
int track_command(lua_State* l, const char* what, const int phase, std::string kind, std::string target, std::string label, std::vector<Argument> arguments) {
    auto& impl = impl_of(l);
    auto& mod = maker(l, what, Permission::track);
    impl.push_command(l, mod, {.phase = phase, .kind = std::move(kind), .target = std::move(target), .label = std::move(label), .arguments = std::move(arguments)});
    return 1;
}

// --- trains --------------------------------------------------------------------------

// Who works a train (§3.4): its crew; a mod only one with no owner and no crew.
bool mod_may_control(const TrainData& t) {
    return t.owners.empty() && t.crew.empty();
}

const TrainData& train_arg(lua_State* l, const int index) {
    auto& impl = impl_of(l);
    const auto number = id_of(l, index, ws_of(impl).train, "Train");
    const auto* t = train_data(impl, number);
    if (!t) raise(l, trf("train %llu is not there", static_cast<unsigned long long>(number)));
    return *t;
}

void push_crew(lua_State* l, ModHost::Impl& impl, const TrainData& t);

int train_get(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    const auto* t = train_data(impl, id);
    if (!t) return 0;
    switch (key_index(key, {"Number", "Name", "Notes", "Kind", "Speed", "Length", "Mass", "Moving", "Version", "Head", "Rear"})) {
    case 0: lua_pushnumber(l, t->number); return 1;
    case 1: lua_pushlstring(l, t->name.data(), t->name.size()); return 1;
    case 2: lua_pushlstring(l, t->notes.data(), t->notes.size()); return 1;
    case 3: lua_pushlstring(l, t->kind.data(), t->kind.size()); return 1;
    case 4: lua_pushnumber(l, t->speed); return 1;
    case 5: lua_pushnumber(l, t->length); return 1;
    case 6: lua_pushnumber(l, t->mass); return 1;
    case 7: lua_pushboolean(l, std::abs(t->speed) > 0.1); return 1;
    case 8: lua_pushnumber(l, static_cast<double>(t->version % (1ull << 53))); return 1;
    case 9: push_place(l, t->head); return 1;
    case 10: push_place(l, t->rear); return 1;
    default: return 0;
    }
}

std::string train_label(const TrainData& t) {
    return trf("train %u", static_cast<unsigned>(t.number));
}

// The platform along whose metres of track a place lies.
const PlatformData* platform_at(ModHost::Impl& impl, const TrackPlace& place) {
    for (const auto& p : platforms_now(impl)) {
        if (p.place && p.place->track == place.track && place.offset >= p.place->offset - 1.0 &&
            place.offset <= p.place->offset + std::max(p.length, 1.0))
            return &p;
    }
    return nullptr;
}

int train_call(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view name) {
    auto& w = ws_of(impl);
    const auto* found = train_data(impl, id);
    if (!found) return -1;
    const TrainData t = *found; // the slot's copy: a command may read the cache again
    const auto number = static_cast<double>(t.number);
    switch (key_index(name, {"Cars", "GetOwners", "GetCrew", "GetAuthority", "CanControl", "GetControlPermissions", "Platform", "Segments", "Hand",
                             "Go", "Stop", "Turn", "SetTraffic", "Cut", "SetKind", "SetName", "SetNotes", "Remove"})) {
    case 0: {
        push_list_begin(l, t.cars.size());
        int n = 0;
        for (const auto& c : t.cars) {
            impl.host->push_handle(l, w.car, c.id);
            lua_rawseti(l, -2, ++n);
        }
        return 1;
    }
    case 1: {
        push_list_begin(l, t.owners.size());
        int n = 0;
        for (const auto p : t.owners) {
            impl.host->push_handle(l, w.player, p);
            lua_rawseti(l, -2, ++n);
        }
        return 1;
    }
    case 2: push_crew(l, impl, t); return 1;
    case 3:
        lua_createtable(l, 0, 2);
        push_string(l, "Kind", t.server_authority ? "server" : "host");
        if (!t.server_authority && t.host != 0) {
            impl.host->push_handle(l, w.player, t.host);
            lua_setfield(l, -2, "Player");
        }
        lua_setreadonly(l, -1, true);
        return 1;
    case 4: {
        // who: a player, or MOD (this mod).
        luaL_checkstring(l, 3);
        if (lua_type(l, 2) == LUA_TUSERDATA && to_handle(l, 2) && to_handle(l, 2)->kind == w.player) {
            const auto player = to_handle(l, 2)->id;
            const bool crew = std::any_of(t.crew.begin(), t.crew.end(), [player](const CrewMemberData& m) { return m.player == player; });
            lua_pushboolean(l, crew);
            return 1;
        }
        const auto* mod = impl.mod_of(l);
        lua_pushboolean(l, mod && mod->source.manifest.has(Permission::trains) && mod_may_control(t));
        return 1;
    }
    case 5: {
        // Today's rights (§3.4, proposed form): "*" for every piece of
        // equipment; the crew's roles; the mods with `trains` on a train
        // nobody owns or works.
        lua_createtable(l, 0, 1);
        lua_createtable(l, 0, 3);
        lua_createtable(l, 2, 0);
        lua_pushstring(l, "driver");
        lua_rawseti(l, -2, 1);
        lua_pushstring(l, "assistant");
        lua_rawseti(l, -2, 2);
        lua_setfield(l, -2, "Roles");
        lua_createtable(l, 0, 0);
        lua_setfield(l, -2, "Players");
        lua_createtable(l, 0, 0);
        if (mod_may_control(t)) {
            int n = 0;
            for (const auto& m : impl.mods) {
                if (m->started && m->source.manifest.has(Permission::trains)) {
                    lua_pushlstring(l, m->id().data(), m->id().size());
                    lua_rawseti(l, -2, ++n);
                }
            }
        }
        lua_setfield(l, -2, "Mods");
        lua_setfield(l, -2, "*");
        return 1;
    }
    case 6: {
        // The platform its owner says, else the one its head or rear stands at.
        if (t.platform != 0 && lookup(platforms_now(impl), w.platform_at, t.platform)) {
            impl.host->push_handle(l, w.platform, t.platform);
            return 1;
        }
        const PlatformData* p = t.head ? platform_at(impl, *t.head) : nullptr;
        if (!p && t.rear) p = platform_at(impl, *t.rear);
        if (p) impl.host->push_handle(l, w.platform, p->id);
        else lua_pushnil(l);
        return 1;
    }
    case 7: {
        const auto& all = segments_now(impl);
        lua_createtable(l, 0, 0);
        int n = 0;
        for (const auto& s : all) {
            if (s.train != t.number) continue;
            impl.host->push_handle(l, w.segment, s.id);
            lua_rawseti(l, -2, ++n);
        }
        return 1;
    }
    case 8: {
        const std::string control = luaL_checkstring(l, 2);
        const double state = luaL_checknumber(l, 3);
        if (!std::isfinite(state) || state < 0.0) raise(l, tr("train:Hand: a state of 0 or more expected"));
        return train_command(l, "train:Hand", 1, "train.hand", t, "hand " + control, trf("train %u: %s", t.number, control.c_str()),
                             {state, number, control}, control);
    }
    case 9: return train_command(l, "train:Go", 1, "train.go", t, "traffic", train_label(t), {true, number}, tr("traffic"));
    case 10: return train_command(l, "train:Stop", 1, "train.stop", t, "traffic", train_label(t), {false, number}, tr("traffic"));
    case 11: return train_command(l, "train:Turn", 1, "train.turn", t, "turn", train_label(t), {true, number}, tr("traffic"));
    case 12: {
        luaL_checktype(l, 2, LUA_TTABLE);
        const auto field = [l](const char* key) {
            lua_getfield(l, 2, key);
            const double v = lua_isnil(l, -1) ? -1.0 : luaL_checknumber(l, -1);
            lua_pop(l, 1);
            return v;
        };
        const double top = field("TopSpeed"), up = field("Up"), down = field("Down");
        lua_getfield(l, 2, "Couple");
        const double couple = lua_isnil(l, -1) ? -1.0 : (lua_toboolean(l, -1) ? 1.0 : 0.0);
        lua_pop(l, 1);
        for (const double v : {top, up, down}) {
            if (!std::isfinite(v) || v > 200.0) raise(l, tr("train:SetTraffic: TopSpeed (m/s), Up and Down (m/s²) of 0 to 200 expected"));
        }
        const std::string packed = std::to_string(top) + " " + std::to_string(up) + " " + std::to_string(down) + " " + std::to_string(couple);
        return train_command(l, "train:SetTraffic", 1, "train.traffic", t, "traffic settings", train_label(t), {packed, number, top, up, down, couple},
                             tr("traffic"));
    }
    case 13: {
        const auto car = id_of(l, 2, w.car, "Car");
        if (std::none_of(t.cars.begin(), t.cars.end(), [car](const CarData& c) { return c.id == car; }))
            raise(l, trf("train:Cut: car %llu is not in train %u", static_cast<unsigned long long>(car), t.number));
        return train_command(l, "train:Cut", 3, "train.cut", t, "structure", train_label(t), {static_cast<double>(car), number}, tr("its cars"));
    }
    case 14: {
        const std::string kind = luaL_checkstring(l, 2);
        if (kind != "static" && kind != "traffic" && kind != "loose") raise(l, tr("train:SetKind: \"static\", \"traffic\" or \"loose\" expected"));
        return train_command(l, "train:SetKind", 1, "train.kind", t, "kind", train_label(t), {kind, number}, tr("its kind"));
    }
    case 15:
    case 16: {
        const bool notes = name == "SetNotes";
        std::size_t length = 0;
        const char* text = luaL_checklstring(l, 2, &length);
        if (length > (notes ? 4096u : 256u)) raise(l, notes ? tr("train:SetNotes: at most 4096 bytes") : tr("train:SetName: at most 256 bytes"));
        return train_command(l, notes ? "train:SetNotes" : "train:SetName", 1, notes ? "train.notes" : "train.name", t, notes ? "notes" : "name",
                             train_label(t), {std::string(text, length), number}, notes ? tr("its notes") : tr("its name"));
    }
    case 17: return train_command(l, "train:Remove", 3, "train.remove", t, "structure", train_label(t), {std::string("remove"), number}, tr("its cars"));
    default: return -1;
    }
}

// A crew (§3.4): GetMembers, GetDriver, GetAssistant; a member: GetRole,
// GetPlayer, GetCab. Plain frozen tables with these methods.
int crew_members(lua_State* l) {
    luaL_checktype(l, 1, LUA_TTABLE);
    lua_rawgetfield(l, 1, "Members");
    return 1;
}

int crew_role_member(lua_State* l, const char* role) {
    luaL_checktype(l, 1, LUA_TTABLE);
    lua_rawgetfield(l, 1, "Members");
    const int n = lua_objlen(l, -1);
    for (int k = 1; k <= n; ++k) {
        lua_rawgeti(l, -1, k);
        lua_rawgetfield(l, -1, "Role");
        const bool match = lua_isstring(l, -1) && std::string_view(lua_tostring(l, -1)) == role;
        lua_pop(l, 1);
        if (match) return 1;
        lua_pop(l, 1);
    }
    lua_pushnil(l);
    return 1;
}

int crew_driver(lua_State* l) {
    return crew_role_member(l, "driver");
}

int crew_assistant(lua_State* l) {
    return crew_role_member(l, "assistant");
}

int member_field(lua_State* l, const char* key) {
    luaL_checktype(l, 1, LUA_TTABLE);
    lua_rawgetfield(l, 1, key);
    return 1;
}

int member_role(lua_State* l) {
    return member_field(l, "Role");
}

int member_player(lua_State* l) {
    return member_field(l, "Player");
}

int member_cab(lua_State* l) {
    return member_field(l, "Cab");
}

void push_methods_table(lua_State* l, const std::initializer_list<std::pair<const char*, lua_CFunction>> methods) {
    lua_createtable(l, 0, 2);
    lua_createtable(l, 0, static_cast<int>(methods.size()));
    for (const auto& [name, f] : methods) {
        lua_pushcfunction(l, f, name);
        lua_setfield(l, -2, name);
    }
    lua_setreadonly(l, -1, true);
    lua_setfield(l, -2, "__index");
    lua_pushstring(l, "locked");
    lua_setfield(l, -2, "__metatable");
    lua_setreadonly(l, -1, true);
}

void push_crew(lua_State* l, ModHost::Impl& impl, const TrainData& t) {
    auto& w = ws_of(impl);
    lua_createtable(l, 0, 1);
    lua_createtable(l, static_cast<int>(t.crew.size()), 0);
    int n = 0;
    for (const auto& m : t.crew) {
        lua_createtable(l, 0, 3);
        push_string(l, "Role", m.role);
        impl.host->push_handle(l, w.player, m.player);
        lua_setfield(l, -2, "Player");
        if (m.cab != 0) {
            impl.host->push_handle(l, w.car, m.cab);
            lua_setfield(l, -2, "Cab");
        }
        push_methods_table(l, {{"GetRole", member_role}, {"GetPlayer", member_player}, {"GetCab", member_cab}});
        lua_setmetatable(l, -2);
        lua_setreadonly(l, -1, true);
        lua_rawseti(l, -2, ++n);
    }
    lua_setreadonly(l, -1, true);
    lua_setfield(l, -2, "Members");
    push_methods_table(l, {{"GetMembers", crew_members}, {"GetDriver", crew_driver}, {"GetAssistant", crew_assistant}});
    lua_setmetatable(l, -2);
    lua_setreadonly(l, -1, true);
}

int car_get(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    const auto* c = car_data(impl, id);
    if (!c) return 0;
    // Its look at this player (after stage 6): its model's nodes (Node).
    if (key == "Visual") {
        push_car_visual(l, impl, id);
        return 1;
    }
    switch (key_index(key, {"Train", "Flipped", "File", "Name", "Kind", "Mass", "Speed", "Place"})) {
    case 0: impl.host->push_handle(l, ws_of(impl).train, c->train); return 1;
    case 1: lua_pushboolean(l, c->flipped); return 1;
    case 2: lua_pushlstring(l, c->file.data(), c->file.size()); return 1;
    case 3: lua_pushlstring(l, c->name.data(), c->name.size()); return 1;
    case 4: lua_pushlstring(l, c->kind.data(), c->kind.size()); return 1;
    case 5: lua_pushnumber(l, c->mass); return 1;
    case 6: lua_pushnumber(l, c->speed); return 1;
    case 7: push_place(l, c->place); return 1;
    default: return 0;
    }
}

// --- a car's data (§6.5): its file's values, and its own over them ----------------

// "Brakes.MaxBrakeForce" as the files have it: "brakes.max_brake_force".
std::string data_path(const std::string_view given) {
    std::string out;
    std::size_t from = 0;
    while (from <= given.size()) {
        const auto dot = given.find('.', from);
        const auto part = given.substr(from, dot == std::string_view::npos ? std::string_view::npos : dot - from);
        if (!out.empty()) out += '.';
        out += snake_case(part);
        if (dot == std::string_view::npos) break;
        from = dot + 1;
    }
    return out;
}

// The field a path names, by the description the engine gave (the types
// only): an error when there is none or it is the engine's own.
reflect::Place data_place(lua_State* l, ModHost::Impl& impl, const std::string& given, const std::string& path) {
    if (!impl.car_data_type || !impl.engine_data_type) raise(l, tr("a car's data is not described in this openRTS"));
    constexpr std::string_view engine = "engine.";
    const bool of_engine = std::string_view(path).starts_with(engine);
    const auto place = reflect::place_of(of_engine ? *impl.engine_data_type : *impl.car_data_type, nullptr,
                                         of_engine ? std::string_view(path).substr(engine.size()) : std::string_view(path));
    if (!place.type) raise(l, trf("a car's data has no field %s (%s)", given.c_str(), place.error.c_str()));
    if (place.internal) raise(l, trf("a car's data: %s is the engine's own, not for mods", given.c_str()));
    return place;
}

int car_data_call(lua_State* l, ModHost::Impl& impl, const CarData& c, const std::string_view name) {
    const bool get = name == "GetData", set = name == "SetData", reset = name == "ResetData";
    if (!get && !set && !reset) return -1;
    const std::string given = reset && lua_isnoneornil(l, 2) ? std::string() : std::string(luaL_checkstring(l, 2));
    const std::string path = data_path(given);
    if (get) {
        (void)data_place(l, impl, given, path);
        // At a player: what the server set for this car, as it sent it;
        // else (and on the server, whose world knows both) the world's.
        if (impl.side == Side::client) {
            if (auto own = car_data_set(impl, c.id, path)) {
                push_json5(l, *own);
                return 1;
            }
        }
        std::string error;
        const auto value = impl.world_data ? impl.world_data->car_data(c, path, error) : std::nullopt;
        if (!value && !error.empty()) raise(l, "car:GetData(" + given + "): " + error);
        if (value) push_json5(l, *value);
        else lua_pushnil(l);
        return 1;
    }
    if (impl.side == Side::client) raise(l, trf("%s: a car's data is the server's: ask the server through net", set ? "car:SetData" : "car:ResetData"));
    const auto* t = train_data(impl, c.train);
    if (!t) raise(l, trf("train %llu is not there", static_cast<unsigned long long>(c.train)));
    const auto car = static_cast<double>(c.id), number = static_cast<double>(t->number);
    if (reset) {
        if (!given.empty()) (void)data_place(l, impl, given, path);
        return train_command(l, "car:ResetData", 1, "train.car_data_reset", *t, "car " + std::to_string(c.id) + " data " + path,
                             trf("car %llu: %s", static_cast<unsigned long long>(c.id), given.empty() ? "*" : given.c_str()), {path, number, car}, {}, 0,
                             Permission::cardata);
    }
    const auto place = data_place(l, impl, given, path);
    if (place.spawn) raise(l, trf("a car's data: %s is set only as the car is made, not on a car there is", given.c_str()));
    if (place.type->kind == reflect::Kind::list || place.type->kind == reflect::Kind::structure)
        raise(l, trf("a car's data: %s is a list or a structure: set its values one by one", given.c_str()));
    // Checked as a field's value is: its type, its range, a choice's names.
    reflect::Member leaf;
    leaf.name = place.member->name;
    leaf.meta = place.member->meta;
    leaf.type = *place.type;
    const auto value = field_value(l, 3, leaf, "CarData");
    Argument argument;
    if (const auto* b = std::get_if<bool>(&value)) argument = *b;
    else if (const auto* whole = std::get_if<std::int64_t>(&value)) argument = static_cast<double>(*whole);
    else if (const auto* real = std::get_if<double>(&value)) argument = *real;
    else if (const auto* text = std::get_if<std::string>(&value)) argument = *text;
    else raise(l, trf("a car's data: %s is a list or a structure: set its values one by one", given.c_str()));
    // On the car itself: a list's item that is not there (the path alone
    // does not tell), said now and not when the command is applied.
    if (impl.world_data) {
        std::string error;
        if (!impl.world_data->car_data(c, path, error) && !error.empty()) raise(l, "car:SetData(" + given + "): " + error);
    }
    return train_command(l, "car:SetData", 1, "train.car_data", *t, "car " + std::to_string(c.id) + " data " + path,
                         trf("car %llu: %s", static_cast<unsigned long long>(c.id), given.c_str()), {argument, number, car, path}, {}, 0,
                         Permission::cardata);
}

// --- a train's draft (§6.5, trains.Spawning) -----------------------------------
//
// The draft and its cars are plain read-only tables; a car's GetData,
// SetData and ResetData come from their metatable and work on the train
// being made now (WorldState::draft), by the car's Index. After the event
// they raise: the train is built.

TrainDraft& draft_now(lua_State* l, ModHost::Impl& impl, const char* what, std::size_t& car) {
    auto& w = ws_of(impl);
    auto* draft = w.draft;
    if (!lua_istable(l, 1) || !lua_getmetatable(l, 1)) raise(l, trf("%s: not a car of a train's draft", what));
    lua_rawgetfield(l, -1, "Draft");
    const bool number = lua_isnumber(l, -1) != 0;
    const double serial = lua_tonumber(l, -1);
    lua_pop(l, 2);
    if (!number) raise(l, trf("%s: not a car of a train's draft", what));
    if (!draft || serial != w.draft_serial) raise(l, tr("the train's draft lives only inside trains.Spawning: it is built by now"));
    lua_rawgetfield(l, 1, "Index");
    const double index = lua_tonumber(l, -1);
    lua_pop(l, 1);
    if (!(index >= 1.0) || index > static_cast<double>(draft->cars.size())) raise(l, trf("%s: not a car of a train's draft", what));
    car = static_cast<std::size_t>(index) - 1;
    return *draft;
}

core::json5::Value json_of(const reflect::Value& value, const std::size_t arity) {
    core::json5::Value out;
    if (const auto* b = std::get_if<bool>(&value)) {
        out.kind = core::json5::Kind::boolean;
        out.boolean = *b;
    } else if (const auto* whole = std::get_if<std::int64_t>(&value)) {
        out.kind = core::json5::Kind::number;
        out.number = static_cast<double>(*whole);
    } else if (const auto* real = std::get_if<double>(&value)) {
        out.kind = core::json5::Kind::number;
        out.number = *real;
    } else if (const auto* text = std::get_if<std::string>(&value)) {
        out.kind = core::json5::Kind::string;
        out.string = *text;
    } else if (const auto* vector = std::get_if<reflect::Vector>(&value)) {
        out.kind = core::json5::Kind::array;
        for (std::size_t k = 0; k < arity && k < vector->size(); ++k) {
            core::json5::Value item;
            item.kind = core::json5::Kind::number;
            item.number = (*vector)[k];
            out.items.push_back(std::move(item));
        }
    }
    return out;
}

int draft_get_data(lua_State* l) {
    auto& impl = impl_of(l);
    std::size_t car = 0;
    auto& draft = draft_now(l, impl, "car:GetData", car);
    const std::string given = luaL_checkstring(l, 2);
    const std::string path = data_path(given);
    (void)data_place(l, impl, given, path);
    std::string error;
    const auto value = draft.car_data(car, path, error);
    if (!value && !error.empty()) raise(l, "car:GetData(" + given + "): " + error);
    if (value) push_json5(l, *value);
    else lua_pushnil(l);
    return 1;
}

int draft_set_data(lua_State* l) {
    auto& impl = impl_of(l);
    std::size_t car = 0;
    auto& draft = draft_now(l, impl, "car:SetData", car);
    auto& mod = maker(l, "car:SetData", Permission::cardata);
    const std::string given = luaL_checkstring(l, 2);
    const std::string path = data_path(given);
    const auto place = data_place(l, impl, given, path);
    if (place.type->kind == reflect::Kind::list || place.type->kind == reflect::Kind::structure)
        raise(l, trf("a car's data: %s is a list or a structure: set its values one by one", given.c_str()));
    reflect::Member leaf;
    leaf.name = place.member->name;
    leaf.meta = place.member->meta;
    leaf.type = *place.type;
    const auto value = json_of(field_value(l, 3, leaf, "CarData"), place.type->arity);
    std::string error;
    if (!draft.set_car_data(car, path, value, mod.id(), error)) raise(l, "car:SetData(" + given + "): " + error);
    return 0;
}

int draft_reset_data(lua_State* l) {
    auto& impl = impl_of(l);
    std::size_t car = 0;
    auto& draft = draft_now(l, impl, "car:ResetData", car);
    (void)maker(l, "car:ResetData", Permission::cardata);
    const std::string given = lua_isnoneornil(l, 2) ? std::string() : std::string(luaL_checkstring(l, 2));
    const std::string path = data_path(given);
    if (!given.empty()) (void)data_place(l, impl, given, path);
    lua_pushboolean(l, draft.reset_car_data(car, path));
    return 1;
}

void push_draft(lua_State* l, const TrainDraft& draft, const double serial) {
    lua_createtable(l, 0, 4);
    lua_pushnumber(l, draft.number);
    lua_setfield(l, -2, "Number");
    lua_pushlstring(l, draft.name.data(), draft.name.size());
    lua_setfield(l, -2, "Name");
    lua_pushlstring(l, draft.kind.data(), draft.kind.size());
    lua_setfield(l, -2, "Kind");
    // The cars' methods, one table for them all, and which draft they are of.
    lua_createtable(l, 0, 2);
    lua_pushnumber(l, serial);
    lua_setfield(l, -2, "Draft");
    lua_createtable(l, 0, 3);
    lua_pushcfunction(l, draft_get_data, "GetData");
    lua_setfield(l, -2, "GetData");
    lua_pushcfunction(l, draft_set_data, "SetData");
    lua_setfield(l, -2, "SetData");
    lua_pushcfunction(l, draft_reset_data, "ResetData");
    lua_setfield(l, -2, "ResetData");
    lua_setreadonly(l, -1, true);
    lua_setfield(l, -2, "__index");
    lua_setreadonly(l, -1, true);
    const int methods = lua_gettop(l);
    lua_createtable(l, static_cast<int>(draft.cars.size()), 0);
    for (std::size_t i = 0; i < draft.cars.size(); ++i) {
        const auto& car = draft.cars[i];
        lua_createtable(l, 0, 4);
        lua_pushnumber(l, static_cast<double>(i + 1));
        lua_setfield(l, -2, "Index");
        lua_pushnumber(l, static_cast<double>(car.id));
        lua_setfield(l, -2, "Id");
        lua_pushlstring(l, car.file.data(), car.file.size());
        lua_setfield(l, -2, "File");
        lua_pushboolean(l, car.flipped);
        lua_setfield(l, -2, "Flipped");
        lua_pushvalue(l, methods);
        lua_setmetatable(l, -2);
        lua_setreadonly(l, -1, true);
        lua_rawseti(l, -2, static_cast<int>(i + 1));
    }
    lua_setreadonly(l, -1, true);
    lua_setfield(l, methods - 1, "Cars");
    lua_pop(l, 1); // the methods' metatable
    lua_setreadonly(l, -1, true);
}

int car_call(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view name) {
    const auto* c = car_data(impl, id);
    if (!c) return -1;
    if (const int n = car_data_call(l, impl, *c, name); n >= 0) return n;
    if (name == "Loads") {
        push_list_begin(l, c->loads.size());
        int n = 0;
        for (const auto& [cargo, mass] : c->loads) {
            lua_createtable(l, 0, 2);
            push_string(l, "Cargo", cargo);
            push_number(l, "Mass", mass);
            lua_setreadonly(l, -1, true);
            lua_rawseti(l, -2, ++n);
        }
        return 1;
    }
    // Its mods' components (stage 5, §6.4): object_modules.cpp.
    return car_components_call(l, impl, id, name);
}

int trains_all(lua_State* l) {
    auto& impl = impl_of(l);
    const auto& all = trains_now(impl);
    push_list_begin(l, all.size());
    int n = 0;
    for (const auto& t : all) {
        impl.host->push_handle(l, ws_of(impl).train, t.number);
        lua_rawseti(l, -2, ++n);
    }
    return 1;
}

int trains_get(lua_State* l) {
    auto& impl = impl_of(l);
    const double number = luaL_checknumber(l, 1);
    trains_now(impl);
    if (number < 0.0 || !lookup(*ws_of(impl).trains, ws_of(impl).train_at, static_cast<std::uint64_t>(number))) {
        lua_pushnil(l);
        return 1;
    }
    impl.host->push_handle(l, ws_of(impl).train, static_cast<std::uint64_t>(number));
    return 1;
}

int trains_car(lua_State* l) {
    auto& impl = impl_of(l);
    const double id = luaL_checknumber(l, 1);
    trains_now(impl);
    if (id < 0.0 || !ws_of(impl).car_at.contains(static_cast<std::uint64_t>(id))) {
        lua_pushnil(l);
        return 1;
    }
    impl.host->push_handle(l, ws_of(impl).car, static_cast<std::uint64_t>(id));
    return 1;
}

int trains_near(lua_State* l) {
    auto& impl = impl_of(l);
    const auto point = to_point(l, 1);
    const double radius = luaL_checknumber(l, 2);
    lua_createtable(l, 0, 0);
    int n = 0;
    for (const auto& t : trains_now(impl)) {
        bool near_it = false;
        for (const auto& c : t.cars) {
            if (c.place && c.place->position && distance2(*c.place->position, point) <= radius * radius) near_it = true;
        }
        for (const auto* end : {&t.head, &t.rear}) {
            if (*end && (*end)->position && distance2(*(*end)->position, point) <= radius * radius) near_it = true;
        }
        if (!near_it) continue;
        impl.host->push_handle(l, ws_of(impl).train, t.number);
        lua_rawseti(l, -2, ++n);
    }
    return 1;
}

int trains_couple(lua_State* l) {
    const TrainData a = train_arg(l, 1);
    const TrainData b = train_arg(l, 2);
    if (a.number == b.number) raise(l, tr("trains.Couple: two different trains expected"));
    return train_command(l, "trains.Couple", 3, "train.couple", a, "structure", trf("trains %u and %u", a.number, b.number),
                         {static_cast<double>(b.number), static_cast<double>(a.number)}, tr("its cars"), b.number);
}

// --- players --------------------------------------------------------------------------

int player_get(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    const auto* p = player_data(impl, id);
    if (!p) return 0;
    switch (key_index(key, {"Nick", "Role", "Connected", "Seat", "Position"})) {
    case 0: lua_pushlstring(l, p->nick.data(), p->nick.size()); return 1;
    case 1: lua_pushlstring(l, p->role.data(), p->role.size()); return 1;
    case 2: lua_pushboolean(l, p->connected && !ws_of(impl).gone_players.contains(id)); return 1;
    case 3:
        if (p->seat != 0 && car_data(impl, p->seat)) impl.host->push_handle(l, ws_of(impl).car, p->seat);
        else lua_pushnil(l);
        return 1;
    case 4: push_point(l, p->position); return 1;
    default: return 0;
    }
}

int player_call(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view name) {
    const auto* p = player_data(impl, id);
    if (!p) return -1;
    auto& w = ws_of(impl);
    switch (key_index(name, {"OwnedTrains", "CrewTrain", "Message"})) {
    case 0: {
        lua_createtable(l, 0, 0);
        int n = 0;
        for (const auto& t : trains_now(impl)) {
            if (std::find(t.owners.begin(), t.owners.end(), id) == t.owners.end()) continue;
            impl.host->push_handle(l, w.train, t.number);
            lua_rawseti(l, -2, ++n);
        }
        return 1;
    }
    case 1:
        for (const auto& t : trains_now(impl)) {
            for (const auto& m : t.crew) {
                if (m.player != id) continue;
                impl.host->push_handle(l, w.train, t.number);
                lua_pushlstring(l, m.role.data(), m.role.size());
                return 2;
            }
        }
        lua_pushnil(l);
        lua_pushnil(l);
        return 2;
    case 2: {
        // The mod's own, at once (§2.3): the console's `say`.
        if (impl.side != Side::server) raise(l, tr("player:Message is the server's: ask the server through net"));
        const auto* running = impl.mod_of(l);
        if (!running || !running->source.manifest.has(Permission::players)) raise(l, tr("the mod has no permission 'players' (mod.json5)"));
        std::size_t length = 0;
        const char* text = luaL_checklstring(l, 2, &length);
        if (length > 1024) raise(l, tr("player:Message: at most 1024 bytes"));
        const std::string kind = luaL_optstring(l, 3, "line");
        if (kind != "box" && kind != "hint" && kind != "line") raise(l, tr("player:Message: kind \"box\", \"hint\" or \"line\" expected"));
        std::string error;
        const bool sent = impl.world_data && impl.world_data->message(id, std::string(text, length), kind, error);
        lua_pushboolean(l, sent);
        if (sent) return 1;
        lua_pushlstring(l, error.data(), error.size());
        return 2;
    }
    default: return -1;
    }
}

int players_server_only(lua_State* l, const char* what) {
    if (impl_of(l).side != Side::server) raise(l, trf("%s is the server's: players.Local is this side's own player", what));
    return 0;
}

int players_all(lua_State* l) {
    players_server_only(l, "players.All");
    auto& impl = impl_of(l);
    const auto& all = players_now(impl);
    push_list_begin(l, all.size());
    int n = 0;
    for (const auto& p : all) {
        impl.host->push_handle(l, ws_of(impl).player, p.id);
        lua_rawseti(l, -2, ++n);
    }
    return 1;
}

int players_get(lua_State* l) {
    players_server_only(l, "players.Get");
    auto& impl = impl_of(l);
    const auto id = static_cast<std::uint64_t>(luaL_checknumber(l, 1));
    if (!lookup(players_now(impl), ws_of(impl).player_at, id)) lua_pushnil(l);
    else impl.host->push_handle(l, ws_of(impl).player, id);
    return 1;
}

int players_by_nick(lua_State* l) {
    players_server_only(l, "players.ByNick");
    auto& impl = impl_of(l);
    const std::string_view nick = luaL_checkstring(l, 1);
    for (const auto& p : players_now(impl)) {
        if (p.nick == nick) {
            impl.host->push_handle(l, ws_of(impl).player, p.id);
            return 1;
        }
    }
    lua_pushnil(l);
    return 1;
}

int players_index(lua_State* l) {
    auto& impl = impl_of(l);
    const std::string_view key = luaL_checkstring(l, 2);
    if (key == "Local") {
        const auto id = impl.world_data ? impl.world_data->local_player() : 0;
        if (impl.side == Side::client && id != 0 && lookup(players_now(impl), ws_of(impl).player_at, id)) impl.host->push_handle(l, ws_of(impl).player, id);
        else lua_pushnil(l);
        return 1;
    }
    raise(l, trf("players has no member '%s'", std::string(key).c_str()));
}

// --- track ----------------------------------------------------------------------------

int switch_get(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    const auto* s = lookup(switches_now(impl), ws_of(impl).switch_at, id);
    if (!s) return 0;
    switch (key_index(key, {"Branch", "Branches", "Locked", "Held", "Occupied", "Position"})) {
    case 0: lua_pushnumber(l, s->branch); return 1;
    case 1: lua_pushnumber(l, s->branches); return 1;
    case 2: lua_pushboolean(l, s->locked); return 1;
    case 3: lua_pushboolean(l, s->held); return 1;
    case 4: lua_pushboolean(l, s->occupied); return 1;
    case 5: push_point(l, s->position); return 1;
    default: return 0;
    }
}

int switch_call(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view name) {
    const auto* s = lookup(switches_now(impl), ws_of(impl).switch_at, id);
    if (!s) return -1;
    const auto label = trf("switch %llu", static_cast<unsigned long long>(id));
    if (name == "Throw") {
        const double branch = luaL_checknumber(l, 2);
        if (branch < 0.0 || branch >= s->branches || branch != std::floor(branch))
            raise(l, trf("switch:Throw: a branch from 0 to %u expected", s->branches > 0 ? s->branches - 1 : 0));
        return track_command(l, "switch:Throw", 4, "switch.throw", "switch " + std::to_string(id), label, {branch, static_cast<double>(id)});
    }
    if (name == "Lock") {
        luaL_checktype(l, 2, LUA_TBOOLEAN);
        return track_command(l, "switch:Lock", 4, "switch.lock", "switch " + std::to_string(id) + " lock", label,
                             {lua_toboolean(l, 2) != 0, static_cast<double>(id)});
    }
    return -1;
}

int signal_get(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    const auto* s = lookup(signals_now(impl), ws_of(impl).signal_at, id);
    if (!s) return 0;
    switch (key_index(key, {"Name", "Aspect", "Mode", "Dispatcher", "Position", "Place"})) {
    case 0: lua_pushlstring(l, s->name.data(), s->name.size()); return 1;
    case 1: lua_pushlstring(l, s->aspect.data(), s->aspect.size()); return 1;
    case 2: lua_pushlstring(l, s->mode.data(), s->mode.size()); return 1;
    case 3: lua_pushboolean(l, s->dispatcher); return 1;
    case 4: push_point(l, s->position); return 1;
    case 5: push_place(l, s->place); return 1;
    default: return 0;
    }
}

int signal_call(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view name) {
    const auto* s = lookup(signals_now(impl), ws_of(impl).signal_at, id);
    if (!s) return -1;
    const auto target = "signal " + std::to_string(id);
    const auto label = s->name.empty() ? trf("signal %llu", static_cast<unsigned long long>(id)) : trf("signal %s", s->name.c_str());
    const double item = static_cast<double>(id);
    switch (key_index(name, {"SetAspect", "Open", "Auto", "Close", "Default"})) {
    case 0: {
        const std::string aspect = luaL_checkstring(l, 2);
        return track_command(l, "signal:SetAspect", 4, "signal.aspect", target, label, {aspect, item});
    }
    case 1: return track_command(l, "signal:Open", 4, "signal.open", target, label, {std::string("open"), item});
    case 2: return track_command(l, "signal:Auto", 4, "signal.auto", target, label, {std::string("auto"), item});
    case 3: return track_command(l, "signal:Close", 4, "signal.close", target, label, {std::string("close"), item});
    case 4: return track_command(l, "signal:Default", 4, "signal.default", target, label, {std::string("default"), item});
    default: return -1;
    }
}

int segment_get(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    const auto* s = segment_data(impl, id);
    if (!s) return 0;
    auto& w = ws_of(impl);
    switch (key_index(key, {"Train", "Route", "Back", "Hold", "Rear", "Priority", "State", "Why"})) {
    case 0: impl.host->push_handle(l, w.train, s->train); return 1;
    case 1:
        if (lookup(routes_now(impl), w.route_at, s->route)) impl.host->push_handle(l, w.station_route, s->route);
        else lua_pushnil(l);
        return 1;
    case 2: lua_pushboolean(l, s->back); return 1;
    case 3: lua_pushboolean(l, s->hold); return 1;
    case 4: lua_pushboolean(l, s->rear); return 1;
    case 5: lua_pushnumber(l, s->priority); return 1;
    case 6: lua_pushlstring(l, s->state.data(), s->state.size()); return 1;
    case 7:
        if (s->why.empty()) lua_pushnil(l);
        else lua_pushlstring(l, s->why.data(), s->why.size());
        return 1;
    default: return 0;
    }
}

int segment_call(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view name) {
    if (!segment_data(impl, id) || name != "Cancel") return -1;
    return track_command(l, "segment:Cancel", 4, "segment.cancel", "segment " + std::to_string(id), trf("segment %llu", static_cast<unsigned long long>(id)),
                         {std::string("cancel"), static_cast<double>(id)});
}

int platform_get(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    const auto* p = lookup(platforms_now(impl), ws_of(impl).platform_at, id);
    if (!p) return 0;
    switch (key_index(key, {"Name", "Station", "Length", "Place"})) {
    case 0: lua_pushlstring(l, p->name.data(), p->name.size()); return 1;
    case 1: lua_pushlstring(l, p->station.data(), p->station.size()); return 1;
    case 2: lua_pushnumber(l, p->length); return 1;
    case 3: push_place(l, p->place); return 1;
    default: return 0;
    }
}

int route_get(lua_State* l, ModHost::Impl& impl, const std::uint64_t id, const std::string_view key) {
    const auto* r = lookup(routes_now(impl), ws_of(impl).route_at, id);
    if (!r) return 0;
    switch (key_index(key, {"Name", "Station", "From", "To", "Flags", "Laid"})) {
    case 0: lua_pushlstring(l, r->name.data(), r->name.size()); return 1;
    case 1: lua_pushlstring(l, r->station.data(), r->station.size()); return 1;
    case 2: lua_pushlstring(l, r->from.data(), r->from.size()); return 1;
    case 3: lua_pushlstring(l, r->to.data(), r->to.size()); return 1;
    case 4: lua_pushnumber(l, r->flags); return 1;
    case 5: lua_pushboolean(l, r->laid); return 1;
    default: return 0;
    }
}

int track_locate(lua_State* l) {
    auto& impl = impl_of(l);
    const auto point = to_point(l, 1);
    push_place(l, impl.world_data ? impl.world_data->locate(point) : std::nullopt);
    return 1;
}

template <class T>
int push_handles(lua_State* l, ModHost::Impl& impl, const std::vector<T>& list, const int kind, const std::function<bool(const T&)>& keep = {}) {
    lua_createtable(l, keep ? 0 : static_cast<int>(list.size()), 0);
    int n = 0;
    for (const auto& item : list) {
        if (keep && !keep(item)) continue;
        impl.host->push_handle(l, kind, item.id);
        lua_rawseti(l, -2, ++n);
    }
    return 1;
}

int track_switch(lua_State* l) {
    auto& impl = impl_of(l);
    const auto id = static_cast<std::uint64_t>(luaL_checknumber(l, 1));
    if (lookup(switches_now(impl), ws_of(impl).switch_at, id)) impl.host->push_handle(l, ws_of(impl).switch_, id);
    else lua_pushnil(l);
    return 1;
}

int track_switches(lua_State* l) {
    auto& impl = impl_of(l);
    return push_handles(l, impl, switches_now(impl), ws_of(impl).switch_);
}

int track_switches_near(lua_State* l) {
    auto& impl = impl_of(l);
    const auto point = to_point(l, 1);
    const double radius = luaL_checknumber(l, 2);
    return push_handles<SwitchData>(l, impl, switches_now(impl), ws_of(impl).switch_,
                                    [&](const SwitchData& s) { return s.position && distance2(*s.position, point) <= radius * radius; });
}

int track_signal(lua_State* l) {
    auto& impl = impl_of(l);
    const auto& all = signals_now(impl);
    if (lua_isnumber(l, 1)) {
        const auto id = static_cast<std::uint64_t>(lua_tonumber(l, 1));
        if (lookup(all, ws_of(impl).signal_at, id)) impl.host->push_handle(l, ws_of(impl).signal, id);
        else lua_pushnil(l);
        return 1;
    }
    const std::string_view name = luaL_checkstring(l, 1);
    for (const auto& s : all) {
        if (s.name == name) {
            impl.host->push_handle(l, ws_of(impl).signal, s.id);
            return 1;
        }
    }
    lua_pushnil(l);
    return 1;
}

int track_signals(lua_State* l) {
    auto& impl = impl_of(l);
    const std::string filter = core::fold_case(luaL_optstring(l, 1, ""));
    return push_handles<SignalData>(l, impl, signals_now(impl), ws_of(impl).signal,
                                    [&](const SignalData& s) { return filter.empty() || core::fold_case(s.name).find(filter) != std::string::npos; });
}

int track_stations(lua_State* l) {
    auto& impl = impl_of(l);
    const auto stations = impl.world_data ? impl.world_data->stations() : std::vector<std::string>{};
    push_list_begin(l, stations.size());
    int n = 0;
    for (const auto& s : stations) {
        lua_pushlstring(l, s.data(), s.size());
        lua_rawseti(l, -2, ++n);
    }
    return 1;
}

int track_routes(lua_State* l) {
    auto& impl = impl_of(l);
    const std::string_view station = luaL_checkstring(l, 1);
    const std::string filter = core::fold_case(luaL_optstring(l, 2, ""));
    return push_handles<StationRouteData>(l, impl, routes_now(impl), ws_of(impl).station_route, [&](const StationRouteData& r) {
        return r.station == station && (filter.empty() || core::fold_case(r.name).find(filter) != std::string::npos);
    });
}

int track_next(lua_State* l) {
    auto& impl = impl_of(l);
    const auto& t = train_arg(l, 1);
    bool back = false;
    if (lua_istable(l, 2)) {
        lua_getfield(l, 2, "Back");
        back = lua_toboolean(l, -1) != 0;
        lua_pop(l, 1);
    }
    const auto choices = impl.world_data ? impl.world_data->next(t.number, back) : std::vector<RouteChoiceData>{};
    auto& w = ws_of(impl);
    routes_now(impl);
    lua_createtable(l, static_cast<int>(choices.size()), 0);
    int n = 0;
    for (const auto& c : choices) {
        if (!lookup(*w.routes, w.route_at, c.route)) continue;
        lua_createtable(l, 0, 7);
        impl.host->push_handle(l, w.station_route, c.route);
        lua_setfield(l, -2, "Route");
        push_bool(l, "Back", c.back);
        push_bool(l, "Rear", c.rear);
        push_bool(l, "MainTrack", c.main_track);
        push_bool(l, "WrongTrack", c.wrong_track);
        if (c.track_length) push_number(l, "TrackLength", *c.track_length);
        push_number(l, "Distance", c.distance);
        lua_setreadonly(l, -1, true);
        lua_rawseti(l, -2, ++n);
    }
    return 1;
}

int track_queue_segment(lua_State* l) {
    auto& impl = impl_of(l);
    const auto& t = train_arg(l, 1);
    auto& w = ws_of(impl);
    const auto route = id_of(l, 2, w.station_route, "StationRoute");
    if (!lookup(routes_now(impl), w.route_at, route)) raise(l, trf("track.QueueSegment: no station route %llu", static_cast<unsigned long long>(route)));
    bool back = false, hold = false, rear = false;
    double priority = 0.0;
    if (lua_istable(l, 3)) {
        const auto flag = [l](const char* key) {
            lua_getfield(l, 3, key);
            const bool v = lua_toboolean(l, -1) != 0;
            lua_pop(l, 1);
            return v;
        };
        back = flag("Back");
        hold = flag("Hold");
        rear = flag("Rear");
        lua_getfield(l, 3, "Priority");
        priority = lua_isnil(l, -1) ? 0.0 : luaL_checknumber(l, -1);
        lua_pop(l, 1);
        if (priority < 0.0 || priority > 1000.0) raise(l, tr("track.QueueSegment: Priority from 0 to 1000 expected"));
    }
    auto& mod = maker(l, "track.QueueSegment", Permission::track);
    // A mod's queued segments: 64 at once (§1.6); each its own (no conflict).
    const std::string by = "mod " + mod.id();
    std::size_t queued = 0;
    for (const auto& s : segments_now(impl)) queued += s.by == by && s.state != "passed";
    for (const auto& r : impl.commands) queued += !r.decided && r.mod == mod.key && r.command.kind == "track.segment";
    static std::uint64_t made = 0;
    impl.push_command(l, mod,
                      {.phase = 4,
                       .kind = "track.segment",
                       .target = "segment new " + std::to_string(++made),
                       .label = trf("train %u: segment %llu", t.number, static_cast<unsigned long long>(route)),
                       .arguments = {static_cast<double>(route), static_cast<double>(t.number), back, hold, rear, priority}});
    if (queued >= 64)
        impl.decide(impl.commands.back(), {.ok = false, .refusal = Refusal::limit, .reason = trf("mod %s: 64 queued segments at once", mod.id().c_str())});
    return 1;
}

int track_segments(lua_State* l) {
    auto& impl = impl_of(l);
    return push_handles(l, impl, segments_now(impl), ws_of(impl).segment);
}

int track_route_to(lua_State* l) {
    const auto& t = train_arg(l, 1);
    luaL_checktype(l, 2, LUA_TTABLE);
    auto& impl = impl_of(l);
    std::string names;
    const int n = lua_objlen(l, 2);
    if (n == 0) raise(l, tr("track.RouteTo: one signal or more expected"));
    for (int k = 1; k <= n; ++k) {
        lua_rawgeti(l, 2, k);
        std::string name;
        if (lua_isstring(l, -1)) name = lua_tostring(l, -1);
        else if (auto* h = to_handle(l, -1); h && h->kind == ws_of(impl).signal) {
            if (const auto* s = lookup(signals_now(impl), ws_of(impl).signal_at, h->id)) name = s->name;
        }
        lua_pop(l, 1);
        if (name.empty() || name.find(' ') != std::string::npos) raise(l, tr("track.RouteTo: signals or their names (without spaces) expected"));
        names += (names.empty() ? "" : " ") + name;
    }
    return track_command(l, "track.RouteTo", 4, "track.route", "train " + std::to_string(t.number) + " route", trf("train %u", t.number),
                         {names, static_cast<double>(t.number)});
}

int track_cancel_route(lua_State* l) {
    const auto& t = train_arg(l, 1);
    return track_command(l, "track.CancelRoute", 4, "track.cancel_route", "train " + std::to_string(t.number) + " route", trf("train %u", t.number),
                         {std::string("cancel"), static_cast<double>(t.number)});
}

int track_platforms(lua_State* l) {
    auto& impl = impl_of(l);
    const std::string station = luaL_optstring(l, 1, "");
    return push_handles<PlatformData>(l, impl, platforms_now(impl), ws_of(impl).platform,
                                      [&](const PlatformData& p) { return station.empty() || p.station == station; });
}


int track_platform_at(lua_State* l) {
    auto& impl = impl_of(l);
    if (const auto* p = platform_at(impl, to_place(l, 1))) impl.host->push_handle(l, ws_of(impl).platform, p->id);
    else lua_pushnil(l);
    return 1;
}

int track_station_at(lua_State* l) {
    auto& impl = impl_of(l);
    if (const auto* p = platform_at(impl, to_place(l, 1)); p && !p->station.empty()) lua_pushlstring(l, p->station.data(), p->station.size());
    else lua_pushnil(l);
    return 1;
}

// --- world (stage 2: the route, the weather, the ground) -------------------------

int world_ground_height(lua_State* l) {
    auto& impl = impl_of(l);
    const auto p = to_point(l, 1);
    const auto h = impl.world_data ? impl.world_data->ground_height(p.x, p.z) : std::nullopt;
    if (h) lua_pushnumber(l, *h);
    else lua_pushnil(l);
    return 1;
}

// The terrain only (stage 2): marched in 2 m steps, then halved down to 1 cm.
int world_raycast(lua_State* l) {
    auto& impl = impl_of(l);
    const auto from = to_point(l, 1);
    const auto direction = to_point(l, 2);
    const double length = luaL_checknumber(l, 3);
    if (!(length > 0.0 && length <= 10000.0)) raise(l, tr("world.Raycast: a length from 0 to 10000 m expected"));
    const double norm = std::sqrt(direction.x * direction.x + direction.y * direction.y + direction.z * direction.z);
    if (!(norm > 1e-9)) raise(l, tr("world.Raycast: a direction that is not zero expected"));
    const Point d{direction.x / norm, direction.y / norm, direction.z / norm};
    const auto at = [&](const double s) { return Point{from.x + d.x * s, from.y + d.y * s, from.z + d.z * s}; };
    const auto below = [&](const double s) {
        const auto p = at(s);
        const auto h = impl.world_data ? impl.world_data->ground_height(p.x, p.z) : std::nullopt;
        return h && p.y <= *h;
    };
    if (!impl.world_data || below(0.0)) {
        lua_pushnil(l);
        return 1;
    }
    double hit = -1.0, previous = 0.0;
    for (double s = 2.0;; s += 2.0) {
        const double here = std::min(s, length);
        if (below(here)) {
            double lo = previous, hi = here;
            while (hi - lo > 0.01) {
                const double mid = (lo + hi) / 2.0;
                (below(mid) ? hi : lo) = mid;
            }
            hit = hi;
            break;
        }
        previous = here;
        if (here >= length) break;
    }
    if (hit < 0.0) {
        lua_pushnil(l);
        return 1;
    }
    const auto p = at(hit);
    // The normal from the heights around.
    const auto height = [&](const double x, const double z) { return impl.world_data->ground_height(x, z).value_or(p.y); };
    const double dx = height(p.x + 1.0, p.z) - height(p.x - 1.0, p.z);
    const double dz = height(p.x, p.z + 1.0) - height(p.x, p.z - 1.0);
    const double nx = -dx / 2.0, ny = 1.0, nz = -dz / 2.0;
    const double nn = std::sqrt(nx * nx + ny * ny + nz * nz);
    lua_createtable(l, 0, 4);
    push_vector(l, p.x, p.y, p.z);
    lua_setfield(l, -2, "Position");
    lua_pushvector(l, static_cast<float>(nx / nn), static_cast<float>(ny / nn), static_cast<float>(nz / nn));
    lua_setfield(l, -2, "Normal");
    push_number(l, "Distance", hit);
    push_bool(l, "Terrain", true);
    lua_setreadonly(l, -1, true);
    return 1;
}

int world_to_lat_lon(lua_State* l) {
    auto& impl = impl_of(l);
    const auto p = to_point(l, 1);
    const auto ll = impl.world_data ? impl.world_data->lat_lon(p) : std::nullopt;
    if (!ll) {
        lua_pushnil(l);
        return 1;
    }
    lua_pushnumber(l, ll->first);
    lua_pushnumber(l, ll->second);
    return 2;
}

int world_set_weather(lua_State* l) {
    auto& mod = maker(l, "world.SetWeather", Permission::world);
    const std::string kind = luaL_checkstring(l, 1);
    if (kind != "clear" && kind != "rain" && kind != "snow" && kind != "storm")
        raise(l, tr("world.SetWeather: \"clear\", \"rain\", \"snow\" or \"storm\" expected"));
    bool dynamic = false;
    if (lua_istable(l, 2)) {
        lua_getfield(l, 2, "Dynamic");
        dynamic = lua_toboolean(l, -1) != 0;
        lua_pop(l, 1);
    }
    impl_of(l).push_command(l, mod, {.phase = 1, .kind = "world.weather", .target = "world.weather", .label = "the weather",
                                     .arguments = {dynamic ? std::string("dynamic") : kind}});
    return 1;
}

int world_set_season(lua_State* l) {
    auto& mod = maker(l, "world.SetSeason", Permission::world);
    const std::string season = luaL_checkstring(l, 1);
    if (season != "spring" && season != "summer" && season != "autumn" && season != "winter")
        raise(l, tr("world.SetSeason: \"spring\", \"summer\", \"autumn\" or \"winter\" expected"));
    impl_of(l).push_command(l, mod, {.phase = 1, .kind = "world.season", .target = "world.season", .label = "the season", .arguments = {season}});
    return 1;
}

void push_weather(lua_State* l, const WeatherData& w) {
    lua_createtable(l, 0, 2);
    push_string(l, "Kind", w.kind);
    push_bool(l, "Dynamic", w.dynamic);
    lua_setreadonly(l, -1, true);
}

int world_index(lua_State* l) {
    auto& impl = impl_of(l);
    const std::string key = luaL_checkstring(l, 2);
    if (key == "Route") {
        auto& w = ws_of(impl);
        if (!w.route) w.route = impl.world_data ? impl.world_data->route() : RouteInfo{};
        lua_createtable(l, 0, 3);
        push_string(l, "Id", w.route->id);
        push_string(l, "Name", w.route->name);
        push_string(l, "Folder", w.route->folder);
        lua_setreadonly(l, -1, true);
        return 1;
    }
    if (key == "Weather") {
        push_weather(l, weather_now(impl));
        return 1;
    }
    if (key == "Season") {
        const auto& season = weather_now(impl).season;
        lua_pushlstring(l, season.data(), season.size());
        return 1;
    }
    raise(l, trf("world has no member '%s'", key.c_str()));
}

void finish_module(lua_State* l, lua_CFunction index, const char* name) {
    lua_createtable(l, 0, 2);
    lua_pushcfunction(l, index, name);
    lua_setfield(l, -2, "__index");
    lua_pushstring(l, "locked");
    lua_setfield(l, -2, "__metatable");
    lua_setreadonly(l, -1, true);
    lua_setmetatable(l, -2);
    lua_setreadonly(l, -1, true);
}

// --- the events of the last tick ------------------------------------------------

bool connected(const ModHost::Impl& impl, const std::initializer_list<std::uint64_t> events) {
    for (const auto e : events) {
        const auto it = impl.events.find(e);
        if (it != impl.events.end() && !it->second.connections.empty()) return true;
    }
    return false;
}

std::uint64_t crew_hash(const TrainData& t) {
    std::uint64_t h = 1469598103934665603ull;
    const auto mix = [&h](const std::uint64_t v) { h = (h ^ v) * 1099511628211ull; };
    for (const auto o : t.owners) mix(o);
    mix(0xffff);
    for (const auto& m : t.crew) {
        mix(m.player);
        mix(m.role == "driver" ? 1 : 2);
        mix(m.cab);
    }
    return h;
}

void fire_handle(ModHost::Impl& impl, const std::uint64_t event, const int kind, const std::uint64_t id) {
    impl.fire(event, [&impl, kind, id](lua_State* l) {
        impl.host->push_handle(l, kind, id);
        return 1;
    });
}

void compare_trains(ModHost::Impl& impl) {
    auto& w = ws_of(impl);
    if (!connected(impl, {w.added, w.removed, w.coupled, w.parted, w.stopped, w.started, w.kind_changed, w.crew_changed})) {
        w.seen_trains = false;
        return;
    }
    if (w.quiet && w.seen_trains) return;
    const auto& now = trains_now(impl);
    std::map<std::uint64_t, WorldState::TrainSeen> next;
    for (const auto& t : now) next[t.number] = {t, std::abs(t.speed) > 0.1};
    if (!w.seen_trains) {
        w.last_trains = std::move(next);
        w.seen_trains = true;
        return;
    }
    // Where each car was.
    std::unordered_map<std::uint64_t, std::uint64_t> was;
    for (const auto& [number, seen] : w.last_trains) {
        for (const auto& c : seen.data.cars) was[c.id] = number;
    }
    // Gone first: their handles still read this slot.
    std::vector<std::uint64_t> gone;
    for (const auto& [number, seen] : w.last_trains) {
        if (!next.contains(number)) {
            gone.push_back(number);
            w.gone_trains[number] = seen.data;
        }
    }
    for (const auto number : gone) fire_handle(impl, w.removed, w.train, number);
    for (const auto& [number, seen] : next) {
        const auto before = w.last_trains.find(number);
        if (before == w.last_trains.end()) {
            // New: parted from a train that is still there, else added.
            std::uint64_t from = 0;
            for (const auto& c : seen.data.cars) {
                if (const auto it = was.find(c.id); it != was.end() && next.contains(it->second)) from = it->second;
            }
            if (from != 0) {
                impl.fire(w.parted, [&impl, &w, from, number](lua_State* l) {
                    impl.host->push_handle(l, w.train, from);
                    impl.host->push_handle(l, w.train, number);
                    return 2;
                });
            } else {
                fire_handle(impl, w.added, w.train, number);
            }
            continue;
        }
        // Cars taken in from another train.
        std::vector<std::uint64_t> taken;
        for (const auto& c : seen.data.cars) {
            if (const auto it = was.find(c.id); it != was.end() && it->second != number) taken.push_back(c.id);
        }
        if (!taken.empty()) {
            impl.fire(w.coupled, [&impl, &w, number, &taken](lua_State* l) {
                impl.host->push_handle(l, w.train, number);
                lua_createtable(l, static_cast<int>(taken.size()), 0);
                int n = 0;
                for (const auto id : taken) {
                    impl.host->push_handle(l, w.car, id);
                    lua_rawseti(l, -2, ++n);
                }
                return 2;
            });
        }
        if (before->second.data.kind != seen.data.kind) {
            const std::string old = before->second.data.kind;
            impl.fire(w.kind_changed, [&impl, &w, number, &old](lua_State* l) {
                impl.host->push_handle(l, w.train, number);
                lua_pushlstring(l, old.data(), old.size());
                return 2;
            });
        }
        if (crew_hash(before->second.data) != crew_hash(seen.data)) fire_handle(impl, w.crew_changed, w.train, number);
        if (before->second.moving && !seen.moving) fire_handle(impl, w.stopped, w.train, number);
        if (!before->second.moving && seen.moving) fire_handle(impl, w.started, w.train, number);
    }
    w.last_trains = std::move(next);
}

void compare_track(ModHost::Impl& impl) {
    auto& w = ws_of(impl);
    if (w.quiet && w.seen_switches) {
    } else if (connected(impl, {w.switch_changed})) {
        std::map<std::uint64_t, std::pair<std::uint32_t, bool>> next;
        for (const auto& s : switches_now(impl)) next[s.id] = {s.branch, s.locked};
        if (w.seen_switches) {
            for (const auto& [id, state] : next) {
                if (const auto it = w.last_switches.find(id); it != w.last_switches.end() && it->second != state)
                    fire_handle(impl, w.switch_changed, w.switch_, id);
            }
        }
        w.last_switches = std::move(next);
        w.seen_switches = true;
    } else {
        w.seen_switches = false;
    }
    if (w.quiet && w.seen_signals) {
    } else if (connected(impl, {w.signal_changed})) {
        std::map<std::uint64_t, std::string> next;
        for (const auto& s : signals_now(impl)) next[s.id] = s.aspect;
        if (w.seen_signals) {
            for (const auto& [id, aspect] : next) {
                const auto it = w.last_signals.find(id);
                if (it == w.last_signals.end() || it->second == aspect) continue;
                const std::string old = it->second;
                impl.fire(w.signal_changed, [&impl, &w, id, &old](lua_State* l) {
                    impl.host->push_handle(l, w.signal, id);
                    lua_pushlstring(l, old.data(), old.size());
                    return 2;
                });
            }
        }
        w.last_signals = std::move(next);
        w.seen_signals = true;
    } else {
        w.seen_signals = false;
    }
    if (w.quiet && w.seen_segments) {
    } else if (connected(impl, {w.segment_changed})) {
        std::map<std::uint64_t, SegmentData> next;
        for (const auto& s : segments_now(impl)) next[s.id] = s;
        if (w.seen_segments) {
            // Gone: passed when it was left behind, else cancelled.
            for (const auto& [id, s] : w.last_segments) {
                if (next.contains(id)) continue;
                auto last = s;
                last.state = s.state == "passed" ? "passed" : "cancelled";
                if (s.state == "passed") continue; // told when it passed
                w.gone_segments[id] = std::move(last);
                fire_handle(impl, w.segment_changed, w.segment, id);
            }
            for (const auto& [id, s] : next) {
                const auto it = w.last_segments.find(id);
                if (it == w.last_segments.end() || it->second.state != s.state) fire_handle(impl, w.segment_changed, w.segment, id);
            }
        }
        w.last_segments = std::move(next);
        w.seen_segments = true;
    } else {
        w.seen_segments = false;
    }
}

void compare_players(ModHost::Impl& impl) {
    auto& w = ws_of(impl);
    if (impl.side != Side::server || !connected(impl, {w.joined, w.left, w.role_changed})) {
        w.seen_players = false;
        return;
    }
    if (w.quiet && w.seen_players) return;
    std::map<std::uint64_t, PlayerData> next;
    for (const auto& p : players_now(impl)) {
        if (p.connected) next[p.id] = p;
    }
    if (w.seen_players) {
        for (const auto& [id, p] : w.last_players) {
            if (next.contains(id)) continue;
            auto left = p;
            left.connected = false;
            w.gone_players[id] = std::move(left);
            fire_handle(impl, w.left, w.player, id);
        }
        for (const auto& [id, p] : next) {
            const auto it = w.last_players.find(id);
            if (it == w.last_players.end()) {
                fire_handle(impl, w.joined, w.player, id);
            } else if (it->second.role != p.role) {
                const std::string old = it->second.role;
                impl.fire(w.role_changed, [&impl, &w, id, &old](lua_State* l) {
                    impl.host->push_handle(l, w.player, id);
                    lua_pushlstring(l, old.data(), old.size());
                    return 2;
                });
            }
        }
    }
    w.last_players = std::move(next);
    w.seen_players = true;
}

void compare_weather(ModHost::Impl& impl) {
    auto& w = ws_of(impl);
    if (!connected(impl, {w.weather_changed})) {
        w.last_weather.reset();
        return;
    }
    if (w.quiet && w.last_weather) return;
    const auto now = weather_now(impl);
    if (w.last_weather && (w.last_weather->kind != now.kind || w.last_weather->dynamic != now.dynamic || w.last_weather->season != now.season)) {
        impl.fire(w.weather_changed, [&now](lua_State* l) {
            push_weather(l, now);
            return 1;
        });
    }
    w.last_weather = now;
}

// A handle kind of stage 2: found in the slot's world, its members and methods here.
HandleKind kind_of(ModHost::Impl& impl, std::string name, std::function<bool(std::uint64_t)> exists,
                   int (*get)(lua_State*, ModHost::Impl&, std::uint64_t, std::string_view),
                   int (*call)(lua_State*, ModHost::Impl&, std::uint64_t, std::string_view)) {
    HandleKind k;
    k.name = std::move(name);
    k.server_state = true;
    // find: any non-null while the thing is there (its data is read by get).
    k.find = [exists = std::move(exists)](const std::uint64_t id) -> void* {
        static int there = 0;
        return exists(id) ? &there : nullptr;
    };
    auto* i = &impl;
    if (get) k.get = [i, get](lua_State* l, const std::uint64_t id, const std::string_view key) { return get(l, *i, id, key); };
    if (call) k.call = [i, call](lua_State* l, const std::uint64_t id, const std::string_view key) { return call(l, *i, id, key); };
    return k;
}

} // namespace

// --- the host's side of it ---------------------------------------------------------

void open_world(ModHost::Impl& impl) {
    impl.world = std::make_shared<WorldState>();
    auto& w = *impl.world;
    auto* i = &impl;
    w.train = impl.host->add_handle_kind(kind_of(impl, "Train", [i](std::uint64_t id) { return train_data(*i, id) != nullptr; }, train_get, train_call));
    w.car = impl.host->add_handle_kind(kind_of(impl, "Car", [i](std::uint64_t id) { return car_data(*i, id) != nullptr; }, car_get, car_call));
    w.player = impl.host->add_handle_kind(kind_of(impl, "Player", [i](std::uint64_t id) { return player_data(*i, id) != nullptr; }, player_get, player_call));
    w.switch_ = impl.host->add_handle_kind(
        kind_of(impl, "Switch", [i](std::uint64_t id) { return lookup(switches_now(*i), i->world->switch_at, id) != nullptr; }, switch_get, switch_call));
    w.signal = impl.host->add_handle_kind(
        kind_of(impl, "Signal", [i](std::uint64_t id) { return lookup(signals_now(*i), i->world->signal_at, id) != nullptr; }, signal_get, signal_call));
    w.segment = impl.host->add_handle_kind(kind_of(impl, "Segment", [i](std::uint64_t id) { return segment_data(*i, id) != nullptr; }, segment_get, segment_call));
    w.platform = impl.host->add_handle_kind(
        kind_of(impl, "Platform", [i](std::uint64_t id) { return lookup(platforms_now(*i), i->world->platform_at, id) != nullptr; }, platform_get, nullptr));
    w.station_route = impl.host->add_handle_kind(
        kind_of(impl, "StationRoute", [i](std::uint64_t id) { return lookup(routes_now(*i), i->world->route_at, id) != nullptr; }, route_get, nullptr));
    w.added = impl.new_event("trains.Added", EventSide::both);
    w.removed = impl.new_event("trains.Removed", EventSide::both);
    w.coupled = impl.new_event("trains.Coupled", EventSide::both);
    w.parted = impl.new_event("trains.Parted", EventSide::both);
    w.stopped = impl.new_event("trains.Stopped", EventSide::both);
    w.started = impl.new_event("trains.Started", EventSide::both);
    w.kind_changed = impl.new_event("trains.KindChanged", EventSide::both);
    w.crew_changed = impl.new_event("trains.CrewChanged", EventSide::both);
    w.cargo_changed = impl.new_event("trains.CargoChanged", EventSide::server);
    w.spawning = impl.new_event("trains.Spawning", EventSide::server);
    w.switch_changed = impl.new_event("track.SwitchChanged", EventSide::both);
    w.signal_changed = impl.new_event("track.SignalChanged", EventSide::both);
    w.segment_changed = impl.new_event("track.SegmentChanged", EventSide::both);
    w.joined = impl.new_event("players.Joined", EventSide::server);
    w.left = impl.new_event("players.Left", EventSide::server);
    w.role_changed = impl.new_event("players.RoleChanged", EventSide::server);
    w.weather_changed = impl.new_event("world.WeatherChanged", EventSide::both);
}

void world_slot(ModHost::Impl& impl) {
    auto& w = ws_of(impl);
    // The last slot's world dropped (station routes stay: the route's);
    // what left before it forgotten for good.
    for (const auto& [number, _] : w.gone_trains) impl.host->forget(w.train, number);
    for (const auto& [id, _] : w.gone_segments) impl.host->forget(w.segment, id);
    w.gone_trains.clear();
    w.gone_segments.clear();
    w.gone_players.clear();
    w.trains.reset();
    w.players.reset();
    w.switches.reset();
    w.signals.reset();
    w.segments.reset();
    w.platforms.reset();
    w.weather.reset();
    if (!impl.world_data) return;
    compare_trains(impl);
    compare_track(impl);
    compare_players(impl);
    compare_weather(impl);
}

void world_baseline(ModHost::Impl& impl) {
    if (!impl.world_data || !impl.world) return;
    auto& w = ws_of(impl);
    w.trains.reset();
    w.players.reset();
    w.switches.reset();
    w.signals.reset();
    w.segments.reset();
    w.weather.reset();
    w.quiet = true;
    compare_trains(impl);
    compare_track(impl);
    compare_players(impl);
    compare_weather(impl);
    w.quiet = false;
}

std::optional<Outcome> check_rights(ModHost::Impl& impl, const CommandRecord& record) {
    const auto& c = record.command;
    const bool train_kind = c.kind.starts_with("train.");
    if (!train_kind && !c.kind.starts_with("switch.") && !c.kind.starts_with("signal.") && !c.kind.starts_with("segment.")) return std::nullopt;
    if (!impl.world_data) return Outcome{.ok = false, .refusal = Refusal::rule, .reason = tr("this side has no world for the command")};
    auto& w = ws_of(impl);
    if (c.kind.starts_with("switch.")) {
        const auto id = static_cast<std::uint64_t>(std::get<double>(c.arguments.at(1)));
        if (!lookup(switches_now(impl), w.switch_at, id)) return Outcome{.ok = false, .refusal = Refusal::stale, .reason = tr("the object is deleted")};
        return std::nullopt;
    }
    if (c.kind.starts_with("signal.") || c.kind.starts_with("segment.")) return std::nullopt; // the owner tells
    // The trains now, read once a phase.
    if (w.fresh_slot != impl.slots || w.fresh_phase != c.phase) {
        w.fresh = impl.world_data->trains();
        w.fresh_slot = impl.slots;
        w.fresh_phase = c.phase;
    }
    const auto& mod = impl.by_key(record.mod);
    for (const auto [number, version] : {std::pair{record.train, c.version}, std::pair{record.second, record.second_version}}) {
        if (number == 0) continue;
        const auto it = std::find_if(w.fresh.begin(), w.fresh.end(), [number](const TrainData& t) { return t.number == number; });
        if (it == w.fresh.end())
            return Outcome{.ok = false, .refusal = Refusal::stale, .reason = trf("train %u is gone", static_cast<unsigned>(number))};
        if (version && *version != it->version)
            return Outcome{.ok = false, .refusal = Refusal::stale, .reason = trf("train %u changed after the command was made", static_cast<unsigned>(number))};
        // A car's data is the world's rule for the car, not a control of
        // its crew's (§6.5): the mod's `cardata` is enough.
        if (!c.kind.starts_with("train.car_data") && !mod_may_control(*it))
            return Outcome{.ok = false,
                           .refusal = Refusal::rights,
                           .reason = trf("train %u: mod %s has no right to %s", static_cast<unsigned>(number), mod.id().c_str(), record.equipment.c_str())};
    }
    return std::nullopt;
}

void push_trains(lua_State* l, ModHost::Impl& impl, Mod& mod) {
    auto& w = ws_of(impl);
    lua_createtable(l, 0, 15);
    set_function(l, "All", trains_all);
    set_function(l, "Get", trains_get);
    set_function(l, "Near", trains_near);
    set_function(l, "Car", trains_car);
    set_function(l, "Couple", trains_couple, &mod);
    for (const auto& [name, event] : {std::pair{"Added", w.added}, std::pair{"Removed", w.removed}, std::pair{"Coupled", w.coupled},
                                      std::pair{"Parted", w.parted}, std::pair{"Stopped", w.stopped}, std::pair{"Started", w.started},
                                      std::pair{"KindChanged", w.kind_changed}, std::pair{"CrewChanged", w.crew_changed},
                                      std::pair{"CargoChanged", w.cargo_changed}, std::pair{"Spawning", w.spawning}}) {
        impl.push_event(l, event, mod.key);
        lua_setfield(l, -2, name);
    }
    freeze_module(l, "trains", {{"Place", 0}});
}

void push_track(lua_State* l, ModHost::Impl& impl, Mod& mod) {
    auto& w = ws_of(impl);
    lua_createtable(l, 0, 22);
    set_function(l, "Locate", track_locate);
    set_function(l, "Switch", track_switch);
    set_function(l, "Switches", track_switches);
    set_function(l, "SwitchesNear", track_switches_near);
    set_function(l, "Signal", track_signal);
    set_function(l, "Signals", track_signals);
    set_function(l, "Stations", track_stations);
    set_function(l, "Routes", track_routes);
    set_function(l, "Next", track_next);
    set_function(l, "QueueSegment", track_queue_segment, &mod);
    set_function(l, "Segments", track_segments);
    set_function(l, "RouteTo", track_route_to, &mod);
    set_function(l, "CancelRoute", track_cancel_route, &mod);
    set_function(l, "Platforms", track_platforms);
    set_function(l, "PlatformAt", track_platform_at);
    set_function(l, "StationAt", track_station_at);
    for (const auto& [name, event] : {std::pair{"SwitchChanged", w.switch_changed}, std::pair{"SignalChanged", w.signal_changed},
                                      std::pair{"SegmentChanged", w.segment_changed}}) {
        impl.push_event(l, event, mod.key);
        lua_setfield(l, -2, name);
    }
    freeze_module(l, "track", {{"LimitAt", 0}, {"Mileage", 0}});
}

void push_players(lua_State* l, ModHost::Impl& impl, Mod& mod) {
    auto& w = ws_of(impl);
    lua_createtable(l, 0, 6);
    set_function(l, "All", players_all);
    set_function(l, "Get", players_get);
    set_function(l, "ByNick", players_by_nick);
    for (const auto& [name, event] : {std::pair{"Joined", w.joined}, std::pair{"Left", w.left}, std::pair{"RoleChanged", w.role_changed}}) {
        impl.push_event(l, event, mod.key);
        lua_setfield(l, -2, name);
    }
    finish_module(l, players_index, "players.__index");
}

void add_world_members(lua_State* l, ModHost::Impl& impl, Mod& mod) {
    set_function(l, "GroundHeight", world_ground_height);
    set_function(l, "Raycast", world_raycast);
    set_function(l, "ToLatLon", world_to_lat_lon);
    set_function(l, "SetWeather", world_set_weather, &mod);
    set_function(l, "SetSeason", world_set_season, &mod);
    impl.push_event(l, ws_of(impl).weather_changed, mod.key);
    lua_setfield(l, -2, "WeatherChanged");
    finish_module(l, world_index, "world.__index");
}

int ModHost::handle_kind(const std::string_view name) const noexcept {
    const auto& kinds = impl_->kinds;
    for (std::size_t k = 0; k < kinds.size(); ++k) {
        if (kinds[k].name == name) return static_cast<int>(k);
    }
    return -1;
}

void ModHost::train_spawning(TrainDraft& draft) {
    auto& impl = *impl_;
    // Asked from inside a mod's call (no command makes a train today):
    // another mod's code cannot run in the middle of it.
    if (!impl.world || !impl.loaded || impl.side != Side::server || impl.depth > 0) return;
    auto& w = ws_of(impl);
    w.draft = &draft;
    w.draft_serial += 1.0;
    impl.fire(w.spawning, [&draft, serial = w.draft_serial](lua_State* l) {
        push_draft(l, draft, serial);
        return 1;
    });
    w.draft = nullptr;
}

void ModHost::set_world_data(WorldData* data) noexcept {
    impl_->world_data = data;
    auto& w = *impl_->world;
    w.routes.reset();
    w.route.reset();
}

} // namespace openrts::mods
