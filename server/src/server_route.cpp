// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <map>
#include <openrts/assets/route_content.hpp>
#include <openrts/core/core.hpp>
#include <openrts/server/server_route.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>

#include <openrts/core/installation.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/electrification.hpp>
#include <openrts/formats/route_database.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/signal_config.hpp>
#include <openrts/formats/signal_script.hpp>
#include <openrts/net/wire.hpp>
#include <openrts/net/world.hpp>
#include <openrts/simulation/cargo.hpp>
#include <openrts/simulation/pneumatic_devices.hpp>
#include <openrts/simulation/track_traveller.hpp>
#include <openrts/ui/cargo_text.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::server {

// The notes and results in the interface language (ui/src/text_console.cpp).
using ui::tr;
using ui::trf;

namespace {

[[nodiscard]] std::string lower(std::string_view text) { return core::fold_case(text); }

const formats::TrackDatabase& database_of(const simulation::TrackNetwork& network) { return network.database(); }

// What the server needs of the route's world, in one walk over its tiles.
struct RouteWorld {
    std::vector<formats::WorldObjectPlacement> signals; // every Signal (the shapes' heads come with them)
    std::vector<assets::RoutePickup> pickups;
    std::vector<formats::WorldObjectPlacement> crossings; // every LevelCr
    std::vector<assets::RouteStore> stores;
};
RouteWorld route_world(const core::Vfs& vfs, const core::VirtualPath& route) {
    RouteWorld world;
    // Through the route's content: a built route's tiles are scenes.
    const auto content = assets::RouteContent::open(vfs, route);
    assets::PickupWalk pickups(vfs, route);
    for (const auto& [_, file] : content->world_tiles()) {
        const auto tile = content->read_world_tile(file);
        for (const auto& object : tile.objects) {
            if (object.kind == formats::WorldObjectKind::signal) world.signals.push_back(object);
            if (object.kind == formats::WorldObjectKind::level_crossing) world.crossings.push_back(object);
        }
        pickups.add(tile);
    }
    world.pickups = pickups.take();
    world.stores = pickups.take_stores();
    return world;
}

// The nearest of the route's places of work to a store, within a kilometre:
// «Краснодар-2, путь 18».
std::string place_near(const industry::Store& store, const industry::Industries& industries, simulation::TrackNetwork& network) {
    const double x = store.place.position.tile_x * simulation::tile_size + store.place.position.x;
    const double z = store.place.position.tile_z * simulation::tile_size + store.place.position.z;
    double nearest = 1000.0;
    std::string out;
    for (const auto& place : industries.all()) {
        for (const auto& spot : place.spots) {
            const auto at = simulation::TrackTraveller(network, spot.node, spot.offset, true).pose();
            const double d = std::hypot(at.tile_x * simulation::tile_size + at.x - x, at.tile_z * simulation::tile_size + at.z - z);
            if (d >= nearest) continue;
            nearest = d;
            out = ui::work_place_text(place.name, place.tracks);
        }
    }
    return out;
}

} // namespace

ServerRoute::~ServerRoute() {
    summaries_stop_ = true;
    if (summaries_thread_.joinable()) summaries_thread_.join();
}

void ServerRoute::start_consist_summaries() {
    if (summaries_thread_.joinable() || summaries_ready_) return;
    summaries_thread_ = std::thread([this] {
        // Its own cars (the shared ones are the commands' thread's), read
        // without the stock scripts (a Luau state is one thread's), let go
        // when done.
        struct Read {
            std::unique_ptr<formats::WagonDefinition> definition;
            std::optional<std::uint32_t> vehicle; // its place in `vehicles`
        };
        std::map<std::string, Read> wagons;
        const auto files = consist_files();
        summaries_total_ = files.size();
        std::vector<ConsistSummary> out;
        std::vector<Vehicle> vehicles;
        for (const auto& file : files) {
            if (summaries_stop_) return;
            ++summaries_read_;
            const auto consist = formats::load_consist(vfs_, file.path);
            if (!consist.ok()) continue;
            ConsistSummary s{.name = file.name, .path = file.path};
            bool engines_only = true, installed = !consist.entries.empty();
            std::size_t cars = 0;
            for (const auto& entry : consist.entries) {
                const auto key = lower(entry.folder + "\\" + entry.name + (entry.engine ? ".eng" : ".wag"));
                auto& read = wagons[key];
                auto& d = read.definition;
                if (!d) d = std::make_unique<formats::WagonDefinition>(formats::load_wagon(vfs_, entry.folder, entry.name, entry.engine));
                if (!d->ok()) {
                    installed = false; // its cars not installed
                    break;
                }
                s.mass += d->mass / 1000.0f;
                s.length += d->length;
                ++cars;
                if (d->engine) {
                    s.rake = false;
                    if (d->engine->kind == formats::EngineKind::electric) s.electric.push_back(d->engine->line_voltages);
                } else {
                    engines_only = false;
                }
                s.passenger = s.passenger || formats::carries_passengers(*d);
                s.freight = s.freight || d->kind == formats::WagonKind::freight;
                if (!read.vehicle) {
                    read.vehicle = static_cast<std::uint32_t>(vehicles.size());
                    Vehicle v{.folder = entry.folder,
                              .name = entry.name,
                              .engine = entry.engine,
                              .passenger = formats::carries_passengers(*d),
                              .mass = d->mass / 1000.0f,
                              .width = d->width,
                              .height = d->height,
                              .length = d->length,
                              .pair_load = d->pair_load,
                              .own_load = d->own_load};
                    if (d->engine) {
                        v.kind = d->engine->kind;
                        v.power = d->engine->max_power;
                        v.force = d->engine->max_force;
                        v.top_speed = d->engine->max_velocity;
                        v.lines = d->engine->line_voltages;
                    }
                    vehicles.push_back(std::move(v));
                }
                s.cars.push_back(*read.vehicle);
                s.loaded = s.loaded || std::any_of(entry.freight.begin(), entry.freight.end(), [](const formats::ConsistFreight& f) {
                               return !f.cargo_type.empty() || !f.cargo_object.empty();
                           });
            }
            if (!installed || s.length <= 0.0) continue;
            s.locomotive = engines_only && cars <= 4 && s.length <= 70.0;
            s.multiple_unit = engines_only && !s.locomotive;
            out.push_back(std::move(s));
        }
        summaries_ = std::move(out);
        vehicles_ = std::move(vehicles);
        summaries_ready_ = true;
    });
}

const std::vector<ServerRoute::ConsistSummary>* ServerRoute::consist_summaries() const noexcept {
    return summaries_ready_ ? &summaries_ : nullptr;
}

namespace {

// The physical air's device data files (simulation/pneumatic_devices.hpp):
// loaded once for the process, what they changed and their mistakes told.
void use_device_data(const openrts::core::Vfs& vfs, std::ostream& out) {
    using openrts::simulation::DeviceDataIssue;
    auto load = openrts::simulation::load_device_data(vfs);
    for (const auto& issue : load.issues) {
        const char* file = issue.file.c_str();
        const char* detail = issue.detail.c_str();
        switch (issue.kind) {
        case DeviceDataIssue::Kind::syntax: out << trf("pneumatics: %s, line %d, column %d: %s", file, issue.line, issue.column, detail); break;
        case DeviceDataIssue::Kind::unknown:
            out << trf("pneumatics: %s, line %d, column %d: unknown parameter %s", file, issue.line, issue.column, detail);
            break;
        case DeviceDataIssue::Kind::not_number:
            out << trf("pneumatics: %s, line %d, column %d: %s needs a number", file, issue.line, issue.column, detail);
            break;
        case DeviceDataIssue::Kind::not_object:
            if (issue.detail.empty()) out << trf("pneumatics: %s: the file needs an object { }", file);
            else out << trf("pneumatics: %s, line %d, column %d: %s needs its members in { }", file, issue.line, issue.column, detail);
            break;
        }
        out << '\n';
    }
    if (!load.files.empty()) {
        std::string files;
        for (const auto& f : load.files) files += (files.empty() ? "" : ", ") + f;
        out << trf("pneumatics: device data from %s: %zu values differ from the built-in ones", files.c_str(), load.changed.size()) << '\n';
    }
    openrts::simulation::set_device_data(std::move(load.set));
}

} // namespace

std::unique_ptr<ServerRoute> ServerRoute::load(const std::filesystem::path& root, const std::string& route, std::string& error,
                                               const std::filesystem::path& data) {
    std::unique_ptr<ServerRoute> result(new ServerRoute());
    auto& r = *result;
    r.data_ = data;
    core::mount_installation(r.vfs_, root, core::load_installation_config(root));
    r.vfs_.build_index();
    // The route folder as written, found case-blind.
    std::string folder = route;
    if (const auto routes = core::VirtualPath::parse("ROUTES")) {
        for (const auto& entry : r.vfs_.list(*routes)) {
            if (entry.directory && lower(entry.path.filename()) == lower(route)) folder = std::string(entry.path.filename());
        }
    }
    const auto path = core::VirtualPath::parse("ROUTES/" + folder);
    if (!path || !r.vfs_.is_directory(*path)) {
        error = trf("no route %s under %s/ROUTES", route.c_str(), core::path_text(root).c_str());
        return nullptr;
    }
    r.route_ = *path;
    r.folder_ = folder;
    // The trains a built route carries, as the game has them (viewer's main).
    if (const auto trains = assets::mount_route_trains(r.vfs_, r.route_); trains.mount)
        r.notes_.push_back(trf("the route's own trains: %zu consists, the data of %zu cars", trains.consists, trains.cars));
    use_device_data(r.vfs_, std::cerr);

    const auto definition = formats::load_route_definition(r.vfs_, r.route_);
    r.route_id_ = definition.route_id.empty() ? folder : definition.route_id;
    r.geo_ = formats::RouteGeo(definition.geo_anchor);
    r.speed_limit_ = definition.ok() ? definition.speed_limit : 0.0f;

    std::string network_error;
    r.network_ = simulation::TrackNetwork::load(r.vfs_, r.route_, &network_error);
    if (!r.network_) {
        error = trf("track database: %s", network_error.c_str());
        return nullptr;
    }
    const auto& database = r.network_->database();
    r.counts_.nodes = database.nodes.empty() ? 0u : static_cast<std::uint32_t>(database.nodes.size() - 1); // [0] unused
    r.counts_.items = static_cast<std::uint32_t>(database.items.size());
    const auto electrification = formats::load_route_electrification(r.vfs_, r.route_);
    if (electrification.has_types) r.counts_.substations = static_cast<std::uint32_t>(electrification.types.substations.size());
    if (electrification.has_database) r.counts_.sections = static_cast<std::uint32_t>(electrification.database.sections.size());
    if (!electrification.error.empty()) r.notes_.push_back(trf("electrification: %s", electrification.error.c_str()));
    if (electrification.has_types && electrification.has_database)
        r.electrification_ = std::make_unique<simulation::Electrification>(electrification, *r.network_);
    else
        r.line_ = std::make_unique<simulation::Electrification>(electrification, *r.network_);
    // The hump's retarders (.objectindex): the server's trains feel them,
    // the dispatchers set them.
    if (const auto retarders = simulation::load_retarders(r.vfs_, r.route_, *r.network_); !retarders.error.empty()) {
        r.notes_.push_back(trf("track retarders: %s", retarders.error.c_str()));
    } else if (retarders.retarders) {
        r.notes_.push_back(trf("track retarders: %zu, their points %zu (not on the track %zu)", retarders.retarders, retarders.points, retarders.unplaced));
    }

    auto world = route_world(r.vfs_, r.route_);
    r.level_crossings_ = std::move(world.crossings);

    // The signals with their scripts; without them the server still runs
    // (the heads keep what the clients show by themselves).
    const auto config = formats::load_signal_config(r.vfs_, r.route_);
    if (config.ok()) {
        auto scripts = formats::load_signal_scripts(r.vfs_, r.route_, config);
        for (const auto& script : scripts.scripts) {
            if (!script.ok()) r.notes_.push_back(trf("signal script %s did not compile", script.name.c_str()));
        }
        r.signal_config_ = std::make_shared<formats::SignalConfig>(config);
        r.signal_scripts_ = std::make_shared<formats::SignalScriptFile>(std::move(scripts));
        r.signals_ = std::make_unique<simulation::SignalSystem>(*r.network_, r.signal_config_, r.signal_scripts_,
                                                                std::move(world.signals));
    } else {
        r.notes_.push_back(trf("sigcfg: %s; the server runs without signals", config.error.c_str()));
    }

    for (auto& p : formats::load_train_paths(r.vfs_, r.route_)) {
        if (p.ok()) r.paths_.push_back(std::move(p));
    }

    // The route database: the one the server saved, else the installation's.
    r.database_file_ = formats::route_database_file(r.vfs_, r.route_);
    r.database_name_ = r.database_file_ ? std::string(r.database_file_->filename()) : r.route_id_ + ".rtsdb";
    {
        std::error_code exists_error;
        const auto saved = r.saved_database_path();
        if (!r.data_.empty() && std::filesystem::is_regular_file(saved, exists_error)) {
            std::ifstream input(saved, std::ios::binary);
            const std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
            r.route_database_ = formats::parse_route_database(bytes);
            r.notes_.push_back(trf("the route database saved by the server: %s", core::path_text(saved).c_str()));
        } else {
            r.route_database_ = formats::load_route_database(r.vfs_, r.route_);
        }
        if (!r.route_database_.ok()) r.notes_.push_back(trf("route database: %s", r.route_database_.error.c_str()));
    }
    const auto& route_database = r.route_database_;
    r.industries_ = industry::load_route_industries(r.vfs_, r.route_, *r.network_, route_database, world.pickups);
    if (const auto places = r.industries_->industries.all().size(); places != 0)
        r.notes_.push_back(trf("%zu places where cars are loaded and unloaded (%zu pickups)", places, world.pickups.size()));
    {
        std::vector<std::string> problems;
        auto stores = std::make_shared<std::vector<industry::Store>>();
        if (!world.stores.empty())
            *stores = industry::load_stores(r.vfs_, r.route_, world.stores, formats::load_cargo_kinds(r.vfs_), formats::load_cargo_objects(r.vfs_, r.route_), &problems);
        for (const auto& store : *stores) r.store_places_.push_back(place_near(store, r.industries_->industries, *r.network_));
        if (!stores->empty()) r.notes_.push_back(trf("open stores: %zu", stores->size()));
        for (const auto& problem : problems) r.notes_.push_back(trf("an open store is left out: %s", problem.c_str()));
        r.stores_ = std::move(stores);
    }
    {
        std::vector<std::string> problems;
        r.route_works_ = r.works_plan_ = industry::load_works(r.vfs_, r.route_, &problems);
        std::error_code missing;
        if (const auto file = r.industry_folder() / "works.json5"; !r.data_.empty() && std::filesystem::is_regular_file(file, missing)) {
            std::ifstream input(file, std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
            std::string error;
            if (auto host = industry::parse_works(text, &error)) {
                r.works_plan_.groups.insert(r.works_plan_.groups.begin(), host->groups.begin(), host->groups.end());
                r.works_plan_.works = std::move(host->works);
                r.works_by_host_ = true;
            } else {
                problems.push_back(core::path_text(file) + ": " + error);
            }
        }
        const auto works = r.works(&problems);
        r.industries_ = industry::with_works(r.industries_, works.works());
        if (!works.empty())
            r.notes_.push_back(r.works_by_host_ ? trf("works set by the server's host: %zu", works.works().size()) : trf("the route's works: %zu", works.works().size()));
        for (const auto& problem : problems) r.notes_.push_back(trf("works: left out: %s", problem.c_str()));
    }
    r.station_routes_ = StationRoutes::build(*r.network_, route_database);
    if (!route_database.routes.empty()) {
        const auto& c = r.station_routes_.counts();
        r.notes_.push_back(trf("station routes: %s", trf("%zu route points (%zu on the track), %zu station routes, %zu paths (%zu laid)", c.points,
                                                         c.placed, c.routes, c.paths, c.laid).c_str()));
    }
    // The signals' names from the route database as rts_server.exe's console
    // has them: each SignalUnit on its signal object (0x449C68, the moved
    // objects at their place 20 m off), the name on every item of it; one
    // entry per named object (its first item) for the lists and commands.
    {
        const auto named = simulation::rts_signal_name_items(*r.network_, route_database, r.network_.get());
        for (std::size_t u = 0; u < named.size(); ++u) {
            if (named[u].empty()) continue;
            const auto& name = route_database.signal_units[u].name;
            r.signal_names_.emplace_back(name, named[u].front());
            for (const auto item : named[u]) r.signal_item_names_[item] = name;
        }
    }
    std::sort(r.signal_names_.begin(), r.signal_names_.end(), [](const auto& a, const auto& b) {
        const auto la = lower(a.first), lb = lower(b.first);
        return la != lb ? la < lb : a.second < b.second;
    });

    // The signals as rts_server.exe runs them (docs/reverse/dispatcher.md,
    // "Signal modes on the server"): its signal units (objects), every one
    // manual and run once with no train (0x402F80), then each with a
    // SignalUnit in the route database takes its defaults (0x449C68,
    // 0x41F39C): UnitFlags bit 2 open, else bit 4 automatic block, else
    // manual at its DefaultAspect. A database unit is found by its
    // position, as the game finds it (0x4903DC).
    if (r.signals_) {
        auto& signals = *r.signals_;
        signals.set_dispatched(true);
        for (const auto& type : route_database.shown_as_normal) signals.set_shown_as_normal(type, true);
        // 0x449C68: the file's SignalUnits in order, each to the unit of its
        // own index when that unit has as many items and stands at its
        // Position (0x41F418: the first head's tile, x, y, z within 0.2),
        // else to the first unit standing there; a later one taking a unit
        // replaces the earlier.
        // The units are rts_signal_objects' (build_units makes them so).
        {
            const auto objects = simulation::rts_signal_objects(database_of(*r.network_));
            std::vector<std::optional<simulation::TrackPoint>> places(objects.size());
            for (std::size_t o = 0; o < objects.size(); ++o) places[o] = simulation::rts_object_place(*r.network_, objects[o], r.network_.get());
            r.unit_records_ = simulation::rts_signal_records(objects, places, route_database);
            r.unit_records_.resize(signals.unit_count(), -1);
        }
        std::size_t by_mode[3]{};
        std::size_t without = 0;
        for (std::uint32_t u = 0; u < signals.unit_count(); ++u) {
            const auto unit = r.unit_records_[u];
            if (unit < 0) {
                ++without;
                continue;
            }
            const auto& record = route_database.signal_units[static_cast<std::size_t>(unit)];
            simulation::UnitDefaults value;
            value.mode = (record.flags & 2u)   ? simulation::UnitMode::open
                         : (record.flags & 4u) ? simulation::UnitMode::automatic
                                             : simulation::UnitMode::manual;
            if (const auto aspect = formats::signal_aspect_from_name(record.default_aspect)) value.aspect = *aspect;
            signals.set_defaults(u, value);
            signals.restore_defaults(u);
            ++by_mode[static_cast<int>(value.mode)];
        }
        r.signal_modes_ = trf("%zu signal units: %zu automatic block, %zu open, %zu manual from the route database (%zu SignalUnits); %zu without one (manual, at what their script gives with no train)",
                              signals.unit_count(), by_mode[2], by_mode[1], by_mode[0], route_database.signal_units.size(), without);
    }
    return result;
}

std::filesystem::path ServerRoute::saved_database_path() const {
    return data_ / "server" / std::filesystem::path(net::from_utf8(folder_)) / std::filesystem::path(net::from_utf8(database_name_));
}

std::filesystem::path ServerRoute::placements_folder() const {
    return data_ / "server" / std::filesystem::path(net::from_utf8(folder_)) / "placements";
}

std::filesystem::path ServerRoute::industry_folder() const {
    return data_ / "server" / std::filesystem::path(net::from_utf8(folder_)) / "industry";
}

industry::WorksStocks ServerRoute::works(std::vector<std::string>* problems) const {
    if (!industries_ || works_plan_.works.empty()) return {};
    return industry::WorksStocks(industry::set_up_works(works_plan_, *industries_, problems));
}

std::string ServerRoute::set_works(std::optional<std::vector<industry::WorksPlan::Works>> works) {
    if (data_.empty()) return tr("the server has no data folder (--data)");
    const auto folder = industry_folder();
    const auto file = folder / "works.json5";
    std::error_code error;
    if (!works) {
        std::filesystem::rename(file, folder / "works.old.json5", error);
        if (error && std::filesystem::exists(file)) return trf("could not write %s", core::path_text(file).c_str());
        works_plan_ = route_works_;
        works_by_host_ = false;
        industries_ = industry::with_works(industries_, this->works().works());
        return {};
    }
    // The groups that are not the route's are the host's own: kept in his file.
    industry::WorksPlan host{.works = std::move(*works)};
    if (works_plan_.groups.size() > route_works_.groups.size())
        host.groups.assign(works_plan_.groups.begin(), works_plan_.groups.end() - static_cast<std::ptrdiff_t>(route_works_.groups.size()));
    std::filesystem::create_directories(folder, error);
    const auto fresh = folder / "works.json5.new";
    {
        std::ofstream output(fresh, std::ios::binary | std::ios::trunc);
        output << industry::write_works(host);
        output.flush();
        if (!output) return trf("could not write %s", core::path_text(file).c_str());
    }
    std::filesystem::rename(fresh, file, error);
    if (error) return trf("could not write %s", core::path_text(file).c_str());
    works_plan_.works = std::move(host.works);
    works_by_host_ = true;
    industries_ = industry::with_works(industries_, this->works().works());
    return {};
}

bool ServerRoute::save_signal_defaults(std::string& result) {
    if (!signals_ || !signals_->dispatched()) {
        result = tr("the route's signals did not load");
        return false;
    }
    if (data_.empty()) {
        result = tr("the server has no data folder (--data)");
        return false;
    }
    const auto& signals = *signals_;
    // The names as the server shows them, by item (every item of a named object).
    const auto& name_of = signal_item_names_;
    formats::RouteDatabase out;
    out.shown_as_normal = signals.shown_as_normal_types();
    for (std::uint32_t u = 0; u < signals.unit_count(); ++u) {
        formats::RouteSignalUnit unit;
        const auto& unit_items = signals.unit_items(u);
        // Its Position as rts_server.exe writes it: its first head's place
        // as it keeps it (unit_places: moved 20 m for some), the one read
        // when there was one.
        const auto record_of = u < unit_records_.size() ? unit_records_[u] : -1;
        if (record_of >= 0) {
            unit.position = route_database_.signal_units[static_cast<std::size_t>(record_of)].position;
        } else if (const auto places = signals.unit_places(u); !places.empty()) {
            const auto& p = places.front();
            unit.position = {.tile_x = p.tile_x, .tile_z = p.tile_z, .x = p.x, .y = p.y, .z = p.z};
        }
        unit.items = static_cast<std::uint32_t>(unit_items.size());
        for (const auto item : unit_items) {
            if (const auto it = name_of.find(item); it != name_of.end()) {
                unit.name = it->second;
                break;
            }
        }
        const auto record = u < unit_records_.size() ? unit_records_[u] : -1;
        if (record >= 0) unit.flags = route_database_.signal_units[static_cast<std::size_t>(record)].flags & ~6u;
        unit.default_aspect = "STOP";
        if (const auto value = signals.defaults(u)) {
            if (value->mode == simulation::UnitMode::open) unit.flags |= 2u;
            if (value->mode == simulation::UnitMode::automatic) unit.flags |= 4u;
            unit.default_aspect = formats::to_string(value->aspect);
        }
        out.signal_units.push_back(std::move(unit));
    }
    // The file to edit: the saved one, else the installation's.
    std::string original;
    std::error_code fs_error;
    const auto path = saved_database_path();
    if (std::filesystem::is_regular_file(path, fs_error)) {
        std::ifstream input(path, std::ios::binary);
        original.assign((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    } else if (database_file_) {
        if (const auto bytes = vfs_.read(*database_file_)) original = *bytes;
    }
    std::string error;
    const auto bytes = formats::write_route_database(original, out, error);
    if (bytes.empty()) {
        result = trf("the route database could not be written: %s", error.c_str());
        return false;
    }
    std::filesystem::create_directories(path.parent_path(), fs_error);
    if (std::filesystem::is_regular_file(path, fs_error)) {
        auto backup = path;
        backup += ".bak";
        std::filesystem::remove(backup, fs_error);
        std::filesystem::rename(path, backup, fs_error);
    }
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!output) {
        result = trf("could not write %s", core::path_text(path).c_str());
        return false;
    }
    result = trf("%zu signal units and %zu types shown as normal saved to %s", out.signal_units.size(), out.shown_as_normal.size(),
                 core::path_text(path).c_str());
    return true;
}

std::vector<std::uint32_t> ServerRoute::signal_items(const std::string_view name) const {
    std::vector<std::uint32_t> items;
    const auto wanted = lower(name);
    for (const auto& [n, item] : signal_names_) {
        if (lower(n) == wanted) items.push_back(item);
    }
    return items;
}

const formats::TrainPath* ServerRoute::path(const std::string_view name) const {
    const auto wanted = lower(name);
    for (const auto& p : paths_) {
        if (lower(p.file) == wanted || lower(p.id) == wanted) return &p;
    }
    return nullptr;
}

std::vector<ServerRoute::ConsistFile> ServerRoute::consist_files() const {
    // As find_consist looks for a name: each folder's own files first, then
    // the folders under it.
    std::map<std::string, ConsistFile> by_name; // folded name
    for (const char* folder : {"TRAINS/CONSISTS_RTS", "TRAINS/CONSISTS"}) {
        const auto root = core::VirtualPath::parse(folder);
        if (!root) continue;
        std::vector<core::VirtualPath> level{*root};
        while (!level.empty()) {
            std::vector<core::VirtualPath> next;
            for (const auto& here : level) {
                for (const auto& entry : vfs_.list(here)) {
                    if (entry.directory) {
                        next.push_back(entry.path);
                        continue;
                    }
                    if (lower(entry.path.extension()) != ".con") continue;
                    auto name = std::string(entry.path.filename());
                    name.resize(name.size() - 4);
                    by_name.try_emplace(core::fold_case(name), ConsistFile{name, entry.path.str()});
                }
            }
            level = std::move(next);
        }
    }
    std::vector<ConsistFile> files;
    files.reserve(by_name.size());
    for (auto& [key, file] : by_name) files.push_back(std::move(file));
    std::sort(files.begin(), files.end(), [](const ConsistFile& a, const ConsistFile& b) { return a.name < b.name; });
    return files;
}

std::vector<std::string> ServerRoute::consist_names() const {
    std::vector<std::string> names;
    for (auto& file : consist_files()) names.push_back(std::move(file.name));
    return names;
}

ConsistTrain ServerRoute::consist(const std::string_view name, const std::uint32_t number) {
    const auto consist = formats::load_consist(vfs_, name);
    if (!consist.ok()) {
        ConsistTrain out;
        out.error = trf("consist %s: %s", std::string(name).c_str(), consist.error.c_str());
        return out;
    }
    auto out = cars(consist.entries, consist.max_velocity, number);
    if (out.cars.empty() && out.error.empty()) out.error = trf("consist %s has no cars", std::string(name).c_str());
    return out;
}

ConsistTrain ServerRoute::consist_of(const std::vector<std::string>& names, const std::uint32_t number) {
    std::vector<formats::ConsistEntry> entries;
    float top = 0.0f;
    for (const auto& name : names) {
        const auto consist = formats::load_consist(vfs_, name);
        if (!consist.ok()) {
            ConsistTrain out;
            out.error = trf("consist %s: %s", name.c_str(), consist.error.c_str());
            return out;
        }
        entries.insert(entries.end(), consist.entries.begin(), consist.entries.end());
        if (consist.max_velocity > 0.0f) top = top > 0.0f ? (std::min)(top, consist.max_velocity) : consist.max_velocity;
    }
    return cars(entries, top, number);
}

net::Bytes ServerRoute::consist_cargo(const formats::ConsistEntry& entry, const formats::WagonDefinition& definition) {
    const bool named = std::any_of(entry.freight.begin(), entry.freight.end(),
                                   [](const formats::ConsistFreight& f) { return !f.cargo_type.empty() || !f.cargo_object.empty(); });
    if (!named) return {};
    const auto& files = cargo_files();
    auto cargo = simulation::CarCargo::of(files.descriptions, entry.name + (entry.engine ? ".eng" : ".wag"), definition);
    for (const auto& f : entry.freight) (void)cargo.take_consist_load(f, files.kinds, files.objects);
    return net::placement_cargo(cargo.kept());
}

const ServerRoute::CargoFiles& ServerRoute::cargo_files() {
    if (!cargo_) {
        cargo_ = std::make_unique<CargoFiles>(CargoFiles{.kinds = formats::load_cargo_kinds(vfs_),
                                                         .descriptions = formats::load_cargo_descriptions(vfs_),
                                                         .objects = formats::load_cargo_objects(vfs_, route_)});
    }
    return *cargo_;
}

namespace {

// A record's car as its cargo is worked: its file's name past the folder.
simulation::CarCargo record_cargo(const formats::CargoDescriptions& types, const net::TrainCar& record, const formats::WagonDefinition& definition) {
    const auto file = net::to_utf8(record.file);
    return simulation::CarCargo::of(types, std::string_view(file).substr(file.find_last_of("\\/") + 1), definition);
}

} // namespace

std::vector<const formats::CargoKind*> ServerRoute::own_cargo_kinds(const ConsistTrain& train) {
    std::vector<const formats::CargoKind*> out;
    if (std::none_of(train.cars.begin(), train.cars.end(), [](const auto& car) { return car.definition && car.definition->own_load > 0.0f; })) return out;
    const auto& files = cargo_files();
    std::uint32_t loading = 0;
    for (std::size_t i = 0; i < train.cars.size() && i < train.records.size(); ++i) {
        if (!train.cars[i].definition) continue;
        const auto cargo = record_cargo(files.descriptions, train.records[i], *train.cars[i].definition);
        if (cargo.own_left()) loading |= cargo.loading();
    }
    for (const auto& kind : files.kinds.all())
        if (kind.loading & loading) out.push_back(&kind);
    return out;
}

void ServerRoute::name_own_cargo(const std::vector<simulation::CarSetup>& cars, const std::vector<net::TrainCar>& records, std::vector<net::Bytes>& cargo,
                                 const simulation::OwnCargoChoice& choice, const std::uint32_t number) {
    if (!choice.named()) return;
    const auto& files = cargo_files();
    std::vector<simulation::CarCargo> loads(cars.size());
    std::vector<simulation::CarCargo*> own(cars.size(), nullptr);
    for (std::size_t i = 0; i < cars.size() && i < records.size(); ++i) {
        if (!cars[i].definition || cars[i].definition->own_load <= 0.0f) continue;
        loads[i] = record_cargo(files.descriptions, records[i], *cars[i].definition);
        if (i < cargo.size())
            if (auto kept = net::placement_loads(cargo[i])) loads[i].restore(std::move(*kept));
        own[i] = &loads[i];
    }
    for (const auto i : simulation::name_own_cargoes(own, files.kinds, choice, number)) {
        if (cargo.size() < cars.size()) cargo.resize(cars.size());
        cargo[i] = net::placement_cargo(loads[i].kept());
    }
}

ConsistTrain ServerRoute::cars(const std::vector<formats::ConsistEntry>& entries, const float max_velocity, const std::uint32_t number) {
    ConsistTrain out;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto& entry = entries[i];
        const auto file = entry.folder + "\\" + entry.name + (entry.engine ? ".eng" : ".wag");
        auto& definition = wagons_[lower(file)];
        if (!definition) {
            if (!stock_rules_) {
                std::string messages;
                stock_rules_ = simulation::StockRules::load(vfs_, messages);
                if (!messages.empty()) std::fprintf(stderr, "%s", messages.c_str());
            }
            definition = std::make_unique<formats::WagonDefinition>(
                formats::load_wagon(vfs_, entry.folder, entry.name, entry.engine, stock_rules_->hook()));
        }
        if (!definition->ok()) {
            out.error = file + ": " + definition->error;
            out.cars.clear();
            return out;
        }
        const float handbrake = entry.handbrake ? std::clamp(*entry.handbrake / 100.0f, 0.0f, 1.0f) : 0.0f;
        out.cars.push_back({.definition = definition.get(), .flipped = entry.flipped, .handbrake = handbrake});

        // The record as the RTS server writes a car (0x460F in 0x4607):
        // kind 0 wagon, 1 electric, 2 diesel; flags 1 flipped, 2 cold.
        net::TrainCar car;
        if (definition->engine) {
            car.kind = definition->engine->kind == formats::EngineKind::electric ? 1 : definition->engine->kind == formats::EngineKind::diesel ? 2 : 0;
        }
        car.file = net::from_utf8(file);
        car.uid = (number << 18) | static_cast<std::uint32_t>(i);
        // RTS's PlaceDrag as the record's 0x100 / 0x200 (docs/reverse/multiplayer-protocol.md).
        car.flags = (entry.flipped ? 1u : 0u) | (entry.engine && entry.cold ? 2u : 0u) | (static_cast<std::uint32_t>(entry.place_drag & 3u) << 8);
        car.mass = definition->mass;
        car.width = definition->width;
        car.length = definition->length;
        car.height = definition->height;
        car.handbrake = handbrake;
        car.max_handbrake = definition->brakes.max_handbrake_force;
        out.records.push_back(std::move(car));
        out.cargo.push_back(consist_cargo(entry, *definition));
        if (out.top_speed <= 0.0f && definition->engine && definition->engine->max_velocity > 0.0f) out.top_speed = definition->engine->max_velocity;
    }
    if (max_velocity > 0.0f) out.top_speed = max_velocity;
    if (out.cars.empty() && out.error.empty()) out.error = tr("no cars");
    return out;
}

std::optional<simulation::TrackTraveller> ServerRoute::path_front(const formats::TrainPath& path, const double length, const double back) {
    if (path.nodes.empty()) return std::nullopt;
    const auto& first = path.nodes.front();
    const auto start = path.points[first.point].position;
    const auto location = network_->locate(
        simulation::TrackPoint{.tile_x = start.tile_x, .tile_z = start.tile_z, .x = start.x, .y = start.y, .z = start.z}, 20.0);
    if (!location) return std::nullopt;
    // The first leg: towards the next node's point (metres, across tiles).
    double dx = 0.0, dz = 0.0;
    if (first.next != formats::PathNode::invalid && first.next < path.nodes.size()) {
        const auto next = path.points[path.nodes[first.next].point].position;
        dx = (next.tile_x - start.tile_x) * 2048.0 + (next.x - start.x);
        dz = (next.tile_z - start.tile_z) * 2048.0 + (next.z - start.z);
    }
    simulation::TrackTraveller rear(*network_, location->node, location->offset, true);
    {
        auto ahead = rear;
        const auto here = rear.pose();
        ahead.move(1.0);
        const auto there = ahead.pose();
        const double ax = (there.tile_x - here.tile_x) * 2048.0 + (there.x - here.x);
        const double az = (there.tile_z - here.tile_z) * 2048.0 + (there.z - here.z);
        if (ax * dx + az * dz < 0.0) rear = simulation::TrackTraveller(*network_, location->node, location->offset, false);
    }
    if (back > 0.0) {
        simulation::TrackTraveller behind(*network_, rear.node(), rear.offset(), !rear.forward());
        behind.move(back);
        rear = simulation::TrackTraveller(*network_, behind.node(), behind.offset(), !behind.forward());
    }
    auto front = rear;
    front.move(length);
    return front;
}

} // namespace openrts::server
