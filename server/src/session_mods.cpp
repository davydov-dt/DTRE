// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "session_mods.hpp"

#include <algorithm>
#include <cmath>

#include <openrts/assets/height_field.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/signal_config.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/mods/engine_world.hpp>
#include <openrts/net/wire.hpp>
#include <openrts/server/game_server.hpp>
#include <openrts/server/server_route.hpp>
#include <openrts/simulation/car_components.hpp>
#include <openrts/simulation/car_registry.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::server {

using ui::tr;
using ui::trf;

namespace {

constexpr const char* kinds[] = {"static", "player", "traffic", "loose"};
constexpr const char* weathers[] = {"clear", "snow", "rain", "storm"};
constexpr const char* seasons[] = {"spring", "summer", "autumn", "winter"};
constexpr const char* states[] = {"waiting", "set", "partial", "occupied", "passed"};

std::uint64_t mix(std::uint64_t h, const std::uint64_t v) {
    h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    return h;
}

std::uint64_t mix(std::uint64_t h, const std::string_view text) {
    for (const char c : text) h = (h ^ static_cast<unsigned char>(c)) * 0x100000001B3ull;
    return mix(h, text.size());
}

double number_at(const mods::Command& c, const std::size_t at) {
    return at < c.arguments.size() && std::holds_alternative<double>(c.arguments[at]) ? std::get<double>(c.arguments[at]) : 0.0;
}

std::string text_at(const mods::Command& c, const std::size_t at) {
    return at < c.arguments.size() && std::holds_alternative<std::string>(c.arguments[at]) ? std::get<std::string>(c.arguments[at]) : std::string();
}

bool flag_at(const mods::Command& c, const std::size_t at) {
    return at < c.arguments.size() && std::holds_alternative<bool>(c.arguments[at]) && std::get<bool>(c.arguments[at]);
}

mods::Outcome done(const bool ok, const std::string& error) {
    if (ok) return {};
    return {.ok = false, .refusal = mods::Refusal::rule, .reason = error};
}

double span(const simulation::TrackPoint& a, const simulation::TrackPoint& b) {
    const auto pa = mods::engine::to_point(a), pb = mods::engine::to_point(b);
    return std::sqrt((pa.x - pb.x) * (pa.x - pb.x) + (pa.y - pb.y) * (pa.y - pb.y) + (pa.z - pb.z) * (pa.z - pb.z));
}

} // namespace

ModServer::ModServer(GameServer& game, ServerRoute& route) : game_(game), route_(route) {}

ModServer::~ModServer() = default;

mods::RouteInfo ModServer::route() const {
    // The folder (what --route takes) as its id on both sides; the game knows no .trk RouteID.
    return {.id = route_.folder(), .name = route_.folder(), .folder = route_.folder()};
}

mods::WeatherData ModServer::weather() const {
    const auto& w = game_.weather();
    const auto season = game_.season();
    return {.kind = weathers[w.weather < 4 ? w.weather : 0], .dynamic = w.dynamic != 0, .season = seasons[season < 4 ? season : 1]};
}

// The engine's own components of a car (stage 6) as the server keeps its
// looks: the doors' sides, the pantographs, the lamps (no cargo here: the
// players' cargo is kept as they send it).
std::optional<mods::CarEngineState> ModServer::car_engine_state(const mods::CarData& car) const {
    // The server's own components of the car (its registry: the doors, the
    // lights, the pantographs of the trains it runs), then what a player
    // running the train sends of it (its looks) over them. No cargo here.
    mods::CarEngineState s;
    bool found = false;
    const auto numbers = game_.car_numbers(car.train);
    const auto ids = game_.car_ids(car.train);
    const auto definitions = game_.car_definitions(car.train);
    for (std::size_t i = 0; i < numbers.size() && i < ids.size(); ++i) {
        if (numbers[i] != car.id) continue;
        found = true;
        const auto& registry = game_.car_registry();
        const auto* c = registry.alive(ids[i]) ? registry.find_components(ids[i]) : nullptr;
        const auto* d = i < definitions.size() ? definitions[i] : nullptr;
        s.pantographs_known = d && d->engine && d->engine->kind == formats::EngineKind::electric;
        if (c) {
            s.doors_known = !c->doors.doors.empty() || !c->doors.groups.empty();
            for (const auto& door : c->doors.doors) s.doors.push_back({.name = door.name, .group = door.group, .open = door.open});
            s.sides_open = c->doors.open_groups();
            s.pantographs_wanted = c->pantographs.wanted | c->pantographs.sent;
            for (std::size_t k = 0; k < simulation::pantograph_count; ++k) {
                if (c->pantographs.rise[k] >= 0.99f) s.pantographs_up |= static_cast<std::uint8_t>(1u << k);
            }
            s.lights_known = !c->lights.lit.empty();
            for (const auto lit : c->lights.lit) s.lights.push_back(lit != 0);
        }
        // Its lights by its file, all out, when the registry has none yet
        // (as a player's game sizes them; the looks below light them).
        if (!s.lights_known && d && !d->lights.empty()) {
            s.lights_known = true;
            s.lights.assign(d->lights.size(), false);
        }
        break;
    }
    const auto looks = game_.car_looks(car.train, car.id);
    if (!found && !looks) return std::nullopt;
    if (looks) {
        if (looks->doors_known) {
            s.doors_known = true;
            s.sides_open = looks->sides_open;
        }
        // A diesel's or a car's looks carry a mask of 0 too: an electric's only.
        if (looks->pantographs_known && (s.pantographs_known || !found)) {
            s.pantographs_known = true;
            s.pantographs_wanted = s.pantographs_up = looks->pantographs;
        }
        if (!looks->lights.empty()) s.lights_known = true;
        for (const auto& [number, lit] : looks->lights) {
            if (number >= 256) continue;
            if (s.lights.size() <= number) s.lights.resize(number + 1, false);
            s.lights[number] = lit;
        }
    }
    return s;
}

std::vector<mods::CarComponentSpec> ModServer::car_components(const mods::CarData& car) const {
    const auto ids = game_.car_numbers(car.train);
    const auto definitions = game_.car_definitions(car.train);
    for (std::size_t i = 0; i < ids.size() && i < definitions.size(); ++i) {
        if (ids[i] == car.id && definitions[i]) return mods::engine::car_components(*definitions[i]);
    }
    return {};
}

std::vector<mods::TrainData> ModServer::trains() const {
    const auto users = game_.users();
    std::map<std::string, std::uint64_t> by_nick;
    for (const auto& u : users) by_nick[u.nick] = u.id;
    const auto player_of = [&by_nick](const std::string& nick) -> std::uint64_t {
        const auto it = by_nick.find(nick);
        return it == by_nick.end() ? 0 : it->second;
    };
    auto& network = route_.network();
    std::vector<mods::TrainData> out;
    for (const auto& t : game_.trains()) {
        mods::TrainData d{.number = t.id, .kind = kinds[t.kind < 4 ? t.kind : 0], .speed = std::abs(static_cast<double>(t.speed))};
        const auto [name, notes] = game_.names(t.id);
        d.name = net::to_utf8(name);
        d.notes = net::to_utf8(notes);
        // Its owners and crew (docs/train-owners.md): the driver its owner
        // at the controls, the helpers (помощники) assistants.
        if (const auto owner = player_of(t.owner)) d.owners.push_back(owner);
        for (const auto& nick : t.owners) {
            if (const auto id = player_of(nick); id && std::find(d.owners.begin(), d.owners.end(), id) == d.owners.end()) d.owners.push_back(id);
        }
        for (const auto& u : users) {
            if (!u.connected || !u.playing) continue;
            if (std::find(u.trains.begin(), u.trains.end(), t.id) != u.trains.end()) d.crew.push_back({.player = u.id, .role = "driver"});
            else if (u.helping == t.id) d.crew.push_back({.player = u.id, .role = "assistant"});
        }
        d.server_authority = t.by_server;
        if (!t.by_server && !d.owners.empty()) d.host = d.owners.front();
        if (const auto traffic = game_.traffic_of(t.id)) d.traffic_moving = traffic->going;
        if (const auto head = game_.train_end(t.id, false)) d.head = mods::engine::place_on(network, head->node, head->offset, head->forward);
        if (const auto rear = game_.train_end(t.id, true)) d.rear = mods::engine::place_on(network, rear->node, rear->offset, rear->forward);
        // Its cars: lasting numbers (WagonId, as the players know them),
        // files, engines; their length from where they stand.
        const auto ids = game_.car_numbers(t.id);
        const auto files = game_.car_names(t.id);
        const auto places = game_.train_cars(t.id);
        std::uint64_t version = 0; // its cars, owners and crew (a kind or a name changed leaves the commands made before)
        for (std::size_t i = 0; i < ids.size(); ++i) {
            mods::CarData c{.id = ids[i], .train = t.id, .speed = d.speed};
            if (i < files.size()) c.file = c.name = files[i];
            c.kind = i < t.engines.size() && t.engines[i] ? "engine" : "other";
            if (i < places.size()) {
                d.length += span(places[i].front, places[i].rear);
                const auto a = mods::engine::to_point(places[i].front), b = mods::engine::to_point(places[i].rear);
                c.place = mods::TrackPlace{.position = mods::Point{(a.x + b.x) / 2.0, (a.y + b.y) / 2.0, (a.z + b.z) / 2.0}};
            }
            version = mix(version, c.id);
            d.cars.push_back(std::move(c));
        }
        for (const auto o : d.owners) version = mix(version, o);
        for (const auto& m : d.crew) version = mix(mix(version, m.player), m.role);
        d.version = version;
        out.push_back(std::move(d));
    }
    return out;
}

std::vector<mods::PlayerData> ModServer::players() const {
    std::vector<mods::PlayerData> out;
    for (const auto& u : game_.users()) {
        out.push_back({.id = u.id,
                       .nick = u.nick,
                       .role = u.console ? "dispatcher" : u.helping ? "helper" : "player",
                       .connected = u.connected});
    }
    return out;
}

std::vector<mods::SwitchData> ModServer::switches() const {
    return mods::engine::switches(route_.network(), [this](const std::uint32_t node) { return game_.junction_locked(node); });
}

std::vector<mods::SignalData> ModServer::signals() const {
    const auto* system = route_.signals();
    if (!system) return {};
    return mods::engine::signals(*system, route_.network(), route_.signal_item_names());
}

std::vector<mods::SegmentData> ModServer::segments() const {
    std::vector<mods::SegmentData> out;
    for (const auto& s : game_.segments()) {
        mods::SegmentData d{.id = s.id,
                            .train = s.train,
                            .route = s.route,
                            .back = s.reverse,
                            .hold = s.hold,
                            .rear = s.reversed,
                            .priority = s.priority,
                            .state = states[s.state < 5 ? s.state : 0],
                            .why = s.waits};
        if (const auto it = segments_by_.find(s.id); it != segments_by_.end()) d.by = it->second;
        out.push_back(std::move(d));
    }
    return out;
}

std::vector<std::string> ModServer::stations() const {
    return mods::engine::stations(route_.station_routes());
}

std::vector<mods::StationRouteData> ModServer::station_routes(const std::string_view station) const {
    return mods::engine::station_routes(route_.station_routes(), station);
}

std::vector<mods::RouteChoiceData> ModServer::next(const std::uint32_t train, const bool back) const {
    const auto next = game_.next_routes(train, back, false);
    std::vector<mods::RouteChoiceData> out;
    for (const auto& r : next.routes) {
        mods::RouteChoiceData d{.route = r.route,
                                .back = r.reverse,
                                .rear = next.rear_first,
                                .main_track = r.main_track,
                                .wrong_track = r.wrong_way,
                                .distance = static_cast<double>(r.distance)};
        if (r.platform || r.track_length > 0.0f) d.track_length = static_cast<double>(r.track_length);
        out.push_back(d);
    }
    return out;
}

std::vector<mods::PlatformData> ModServer::platforms() const {
    return mods::engine::platforms(route_.network());
}

std::optional<mods::TrackPlace> ModServer::locate(const mods::Point& point) const {
    return mods::engine::locate(route_.network(), point);
}

std::optional<double> ModServer::ground_height(const double x, const double z) const {
    // The route's terrain tiles, read as asked (a tile once).
    if (!ground_) ground_ = std::make_unique<assets::HeightField>(assets::HeightField::route_tiles(route_.vfs(), route_.route_path()));
    const auto t = mods::engine::to_track_point({x, 0.0, z});
    const auto h = ground_->height(t.tile_x, t.tile_z, t.x, t.z);
    if (!h) return std::nullopt;
    return static_cast<double>(*h);
}

std::optional<std::pair<double, double>> ModServer::lat_lon(const mods::Point& point) const {
    return mods::engine::lat_lon(point, route_.geo());
}

bool ModServer::message(const std::uint64_t player, const std::string& text, const std::string&, std::string& error) {
    for (const auto& u : game_.users()) {
        if (u.id == player) return game_.message(u.nick, net::from_utf8(text), error);
    }
    error = trf("no player %llu", static_cast<unsigned long long>(player));
    return false;
}

mods::Outcome ModServer::apply(const mods::Command& command) {
    const auto& kind = command.kind;
    const auto& argument = command.arguments.empty() ? mods::Argument{} : command.arguments.front();
    // The time (stage 1): the console's time, speed and pause.
    if (kind == "time.set_time_of_day") {
        game_.set_time(std::get<double>(argument));
        return {};
    }
    if (kind == "time.set_speed") {
        game_.set_clock(static_cast<float>(std::get<double>(argument)), game_.season());
        return {};
    }
    if (kind == "time.set_paused") {
        game_.set_paused(std::get<bool>(argument));
        return {};
    }
    if (kind.starts_with("train.")) return apply_train(command);
    if (kind.starts_with("switch.") || kind.starts_with("signal.") || kind.starts_with("segment.") || kind.starts_with("track.")) return apply_track(command);
    // The weather and the season, as the console's weather and season.
    if (kind == "world.weather") {
        auto w = game_.weather();
        const auto which = text_at(command, 0);
        if (which == "dynamic") {
            w.dynamic = 1;
        } else {
            const auto at = std::find(std::begin(weathers), std::end(weathers), which);
            w.dynamic = 0;
            w.weather = static_cast<std::uint8_t>(at == std::end(weathers) ? 0 : at - std::begin(weathers));
        }
        game_.set_weather(w);
        return {};
    }
    if (kind == "world.season") {
        const auto at = std::find(std::begin(seasons), std::end(seasons), text_at(command, 0));
        game_.set_clock(game_.clock_speed(), static_cast<std::uint8_t>(at == std::end(seasons) ? 1 : at - std::begin(seasons)));
        return {};
    }
    return {.ok = false, .refusal = mods::Refusal::rule, .reason = trf("the server does not know the command %s", kind.c_str())};
}

// A car's value as it has it now: its own when one was set for it (§6.5).
std::optional<core::json5::Value> ModServer::car_data(const mods::CarData& car, const std::string_view path, std::string& error) const {
    return game_.car_data(static_cast<std::uint32_t>(car.train), car.id, path, error);
}

mods::Outcome ModServer::apply_train(const mods::Command& c) {
    const auto& kind = c.kind;
    const auto train = static_cast<std::uint32_t>(number_at(c, 1));
    std::string error;
    if (kind == "train.car_data") {
        // car:SetData: the value as the car's file would have it.
        core::json5::Value value;
        if (!c.arguments.empty()) {
            if (const auto* flag = std::get_if<bool>(&c.arguments[0])) {
                value.kind = core::json5::Kind::boolean;
                value.boolean = *flag;
            } else if (const auto* number = std::get_if<double>(&c.arguments[0])) {
                value.kind = core::json5::Kind::number;
                value.number = *number;
            } else if (const auto* text = std::get_if<std::string>(&c.arguments[0])) {
                value.kind = core::json5::Kind::string;
                value.string = *text;
            }
        }
        return done(game_.set_car_data(train, static_cast<std::uint64_t>(number_at(c, 2)), text_at(c, 3), value, error, c.mod), error);
    }
    if (kind == "train.car_data_reset") {
        // Nothing set there: done, with no change.
        (void)game_.reset_car_data(train, static_cast<std::uint64_t>(number_at(c, 2)), text_at(c, 0), error);
        return done(error.empty(), error);
    }
    if (kind == "train.go" || kind == "train.stop") return done(game_.traffic_go(train, flag_at(c, 0), error), error);
    if (kind == "train.turn") return done(game_.traffic_turn(train, error), error);
    if (kind == "train.traffic") {
        // -1: as it is.
        const auto now = game_.traffic_of(train);
        const auto pick = [](const double v, const float old) { return v < 0.0 ? old : static_cast<float>(v); };
        const double top = number_at(c, 2), up = number_at(c, 3), down = number_at(c, 4), couple = number_at(c, 5);
        if (top >= 0.0 || up >= 0.0 || down >= 0.0) {
            if (!game_.traffic_speed(train, pick(top, now ? now->top_speed : 0.0f), pick(up, now ? now->acceleration : 0.0f),
                                     pick(down, now ? now->deceleration : 0.0f), error))
                return done(false, error);
        }
        if (couple >= 0.0 && !game_.traffic_couple(train, couple > 0.0, error)) return done(false, error);
        return {};
    }
    if (kind == "train.kind") {
        const auto which = text_at(c, 0);
        const auto at = std::find(std::begin(kinds), std::end(kinds), which);
        return done(game_.set_kind(train, static_cast<std::uint16_t>(at - std::begin(kinds)), error), error);
    }
    if (kind == "train.name" || kind == "train.notes") {
        auto [name, notes] = game_.names(train);
        (kind == "train.name" ? name : notes) = net::from_utf8(text_at(c, 0));
        return done(game_.set_names(train, name, notes, error), error);
    }
    if (kind == "train.cut") {
        // Before the car: it and those behind it a train of their own.
        const auto car = static_cast<std::uint64_t>(number_at(c, 0));
        const auto ids = game_.car_numbers(train);
        const auto at = std::find_if(ids.begin(), ids.end(), [car](const std::uint64_t id) { return id == car; });
        if (at == ids.end()) return done(false, trf("train:Cut: car %llu is not in train %u", static_cast<unsigned long long>(car), train));
        return done(game_.cut(train, static_cast<std::uint32_t>(at - ids.begin()), error), error);
    }
    if (kind == "train.couple") {
        const auto a = static_cast<std::uint32_t>(number_at(c, 1)), b = static_cast<std::uint32_t>(number_at(c, 0));
        return done(game_.couple(a, b, error), error);
    }
    if (kind == "train.remove") return done(game_.remove_train(train, error), error);
    if (kind == "train.hand") {
        // A cab's control by its number (its DLL's), on a train the server
        // runs; by name with the cab plugins (stage 5).
        const auto control = text_at(c, 2);
        char* end = nullptr;
        const auto number = std::strtoul(control.c_str(), &end, 10);
        if (control.empty() || *end != '\0')
            return done(false, trf("train:Hand on the server: the control's number expected (%s); names come with stage 5", control.c_str()));
        return done(game_.server_hand(train, static_cast<std::uint32_t>(number), static_cast<std::uint32_t>(number_at(c, 0)), error), error);
    }
    return {.ok = false, .refusal = mods::Refusal::rule, .reason = trf("the server does not know the command %s", kind.c_str())};
}

mods::Outcome ModServer::apply_track(const mods::Command& c) {
    const auto& kind = c.kind;
    std::string error;
    if (kind == "switch.throw") {
        const auto node = static_cast<std::uint32_t>(number_at(c, 1));
        // The dispatcher's lock holds for the mods as for the players.
        if (game_.junction_locked(node)) return done(false, trf("switch %u is locked by the dispatcher", node));
        return done(game_.set_junction(node, static_cast<std::uint32_t>(number_at(c, 0)), std::nullopt, error), error);
    }
    if (kind == "switch.lock") return done(game_.set_junction(static_cast<std::uint32_t>(number_at(c, 1)), std::nullopt, flag_at(c, 0), error), error);
    if (kind.starts_with("signal.")) {
        const auto item = static_cast<std::uint32_t>(number_at(c, 1));
        if (kind == "signal.aspect") {
            const auto aspect = formats::signal_aspect_from_name(text_at(c, 0));
            if (!aspect) return done(false, trf("no aspect %s (STOP, CLEAR_2 ...)", text_at(c, 0).c_str()));
            return done(game_.set_signal(item, aspect, error), error);
        }
        const auto action = kind == "signal.open"   ? GameServer::SignalAction::open
                            : kind == "signal.auto" ? GameServer::SignalAction::automatic
                            : kind == "signal.close" ? GameServer::SignalAction::close
                                                     : GameServer::SignalAction::defaults;
        return done(game_.control_signal(item, action, error), error);
    }
    if (kind == "segment.cancel") return done(game_.cancel_segment(static_cast<std::uint32_t>(number_at(c, 1)), error), error);
    if (kind == "track.segment") {
        const GameServer::SegmentRequest request{.train = static_cast<std::uint32_t>(number_at(c, 1)),
                                                 .route = static_cast<std::uint32_t>(number_at(c, 0)),
                                                 .reverse = flag_at(c, 2),
                                                 .hold = flag_at(c, 3),
                                                 .reversed = flag_at(c, 4),
                                                 .priority = static_cast<std::uint32_t>(number_at(c, 5))};
        const auto id = game_.add_segment(request, error);
        if (!id) return done(false, error);
        segments_by_[*id] = "mod " + c.mod;
        return {.result_kind = "Segment", .result = *id};
    }
    if (kind == "track.route") {
        // As the console's "route <train> <signal> ...": each name's signals.
        const auto train = static_cast<std::uint32_t>(number_at(c, 1));
        std::vector<std::vector<std::uint32_t>> stops;
        const auto names = text_at(c, 0);
        for (std::size_t at = 0; at < names.size();) {
            const auto space = names.find(' ', at);
            const auto name = names.substr(at, space == std::string::npos ? std::string::npos : space - at);
            at = space == std::string::npos ? names.size() : space + 1;
            if (name.empty()) continue;
            auto items = route_.signal_items(name);
            if (items.empty() && !name.empty() && std::all_of(name.begin(), name.end(), [](const char ch) { return ch >= '0' && ch <= '9'; }))
                items.push_back(static_cast<std::uint32_t>(std::stoul(name)));
            if (items.empty()) return done(false, trf("no signal named %s (see: signals)", name.c_str()));
            stops.push_back(std::move(items));
        }
        std::string result;
        const GameServer::RouteOrigin origin(game_, trf("mod %s", c.mod.c_str()));
        return done(game_.set_route(train, stops, result), result);
    }
    if (kind == "track.cancel_route") return done(game_.cancel_route(static_cast<std::uint32_t>(number_at(c, 1)), error), error);
    return {.ok = false, .refusal = mods::Refusal::rule, .reason = trf("the server does not know the command %s", kind.c_str())};
}

} // namespace openrts::server
