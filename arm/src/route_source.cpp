// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "route_source.hpp"

#include <openrts/assets/route_content.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/route_database.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/signal_config.hpp>
#include <openrts/signalling/route_line.hpp>
#include <openrts/signalling/route_profile.hpp>
#include <openrts/signalling/signalling_file.hpp>
#include <openrts/signalling/sim/simulator.hpp>
#include <openrts/signalling/sim/timetable_line.hpp>
#include <openrts/simulation/electrification.hpp>
#include <openrts/simulation/retarders.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/timetables/rts_import.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <memory>

namespace openrts::arm {

namespace fs = std::filesystem;
namespace sg = openrts::signalling;
namespace sim = openrts::signalling::sim;
using ui::tr;
using ui::trf;

namespace {

std::string utf8(const fs::path& path) {
    const auto u = path.u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}

} // namespace

std::vector<std::string> list_routes(const fs::path& root) {
    // As the game's start menu finds them: ROUTES on disk, packs and mods.
    std::error_code ec;
    if (root.empty() || !fs::is_directory(root / "ROUTES", ec)) return {};
    return core::installation_routes(root, ".tdb");
}

sim::LineResult open_route(const fs::path& root, const std::string& route, std::string& note) {
    sim::LineResult out;
    const auto began = std::chrono::steady_clock::now();
    std::error_code ec;
    if (root.empty() || !fs::is_directory(root / "ROUTES", ec)) {
        out.error = trf("«%s» is not a game's folder: it has no ROUTES", utf8(root).c_str());
        return out;
    }
    core::Vfs vfs;
    core::mount_installation(vfs, root, core::load_installation_config(root));
    vfs.build_index();
    const auto path = core::VirtualPath::parse("ROUTES/" + route);
    std::string error;
    const std::shared_ptr<simulation::TrackNetwork> network = path ? simulation::TrackNetwork::load(vfs, *path, &error) : nullptr;
    if (!network) {
        out.error = trf("route «%s»: its track does not load: %s", route.c_str(), error.c_str());
        return out;
    }
    (void)simulation::load_retarders(vfs, *path, *network); // a hump yard's (signalling/hump_data.hpp)
    const auto database = formats::load_route_database(vfs, *path);
    // The route's sigcfg for the masts' white lenses, as the server's line has them.
    const auto lamps = formats::load_signal_config(vfs, *path);
    const auto electrification = simulation::Electrification::load(vfs, *path, *network);
    const auto crossings = assets::level_crossing_objects(vfs, *path, network->database());
    const auto definition = formats::load_route_definition(vfs, *path);
    // The map's author's edits, as the server takes them.
    std::vector<std::string> wrong;
    const auto file = sg::load_signalling_file(vfs, *path, wrong);
    const auto edits = file ? file->edits : sg::AuthorEdits{};
    const auto places = sg::signal_places(assets::signal_objects(vfs, *path, sg::signal_tiles(edits)));
    auto built = sg::build_route_line(*network, database, {}, {}, lamps.ok() ? &lamps : nullptr, electrification.get(), &crossings,
                                      definition.ok() ? definition.speed_limit : 0.0f, sg::load_route_corrections(vfs, route), {.author = &edits, .places = &places, .side_tracks = sg::side_tracks_coded(file ? &*file : nullptr)});
    if (!built.ok()) {
        out.error = trf("the interlocking on the route: %s", built.error.c_str());
        return out;
    }
    // The line as the consoles take it: the texts a server would send, read here.
    auto files = sg::console_files(*built.line, route, core::fold_case(route), sg::RouteBuildOptions{}.search);
    sim::LineFiles texts;
    texts.main = std::move(files.main);
    texts.texts = std::move(files.texts);
    auto loaded = sim::load_line(std::move(texts));
    if (!loaded.ok()) {
        out.error = trf("route «%s»: the consoles get no line: %s", route.c_str(), loaded.error.c_str());
        return out;
    }
    if (loaded.line->infra->hash != built.line->infra->hash) {
        out.error = trf("route «%s»: %s", route.c_str(), tr("the consoles get no line: its texts give another graph when read back"));
        return out;
    }
    auto line = std::make_shared<sim::Line>(*loaded.line);
    line->name = route;
    // The trainer's own line from here on: its trains and its time are the trainer's, not a server's.
    line->route.clear();
    line->scenario = {};
    const auto& in = *line->infra;
    // Its speeds and grades, from the track database the way the game's trains read them.
    sg::RouteProfileReport report;
    line->profile = std::make_shared<const sg::LineProfile>(sg::route_profile(*network, *built.line, definition.ok() ? definition.speed_limit : 0.0f, &report));
    // The tracks with a platform, by the derivation's stations.
    for (std::size_t i = 0; i < built.line->stations.stations.size() && i < built.line->binding.stations.size(); ++i) {
        const auto id = built.line->binding.stations[i];
        if (id == sg::StationId::none || sg::ix(id) >= line->stations.size()) continue;
        for (const auto& track : built.line->stations.stations[i].tracks)
            if (track.platform) line->stations[sg::ix(id)].platforms.push_back(track.number);
    }
    // What the route's scenarios hold of a timetable, and what its data lacks.
    auto extras = std::make_shared<sim::RouteExtras>();
    {
        std::vector<std::string> names;
        for (const auto& station : in.stations) names.push_back(station.name);
        auto imported = timetables::import_rts_activities(vfs, *path, names);
        extras->imported = std::move(imported.timetable);
        extras->imported.route = route;
        extras->imported.name = trf("%s: from the route's scenarios", route.c_str());
        extras->import_notes = std::move(imported.notes);
        extras->import_notes.insert(extras->import_notes.begin(),
                                    trf("the route's scenarios: %d read, %d trains in them, %d with a timetable", static_cast<int>(imported.activities),
                                        static_cast<int>(imported.trains), static_cast<int>(imported.scheduled)));
    }
    using Area = sim::DataIssue::Area;
    if (report.posts == 0)
        extras->issues.push_back({Area::speed, true, {}, tr("the route has no speed post at all: the trains know only the route's own limit")});
    if (report.route_limit_kmh == 0)
        extras->issues.push_back({Area::speed, false, {}, tr("the route names no speed limit of its own (SpeedLimit): where no post applies there is no limit")});
    if (report.edges_unbound > 0)
        extras->issues.push_back({Area::speed, false, {}, trf("%d pieces of the graph have no place on the route's track: no limit and no grade there",
                                                           static_cast<int>(report.edges_unbound))});
    if (report.no_height > 0)
        extras->issues.push_back({Area::grade, false, {}, trf("%d pieces of track give no height: counted as level", static_cast<int>(report.no_height))});
    if (report.steep > 0)
        extras->issues.push_back({Area::grade, false, {}, trf("%d places steeper than 40 per mille (a step in the track's heights): cut to 40", static_cast<int>(report.steep))});
    extras->profile_note = trf("Speeds and grades of the route: %d speed posts, the route's own limit %d km/h, the limits from %d to %d km/h, %d side-track "
                               "pieces at the rules' %d km/h; grades up to %.1f per mille; read in %.0f ms",
                               static_cast<int>(report.posts), report.route_limit_kmh, report.least_kmh, report.most_kmh, static_cast<int>(report.side_capped),
                               static_cast<int>(sg::side_track_kmh), report.steepest, report.ms);
    line->extras = std::move(extras);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
    note = trf("Route «%s» is the trainer's line: %d stations, %d switches, %d signals, %d routes; built in %.1f s", route.c_str(),
               static_cast<int>(in.stations.size()), static_cast<int>(in.switches.size()), static_cast<int>(in.signals.size()),
               static_cast<int>(in.routes.size()), seconds);
    out.line = std::move(line);
    return out;
}

} // namespace openrts::arm
