// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "game_mods_world.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>

#include <openrts/formats/rolling_stock.hpp>
#include <openrts/mods/engine_world.hpp>
#include <openrts/simulation/car_components.hpp>
#include <openrts/simulation/cargo.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train.hpp>

#include "train_view.hpp"
#include "ui_text.hpp"

namespace openrts::viewer {

namespace {

constexpr const char* weathers[] = {"clear", "snow", "rain", "storm"};
constexpr const char* seasons[] = {"spring", "summer", "autumn", "winter"};
constexpr double tile = 2048.0;

std::uint64_t mix(std::uint64_t h, const std::uint64_t v) {
    h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    return h;
}

std::string kind_of(const formats::WagonDefinition* d) {
    if (!d) return "other";
    if (d->engine || d->kind == formats::WagonKind::engine) return "engine";
    switch (d->kind) {
    case formats::WagonKind::passenger: return "passenger";
    case formats::WagonKind::freight: return "freight";
    case formats::WagonKind::tender: return "tender";
    default: return "other";
    }
}

} // namespace

mods::RouteInfo GameModWorld::route() const {
    return {.id = sources_.route, .name = sources_.route, .folder = sources_.route};
}

mods::WeatherData GameModWorld::weather() const {
    const int w = weather_ ? *weather_ : 0, s = season_ ? *season_ : 1;
    return {.kind = weathers[w >= 0 && w < 4 ? w : 0], .season = seasons[s >= 0 && s < 4 ? s : 1]};
}

std::vector<mods::TrainData> GameModWorld::trains() const {
    std::vector<mods::TrainData> out;
    const auto* view = sources_.trains ? sources_.trains() : nullptr;
    auto* network = sources_.network ? sources_.network() : nullptr;
    if (!view || !network) return out;
    std::map<std::uint64_t, TrainView::Summary> summaries;
    for (const auto& s : view->summaries()) summaries[s.id] = s;
    // A network game: the server's trains by its numbers, their cars by
    // their lasting numbers; drawn here where the game draws them. Their
    // owners and crew are the server's (none here); his own train "player".
    if (sources_.networked) {
        if (!sources_.server_trains) return out;
        std::map<std::uint64_t, const simulation::Train*> here;
        for (const auto* train : view->trains()) here[train->id()] = train;
        for (const auto& s : sources_.server_trains()) {
            const auto it = here.find(s.local);
            if (it == here.end() || it->second->cars().size() != s.cars.size()) continue;
            const auto* train = it->second;
            mods::TrainData d{.number = s.number, .kind = "static", .speed = std::abs(train->speed()), .length = train->length(), .mass = train->mass()};
            if (const auto summary = summaries.find(train->id()); summary != summaries.end()) {
                d.name = summary->second.name;
                if (summary->second.role == TrainView::Role::ai) d.kind = "traffic";
            }
            if (s.his) d.kind = "player";
            if (const auto f = train->front_end()) d.head = mods::engine::place_on(*network, f->node(), f->offset(), f->forward());
            if (const auto r = train->rear_end()) d.rear = mods::engine::place_on(*network, r->node(), r->offset(), r->forward());
            const auto centres = train->car_centres();
            std::uint64_t version = 0;
            for (std::size_t i = 0; i < train->cars().size(); ++i) {
                const auto& car = train->cars()[i];
                mods::CarData c{.id = s.cars[i],
                                .train = s.number,
                                .flipped = car.flipped,
                                .kind = kind_of(car.definition),
                                .mass = car.definition ? static_cast<double>(car.definition->mass) : 0.0,
                                .speed = std::abs(static_cast<double>(car.velocity))};
                if (car.definition) c.file = c.name = car.definition->name;
                if (i < centres.size()) c.place = mods::engine::place_on(*network, centres[i].node(), centres[i].offset(), centres[i].forward());
                version = mix(version, c.id);
                d.cars.push_back(std::move(c));
            }
            d.version = version;
            out.push_back(std::move(d));
        }
        return out;
    }
    for (const auto* train : view->trains()) {
        const auto number = static_cast<std::uint32_t>(train->id());
        mods::TrainData d{.number = number, .speed = std::abs(train->speed()), .length = train->length(), .mass = train->mass()};
        const auto summary = summaries.find(train->id());
        if (summary != summaries.end()) {
            d.name = summary->second.name;
            d.kind = summary->second.role == TrainView::Role::ai ? "traffic" : "static";
            d.traffic_moving = summary->second.role == TrainView::Role::ai && summary->second.target != 0.0f;
        }
        // Single player: the player's own train, he at its controls.
        if (view->is_player(train->id())) {
            d.kind = "player";
            d.owners = {1};
            d.crew = {{.player = 1, .role = "driver"}};
            d.server_authority = true;
        }
        if (const auto f = train->front_end()) d.head = mods::engine::place_on(*network, f->node(), f->offset(), f->forward());
        if (const auto r = train->rear_end()) d.rear = mods::engine::place_on(*network, r->node(), r->offset(), r->forward());
        const auto centres = train->car_centres();
        std::uint64_t version = 0; // its cars and crew
        for (std::size_t i = 0; i < train->cars().size(); ++i) {
            const auto& car = train->cars()[i];
            mods::CarData c{.id = car.id.value,
                            .train = number,
                            .flipped = car.flipped,
                            .kind = kind_of(car.definition),
                            .mass = car.definition ? static_cast<double>(car.definition->mass) : 0.0,
                            .speed = std::abs(static_cast<double>(car.velocity))};
            if (car.definition) c.file = c.name = car.definition->name;
            if (i < centres.size()) c.place = mods::engine::place_on(*network, centres[i].node(), centres[i].offset(), centres[i].forward());
            version = mix(version, c.id);
            d.cars.push_back(std::move(c));
        }
        for (const auto& m : d.crew) version = mix(version, m.player);
        d.version = version;
        out.push_back(std::move(d));
    }
    return out;
}

std::vector<mods::CarComponentSpec> GameModWorld::car_components(const mods::CarData& car) const {
    const auto* view = sources_.trains ? sources_.trains() : nullptr;
    if (!view || sources_.networked) return {};
    for (const auto* train : view->trains()) {
        if (static_cast<std::uint32_t>(train->id()) != car.train) continue;
        for (const auto& c : train->cars()) {
            if (c.id.value == car.id && c.definition) return mods::engine::car_components(*c.definition);
        }
    }
    return {};
}

// A car's value as this game's train has it: its file's, or its own once
// one was set for it (single player; a network game's are the server's,
// sent on the car).
std::optional<core::json5::Value> GameModWorld::car_data(const mods::CarData& car, const std::string_view path, std::string& error) const {
    const auto* view = sources_.trains ? sources_.trains() : nullptr;
    if (!view) return std::nullopt;
    const formats::WagonDefinition* definition = nullptr;
    if (sources_.networked) {
        if (const auto here = local_car(*view, car)) definition = here->train->cars()[here->index].definition;
    } else {
        for (const auto* train : view->trains()) {
            for (const auto& c : train->cars()) {
                if (c.id.value == car.id) definition = c.definition;
            }
        }
    }
    if (!definition) return std::nullopt;
    simulation::CarDataResult result;
    auto value = simulation::CarDataStore::get(*definition, path, result);
    if (!value) error = result.detail;
    return value;
}

mods::SpawnOutcome GameModWorld::spawn(const mods::SpawnTrain& train, const mods::SpawnBuild& build) {
    if (sources_.networked) {
        mods::SpawnOutcome out;
        std::vector<const formats::WagonDefinition*> cars;
        for (const auto& car : train.cars) cars.push_back(car.file);
        out.built = build(cars, out.error);
        return out;
    }
    return mods::spawn_train(car_data_, train, sources_.spawning, build);
}

// The engine's own components of a car (stage 6), as this game has them:
// its registry's doors, lights and pantographs, its cargo.
void GameModWorld::server_car_data(const std::vector<mods::ModHost::CarDataSetInfo>& sets) {
    if (!sources_.networked || (sets.empty() && server_sets_.empty())) return;
    // Nothing is set for a car any more: its file's values again (its copy
    // stays where its train reads it).
    for (auto it = server_sets_.begin(); it != server_sets_.end();) {
        const auto car = it->first;
        if (std::any_of(sets.begin(), sets.end(), [car](const auto& set) { return set.car == car; })) {
            ++it;
            continue;
        }
        (void)car_data_.reset(car, {});
        it = server_sets_.erase(it);
    }
    if (sets.empty() || !sources_.server_trains || !sources_.train_to_change) return;
    // Each car here by its lasting number: its train in this game, its place.
    std::map<std::uint64_t, std::pair<std::uint64_t, std::size_t>> here;
    for (const auto& train : sources_.server_trains()) {
        if (train.local == 0) continue;
        for (std::size_t k = 0; k < train.cars.size(); ++k) here[train.cars[k]] = {train.local, k};
    }
    for (const auto& set : sets) {
        auto& kept = server_sets_[set.car];
        const auto at = here.find(set.car);
        if (at == here.end()) continue; // not on the track here yet
        auto* train = sources_.train_to_change(at->second.first);
        const auto index = at->second.second;
        if (!train || index >= train->cars().size() || !train->cars()[index].definition) continue;
        const auto* now = train->cars()[index].definition;
        if (!kept.set || kept.fields != set.fields || kept.by != set.by) {
            // As the server has it: all it set, its Spawn fields too (it
            // checked them as the car was made).
            const auto fields = core::json5::parse(set.fields);
            const auto by = core::json5::parse(set.by);
            if (!fields.value) continue;
            (void)car_data_.reset(set.car, {});
            const auto* file = car_data_.file(set.car);
            car_data_.restore(set.car, file ? *file : *now, *fields.value, nullptr, by.value ? &*by.value : nullptr, true);
            kept = {.fields = set.fields, .by = set.by, .set = true};
        }
        // The car's train reads its copy: also one made anew here since
        // (a coupling, a cut, the train come back into view).
        if (const auto* own = car_data_.definition(set.car); own && own != now) train->set_car_definition(index, own);
    }
}

std::vector<simulation::CarDataStore::Row> GameModWorld::car_overrides(const simulation::Train& train, const std::size_t car) const {
    if (car >= train.cars().size()) return {};
    if (!sources_.networked) return car_data_.rows(train.cars()[car].id.value);
    if (!sources_.server_trains) return {};
    for (const auto& s : sources_.server_trains()) {
        if (s.local == train.id() && car < s.cars.size()) return car_data_.rows(s.cars[car]);
    }
    return {};
}

std::optional<GameModWorld::LocalCar> GameModWorld::local_car(const TrainView& view, const mods::CarData& car) const {
    if (!sources_.server_trains) return std::nullopt;
    for (const auto& s : sources_.server_trains()) {
        if (s.number != car.train) continue;
        const auto at = std::find(s.cars.begin(), s.cars.end(), car.id);
        if (at == s.cars.end()) return std::nullopt;
        for (const auto* train : view.trains()) {
            if (train->id() != s.local || train->cars().size() != s.cars.size()) continue;
            return LocalCar{.train = train, .index = static_cast<std::size_t>(at - s.cars.begin())};
        }
    }
    return std::nullopt;
}

std::optional<mods::CarEngineState> GameModWorld::car_engine_state(const mods::CarData& car) const {
    const auto* view = sources_.trains ? sources_.trains() : nullptr;
    if (!view) return std::nullopt;
    // A network game: the car here by its lasting number; its doors,
    // lights and pantographs as the server sends them (set_remote_doors,
    // set_remote_look, set_remote_light), no cargo.
    simulation::CarId id{static_cast<std::uint32_t>(car.id)};
    const formats::WagonDefinition* definition = nullptr;
    if (sources_.networked) {
        const auto here = local_car(*view, car);
        if (!here) return std::nullopt;
        id = here->train->cars()[here->index].id;
        definition = here->train->cars()[here->index].definition;
    } else {
        for (const auto* train : view->trains()) {
            for (const auto& c : train->cars()) {
                if (c.id == id) definition = c.definition;
            }
        }
    }
    const auto* c = view->car_registry().alive(id) ? view->car_registry().find_components(id) : nullptr;
    const auto* cargo = sources_.networked ? nullptr : view->cargo_of(static_cast<std::uint32_t>(car.id));
    if (!c && !cargo) return std::nullopt;
    mods::CarEngineState s;
    if (c) {
        s.doors_known = !c->doors.doors.empty() || !c->doors.groups.empty();
        for (const auto& d : c->doors.doors) s.doors.push_back({.name = d.name, .group = d.group, .open = d.open});
        s.sides_open = c->doors.open_groups();
        s.pantographs_known = definition && definition->engine && definition->engine->kind == formats::EngineKind::electric;
        s.pantographs_wanted = c->pantographs.wanted | c->pantographs.sent; // another computer's car: as sent
        for (std::size_t k = 0; k < simulation::pantograph_count; ++k) {
            if (c->pantographs.rise[k] >= 0.99f) s.pantographs_up |= static_cast<std::uint8_t>(1u << k);
        }
        s.lights_known = !c->lights.lit.empty();
        for (const auto lit : c->lights.lit) s.lights.push_back(lit != 0);
    }
    if (cargo) {
        s.cargo_known = true;
        s.loadable = cargo->loadable();
        for (const auto& load : cargo->loads()) s.loads.emplace_back(load.object.empty() ? std::to_string(load.cargo) : load.object, load.mass);
        s.load_mass = cargo->load_mass();
        s.mass_limit = cargo->mass_limit();
        s.fill_percent = cargo->fill_percent();
    }
    return s;
}

std::vector<mods::PlayerData> GameModWorld::players() const {
    // This side's own player (single player: the only one).
    mods::PlayerData me{.id = 1, .nick = tr("the player")};
    if (const auto* view = sources_.trains ? sources_.trains() : nullptr; view && !sources_.networked) {
        for (const auto* train : view->trains()) {
            if (view->is_player(train->id()) && !train->cars().empty()) me.seat = train->cars().front().id.value;
        }
    } else if (view && sources_.server_trains) {
        // A network game: his own train's front car by its lasting number.
        for (const auto& t : sources_.server_trains()) {
            if (t.his && t.local != 0 && !t.cars.empty()) me.seat = t.cars.front();
        }
    }
    return {me};
}

std::vector<mods::SwitchData> GameModWorld::switches() const {
    auto* network = sources_.network ? sources_.network() : nullptr;
    if (!network) return {};
    return mods::engine::switches(*network);
}

std::vector<mods::SignalData> GameModWorld::signals() const {
    auto* network = sources_.network ? sources_.network() : nullptr;
    const auto* system = sources_.signals ? sources_.signals() : nullptr;
    if (!network || !system) return {};
    const auto* names = sources_.signal_names ? sources_.signal_names() : nullptr;
    static const std::map<std::uint32_t, std::string> none;
    return mods::engine::signals(*system, *network, names ? *names : none);
}

std::vector<mods::PlatformData> GameModWorld::platforms() const {
    auto* network = sources_.network ? sources_.network() : nullptr;
    if (!network) return {};
    return mods::engine::platforms(*network);
}

std::optional<mods::TrackPlace> GameModWorld::locate(const mods::Point& point) const {
    auto* network = sources_.network ? sources_.network() : nullptr;
    if (!network) return std::nullopt;
    return mods::engine::locate(*network, point);
}

std::optional<double> GameModWorld::ground_height(const double x, const double z) const {
    const auto* view = sources_.trains ? sources_.trains() : nullptr;
    if (!view) return std::nullopt;
    // The scene's place: from the origin's tile and point.
    const auto& o = sources_.origin;
    const double lx = x - (static_cast<double>(o.tile_x) * tile + o.x), lz = z - (static_cast<double>(o.tile_z) * tile + o.z);
    const auto h = view->ground_at({static_cast<float>(lx), 0.0f, static_cast<float>(lz)});
    if (!h) return std::nullopt;
    return static_cast<double>(*h) + o.y;
}

std::optional<std::pair<double, double>> GameModWorld::lat_lon(const mods::Point& point) const {
    return mods::engine::lat_lon(point, sources_.geo ? sources_.geo() : formats::RouteGeo{});
}

bool GameModWorld::message(const std::uint64_t player, const std::string& text, const std::string&, std::string& error) {
    if (player != 1) {
        error = trf("no player %llu", static_cast<unsigned long long>(player));
        return false;
    }
    // Into the game's log until the mods' ui (stage 3) shows it on the screen.
    std::cout << trf("a mod to the player: %s", text.c_str()) << std::endl;
    return true;
}

mods::Outcome GameModWorld::apply(const mods::Command& c) {
    const auto number_at = [&c](const std::size_t at) {
        return at < c.arguments.size() && std::holds_alternative<double>(c.arguments[at]) ? std::get<double>(c.arguments[at]) : 0.0;
    };
    const auto text_at = [&c](const std::size_t at) {
        return at < c.arguments.size() && std::holds_alternative<std::string>(c.arguments[at]) ? std::get<std::string>(c.arguments[at]) : std::string();
    };
    if (c.kind == "switch.throw") {
        auto* network = sources_.network ? sources_.network() : nullptr;
        if (!network || !network->throw_junction(static_cast<std::uint32_t>(number_at(1)), static_cast<std::uint32_t>(number_at(0))))
            return {.ok = false, .refusal = mods::Refusal::rule, .reason = trf("junction %u is occupied or reserved", static_cast<unsigned>(number_at(1)))};
        return {};
    }
    if (c.kind == "world.weather" && weather_) {
        const auto which = text_at(0);
        const auto at = std::find(std::begin(weathers), std::end(weathers), which);
        if (at == std::end(weathers))
            return {.ok = false, .refusal = mods::Refusal::rule, .reason = tr("single player has no dynamic weather from the mods yet")};
        *weather_ = static_cast<int>(at - std::begin(weathers));
        return {};
    }
    if (c.kind == "world.season" && season_) {
        const auto at = std::find(std::begin(seasons), std::end(seasons), text_at(0));
        *season_ = static_cast<int>(at == std::end(seasons) ? 1 : at - std::begin(seasons));
        return {};
    }
    // A car's data (§6.5) in single player: this game's own trains read the
    // car's own copy from their next step. Not kept across a restart: the
    // mod sets it again when the train appears (trains.Added).
    if ((c.kind == "train.car_data" || c.kind == "train.car_data_reset") && !sources_.networked) {
        const bool set = c.kind == "train.car_data";
        const auto id = static_cast<std::uint64_t>(number_at(1));
        const auto car = static_cast<std::uint64_t>(number_at(2));
        const std::string path = text_at(set ? 3 : 0);
        auto* train = sources_.train_to_change ? sources_.train_to_change(id) : nullptr;
        if (!train) return {.ok = false, .refusal = mods::Refusal::stale, .reason = trf("train %u is gone", static_cast<unsigned>(id))};
        if (!set) {
            (void)car_data_.reset(car, path);
            return {};
        }
        const auto& cars = train->cars();
        for (std::size_t k = 0; k < cars.size(); ++k) {
            if (cars[k].id.value != car || !cars[k].definition) continue;
            core::json5::Value value;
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
            const auto result = car_data_.set(car, *cars[k].definition, path, value, c.mod);
            // The same words as the server's (mods/train_spawn.hpp).
            if (!result.ok()) return {.ok = false, .refusal = mods::Refusal::rule, .reason = mods::car_data_refusal(result, path)};
            train->set_car_definition(k, car_data_.definition(car));
            return {};
        }
        return {.ok = false, .refusal = mods::Refusal::stale, .reason = trf("car %llu is not in train %u", static_cast<unsigned long long>(car), static_cast<unsigned>(id))};
    }
    // The trains' and the dispatcher's commands: the server's (a network
    // game) and the consoles' things; single player does them later.
    return {.ok = false, .refusal = mods::Refusal::rule, .reason = trf("single player does not do %s yet: the server does", c.kind.c_str())};
}

} // namespace openrts::viewer
