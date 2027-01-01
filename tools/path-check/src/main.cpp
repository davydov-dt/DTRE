// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openrts-path-check <installation root> <route> <consist> [path...] [--seconds N] [--together] [--following M] [--mount <folder|zip>]
// openrts-path-check <installation root> <route> x --replan      (plan every path from its ends, compare)
// openrts-path-check <installation root> <route> x --junction N  (a junction, its tracks and their signals)
// openrts-path-check <installation root> <route> x --station-routes <station|*>  (the station routes as the КЛУБ's map lays them)
// openrts-path-check <installation root> <route> x [path...] --ek-drive <track> [--ek-branch <junction> <branch>]... [--ek-move <node> <node>]... [--ek-file <corrections>] [--ek-k1 <m>]...
//     (the ЭК's target along each path; OPENRTS_EK_VERBOSE=1: its state and the way's limits too)
// openrts-path-check <installation root> <route> x --ek-order <station|*>  (track numbers entered one after another on each station track, against each entered first)
// openrts-path-check <installation root> <route> x --ek-node <node>  (a node's line number, signals, neighbours; a switch's curves)
//
// Drives a consist with the test driver along route paths (docs/paths.md):
// the path resolved on the network, its junctions reserved by the
// dispatcher, signals evaluated with the train's reserved way, speed limits
// from the speed posts. Each path runs on its own; with --together all the
// given paths run at once (their trains meet at shared junctions). Reports
// how far each train got, its stops, speed against the limit, signals
// passed at danger and what it waits for at the end.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include <openrts/assets/route_content.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/sound.hpp>
#include <openrts/simulation/savpe.hpp>
#include <openrts/simulation/timetable.hpp>
#include <openrts/simulation/electronic_map.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/formats/route_database.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/signal_config.hpp>
#include <openrts/formats/signal_script.hpp>
#include <openrts/formats/train_path.hpp>
#include <openrts/simulation/auto_driver.hpp>
#include <openrts/simulation/dispatcher.hpp>
#include <openrts/simulation/milepost.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/savpe_timetable.hpp>
#include <openrts/simulation/speed_limits.hpp>
#include <openrts/simulation/train.hpp>
#include <openrts/simulation/train_route.hpp>

namespace {

using namespace openrts;

struct Runner {
    std::string path_name;
    std::vector<std::unique_ptr<formats::WagonDefinition>> stock;
    std::unique_ptr<simulation::Train> train;
    std::unique_ptr<simulation::AutoDriver> driver;
    bool freight = true;
    float wait_left = -1.0f;
    double travelled = 0.0;
    simulation::MilepostState milepost; // as the game keeps it (--mileposts)
    double over_limit = 0.0; // worst speed above the limit, m/s
    double top_speed = 0.0;
    std::size_t stops = 0;
    bool moving = false;
    std::size_t passed_at_danger = 0;
    std::vector<std::string> history; // the next signal over the last steps
    std::string failure;
};

std::string load_train(const core::Vfs& vfs, const std::string& consist_name, Runner& runner) {
    const auto consist = formats::load_consist(vfs, consist_name);
    if (!consist.ok()) return "consist: " + consist.error;
    std::vector<simulation::CarSetup> setups;
    bool passenger = false;
    for (const auto& entry : consist.entries) {
        auto wagon = std::make_unique<formats::WagonDefinition>(formats::load_wagon(vfs, entry.folder, entry.name, entry.engine));
        if (!wagon->ok()) return entry.name + ": " + wagon->error;
        passenger = passenger || formats::carries_passengers(*wagon);
        setups.push_back({.definition = wagon.get(), .flipped = entry.flipped,
                          .handbrake = entry.handbrake ? *entry.handbrake / 100.0f : 0.0f});
        runner.stock.push_back(std::move(wagon));
    }
    runner.freight = !passenger;
    runner.train = std::make_unique<simulation::Train>(std::move(setups));
    return {};
}

} // namespace

int main(int argc, char** argv) {
    core::Utf8CommandLine command_line(argc, argv);
    core::utf8_console();
    if (argc < 4) {
        std::fprintf(stderr, "usage: openrts-path-check <installation root> <route> <consist> [path...] [--seconds N] [--together] [--following M]\n");
        return 2;
    }
    const std::filesystem::path root = core::utf8_path(argv[1]);
    const std::string route_name = argv[2];
    const std::string consist = argv[3];
    std::vector<std::string> wanted;
    double seconds = 1800.0;
    bool together = false;
    double following = 0.0;
    bool mileposts = false; // --mileposts: Engine::CurrentMilepost every 10 s
    std::string savpe_voice;       // --savpe-voice <folder>: another voice of the route's
    bool savpe_doors_first = false; // --savpe-doors-first: "двери закрываются" before the next stop
    bool savpe_arrival_alone = false; // --savpe-arrival-alone: arriving, the stop's name without the next one's
    std::vector<std::filesystem::path> mounts; // --mount <folder | zip>: a mod's (as the viewer's --mount)
    for (int i = 4; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--mount" && i + 1 < argc) {
            const std::string value = argv[++i];
            mounts.emplace_back(std::u8string(value.begin(), value.end()));
        } else if (arg == "--seconds" && i + 1 < argc) {
            seconds = std::atof(argv[++i]);
        } else if (arg == "--mileposts") {
            mileposts = true;
        } else if (arg == "--savpe-voice" && i + 1 < argc) {
            savpe_voice = argv[++i];
        } else if (arg == "--savpe-doors-first") {
            savpe_doors_first = true;
        } else if (arg == "--savpe-arrival-alone") {
            savpe_arrival_alone = true;
        } else if (arg == "--together") {
            together = true;
        } else if (arg == "--following" && i + 1 < argc) {
            following = std::atof(argv[++i]);
        } else if ((arg == "--junction" || arg == "--station-routes") && i + 1 < argc) {
            ++i;
        } else if (arg == "--between" && i + 2 < argc) {
            i += 2;
        } else if (arg == "--replan" || arg == "--savpe" || arg == "--ek-lines" || arg == "--ek-sweep") {
        } else if (arg == "--ek" && i + 2 < argc) {
            i += 2;
        } else if ((arg == "--ek-drive" || arg == "--ek-node" || arg == "--ek-file" || arg == "--ek-k1" || arg == "--ek-beyond" || arg == "--ek-order") && i + 1 < argc) {
            ++i;
        } else if (arg == "--ek-route" && i + 1 < argc) {
            ++i;
        } else if ((arg == "--ek-branch" || arg == "--ek-move" || arg == "--ek-enter") && i + 2 < argc) {
            i += 2;
        } else if (arg == "--way" && i + 4 < argc) {
            i += 4;
        } else if (arg == "--items") {
            break; // the node numbers after it
        } else {
            wanted.push_back(arg);
        }
    }
    core::Vfs vfs;
    core::mount_installation(vfs, root, core::load_installation_config(root));
    int mount_order = 1000;
    for (const auto& extra : mounts) {
        const core::VfsMountOptions mount{.layer = core::VfsLayer::mod, .priority = mount_order++};
        if (std::filesystem::is_directory(extra)) {
            vfs.mount_directory(extra, mount);
        } else {
            vfs.mount_zip(extra, mount);
        }
    }
    if (!mounts.empty()) vfs.build_index();
    const auto route = *core::VirtualPath::parse("ROUTES/" + route_name);
    assets::mount_route_trains(vfs, route);
    std::string error;
    auto network = simulation::TrackNetwork::load(vfs, route, &error);
    if (!network) {
        std::printf("network: %s\n", error.c_str());
        return 1;
    }
    // Signals as the viewer loads them.
    auto config = std::make_shared<formats::SignalConfig>(formats::load_signal_config(vfs, route));
    auto scripts = std::make_shared<formats::SignalScriptFile>(formats::load_signal_scripts(vfs, route, *config));
    std::vector<formats::WorldObjectPlacement> placements;
    {
        const auto content = assets::RouteContent::open(vfs, route);
        for (const auto& [_, tile_file] : content->world_tiles()) {
            const auto tile = content->read_world_tile(tile_file);
            for (const auto& object : tile.objects) {
                if (object.kind == formats::WorldObjectKind::signal) placements.push_back(object);
            }
        }
    }
    simulation::SignalSystem signals(*network, config, scripts, std::move(placements));
    simulation::Dispatcher dispatcher(*network);
    signals.set_authority([&](const simulation::Train& train) { return dispatcher.reserved_way(train.id()); });
    const auto definition = formats::load_route_definition(vfs, route);
    simulation::SpeedLimits limits(*network, definition.ok() ? definition.speed_limit : 0.0f);
    std::printf("%s: %zu signal heads, %zu limit posts, route limit %.0f km/h\n", route_name.c_str(), signals.heads().size(),
                limits.posts().size(), limits.route_limit() * 3.6f);
    {
        // Signal names of the route database against the TDB signal items,
        // as RTS matches them (0x4903DC: same tile, x/y/z within 0.2 m).
        const auto database = formats::load_route_database(vfs, route);
        std::size_t named = 0, exact = 0;
        for (const auto& unit : database.signal_units) named += unit.name.empty() ? 0 : 1;
        const auto all = formats::match_signal_units(network->database(), database);
        const auto strict = formats::match_signal_units(network->database(), database, 0.0);
        exact = strict.size();
        const std::size_t matched = all.size();
        {
            // How far the moved ones are from their unit.
            std::vector<double> moved;
            for (const auto& [item, u] : all) {
                if (strict.contains(item)) continue;
                const auto& at = network->database().items[item];
                const auto& p = database.signal_units[u].position;
                const double dx = (at.tile_x - p.tile_x) * 2048.0 + at.x - p.x, dz = (at.tile_z - p.tile_z) * 2048.0 + at.z - p.z;
                moved.push_back(std::sqrt(dx * dx + dz * dz + (at.y - p.y) * (at.y - p.y)));
            }
            std::sort(moved.begin(), moved.end());
            if (!moved.empty()) {
                std::printf("  moved signals: %zu, distance median %.1f m, 90%% %.1f m, max %.1f m\n", moved.size(), moved[moved.size() / 2],
                            moved[moved.size() * 9 / 10], moved.back());
            }
        }
        std::printf("  route database: %zu signal units, %zu named, %zu at their TDB signal as RTS matches, %zu with the "
                    "nearest within 30 m\n",
                    database.signal_units.size(), named, exact, matched);
        // As the names go now: on rts_server.exe's signal objects (0x449C68,
        // the second way's of a mast 20 m off), openRTS's 3 m after.
        std::size_t on_objects = 0;
        for (const auto& items : simulation::rts_signal_name_items(*network, database, network.get())) on_objects += items.empty() ? 0 : 1;
        std::printf("  named units on rts_server.exe's signal objects: %zu of %zu\n", on_objects, named);
    }

    // --between <a> <b>: the junctions joining vector nodes a and b, with
    // their shape, MainRoute and each path's curves (the ЭК's switch speeds).
    for (int i = 4; i + 2 < argc; ++i) {
        if (std::string(argv[i]) != "--between") continue;
        const auto a = static_cast<std::uint32_t>(std::atoi(argv[i + 1]));
        const auto b = static_cast<std::uint32_t>(std::atoi(argv[i + 2]));
        const auto* from = network->node(a);
        if (!from) return 1;
        for (const auto& pin : from->pins) {
            const auto* j = network->node(pin.node);
            if (!j || j->kind != formats::TrackNodeKind::junction) continue;
            bool joins = false;
            for (const auto& other : j->pins) joins = joins || other.node == b;
            if (!joins) continue;
            const auto* shape = j->shape;
            std::printf("junction %u: shape %s, MainRoute %u, pins", j->index, shape ? shape->file_name.c_str() : "?",
                        shape ? shape->main_route.value_or(0) : 0u);
            for (const auto& p : j->pins) std::printf(" %u", p.node);
            std::printf("\n");
            // Each pin's vector node at the junction: its sections there (the
            // switch's own ones are the shape's paths), and its heading.
            const auto& nodes = network->database().nodes;
            for (std::size_t k = 0; k < j->pins.size(); ++k) {
                const auto n = j->pins[k].node;
                if (n >= nodes.size() || nodes[n].sections.empty()) continue;
                const auto& secs = nodes[n].sections;
                // The end at the junction: the start if the node's first pin is the junction.
                const bool at_start = !nodes[n].pins.empty() && nodes[n].pins[0].node == j->index;
                std::printf("  pin %zu node %u (%s end):", k, n, at_start ? "start" : "last");
                for (std::size_t s = 0; s < (std::min)(secs.size(), std::size_t{3}); ++s) {
                    const auto& v = at_start ? secs[s] : secs[secs.size() - 1 - s];
                    const auto* section = network->sections().section(v.section);
                    std::printf(" [%u shape %u r %.0f a %.2f hdg %.1f]", v.section, v.shape, section ? section->radius : -1.0f,
                                section ? section->angle_degrees : 0.0f, v.heading * 57.2958f);
                }
                std::printf("\n");
            }
            if (!shape) continue;
            for (std::size_t p = 0; p < shape->paths.size(); ++p) {
                std::printf("  path %zu:", p);
                for (const auto index : shape->paths[p].sections) {
                    const auto* section = network->sections().section(index);
                    std::printf(" [%u r %.0f a %.2f]", index, section ? section->radius : -1.0f, section ? section->angle_degrees : 0.0f);
                }
                std::printf("\n");
            }
        }
        return 0;
    }
    for (int i = 4; i + 1 < argc; ++i) {
        if (std::string(argv[i]) != "--junction") continue;
        const auto n = static_cast<std::uint32_t>(std::atoi(argv[i + 1]));
        const auto* node = network->node(n);
        const auto* state = network->junction(n);
        if (!node || !state) {
            std::printf("no junction %u\n", n);
            return 1;
        }
        std::printf("junction %u: %zu branches, MainRoute %u, selected %u\n", n, node->branch_count(), state->main_route, state->selected);
        const auto& items = network->database().items;
        for (std::size_t k = 0; k < node->pins.size(); ++k) {
            const auto& pin = node->pins[k];
            const auto* track = network->node(pin.node);
            std::string signs;
            if (track) {
                for (const auto& entry : track->items) {
                    if (entry.item < items.size() && items[entry.item].kind == formats::TrackItemKind::signal) {
                        signs += items[entry.item].signal_direction == 0 ? " along@" : " against@";
                        signs += std::to_string(static_cast<int>(entry.offset));
                    }
                }
            }
            std::printf("  %s pin -> node %u (%s), %.0f m, signals:%s\n", k == 0 ? "trunk " : "branch", pin.node,
                        pin.direction == 1 ? "its start" : "its end", track ? track->length : 0.0, signs.c_str());
        }
        return 0;
    }
    auto paths = formats::load_train_paths(vfs, route);
    std::erase_if(paths, [](const formats::TrainPath& path) { return !path.ok(); });
    // Paths by file name, or by number (#1 is the first) where the console
    // cannot pass the name.
    for (std::size_t i = 0; i < paths.size(); ++i) paths[i].id = "#" + std::to_string(i + 1);
    std::erase_if(paths, [&](const formats::TrainPath& path) {
        return !wanted.empty() && std::find(wanted.begin(), wanted.end(), path.file) == wanted.end()
            && std::find(wanted.begin(), wanted.end(), path.id) == wanted.end();
    });
    if (paths.empty()) {
        std::printf("no paths\n");
        return 1;
    }
    // --items <node...>: the track items on those vector nodes, at their
    // offsets: speed posts (limit, resume, warning, passenger / freight, the
    // speed), signals, platforms.
    for (int a = 4; a < argc; ++a) {
        if (std::string(argv[a]) != "--items") continue;
        const auto& items = network->database().items;
        for (int n = a + 1; n < argc; ++n) {
            const auto id = static_cast<std::uint32_t>(std::atoi(argv[n]));
            const auto* node = network->node(id);
            if (!node) continue;
            std::printf("node %u (%s, %zu pins:", id, node->kind == formats::TrackNodeKind::junction ? "junction" : "vector", node->pins.size());
            for (const auto& pin : node->pins) std::printf(" %u/%u", pin.node, static_cast<unsigned>(pin.direction));
            if (node->kind == formats::TrackNodeKind::junction) {
                if (const auto* state = network->junction(id)) std::printf("; selected %u", state->selected);
                if (node->shape) std::printf("; shape %s main %d", node->shape->file_name.c_str(), node->shape->main_route.value_or(-1));
            }
            std::printf("):\n");
            for (const auto& entry : node->items) {
                if (entry.item >= items.size()) continue;
                const auto& item = items[entry.item];
                std::printf("  at %7.1f item %u %s", entry.offset, entry.item, item.keyword.c_str());
                if (const auto post = formats::speed_post(item)) {
                    std::printf(" flags 0x%X limit %d resume %d warning %d pass %d freight %d speed %.0f km/h number %.0f", post->flags,
                                post->limit, post->resume, post->warning, post->passenger, post->freight, post->speed * 3.6, post->number);
                    // Which way it is for (SpeedLimits: along / against the node).
                    const simulation::SpeedLimits limits(*network, -1.0f);
                    if (const auto* on = limits.post(entry.item)) std::printf(" angle %.3f along %d against %d", post->angle, on->along, on->against);
                }
                if (!item.name.empty()) std::printf(" '%s'", item.name.c_str());
                if (!item.station.empty()) std::printf(" station '%s'", item.station.c_str());
                std::printf(" data_flags 0x%X\n", item.data_flags);
            }
        }
        return 0;
    }
    // --station-routes <station|*>: the route database's station routes as
    // the КЛУБ's map lays them (ElectronicMap::routes): for each station
    // whose name holds the text, each route's way (both ways but a one-way
    // route's, each of its paths laid), its ends (a station track's number,
    // "line" for an end onto a stretch, and the stations that line leads to:
    // MapRoute::toward), the train signals along it with
    // their names and the switches it passes off the straight; then the
    // routes that were not laid. "@<file>": the station's name in a UTF-8
    // file (the console passes the code page's).
    for (int a = 4; a + 1 < argc; ++a) {
        if (std::string(argv[a]) != "--station-routes") continue;
        std::string station = argv[a + 1];
        if (!station.empty() && station[0] == '@') {
            std::ifstream in(std::filesystem::path(station.substr(1)), std::ios::binary);
            std::getline(in, station);
            if (station.size() >= 3 && station.compare(0, 3, "\xEF\xBB\xBF") == 0) station.erase(0, 3);
            while (!station.empty() && (station.back() == '\r' || station.back() == '\n')) station.pop_back();
        }
        const auto database = formats::load_route_database(vfs, route);
        const auto item_unit = formats::rts_signal_units(network->database(), database);
        const simulation::ElectronicMap map(*network, database, simulation::map_signals(signals, item_unit, database));
        std::map<std::uint32_t, std::uint32_t> item_of; // signal object -> TDB item
        for (const auto& head : signals.heads()) item_of.emplace(head.object, head.track_item);
        const auto name_of = [&](const std::uint32_t object) -> std::string {
            const auto it = item_of.find(object);
            if (it == item_of.end() || it->second >= item_unit.size()) return "?";
            const auto u = item_unit[it->second];
            if (u < 0 || static_cast<std::size_t>(u) >= database.signal_units.size()) return "?";
            const auto& name = database.signal_units[static_cast<std::size_t>(u)].name;
            return name.empty() ? "(no name)" : name;
        };
        const auto end_of = [&](const std::optional<std::size_t> track, const bool line) -> std::string {
            if (track) return "track " + map.tracks()[*track].name;
            return line ? "line" : "point";
        };
        std::printf("station routes: %zu in the table, %zu ways laid; map: %zu station tracks\n", map.table_routes(), map.routes().size(),
                    map.tracks().size());
        std::set<std::size_t> laid;
        for (const auto& r : map.routes()) {
            laid.insert(r.route);
            if (station != "*" && r.station.find(station) == std::string::npos) continue;
            std::printf("'%s' route %zu '%s'%s%s%s%s: '%s' (%s) -> '%s' (%s), %.0f m\n", r.station.c_str(), r.route, r.name.c_str(),
                        r.reverse ? " reversed" : "", r.alternative ? " (another path)" : "", r.main_track ? " [main]" : "",
                        r.shunting ? " [shunting]" : "", r.from.c_str(), end_of(r.from_track, r.from_line).c_str(), r.to.c_str(),
                        end_of(r.to_track, r.to_line).c_str(), r.length);
            // The stations its line leads to (the names for the corrections' branches).
            if (!r.toward.empty()) {
                std::printf("  toward:");
                for (std::size_t k = 0; k < r.toward.size(); ++k) std::printf("%s '%s'", k ? "," : "", r.toward[k].c_str());
                std::printf("\n");
            }
            std::printf("  signals:");
            for (const auto& s : r.signals) std::printf(" %s at %.0f", name_of(s.object).c_str(), s.distance);
            std::printf("\n  switches off the straight:");
            for (const auto& t : r.turns) std::printf(" at %.0f %.0f km/h%s", t.distance, t.speed * 3.6f, t.facing ? "" : " (trailing)");
            std::printf("\n");
        }
        std::size_t missing = 0;
        for (std::size_t i = 0; i < database.routes.size(); ++i) {
            if (laid.contains(i)) continue;
            ++missing;
            if (station != "*" && database.routes[i].station.find(station) == std::string::npos) continue;
            std::printf("not laid: '%s' route %zu '%s' (%s -> %s)\n", database.routes[i].station.c_str(), i, database.routes[i].name.c_str(),
                        database.routes[i].start.c_str(), database.routes[i].end.c_str());
        }
        std::printf("%zu routes not laid\n", missing);
        return 0;
    }
    // --way <node> <offset> <+|-> <track>: the ЭК's way (ElectronicMap::way)
    // to station track <track> from that point: its parts, the station
    // tracks it runs on and the switches it takes off the straight.
    for (int a = 4; a + 4 < argc; ++a) {
        if (std::string(argv[a]) != "--way") continue;
        const auto node = static_cast<std::uint32_t>(std::atoi(argv[a + 1]));
        const double offset = std::atof(argv[a + 2]);
        const bool forward = std::string(argv[a + 3]) == "+";
        const auto number = static_cast<std::uint32_t>(std::atoi(argv[a + 4]));
        const auto database = formats::load_route_database(vfs, route);
        const simulation::ElectronicMap map(*network, database, {});
        const auto way = map.way(*network, node, offset, forward, number);
        std::printf("way from %u at %.0f %s to track %u: %zu parts\n", node, offset, forward ? "+" : "-", number, way.parts.size());
        for (const auto& part : way.parts) {
            std::printf("  [%u %s %.0f..%.0f at %.0f m]", part.node, part.forward ? "+" : "-", part.entry, part.exit, part.distance);
            for (const auto& t : map.tracks())
                for (const auto& sp : t.spans)
                    if (sp.node == part.node) std::printf(" '%s' '%s'", t.station.c_str(), t.name.c_str());
            std::printf("\n");
        }
        for (const auto& t : way.turns) std::printf("  turn at %.0f m %.0f km/h\n", t.distance, t.speed * 3.6);
        return 0;
    }
    // --ek <track> <station>: at each platform of that station on the paths
    // (its name containing the text), the КЛУБ's way to station track
    // <track> (ElectronicMap::way): its parts and the switches it takes off
    // the straight with their speeds (the limits it gives).
    for (int a = 4; a + 2 < argc; ++a) {
        if (std::string(argv[a]) != "--ek") continue;
        const auto number = static_cast<std::uint32_t>(std::atoi(argv[a + 1]));
        const std::string station = argv[a + 2];
        const auto database = formats::load_route_database(vfs, route);
        const simulation::ElectronicMap map(*network, database, {});
        std::printf("map: %zu station tracks; track %u at '%s'\n", map.tracks().size(), number, station.c_str());
        // Every station track with its name, number and nodes (to find a station's).
        for (const auto& t : map.tracks()) {
            std::printf("track '%s' '%s' number %u park '%s' nodes", t.station.c_str(), t.name.c_str(), t.number, t.park.c_str());
            for (const auto& sp : t.spans) std::printf(" %u[%.0f..%.0f]", sp.node, sp.from, sp.to);
            std::printf("\n");
        }
        for (const auto& path : paths) {
            auto plan = simulation::plan_from_path(*network, path, &error);
            if (!plan) continue;
            const auto built = simulation::build_route(*network, *plan);
            if (!built.ok()) continue;
            const auto& items = network->database().items;
            for (const auto& pass : simulation::platform_passes(*network, built)) {
                if (pass.far_item >= items.size() || (station != "*" && items[pass.far_item].station.find(station) == std::string::npos)) continue;
                for (const double back : {pass.length + 1500.0, pass.length + 1000.0, pass.length + 600.0, pass.length + 300.0, pass.length, 0.0}) {
                    const auto at = built.legs[pass.leg].at(pass.far - back);
                    if (!at) continue;
                    for (const bool turned : {false, true}) {
                    const auto way = map.way(*network, at->node, at->offset, turned ? !at->forward : at->forward, number);
                    if (turned) std::printf("  facing back: ");
                    std::printf("%s %s: %s, %s end (node %u at %.0f): way %zu parts", path.id.c_str(), path.file.c_str(),
                                items[pass.far_item].station.c_str(), back > pass.length + 1.0 ? "before" : back > 0.0 ? "near" : "far", at->node, at->offset,
                                way.parts.size());
                    if (!way.parts.empty()) std::printf(" (to %.0f m, last node %u)", way.parts.back().distance, way.parts.back().node);
                    for (const auto& part : way.parts)
                        std::printf(" [%u %s %.0f..%.0f at %.0f m]", part.node, part.forward ? "+" : "-", part.entry, part.exit, part.distance);
                    for (const auto& t : way.turns) std::printf(", turn at %.0f m %.0f km/h", t.distance, t.speed * 3.6);
                    std::printf("\n");
                    }
                }
            }
        }
        return 0;
    }
    // --ek-order <station|*>: a train standing on each of the station's
    // tracks (a quarter, half and three quarters along it, facing either
    // way), each of the station's numbers entered after each other one, and
    // again after that one (or itself): the ЭК's target must be the one the
    // number entered first gives. "@<file>" as for --station-routes.
    for (int a = 4; a + 1 < argc; ++a) {
        if (std::string(argv[a]) != "--ek-order") continue;
        std::string station = argv[a + 1];
        if (!station.empty() && station[0] == '@') {
            std::ifstream in(std::filesystem::path(station.substr(1)), std::ios::binary);
            std::getline(in, station);
            while (!station.empty() && station.back() == '\r') station.pop_back();
        }
        const auto database = formats::load_route_database(vfs, route);
        const auto item_unit = simulation::signal_units_by_item(*network, database);
        simulation::ElectronicMap map(*network, database, simulation::map_signals(signals, item_unit, database));
        (void)simulation::load_ek_corrections(map, vfs, route.str());
        std::map<std::uint32_t, std::uint32_t> item_of; // signal object -> TDB item
        for (const auto& head : signals.heads()) item_of.emplace(head.object, head.track_item);
        const auto shown = [&](const simulation::EkTarget& target) -> std::string {
            if (!target.matched) return "без ЭК";
            if (!target.has_target) return "no target";
            const auto it = item_of.find(target.object);
            const auto unit = it == item_of.end() || it->second >= item_unit.size() ? -1 : item_unit[it->second];
            const auto name = unit < 0 ? std::string("?") : database.signal_units[static_cast<std::size_t>(unit)].name;
            return name + " " + std::to_string(static_cast<int>(target.distance)) + " m";
        };
        std::map<std::string, std::set<std::uint32_t>> numbers;
        for (const auto& t : map.tracks()) numbers[t.station].insert(t.number);
        std::size_t asked = 0, other = 0;
        for (const auto& t : map.tracks()) {
            if ((station != "*" && t.station != station) || t.spans.empty()) continue;
            const auto& span = t.spans[t.spans.size() / 2];
            auto entered = numbers[t.station];
            entered.insert({1, 2});
            for (const double part : {0.25, 0.5, 0.75})
                for (const bool forward : {true, false}) {
                    const double at = span.from + (span.to - span.from) * part;
                    std::map<std::uint32_t, simulation::EkTarget> first;
                    std::map<std::uint32_t, simulation::EkState> states;
                    for (const auto n : entered) first[n] = map.update(states[n], *network, span.node, at, forward, n, {});
                    for (const auto before : entered)
                        for (const auto n : entered) {
                            if (n == before) continue;
                            auto state = states[before];
                            const auto then = map.update(state, *network, span.node, at, forward, n, {});
                            const auto& was = first[n];
                            ++asked;
                            if (then.matched == was.matched && then.has_target == was.has_target && then.object == was.object
                                && std::abs(then.distance - was.distance) < 1.0)
                                continue;
                            ++other;
                            std::printf("'%s' track %s, %.0f of %u %s: %u after %u: %s, entered first: %s\n", t.station.c_str(), t.name.c_str(), at, span.node,
                                        forward ? "+" : "-", n, before, shown(then).c_str(), shown(was).c_str());
                        }
                    // The number entered again, the КЛУБ making it afresh (LegacyConsist::klub_after).
                    for (const auto n : entered)
                        for (const auto between : entered) {
                            auto state = states[n];
                            if (between != n) (void)map.update(state, *network, span.node, at, forward, between, {});
                            state.number = ~0u;
                            const auto again = map.update(state, *network, span.node, at, forward, n, {});
                            const auto& was = first[n];
                            ++asked;
                            if (again.matched == was.matched && again.has_target == was.has_target && again.object == was.object
                                && std::abs(again.distance - was.distance) < 1.0)
                                continue;
                            ++other;
                            std::printf("'%s' track %s, %.0f of %u %s: %u again after %u: %s, entered first: %s\n", t.station.c_str(), t.name.c_str(), at,
                                        span.node, forward ? "+" : "-", n, between, shown(again).c_str(), shown(was).c_str());
                        }
                }
        }
        std::printf("%zu entered after another, %zu with another answer\n", asked, other);
        return 0;
    }
    // --ek-lines: every line node of the ЭК: its track number (0: numbered
    // twice), single or not, its train signals' names.
    for (int a = 4; a < argc; ++a) {
        if (std::string(argv[a]) != "--ek-lines") continue;
        const auto database = formats::load_route_database(vfs, route);
        const auto item_unit = simulation::signal_units_by_item(*network, database);
        const auto listed = simulation::map_signals(signals, item_unit, database);
        const simulation::ElectronicMap map(*network, database, listed);
        for (std::uint32_t k = 0; k < network->node_count(); ++k) {
            const auto* n = network->node(k);
            if (!n || n->kind != formats::TrackNodeKind::vector) continue;
            std::string names;
            for (const auto& s : listed)
                if (s.node == k) names += " " + (s.name.empty() ? std::string("?") : s.name) + (s.forward ? "+" : "-");
            std::printf("%u: line %u%s, %.0f m:%s\n", k, map.line_number(k),
                        map.one_track_line(k) ? " single, one track" : map.single_line(k) ? " single" : "", n->length, names.c_str());
        }
        return 0;
    }
    // --ek-node <node>: the ЭК's line data of a vector node: its line
    // track number, single or not, its train signals (name, offset, way)
    // and, every 250 m, the nearest other track's point (its line number,
    // 0 none, node, metres off).
    for (int a = 4; a + 1 < argc; ++a) {
        if (std::string(argv[a]) != "--ek-node") continue;
        const auto probe = static_cast<std::uint32_t>(std::atoi(argv[a + 1]));
        const auto database = formats::load_route_database(vfs, route);
        const auto item_unit = simulation::signal_units_by_item(*network, database);
        const auto listed = simulation::map_signals(signals, item_unit, database);
        const simulation::ElectronicMap map(*network, database, listed);
        const auto* n = network->node(probe);
        if (!n) return 1;
        if (n->kind == formats::TrackNodeKind::junction) {
            // A switch: its shape, each path's sharpest curve and the ЭК's speed off its MainRoute.
            const auto* shape = n->shape;
            std::printf("junction %u: shape %s, MainRoute %u, ЭК turn %.0f km/h\n", probe, shape ? shape->file_name.c_str() : "?",
                        shape ? shape->main_route.value_or(0) : 0u, simulation::switch_speed(shape, network->sections()) * 3.6f);
            if (shape)
                for (std::size_t k = 0; k < shape->paths.size(); ++k) {
                    std::printf("  path %zu:", k);
                    for (const auto index : shape->paths[k].sections)
                        if (const auto* section = network->sections().section(index))
                            std::printf(" %u (length %.1f radius %.0f)", index, section->length, section->radius);
                    std::printf("\n");
                }
            return 0;
        }
        std::printf("node %u: %.0f m, line %u%s\n", probe, n->length, map.line_number(probe),
                    map.one_track_line(probe) ? " single, one track" : map.single_line(probe) ? " single" : "");
        for (std::size_t e = 0; e < n->pins.size() && e < 2; ++e) {
            const auto* j = network->node(n->pins[e].node);
            std::printf("  end %zu: node %u", e, n->pins[e].node);
            if (j && j->kind == formats::TrackNodeKind::junction) {
                const auto* state = network->junction(j->index);
                std::printf(" junction (MainRoute %u):", state ? state->main_route : 0u);
                for (const auto& pin : j->pins) std::printf(" %u [line %u]", pin.node, map.line_number(pin.node));
            }
            std::printf("\n");
        }
        for (const auto& c : map.line_conflicts())
            if (c.node == probe) std::printf("  numbered %u by %s, %u by %s\n", c.number, c.station.c_str(), c.other, c.other_station.c_str());
        std::map<std::uint32_t, std::uint32_t> item_of;
        for (const auto& head : signals.heads()) item_of.emplace(head.object, head.track_item);
        for (const auto& s : listed) {
            if (s.node != probe) continue;
            std::string name = "?";
            if (const auto it = item_of.find(s.object); it != item_of.end() && it->second < item_unit.size()) {
                const auto u = item_unit[it->second];
                if (u >= 0 && static_cast<std::size_t>(u) < database.signal_units.size()) name = database.signal_units[static_cast<std::size_t>(u)].name;
            }
            std::printf("  signal %s at %.0f %s\n", name.c_str(), s.offset, s.forward ? "+" : "-");
        }
        std::vector<std::pair<std::uint32_t, std::pair<double, double>>> others; // node, (x, z) every 10 m
        std::vector<std::pair<double, double>> places;
        for (std::uint32_t k = 0; k < network->node_count(); ++k) {
            const auto* m = network->node(k);
            if (!m || k == probe || m->kind != formats::TrackNodeKind::vector) continue;
            for (double at = 0.0; at <= m->length; at += 10.0)
                if (const auto p = network->point(k, at))
                    others.push_back({k, {p->tile_x * 2048.0 + p->x, p->tile_z * 2048.0 + p->z}});
        }
        for (double at = 0.0; at <= n->length; at += 250.0) {
            const auto p = network->point(probe, at);
            if (!p) continue;
            const double x = p->tile_x * 2048.0 + p->x, z = p->tile_z * 2048.0 + p->z;
            double best = 1e18;
            std::uint32_t best_node = 0;
            for (const auto& [k, q] : others) {
                const double d = (q.first - x) * (q.first - x) + (q.second - z) * (q.second - z);
                if (d < best) {
                    best = d;
                    best_node = k;
                }
            }
            std::printf("  at %5.0f m: nearest track: line %u (node %u) %.1f m off\n", at, map.line_number(best_node), best_node, std::sqrt(best));
        }
        return 0;
    }
    // --ek-drive <track>: the КЛУБ's ЭК (ElectronicMap::update) with track
    // <track> entered, the front driven along each path 5 m a step: a line
    // where the mode, the target or the line track's number changes, the
    // target's name and whether it faces the train ("faces") or stands with
    // its back to it ("back"; "?" off the path); the station track the
    // front is on, else the last one it left ("after ..."). --ek-branch
    // <junction> <branch>: the path takes that facing junction's branch
    // (0 its first) instead (a train set onto another track of a station);
    // --ek-move <node> <node>: its points on the first node on the second.
    // --ek-k1 <m>: К1 entered there (metres along the path; again for more).
    // --ek-route <n>: driven along the station's route n of --station-routes
    // instead of the paths ("n,m": one after the other; again for more:
    // each on its own; "*": every one out of a station track, that track's
    // number entered);
    // --ek-enter <m> <track>: another number entered there on the way;
    // --ek-beyond <m>: that far on past the last route's end, as the
    // switches lie (their MainRoute), to the next station.
    for (int a = 4; a + 1 < argc; ++a) {
        if (std::string(argv[a]) != "--ek-drive") continue;
        const auto number = static_cast<std::uint32_t>(std::atoi(argv[a + 1]));
        const auto database = formats::load_route_database(vfs, route);
        const auto item_unit = simulation::signal_units_by_item(*network, database);
        const auto listed = simulation::map_signals(signals, item_unit, database);
        simulation::ElectronicMap map(*network, database, listed);
        // The route's ЭК corrections: --ek-file <file>, else the installation's.
        {
            std::string file;
            for (int b = 4; b + 1 < argc; ++b)
                if (std::string(argv[b]) == "--ek-file") file = argv[b + 1];
            if (file.empty()) {
                for (const auto& line : simulation::load_ek_corrections(map, vfs, route.str())) std::cout << "  " << line << "\n";
            } else {
                std::ifstream in(std::filesystem::path(reinterpret_cast<const char8_t*>(file.c_str())), std::ios::binary);
                const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                std::string wrong;
                if (const auto corrections = simulation::parse_ek_corrections(text, &wrong)) {
                    std::vector<std::string> notes;
                    map.set_corrections(*corrections, &notes);
                    std::cout << "  " << file << ": " << corrections->stations.size() << " stations, " << corrections->branches.size() << " forks\n";
                    for (const auto& note : notes) std::cout << "  " << note << "\n";
                } else {
                    std::cout << "  " << file << ": " << (in ? wrong : std::string("not read")) << "\n";
                }
            }
        }
        std::map<std::uint32_t, std::vector<std::pair<const simulation::MapTrack*, const simulation::MapTrack::Span*>>> track_spans;
        for (const auto& t : map.tracks())
            for (const auto& s : t.spans) track_spans[s.node].push_back({&t, &s});
        const auto track_here = [&](const std::uint32_t node, const double offset) -> std::string {
            const auto it = track_spans.find(node);
            if (it == track_spans.end()) return {};
            for (const auto& [t, s] : it->second)
                if (offset >= s->from && offset <= s->to) return t->station + " " + t->name;
            return {};
        };
        std::map<std::uint32_t, std::uint32_t> item_of; // signal object -> TDB item
        for (const auto& head : signals.heads()) item_of.emplace(head.object, head.track_item);
        std::map<std::uint32_t, std::vector<const simulation::MapSignal*>> on_node;
        std::map<std::uint32_t, const simulation::MapSignal*> by_object;
        for (const auto& s : listed) {
            on_node[s.node].push_back(&s);
            by_object.emplace(s.object, &s);
        }
        const auto name_of = [&](const std::uint32_t object) -> std::string {
            const auto it = item_of.find(object);
            if (it == item_of.end() || it->second >= item_unit.size()) return "?";
            const auto u = item_unit[it->second];
            if (u < 0 || static_cast<std::size_t>(u) >= database.signal_units.size()) return "?";
            const auto& name = database.signal_units[static_cast<std::size_t>(u)].name;
            return name.empty() ? "(no name)" : name;
        };
        // --ek-sweep: every route of the stations with each number of its
        // station in turn, entered afresh every 100 m ("E") and at its start
        // and driven along ("D", the changes): to compare two builds by.
        if (std::any_of(argv + 4, argv + argc, [](const char* flag) { return std::string(flag) == "--ek-sweep"; })) {
            std::map<std::string, std::set<std::uint32_t>> numbers;
            for (const auto& t : map.tracks())
                if (const auto n = simulation::ElectronicMap::track_number(t.name); n != 0) numbers[t.station].insert(n);
            const auto say = [&](const char kind, const simulation::MapRoute& r, const std::uint32_t n, const double d, const simulation::EkTarget& target) {
                std::printf("%c|%s|%zu|%s|%u|%.0f|%s|%s|%.1f\n", kind, r.station.c_str(), r.route, r.name.c_str(), n, d, target.matched ? "ЭК" : "без ЭК",
                            target.has_target ? name_of(target.object).c_str() : "-", target.has_target ? target.distance : 0.0);
            };
            for (const auto& r : map.routes()) {
                if (r.alternative != 0 || r.shunting) continue;
                auto list = numbers[r.station];
                list.insert({1u, 2u});
                for (const auto n : list) {
                    for (double d = 0.0; d < r.length; d += 100.0) {
                        simulation::EkState state;
                        simulation::EkTarget target;
                        for (const double at_m : {d, d + 1.0})
                            if (const auto at = r.leg.at((std::min)(at_m, r.length))) target = map.update(state, *network, at->node, at->offset, at->forward, n, {});
                        say('E', r, n, d, target);
                    }
                    simulation::EkState state;
                    std::string last;
                    double before = 0.0;
                    for (double d = 0.0; d < r.length; d += 10.0) {
                        const auto at = r.leg.at(d);
                        if (!at) break;
                        std::vector<std::uint32_t> passed;
                        for (const auto& s : r.signals)
                            if (s.distance > before && s.distance <= d) passed.push_back(s.object);
                        before = d;
                        const auto target = map.update(state, *network, at->node, at->offset, at->forward, n, passed);
                        const auto key = std::string(target.matched ? "ЭК " : "без ЭК ") + (target.has_target ? name_of(target.object) : std::string("-"));
                        if (key != last) say('D', r, n, d, target);
                        last = key;
                    }
                }
            }
            return 0;
        }
        std::map<std::uint32_t, std::uint32_t> forced, moved;
        std::vector<double> k1_at;
        for (int b = 4; b + 1 < argc; ++b)
            if (std::string(argv[b]) == "--ek-k1") k1_at.push_back(std::atof(argv[b + 1]));
        std::vector<std::pair<double, std::uint32_t>> entries;
        for (int b = 4; b + 2 < argc; ++b)
            if (std::string(argv[b]) == "--ek-enter") entries.emplace_back(std::atof(argv[b + 1]), static_cast<std::uint32_t>(std::atoi(argv[b + 2])));
        std::sort(entries.begin(), entries.end());
        for (int b = 4; b + 2 < argc; ++b) {
            const std::string flag = argv[b];
            if (flag == "--ek-branch" || flag == "--ek-move")
                (flag == "--ek-branch" ? forced : moved)[static_cast<std::uint32_t>(std::atoi(argv[b + 1]))] =
                    static_cast<std::uint32_t>(std::atoi(argv[b + 2]));
        }
        struct Drive {
            std::string title;
            std::vector<simulation::RouteLeg> legs;
            std::uint32_t number{};
        };
        std::vector<Drive> drives;
        for (int b = 4; b + 1 < argc; ++b) {
            if (std::string(argv[b]) != "--ek-route") continue;
            if (std::string(argv[b + 1]) == "*") {
                for (const auto& r : map.routes()) {
                    if (r.alternative != 0 || r.shunting || !r.from_track) continue;
                    const auto own = static_cast<std::uint32_t>(std::atoi(map.tracks()[*r.from_track].name.c_str()));
                    if (own != 0) drives.push_back({r.station + " route " + std::to_string(r.route) + " '" + r.name + "'", {r.leg}, own});
                }
                continue;
            }
            // "n,m": one after the other.
            Drive drive{.number = number};
            std::istringstream numbers(argv[b + 1]);
            for (std::string n; std::getline(numbers, n, ',');) {
                const auto of_route = static_cast<std::size_t>(std::atoi(n.c_str()));
                for (const auto& r : map.routes()) {
                    if (r.route != of_route || r.alternative != 0) continue;
                    drive.title += (drive.title.empty() ? r.station : std::string(",")) + " route " + n + " '" + r.name + "'";
                    drive.legs.push_back(r.leg);
                }
            }
            if (!drive.legs.empty()) drives.push_back(std::move(drive));
        }
        for (int b = 4; b + 1 < argc; ++b) {
            if (std::string(argv[b]) != "--ek-beyond") continue;
            for (auto& drive : drives) {
                auto& leg = drive.legs.back();
                const auto end = leg.at(leg.length());
                if (!end) continue;
                simulation::TrackTraveller t(*network, end->node, end->offset, end->forward);
                for (double left = std::atof(argv[b + 1]); left > 0.0;) {
                    const auto* n = network->node(t.node());
                    const double rest = (std::max)(t.forward() ? n->length - t.offset() : t.offset(), 0.01);
                    const double from = t.offset(), step = (std::min)(rest, left);
                    leg.spans.push_back({.node = t.node(), .forward = t.forward(), .from = from, .to = t.forward() ? from + step : from - step, .start = leg.length()});
                    left -= step;
                    if (!t.move(step + 0.01).ok()) break;
                }
            }
        }
        const bool by_routes = !drives.empty();
        for (const auto& path : paths) {
            if (by_routes) break;
            auto plan = simulation::plan_from_path(*network, path, &error);
            if (!plan) continue;
            for (auto& point : plan->points) {
                for (const auto& [junction, pin] : forced) point.branches[junction] = pin;
                if (const auto it = moved.find(point.node); it != moved.end()) {
                    point.node = it->second;
                    if (const auto* m = network->node(point.node)) point.offset = (std::min)(point.offset, m->length - 1.0);
                }
            }
            const auto built = simulation::build_route(*network, *plan);
            if (!built.ok()) {
                std::printf("%s %s: %s\n", path.id.c_str(), path.file.c_str(), built.error.c_str());
                continue;
            }
            drives.push_back({path.id + " " + path.file, built.legs, number});
        }
        for (const auto& [title, legs, first_number] : drives) {
            std::printf("%s, track %u entered:\n", title.c_str(), first_number);
            auto entered = first_number;
            std::size_t entry = 0;
            simulation::EkState state;
            std::string last, left;
            double done = 0.0;
            std::size_t k1_done = 0;
            std::sort(k1_at.begin(), k1_at.end());
            for (const auto& leg : legs) {
                std::optional<simulation::TrackLocation> before;
                for (double d = 0.0;; d += 5.0) {
                    const double here = (std::min)(d, leg.length());
                    const auto at = leg.at(here);
                    if (!at) break;
                    // The train signals passed since the last step (on this node, the way it runs).
                    std::vector<std::uint32_t> passed;
                    if (before && before->node != at->node) // the rest of the node before, and on from this one's start
                        for (const auto& [place, from_start] : {std::pair{*before, false}, std::pair{*at, true}})
                            for (const auto* s : on_node[place.node])
                                if (s->forward == place.forward && (s->offset > place.offset) != (place.forward == from_start)
                                    && std::abs(s->offset - place.offset) <= 5.0)
                                    passed.push_back(s->object);
                    if (before && before->node == at->node) {
                        const double low = (std::min)(before->offset, at->offset), high = (std::max)(before->offset, at->offset);
                        for (const auto* s : on_node[at->node])
                            if (s->forward == at->forward && s->offset > low && s->offset <= high) passed.push_back(s->object);
                    }
                    for (; k1_done < k1_at.size() && k1_at[k1_done] <= done + here; ++k1_done) ++state.branch_requests;
                    for (; entry < entries.size() && entries[entry].first <= done + here; ++entry) {
                        entered = entries[entry].second;
                        std::printf("  %7.0f m: %u entered\n", done + here, entered);
                        last.clear();
                    }
                    const auto target = map.update(state, *network, at->node, at->offset, at->forward, entered, passed);
                    if (target.branch != simulation::EkBranch::none) {
                        static constexpr const char* answers[] = {"", "taken", "без ЭК", "no fork here", "too far", "one line this way"};
                        std::printf("  %7.0f m: К1 %s%s%s", done + here, answers[static_cast<int>(target.branch)],
                                    target.branch_to.empty() ? "" : ", the ЭК leads to ", target.branch_to.c_str());
                        if (target.branch == simulation::EkBranch::too_far) std::printf(" (%.0f m past the exit, reach %.0f)", target.branch_past, target.branch_reach);
                        std::printf("\n");
                    }
                    std::string facing = "?";
                    if (target.has_target)
                        if (const auto it = by_object.find(target.object); it != by_object.end())
                            if (const auto along = leg.locate(it->second->node, it->second->offset))
                                if (const auto there = leg.at(*along)) facing = there->forward == it->second->forward ? "faces" : "back";
                    const auto on_track = track_here(at->node, at->offset);
                    if (!on_track.empty()) left = on_track;
                    const std::string where = !on_track.empty() ? on_track : left.empty() ? std::string("-") : "after " + left;
                    const std::string key = where + " | " + std::string(target.matched ? "ЭК" : "без ЭК") + " | line " + std::to_string(map.line_number(at->node)) +
                                            (map.single_line(at->node) ? " single" : "") + " | " +
                                            (target.has_target ? name_of(target.object) + " (" + facing + ")" : std::string("no target"));
                    if (key != last) {
                        std::printf("  %7.0f m (node %u %s %.0f): %s%s\n", done + here, at->node, at->forward ? "+" : "-", at->offset, key.c_str(),
                                    target.has_target ? (" at " + std::to_string(static_cast<int>(target.distance)) + " m").c_str() : "");
                        if (std::getenv("OPENRTS_EK_VERBOSE"))
                            std::printf("            table %d route %s chain %zu along %.0f exit_until %s left_exit %s leaving '%s'%s latched %d%s\n",
                                        state.table ? 1 : 0,
                                        state.route ? (map.routes()[*state.route].station + " " + map.routes()[*state.route].name).c_str() : "-",
                                        state.chain.size(), state.along, state.exit_until ? name_of(*state.exit_until).c_str() : "-",
                                        state.left_exit ? name_of(state.left_exit->object).c_str() : "-", state.leaving.c_str(),
                                        state.leaving_own ? " own" : "", state.latched_off ? 1 : 0, state.without_track ? " without_track" : "");
                        if (std::getenv("OPENRTS_EK_VERBOSE"))
                            for (const auto k : state.chain) {
                                const auto& r = map.routes()[k];
                                std::printf("            chain: route %zu '%s' %.0f m:", r.route, r.name.c_str(), r.length);
                                for (const auto& s : r.signals) std::printf(" %s at %.0f", name_of(s.object).c_str(), s.distance);
                                std::printf("\n");
                            }
                        // The limits of the ЭК's way (as the game's КЛУБ gets them; a passenger train) and the train's own.
                        if (std::getenv("OPENRTS_EK_VERBOSE") && target.matched) {
                            const auto way = map.way(state, *network, at->node, at->offset, at->forward, entered);
                            std::vector<std::pair<float, double>> ahead;
                            for (const auto& part : way.parts)
                                limits.limits_on(part.node, part.entry, part.exit, part.forward, part.distance, simulation::TrainCategory::passenger, ahead);
                            std::printf("            own limit %.0f; way limits:", limits.limit_at(at->node, at->offset, at->forward, simulation::TrainCategory::passenger) * 3.6f);
                            for (std::size_t k = 0; k < ahead.size() && k < 4; ++k) std::printf(" %.0f@%.0f", ahead[k].first * 3.6f, ahead[k].second);
                            for (const auto& turn : way.turns) std::printf(" switch %.0f@%.0f", turn.speed * 3.6f, turn.distance);
                            std::printf("\n");
                        }
                        last = key;
                    }
                    before = at;
                    if (here >= leg.length()) break;
                }
                done += leg.length();
            }
        }
        return 0;
    }
    // --savpe: each path's stops as openRTS's САВПЭ sees them (simulation/
    // savpe.hpp): the platforms in order, their kind, km and the voice of
    // their name found in the installed САВПЭ's script. With --savpe-voice,
    // --savpe-doors-first or --savpe-arrival-alone (a train's choice in the
    // timetable maker) every announcement is printed.
    if (std::find(argv + 4, argv + argc, std::string("--savpe")) != argv + argc) {
        const auto script_path = core::VirtualPath::parse("TRAINS/TRAINSET/mdd_Libraries/Usavp/Usavp.sms");
        const auto script = script_path && vfs.exists(*script_path) ? formats::load_sound_script(vfs, *script_path) : formats::SoundScript{};
        const auto lines = simulation::savpe_voice_lines(script);
        // Stations by the route's station base, the other platforms halts (as the game's maker).
        std::vector<std::string> stations;
        for (const auto& point : formats::load_route_database(vfs, route).points)
            if (!point.station.empty()) stations.push_back(point.station);
        // The train signals, for the speed over switches (as the game's maker).
        const auto unit_base = formats::load_route_database(vfs, route);
        const auto guards = simulation::map_signals(signals, simulation::signal_units_by_item(*network, unit_base), unit_base);
        std::printf("САВПЭ voices: %zu lines\n", lines.size());
        for (const auto& line : lines)
            std::printf("  line %u: %zu trains, %zu points, odd trains %s, next '%s' doors '%s' welcome '%s' all '%s' terminus '%s'\n",
                        line.route, line.trains.size(), line.points.size(),
                        line.odd_direction > 0 ? "km rising" : line.odd_direction < 0 ? "km falling" : "not told", line.next.c_str(),
                        line.doors.c_str(), line.welcome.c_str(), line.all_stops.c_str(), line.terminus.c_str());
        for (const auto& path : paths) {
            auto plan = simulation::plan_from_path(*network, path, &error);
            if (!plan) continue;
            const auto built = simulation::build_route(*network, *plan);
            if (!built.ok()) continue;
            auto stops = simulation::savpe_stops(*network, built);
            // The installed САВПЭ's voices and the route's own (as the game finds them).
            const auto script_folder = script_path ? std::optional(script_path->parent()) : std::nullopt;
            const auto choices = simulation::savpe_voice_choices(stops, lines, script_folder, vfs, route_name);
            const auto voicing = simulation::savpe_voice_stops(stops, lines, script_folder, vfs, route_name, savpe_voice);
            const int line = voicing.line;
            // The kinds by the base after the voices are found (as the game: the maker's and the window's).
            simulation::savpe_mark_halts(stops, stations);
            std::size_t voiced = 0;
            for (const auto& s : stops) voiced += s.voiced() ? 1 : 0;
            std::printf("%s %s: %zu stops, %zu voiced (line %d)\n", path.id.c_str(), path.file.c_str(), stops.size(), voiced,
                        line >= 0 ? static_cast<int>(lines[static_cast<std::size_t>(line)].route) : -1);
            if (voicing.own_files > 0)
                std::printf("  own voices: %zu files, %zu stops voiced by them\n", voicing.own_files, voicing.own);
            for (std::size_t c = 1; c < choices.size(); ++c)
                std::printf("  another voice: %s, %td stops\n", choices[c].name.c_str(), std::count(choices[c].says.begin(), choices[c].says.end(), 1));
            if (!savpe_voice.empty()) std::printf("  by the voice %s: %s, %zu stops\n", savpe_voice.c_str(), voicing.voice_found ? "there" : "not there", voicing.voice_stops);
            const auto base = [&](const std::string& f) {
                auto at = f.find_last_of('/');
                // A numbered phrase with its train's folder: "6409_6410_moscow_nara/10.wav"; a file of the voice asked for with its folder.
                if (at != std::string::npos && at > 0 && at + 1 < f.size() &&
                    ((f[at + 1] >= '0' && f[at + 1] <= '9') ||
                     (!savpe_voice.empty() && core::fold_case(f.substr(0, at)).ends_with('/' + core::fold_case(savpe_voice)))))
                    if (const auto up = f.find_last_of('/', at - 1); up != std::string::npos) at = up;
                return f.substr(at + 1);
            };
            for (const auto& s : stops)
            {
                const auto join = [&](const std::vector<std::string>& files) {
                    std::string out;
                    for (const auto& f : files) out += (out.empty() ? "" : " + ") + base(f);
                    return out;
                };
                std::printf("  %-28s %-7s at %8.0f m, platform %4.0f m, km %7.2f  name [%s] approach [%s] arrival [%s]%s\n",
                            s.name.c_str(), s.station ? "station" : "halt", s.far, s.length, s.km, base(s.voice).c_str(),
                            join(s.approach).c_str(), join(s.arrival).c_str(), s.chosen ? " chosen" : s.own ? " own" : "");
            }
            // The device along the path, as the game drives it: standing 20 s
            // at each stop, 15 m/s between them. What it says, and whether
            // every file is there.
            if (stops.size() >= 2) {
                std::vector<double> leg_start;
                double start = 0.0;
                for (const auto& leg : built.legs) {
                    leg_start.push_back(start);
                    start += leg.length();
                }
                std::vector<double> along;
                for (const auto& s : stops) along.push_back((s.leg < leg_start.size() ? leg_start[s.leg] : 0.0) + s.far);
                simulation::SavpeDevice device(stops, along, voicing.phrases);
                device.set_doors_first(savpe_doors_first);
                device.set_arrival_alone(savpe_arrival_alone);
                std::size_t said = 0, silent = 0, missing = 0;
                std::string first_words;
                const auto hear = [&](const std::vector<simulation::SavpeAnnouncement>& heard) {
                    for (const auto& a : heard) {
                        if (a.files.empty()) {
                            // A stop without a phrase (a line without a welcome is not one).
                            if (a.kind != simulation::SavpeAnnouncement::Kind::welcome) ++silent;
                            continue;
                        }
                        ++said;
                        std::string words;
                        for (const auto& f : a.files) {
                            const auto file = core::VirtualPath::parse(f);
                            if (!file || !vfs.exists(*file)) {
                                ++missing;
                                std::printf("  САВПЭ heard a missing file: %s\n", f.c_str());
                            }
                            words += (words.empty() ? "" : " + ") + base(f);
                        }
                        if (first_words.empty()) first_words = words;
                        if (!savpe_voice.empty() || savpe_doors_first || savpe_arrival_alone) {
                            static constexpr const char* kinds[] = {"welcome", "leaving for", "arriving at", "last stop ahead", "stopped at the last"};
                            std::printf("  САВПЭ says, %s %s: %s\n", kinds[static_cast<std::size_t>(a.kind)], stops[a.stop].name.c_str(), words.c_str());
                        }
                    }
                };
                double at = along.front() - 10.0;
                for (std::size_t i = 0; i < along.size(); ++i) {
                    for (double t = 0.0; t < 20.0; t += 0.5) hear(device.update(at, 0.0f, 0.5f));
                    if (i + 1 == along.size()) break;
                    for (; at < along[i + 1] - 10.0; at = (std::min)(along[i + 1] - 10.0, at + 7.5)) hear(device.update(at, 15.0f, 0.5f));
                }
                std::printf("  САВПЭ heard: %zu announcements, %zu silent, %zu files missing; the first: %s\n", said, silent, missing,
                            first_words.c_str());
            }
            // The timetable maker's times (stage 4) for a 130 m train at
            // most 120 km/h stopping everywhere from 0:00, strict and easy.
            if (stops.size() >= 2) {
                std::vector<double> leg_start;
                double start = 0.0;
                for (const auto& leg : built.legs) {
                    leg_start.push_back(start);
                    start += leg.length();
                }
                std::vector<double> along;
                for (const auto& s : stops) along.push_back((s.leg < leg_start.size() ? leg_start[s.leg] : 0.0) + s.far);
                const auto route_limits = simulation::savpe_route_limits(*network, limits, built, simulation::TrainCategory::passenger, guards);
                auto strict = simulation::savpe_new_timetable(stops);
                auto easy = strict;
                easy.strict = false;
                simulation::savpe_make_times(strict, along, route_limits, 130.0, 120.0f / 3.6f);
                simulation::savpe_make_times(easy, along, route_limits, 130.0, 120.0f / 3.6f);
                std::printf("  timetable: %zu limit steps, %zu switches off the straight; strict %.1f min, easy %.1f min (130 m, 120 km/h, every stop)\n",
                            route_limits.posts.size(), route_limits.turns.size(), strict.stops.back().arrival / 60.0,
                            easy.stops.back().arrival / 60.0);
                for (const auto& p : route_limits.posts) std::printf("    limit %8.0f m: %.0f km/h\n", p.at, p.speed * 3.6f);
                for (const auto& p : route_limits.turns) std::printf("    switch %8.0f m: %.0f km/h from %.0f m\n", p.at, p.speed * 3.6f, p.from >= 0.0 ? p.from : p.at);
                for (std::size_t i = 0; i < stops.size(); ++i)
                    std::printf("    %-28s strict %s - %s  easy %s - %s\n", stops[i].name.c_str(),
                                simulation::savpe_clock_text(strict.stops[i].arrival).c_str(),
                                simulation::savpe_clock_text(strict.stops[i].departure).c_str(),
                                simulation::savpe_clock_text(easy.stops[i].arrival).c_str(),
                                simulation::savpe_clock_text(easy.stops[i].departure).c_str());
            }
        }
        return 0;
    }
    // --replan: each path planned again from its start and end only (as
    // Track control plans a new path) and compared with the .pat, junction
    // by junction: where the planned way leaves the author's.
    if (std::find(argv + 4, argv + argc, std::string("--replan")) != argv + argc) {
        std::size_t agree_total = 0, pat_total = 0;
        for (const auto& path : paths) {
            auto plan = simulation::plan_from_path(*network, path, &error);
            if (!plan) continue;
            const auto original = simulation::build_route(*network, *plan);
            simulation::PathPlan bare = *plan;
            bare.points = {plan->points.back()};
            bare.points.front().through.clear();
            bare.points.front().places.clear();
            bare.points.front().branches.clear();
            const auto planned = simulation::build_route(*network, bare);
            if (!original.ok() || !planned.ok()) {
                std::printf("  %s: %s\n", path.id.c_str(), planned.error.c_str());
                continue;
            }
            const auto& a = original.legs.front().junctions;
            const auto& b = planned.legs.front().junctions;
            {
                std::multiset<std::tuple<std::uint32_t, std::uint32_t, bool>> pat;
                for (const auto& j : a) pat.insert({j.junction, j.branch, j.facing});
                for (const auto& j : b) {
                    if (const auto it = pat.find({j.junction, j.branch, j.facing}); it != pat.end()) {
                        ++agree_total;
                        pat.erase(it);
                    }
                }
                pat_total += a.size();
            }
            std::size_t same = 0;
            while (same < a.size() && same < b.size() && a[same].junction == b[same].junction && a[same].branch == b[same].branch) ++same;
            std::printf("  %s: %.0f m by the .pat, %.0f m planned; same for %zu of %zu junctions", path.id.c_str(),
                        original.legs.front().length(), planned.legs.front().length(), same, a.size());
            if (same < a.size() && same < b.size()) {
                std::printf("; first difference: .pat junction %u branch %u, planned junction %u branch %u at %.0f m", a[same].junction,
                            a[same].branch, b[same].junction, b[same].branch, b[same].distance);
            }
            std::printf("\n");
        }
        std::printf("  junction passes as the authors chose them: %zu of %zu\n", agree_total, pat_total);
        return 0;
    }

    const auto run = [&](std::vector<const formats::TrainPath*> group) {
        std::vector<std::unique_ptr<Runner>> runners;
        for (const auto* path : group) {
            // With --following a second train runs the same path, starting
            // `following` metres ahead of the first.
            for (int copy = 0; copy < (following > 0.0 ? 2 : 1); ++copy) {
                auto runner = std::make_unique<Runner>();
                runner->path_name = path->id + (copy == 1 ? " ahead" : "") + " " + path->file;
                if (auto e = load_train(vfs, consist, *runner); !e.empty()) {
                    std::printf("  %s: %s\n", path->file.c_str(), e.c_str());
                    continue;
                }
                auto plan = simulation::plan_from_path(*network, *path, &error);
                if (!plan) {
                    std::printf("  %s: %s\n", path->file.c_str(), error.c_str());
                    continue;
                }
                auto built = simulation::build_route(*network, *plan);
                if (!built.ok()) {
                    std::printf("  %s: %s\n", path->file.c_str(), built.error.c_str());
                    continue;
                }
                // The rear at the path start, the front a train length along it.
                const auto& leg = built.legs.front();
                const double ahead = copy == 1 ? following : 0.0;
                const auto front = leg.at((std::min)(runner->train->length() + ahead, leg.length()));
                if (!front || !runner->train->place(*network, front->node, front->offset, front->forward, &error)) {
                    std::printf("  %s: cannot place: %s\n", path->file.c_str(), error.c_str());
                    continue;
                }
                runner->driver = std::make_unique<simulation::AutoDriver>(simulation::attach_keyboard_driver(*runner->train));
                dispatcher.assign(runner->train->id(), std::move(*plan), std::move(built));
                runners.push_back(std::move(runner));
            }
        }
        std::vector<const simulation::Train*> trains;
        std::vector<simulation::Train*> moving;
        for (const auto& r : runners) {
            trains.push_back(r->train.get());
            moving.push_back(r->train.get());
        }
        dispatcher.update(trains);
        signals.update(trains, simulation::train_step);
        std::size_t contacts = 0;
        const int steps = static_cast<int>(seconds / simulation::train_step);
        for (int step = 0; step < steps; ++step) {
            bool all_done = true;
            for (auto& r : runners) {
                auto& train = *r->train;
                const auto* progress = dispatcher.progress(train.id());
                const auto orders = simulation::path_orders(train, dispatcher, &signals, limits, simulation::category_from_cars(r->freight), r->wait_left);
                if (progress && progress->on_route && !progress->finished && !train.derailed()) {
                    all_done = false;
                    const double speed = std::abs(train.speed());
                    r->top_speed = (std::max)(r->top_speed, speed);
                    const auto track = limits.evaluate(train, simulation::category_from_cars(r->freight));
                    if (track.current > 0.0f) r->over_limit = (std::max)(r->over_limit, speed - track.current);
                }
                r->driver->step(simulation::train_step, train, orders);
                {
                    const auto next = signals.ahead(train);
                    char line[160];
                    std::snprintf(line, sizeof line, "next signal %u at %.1f m: %s; speed %.1f km/h, stop in %.0f m, target %.0f km/h",
                                  next.object, next.distance, next.valid ? formats::to_string(next.aspect) : "-",
                                  std::abs(train.speed()) * 3.6, orders.stop_distance, r->driver->target_speed() * 3.6);
                    r->history.push_back(line);
                    if (r->history.size() > 12) r->history.erase(r->history.begin());
                }
            }
            contacts += simulation::resolve_contacts(moving).size();
            // Engine::CurrentMilepost as the game gives the DLLs (RTS's rule,
            // simulation/milepost.hpp), every 10 s with --mileposts.
            if (mileposts) {
                for (auto& r : runners) {
                    const auto rear = r->train->rear_end();
                    if (!rear) continue;
                    if (!r->milepost.known || std::abs(r->train->speed()) > 0.0)
                        simulation::update_milepost(r->milepost, *network, rear->node(), rear->offset(), rear->forward(),
                                                    r->train->speed() * simulation::train_step);
                    if (step % static_cast<int>(10.0 / simulation::train_step) != 0) continue;
                    const auto& m = r->milepost;
                    std::printf("    %s %6.0f s: milepost %.3f km%s, %.0f km/h, %.0f m run\n", r->path_name.c_str(), step * simulation::train_step,
                                m.base, m.decreasing ? " falling" : "", std::abs(r->train->speed()) * 3.6, r->travelled);
                }
            }
            for (auto& r : runners) {
                const auto before = r->train->front_end();
                r->train->step();
                const double speed = std::abs(r->train->speed());
                r->travelled += speed * simulation::train_step;
                if (r->moving && speed < 0.05) ++r->stops;
                r->moving = speed > 0.3 || (r->moving && speed >= 0.05);
                (void)before;
                for (const auto& event : r->train->take_events()) {
                    if (event.kind != simulation::TrainEventKind::derailment) continue;
                    const auto& car = r->train->cars()[event.car];
                    const auto* p = dispatcher.progress(r->train->id());
                    std::printf("    derailment: car %u, %.0f km/h, curve radius %.0f m, kind %d, at %.0f m of the leg; m v^2/R %.0f kN vs DerailRailForce %.0f kN\n",
                                event.car + 1, std::abs(car.velocity) * 3.6, car.radius, static_cast<int>(car.derail), p ? p->head : -1.0,
                                car.radius > 0 ? car.definition->mass * car.velocity * car.velocity / car.radius / 1000.0 : 0.0,
                                car.definition->derail_rail_force / 1000.0);
                }
            }
            dispatcher.update(trains);
            signals.update(trains, simulation::train_step);
            for (const auto& pass : signals.take_passes()) {
                if (!pass.at_danger()) continue;
                for (auto& r : runners) {
                    if (r->train->id() != pass.train) continue;
                    ++r->passed_at_danger;
                    const auto* p = dispatcher.progress(pass.train);
                    const auto& object = signals.objects()[pass.object];
                    std::printf("    %s passed signal object %u (UiD %u) at %s, %.0f km/h, at %.0f m, way reserved to %.0f m\n",
                                r->path_name.c_str(), pass.object, object.placement.uid, formats::to_string(pass.aspect),
                                std::abs(r->train->speed()) * 3.6, p ? p->head : -1.0, p ? p->authority : -1.0);
                    for (const auto h : object.heads) {
                        const auto& head = signals.heads()[h];
                        std::printf("      head %u %s: now %s, block %d, route %d\n", h, head.type ? head.type->name.c_str() : "?",
                                    formats::to_string(head.aspect()), signals.block_state(h), signals.route_set(h));
                    }
                    for (const auto& line : r->history) std::printf("      %s\n", line.c_str());
                    // The train's own extent against its front.
                    if (const auto rear = r->train->rear_end(); rear && r->train->front_end()) {
                        auto walker = *rear;
                        walker.move(r->train->length());
                        const auto front = r->train->front_end()->pose();
                        std::printf("      rear + length lands %.2f m from the front\n", simulation::distance(walker.pose(), front));
                    }
                }
            }
            if (all_done) break;
        }
        for (const auto& r : runners) {
            const auto* progress = dispatcher.progress(r->train->id());
            const auto* route_now = dispatcher.route(r->train->id());
            std::string where = "-";
            if (progress && route_now) {
                char text[200];
                std::snprintf(text, sizeof text, "leg %zu/%zu at %.0f of %.0f m%s", progress->leg + 1, route_now->legs.size(),
                              progress->head, route_now->legs[progress->leg].length(), progress->finished ? ", ARRIVED" : "");
                where = text;
                if (!progress->finished && progress->blocked_at) {
                    where += ", waits at junction " + std::to_string(*progress->blocked_at);
                }
            }
            if (const auto km = limits.ordinate(*r->train)) std::printf("    at km %.3f\n", *km);
            std::printf("  %-14s %s; ran %.0f m, top %.0f km/h, worst over the limit %+.1f km/h, %zu stops, %zu signals passed at danger%s\n",
                        r->path_name.c_str(), where.c_str(), r->travelled, r->top_speed * 3.6, r->over_limit * 3.6, r->stops,
                        r->passed_at_danger, r->train->derailed() ? ", DERAILED" : "");
            dispatcher.clear(r->train->id());
            r->train->vacate();
        }
        if (contacts > 0) std::printf("  trains touched %zu times\n", contacts);
    };

    if (together) {
        std::vector<const formats::TrainPath*> group;
        for (const auto& path : paths) group.push_back(&path);
        run(group);
    } else {
        for (const auto& path : paths) run({&path});
    }
    return 0;
}
