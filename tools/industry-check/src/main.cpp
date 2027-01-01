// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openrts-industry-check: a route's industries as the game and the server
// find them (docs/cargo.md, "Destinations"), and where its cars would go:
//
//   openrts-industry-check <installation> [<route's folder> ...]
//
// Each industry: + sure or ? not, its name, tracks and purpose, what it
// loads and unloads, its pickups, where the first of them is on the track
// (its node and metres along it, as the server's `place` takes them) and its
// key, the name a works' file calls it by. The open stores, the works. Then
// every cargo the route loads with the industries that take it, the nearest
// to a place that gives it first.

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/route_database.hpp>
#include <openrts/industry/destination.hpp>
#include <openrts/industry/load.hpp>
#include <openrts/industry/stores.hpp>
#include <openrts/industry/works.hpp>
#include <openrts/simulation/track_network.hpp>

using namespace openrts;

namespace {

std::string loading_names(const std::uint32_t bits) {
    static constexpr std::pair<std::uint32_t, const char*> names[] = {{0x1, "pile"},  {0x2, "liquid"}, {0x4, "container"}, {0x8, "stack"},
                                                                     {0x10, "gas"}, {0x20, "box"},   {0x80, "dump"},     {0x100, "fridge"}};
    std::string out;
    for (const auto& [bit, name] : names)
        if (bits & bit) out += (out.empty() ? "" : "+") + std::string(name);
    return out;
}

std::string kind_names(const std::vector<std::uint16_t>& codes, const formats::CargoKinds& kinds) {
    std::string out;
    for (const auto code : codes) {
        const auto* kind = kinds.find(code);
        out += (out.empty() ? "" : " ") + (kind ? kind->id : std::to_string(code));
    }
    return out;
}

std::string title(const industry::Industry& i) {
    return i.name + (i.tracks.empty() ? "" : ", п." + i.tracks) + (i.purpose.empty() ? "" : " (" + i.purpose + ")");
}

} // namespace

int main(int argc, char* argv[]) {
    core::Utf8CommandLine command_line(argc, argv);
    core::utf8_console();
    if (argc < 2) {
        std::fprintf(stderr, "openrts-industry-check <installation> [<route's folder> ...]\n");
        return 64;
    }
    core::Vfs vfs;
    const auto root = core::utf8_path(argv[1]);
    core::mount_installation(vfs, root, core::load_installation_config(root));
    std::vector<std::string> routes(argv + 2, argv + argc);
    if (routes.empty())
        for (const auto& entry : vfs.list(*core::VirtualPath::parse("ROUTES")))
            if (entry.directory) routes.emplace_back(entry.path.filename());
    const auto kinds = formats::load_cargo_kinds(vfs);
    int failed = 0;
    for (const auto& name : routes) {
        const auto route = core::VirtualPath::parse("ROUTES/" + name);
        if (!route) continue;
        std::string error;
        const auto network = simulation::TrackNetwork::load(vfs, *route, &error);
        if (!network) {
            std::printf("== %s: %s\n", name.c_str(), error.c_str());
            ++failed;
            continue;
        }
        const auto database = formats::load_route_database(vfs, *route);
        const auto objects = formats::load_cargo_objects(vfs, route);
        const auto start = std::chrono::steady_clock::now();
        std::vector<assets::RouteStore> grounds;
        const auto pickups = assets::route_pickups(vfs, *route, &grounds);
        const auto read = std::chrono::steady_clock::now();
        const auto industries = industry::load_industries(pickups, *network, database, kinds, objects);
        const auto done = std::chrono::steady_clock::now();
        const auto seconds = [](const auto a, const auto b) { return std::chrono::duration<double>(b - a).count(); };
        std::printf("== %s: %zu pickups, %zu industries (world %.2f s, industries %.2f s)\n", name.c_str(), pickups.size(), industries.all().size(),
                    seconds(start, read), seconds(read, done));
        for (const auto& i : industries.all()) {
            std::printf("%s %s |", i.sure ? "+" : "?", title(i).c_str());
            if (i.loads) std::printf(" loads %s %s", kind_names(i.gives, kinds).c_str(), loading_names(i.gives_loading).c_str());
            if (i.unloads) {
                std::printf(" unloads %s", loading_names(i.takes_loading).c_str());
                if (i.names_unknown) std::printf(" [unknown]");
                if (i.names_bulk() || i.names_objects())
                    std::printf(" [%s | %s | %s | %zu objects]", kind_names(i.takes, kinds).c_str(), kind_names(i.takes_as_loaded, kinds).c_str(),
                                loading_names(i.takes_named).c_str(), i.takes_objects.size());
            }
            std::printf(" | %zu pickups, type %u, at %u %.0f, %s\n", i.pickups.size(), i.type, i.spots.empty() ? 0 : i.spots.front().node,
                        i.spots.empty() ? 0.0 : i.spots.front().offset, i.key.c_str());
        }
        // The open stores (docs/cargo.md): what lies on each, and those left out.
        std::vector<std::string> problems;
        for (const auto& s : industry::load_stores(vfs, *route, grounds, kinds, objects, &problems)) {
            std::printf("store %s: tile %d %d, transfer %u, %.0f x %.0f m, ", s.place.cargo.c_str(), s.place.tile_x, s.place.tile_z, s.place.uid,
                        s.place.width, s.place.length);
            if (s.look == industry::Store::Look::goods) std::printf("%u x %u, %u high", s.columns, s.rows, s.tiers);
            else std::printf("a heap %.1f m high", s.tall);
            if (s.capacity > 0.0) std::printf(", %.0f t of %s", s.capacity / 1000.0, s.cargo.c_str());
            else std::printf(", its cargo is not known: the cars do not move it");
            std::printf("\n");
        }
        for (const auto& problem : problems) std::printf("store left out: %s\n", problem.c_str());
        // The works (docs/cargo.md, "Works").
        problems.clear();
        const auto plan = industry::load_works(vfs, *route, &problems);
        for (const auto& works : industry::set_up_works(plan, {.kinds = kinds, .objects = objects, .industries = industries}, &problems)) {
            std::printf("works %s: %zu pickups\n", works.name.c_str(), works.pickups.size());
            const auto side = [&](const std::vector<industry::Works::Recipe::Part>& parts) {
                std::string out;
                for (const auto& part : parts) {
                    char mass[32];
                    std::snprintf(mass, sizeof mass, " %.4g t", part.mass / 1000.0);
                    out += (out.empty() ? "" : ", ") + works.cargoes[part.cargo].id + mass;
                }
                return out.empty() ? std::string("nothing") : out;
            };
            for (const auto& recipe : works.recipes) std::printf("    %s -> %s, %.4g min\n", side(recipe.takes).c_str(), side(recipe.gives).c_str(), recipe.seconds / 60.0);
            for (const auto& cargo : works.cargoes) std::printf("    %s: %zu cargoes, %.1f t at first\n", cargo.id.c_str(), cargo.loads.size(), cargo.mass / 1000.0);
        }
        for (const auto& problem : problems) std::printf("works left out: %s\n", problem.c_str());
        std::set<std::uint16_t> given;
        for (const auto& i : industries.all()) given.insert(i.gives.begin(), i.gives.end());
        for (const auto code : given) {
            const auto* kind = kinds.find(code);
            if (!kind) continue;
            const industry::CarSpec car{.loading = kind->loading, .loads = {{.kind = code, .loading = kind->loading}}};
            std::printf("-- %s:", kind->id.c_str());
            for (std::size_t i = 0; i < industries.all().size(); ++i) {
                const auto& from = industries.all()[i];
                if (std::find(from.gives.begin(), from.gives.end(), code) == from.gives.end()) continue;
                const auto to = industry::choose(industries, car, industry::Action::unload, from.spots.front(), {}, [&](const std::size_t k) { return k == i; });
                if (to) std::printf(" [%s -> %s %.1f km]", title(from).c_str(), title(industries.all()[to->industry]).c_str(), to->distance / 1000.0);
                else std::printf(" [%s -> nowhere]", title(from).c_str());
            }
            std::printf("\n");
        }
        std::fflush(stdout);
    }
    return failed ? 1 : 0;
}
