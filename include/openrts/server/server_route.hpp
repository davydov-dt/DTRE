// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <thread>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/cargo.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/simulation/cargo.hpp>
#include <openrts/simulation/stock_rules.hpp>
#include <openrts/formats/route_database.hpp>
#include <openrts/formats/route_geo.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/train_path.hpp>
#include <openrts/industry/load.hpp>
#include <openrts/industry/stores.hpp>
#include <openrts/industry/works.hpp>
#include <openrts/net/snapshot.hpp>
#include <openrts/server/station_routes.hpp>
#include <openrts/simulation/electrification.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/track_traveller.hpp>
#include <openrts/simulation/train.hpp>

// The route an openRTS server plays (docs/server.md): its track network, its
// signals running their scripts, the paths and the rolling stock the
// dispatcher makes trains from, and the counts a client checks at the login.
namespace openrts::server {

// The four counts of the login reply. rts1.exe compares them with its own
// route's (0x47A1A0, 0x47AAEE..0x47AB42) and refuses a route that differs:
// "Route count of tdb items / track items / electric substations /
// electrosections doesn't match server's". CONFIRMED against the live
// capture of 2026-11-05 (Kuban: 1653 nodes = 921 vector + 555 junction + 177
// end, 4074 items, 3, 3).
struct RouteCounts {
    std::uint32_t nodes{};       // TDB TrackNodes
    std::uint32_t items{};       // TDB TrItemTable
    std::uint32_t substations{}; // .electrotype substations
    std::uint32_t sections{};    // .electrodb electrosections
};

// A consist made a train: the cars for the server's simulation and their
// records for the network.
struct ConsistTrain {
    std::vector<simulation::CarSetup> cars;
    std::vector<net::TrainCar> records;
    // Each car's own load from the consist (docs/cargo.md, "Loaded from the
    // start"), as a placement keeps it (net::placement_cargo); empty: none.
    std::vector<net::Bytes> cargo;
    float top_speed{}; // m/s: the consist's MaxVelocity, else its first engine's
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty() && !cars.empty(); }
};

class ServerRoute {
public:
    // `root`: the RTS installation; `route`: its folder under ROUTES.
    // `data`: where the server keeps its files (never the installation); a
    // route database saved there (save_signal_defaults) is read in place of
    // the installation's.
    [[nodiscard]] static std::unique_ptr<ServerRoute> load(const std::filesystem::path& root, const std::string& route,
                                                           std::string& error, const std::filesystem::path& data = {});
    ~ServerRoute();
    ServerRoute(const ServerRoute&) = delete;
    ServerRoute& operator=(const ServerRoute&) = delete;

    [[nodiscard]] const std::string& folder() const noexcept { return folder_; }
    // The content and the route's folder in it (the trains the server runs
    // itself load their DLLs from there).
    [[nodiscard]] const core::Vfs& vfs() const noexcept { return vfs_; }
    [[nodiscard]] const core::VirtualPath& route_path() const noexcept { return route_; }
    [[nodiscard]] const std::string& route_id() const noexcept { return route_id_; } // the .trk RouteID
    [[nodiscard]] float speed_limit() const noexcept { return speed_limit_; }        // the .trk's SpeedLimit, m/s (0: none)
    [[nodiscard]] const formats::RouteGeo& geo() const noexcept { return geo_; }     // where it is on the globe
    [[nodiscard]] const RouteCounts& counts() const noexcept { return counts_; }
    [[nodiscard]] simulation::TrackNetwork& network() noexcept { return *network_; }
    // nullptr when the route's signals did not load (the server runs without).
    [[nodiscard]] simulation::SignalSystem* signals() noexcept { return signals_.get(); }
    // The route's line (.electrotype, .electrodb) as the clients load it:
    // its substations and electrosections for the dispatcher (GameServer's
    // power_*); nullptr on a route not electrified by sections.
    [[nodiscard]] simulation::Electrification* electrification() noexcept { return electrification_.get(); }
    // The line as its files have it, whatever they are (Electrification::mode:
    // a route with nothing but .trk's Electrified, one without a wire): what
    // an engine for this route is chosen by. The one above when there is one.
    [[nodiscard]] const simulation::Electrification& line() const noexcept { return electrification_ ? *electrification_ : *line_; }
    // The world's LevelCr objects (the consoles' diagrams: signalling/route_crossings.hpp).
    [[nodiscard]] const std::vector<formats::WorldObjectPlacement>& level_crossings() const noexcept { return level_crossings_; }
    [[nodiscard]] const std::vector<formats::TrainPath>& paths() const noexcept { return paths_; }
    // A path by file stem or TrPathName, case ignored.
    [[nodiscard]] const formats::TrainPath* path(std::string_view name) const;
    // The consists of the installation (TRAINS/CONSISTS_RTS, then CONSISTS,
    // and the folders under them: the MDD build keeps its freight trains in
    // "Грузовые поезда РЖД/..."), by name, the first of a name kept.
    [[nodiscard]] std::vector<std::string> consist_names() const;
    // The same with each one's file (a path consist() takes as it is).
    struct ConsistFile {
        std::string name; // the file's stem
        std::string path; // e.g. "TRAINS/CONSISTS/Грузовые поезда РЖД/Крытые/x.con"
    };
    [[nodiscard]] std::vector<ConsistFile> consist_files() const;
    // What the placement generator needs of each consist whose cars are
    // installed, read on a thread of its own (the MDD build's 2800
    // consists take some 12 s; the server goes on meanwhile): started by
    // start_consist_summaries() (the session's start), null until read.
    struct ConsistSummary {
        std::string name, path;
        bool passenger = false, freight = false;
        // An engine alone (up to 4 sections, 70 m: 3ТЭ10М, ВЛ80С by 2); a
        // multiple unit: its cars all engines (RTS's ЭР9 and ЭД9М trailers
        // are engines too), not an engine alone; a rake: no engine at all.
        bool locomotive = false, multiple_unit = false, rake = true;
        float mass = 0.0f; // t
        double length = 0.0;
        // Each electric engine's WorksOnLineVoltages (empty: any line).
        std::vector<std::vector<formats::LineVoltageRange>> electric;
        std::vector<std::uint32_t> cars; // front to back, by their place in consist_vehicles()
        bool loaded = false;             // its file puts a cargo on a car
    };
    // A car the consists name, as the freight trains' maker weighs it (freight_maker.hpp).
    struct Vehicle {
        std::string folder, name; // name: the file's stem
        bool engine = false;      // an .eng
        bool passenger = false;
        float mass = 0.0f; // t
        float width = 0.0f, height = 0.0f, length = 0.0f;
        float pair_load = 0.0f, own_load = 0.0f; // kg: WagonDefinition::pair_load, own_load
        formats::EngineKind kind = formats::EngineKind::unknown; // an engine's
        float power = 0.0f, force = 0.0f, top_speed = 0.0f;      // W, N, m/s; 0: its file gives none
        std::vector<formats::LineVoltageRange> lines;            // an electric one's WorksOnLineVoltages (empty: any)
    };
    void start_consist_summaries();
    [[nodiscard]] const std::vector<ConsistSummary>* consist_summaries() const noexcept;
    // The cars of those consists; ready with them.
    [[nodiscard]] const std::vector<Vehicle>& consist_vehicles() const noexcept { return vehicles_; }
    [[nodiscard]] std::pair<std::size_t, std::size_t> consist_summaries_read() const noexcept { return {summaries_read_, summaries_total_}; }
    // A consist's cars; `number` goes into each car's uid (number << 18 |
    // index). The wagon files are read once and kept for the server's life.
    [[nodiscard]] ConsistTrain consist(std::string_view name, std::uint32_t number);
    // The cargoes the loaded files' own may be (docs/cargo.md, "The loaded
    // file's own cargo") on any of these cars; empty: none of them has one.
    [[nodiscard]] std::vector<const formats::CargoKind*> own_cargo_kinds(const ConsistTrain& train);
    // Says which it is on the cars of train `number` that the choice takes
    // in (simulation::name_own_cargoes); the loads they have besides stay.
    void name_own_cargo(const std::vector<simulation::CarSetup>& cars, const std::vector<net::TrainCar>& records, std::vector<net::Bytes>& cargo,
                        const simulation::OwnCargoChoice& choice, std::uint32_t number);
    // Several consists one after another as one train (the placement
    // generator's engine at a rake's head); its top speed the lowest given.
    [[nodiscard]] ConsistTrain consist_of(const std::vector<std::string>& names, std::uint32_t number);
    // The same from the cars alone (a console's consist): `max_velocity` the
    // consist's (m/s, 0 none).
    [[nodiscard]] ConsistTrain cars(const std::vector<formats::ConsistEntry>& entries, float max_velocity, std::uint32_t number);
    // The front of a train `length` m long whose rear stands at the path's
    // start (`back` m behind it), facing along the path's first leg (as the
    // single player's explore start, TrainView::place_on_path).
    [[nodiscard]] std::optional<simulation::TrackTraveller> path_front(const formats::TrainPath& path, double length, double back = 0.0);
    // Problems met while loading (signals without scripts and the like).
    [[nodiscard]] const std::vector<std::string>& notes() const noexcept { return notes_; }
    // The TDB signal items named `name` in the route database (the
    // signals' "литеры", <RouteID>.rtsdb), case ignored.
    [[nodiscard]] std::vector<std::uint32_t> signal_items(std::string_view name) const;
    // Every signal name with its item (one per named signal object: its
    // first TDB item), by name.
    [[nodiscard]] const std::vector<std::pair<std::string, std::uint32_t>>& signal_names() const noexcept { return signal_names_; }
    // The names by TDB signal item: every item of a named signal object
    // (simulation::rts_signal_names), as the console's map, the journal and
    // "save all" look them up.
    [[nodiscard]] const std::map<std::uint32_t, std::string>& signal_item_names() const noexcept { return signal_item_names_; }
    // The route database's station routes on the network (the dispatcher's
    // segments, GameServer::add_segment).
    [[nodiscard]] const StationRoutes& station_routes() const noexcept { return station_routes_; }
    // The route database as read (the server's saved copy when there is one).
    [[nodiscard]] const formats::RouteDatabase& route_database() const noexcept { return route_database_; }
    // The route's industries (docs/cargo.md, "Destinations"): its pickups by
    // the tracks they serve; empty on a route without them.
    [[nodiscard]] const std::shared_ptr<const industry::RouteIndustries>& industries() const noexcept { return industries_; }
    // Its open stores (docs/cargo.md, "Open stores"), and for each the
    // nearest place where cars are worked, "" none near.
    [[nodiscard]] const std::shared_ptr<const std::vector<industry::Store>>& stores() const noexcept { return stores_; }
    [[nodiscard]] const std::vector<std::string>& store_places() const noexcept { return store_places_; }
    // Its works (docs/cargo.md, "Works"): the route's own file's, or the
    // host's instead of them all once he has changed any (works.json5 in
    // industry_folder). `problems`: those left out, and why.
    [[nodiscard]] const industry::WorksPlan& works_plan() const noexcept { return works_plan_; }
    [[nodiscard]] bool works_by_host() const noexcept { return works_by_host_; }
    [[nodiscard]] industry::WorksStocks works(std::vector<std::string>* problems = nullptr) const;
    // The host's, written; without: the route's own again, the host's file
    // kept as works.old.json5. "" or why not.
    std::string set_works(std::optional<std::vector<industry::WorksPlan::Works>> works);
    // How the signals' modes were set at the load (from the route database).
    [[nodiscard]] const std::string& signal_modes() const noexcept { return signal_modes_; }
    // The route database the server writes and reads first:
    // <data>/server/<route folder>/<the installation's file name>.
    [[nodiscard]] std::filesystem::path saved_database_path() const;
    // The server's placements of this route: <data>/server/<route>/placements.
    [[nodiscard]] std::filesystem::path placements_folder() const;
    // The industry's statistics of this route: <data>/server/<route>/industry.
    [[nodiscard]] std::filesystem::path industry_folder() const;
    // rts_server.exe's "Сохранить всё" for the signals (0x448914): the route
    // database with every signal unit's defaults (UnitFlags bits 2 and 4,
    // DefaultAspect, the name and the other flags as they were) and the
    // types shown as normal, the rest of it as it was, written to
    // saved_database_path() (the one there before kept as .bak).
    // `result`: where, or why not.
    bool save_signal_defaults(std::string& result);

private:
    ServerRoute() = default;

    std::thread summaries_thread_;
    std::atomic<bool> summaries_stop_{false}, summaries_ready_{false};
    std::atomic<std::size_t> summaries_read_{0}, summaries_total_{0};
    std::vector<ConsistSummary> summaries_; // written once, before summaries_ready_
    std::vector<Vehicle> vehicles_;         // with them

    // A consist's car's load for its record (ConsistTrain::cargo).
    [[nodiscard]] net::Bytes consist_cargo(const formats::ConsistEntry& entry, const formats::WagonDefinition& definition);

    core::Vfs vfs_;
    std::shared_ptr<simulation::StockRules> stock_rules_; // TRAINS/OPENRTS/STOCK, read with the first car
    // The cargo files, read with the first consist that names a cargo.
    struct CargoFiles {
        formats::CargoKinds kinds;
        formats::CargoDescriptions descriptions;
        std::vector<formats::CargoObject> objects;
    };
    std::unique_ptr<CargoFiles> cargo_;
    const CargoFiles& cargo_files();
    core::VirtualPath route_;
    std::string folder_;
    std::string route_id_;
    formats::RouteGeo geo_;
    RouteCounts counts_;
    std::unique_ptr<simulation::TrackNetwork> network_;
    std::shared_ptr<const formats::SignalConfig> signal_config_;
    std::shared_ptr<const formats::SignalScriptFile> signal_scripts_;
    std::unique_ptr<simulation::SignalSystem> signals_;
    std::unique_ptr<simulation::Electrification> electrification_;
    std::unique_ptr<simulation::Electrification> line_; // line(), when that is null
    std::vector<formats::WorldObjectPlacement> level_crossings_;
    float speed_limit_ = 0.0f;
    std::vector<formats::TrainPath> paths_;
    std::map<std::string, std::unique_ptr<formats::WagonDefinition>> wagons_; // by folder\name.ext, lower case
    std::vector<std::pair<std::string, std::uint32_t>> signal_names_;           // name, TDB item; by name
    std::map<std::uint32_t, std::string> signal_item_names_;                     // TDB item -> name
    std::string signal_modes_;
    std::filesystem::path data_;
    std::string database_name_;                      // the route database's file name
    std::optional<core::VirtualPath> database_file_; // the installation's
    formats::RouteDatabase route_database_;          // as read (the saved one when there is one)
    std::vector<std::int32_t> unit_records_;         // by signal unit: its SignalUnit in route_database_, -1 none
    StationRoutes station_routes_;                   // points into route_database_
    std::shared_ptr<const industry::RouteIndustries> industries_;
    std::shared_ptr<const std::vector<industry::Store>> stores_;
    std::vector<std::string> store_places_;
    industry::WorksPlan route_works_, works_plan_; // the route's own; those that are
    bool works_by_host_ = false;
    std::vector<std::string> notes_;
};

} // namespace openrts::server
