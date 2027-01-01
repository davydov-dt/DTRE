// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openrts-bots: headless players against a server (docs/net.md, "Bots"):
// they log in (protocol 2 by default, RTS's when the server speaks only
// that), come in without a train, take the world and keep reading,
// answering pings and keeping the trains' structures. A line a second says
// how they fare. Through a slow link if asked: --delay, --jitter, --rate.
//
//   openrts-bots --server <host:port> [--count 16] [--prefix bot] [--seconds 60]
//                [--delay <ms>] [--jitter <ms>] [--rate <bytes a second>] [--protocol auto|1|2]
//                [--drive [--hand <ms>]] [--camera --route <the route's folder>] [--check]
//                [--listen <port>]
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/net/bots.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/track_traveller.hpp>

namespace {

constexpr const char* usage =
    "usage: openrts-bots --server <host:port> [--count 16] [--prefix bot] [--seconds 60]\n"
    "                    [--delay <ms>] [--jitter <ms>] [--rate <bytes a second>] [--protocol auto|1|2]\n"
    "                    [--drive [--hand <ms>]] [--camera --route <the route's folder>] [--check]\n"
    "                    [--listen <port>]\n"
    "  headless players: each logs in as <prefix><n>, comes in without a train, takes the world and keeps reading;\n"
    "  a line a second: logged in, by protocol 2, in the world, gone, failed, the pings, the structures held;\n"
    "  the world as one message (revision 3: how many, from asking to having it, its size) and the server's clock\n"
    "  (how many know it, how far off it may be at most, the worst offset: its error against a server on this computer).\n"
    "  --delay/--jitter/--rate put a slow link of their own between the bots and the server.\n"
    "  --drive: a bot given a train the server runs sits at its controls, says its car every second and puts its\n"
    "  hand on a control no cab has every --hand ms (200); the line adds the bots driving, their hands, the cabs\n"
    "  and the places of their trains that came back.\n"
    "  --camera: each bot says where its camera is as the game does (four times a second while it moves): a driving\n"
    "  bot rides its train, the others watch a train each; it asks for a train's look when the train is near again.\n"
    "  The places come from the track database of --route (the route's folder in the installation, its full path).\n"
    "  --check: at the end the bots' trains (their places, their cars' looks) against the world a player joining then\n"
    "  is given, twice, 2 s apart: lost is what is off both times; the exit code 1 when anything is.\n"
    "  --listen <port>: the link (slow by --delay/--jitter/--rate, or as it is) listens on 127.0.0.1:<port>, so a game\n"
    "  joins the server through it (--mp-connect 127.0.0.1:<port>); with --count 0 the link alone, for --seconds.\n";

} // namespace

int main(int argc, char** argv) {
    using namespace openrts;
    std::string server, route;
    net::BotOptions bots;
    bots.count = 16;
    double seconds = 60.0;
    int listen = 0;
    net::LinkProxy::Options link;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool has_value = i + 1 < argc;
        if (a == "--server" && has_value) server = argv[++i];
        else if (a == "--count" && has_value) bots.count = static_cast<std::size_t>(std::strtoul(argv[++i], nullptr, 10));
        else if (a == "--prefix" && has_value) bots.prefix = argv[++i];
        else if (a == "--drive") bots.drive = true;
        else if (a == "--camera") bots.camera = true;
        else if (a == "--check") bots.check = true;
        else if (a == "--route" && has_value) route = argv[++i];
        else if (a == "--hand" && has_value) bots.hand_every_ms = (std::max)(std::atoi(argv[++i]), 10);
        else if (a == "--seconds" && has_value) seconds = std::strtod(argv[++i], nullptr);
        else if (a == "--delay" && has_value) link.delay_ms = std::atoi(argv[++i]);
        else if (a == "--jitter" && has_value) link.jitter_ms = std::atoi(argv[++i]);
        else if (a == "--rate" && has_value) link.bytes_per_second = static_cast<std::size_t>(std::strtoull(argv[++i], nullptr, 10));
        else if (a == "--listen" && has_value) listen = std::atoi(argv[++i]);
        else if (a == "--protocol" && has_value) {
            const std::string p = argv[++i];
            bots.protocol = p == "1" ? net::Protocol::rts : p == "2" ? net::Protocol::v2 : net::Protocol::automatic;
        } else {
            std::fputs(usage, stderr);
            return 2;
        }
    }
    if (server.empty() || listen < 0 || listen > 65535 || (bots.count == 0 && listen == 0) ||
        bots.prefix.size() + std::to_string(bots.count).size() > 15) {
        std::fputs(usage, stderr);
        return 2;
    }
    // The cameras' places: the route's track database.
    core::Vfs vfs;
    std::unique_ptr<simulation::TrackNetwork> network;
    if (bots.camera && route.empty()) {
        std::fputs("--camera needs --route <the route's folder>\n", stderr);
        return 2;
    }
    if (!route.empty()) {
        const std::filesystem::path folder(std::u8string(route.begin(), route.end()));
        const auto root = folder.parent_path().parent_path();
        core::mount_installation(vfs, root, core::load_installation_config(root));
        vfs.build_index();
        const auto name = folder.filename().u8string();
        const auto path = core::VirtualPath::parse("ROUTES/" + std::string(name.begin(), name.end()));
        std::string error;
        if (path) network = simulation::TrackNetwork::load(vfs, *path, &error);
        if (!network) {
            std::fprintf(stderr, "the route %s: %s\n", route.c_str(), error.empty() ? "not a route's folder" : error.c_str());
            return 1;
        }
        bots.place = [&network](const std::uint32_t node, const float offset) -> std::optional<net::BotOptions::WorldPlace> {
            const auto* found = network->node(node);
            if (!found || found->kind != formats::TrackNodeKind::vector) return std::nullopt;
            const auto at = simulation::TrackTraveller(*network, node, std::clamp(static_cast<double>(offset), 0.0, found->length), true).pose();
            return net::BotOptions::WorldPlace{.tile_x = at.tile_x, .tile_z = at.tile_z, .x = at.x, .y = at.y + 3.0, .z = at.z};
        };
        std::printf("the route's track: %zu nodes\n", network->node_count());
    }
    net::LinkProxy proxy;
    bots.address = server;
    if (listen != 0 || link.delay_ms > 0 || link.jitter_ms > 0 || link.bytes_per_second > 0) {
        link.target = server;
        link.port = static_cast<std::uint16_t>(listen);
        std::string error;
        if (!proxy.start(link, error)) {
            std::fprintf(stderr, "the slow link: %s\n", error.c_str());
            return 1;
        }
        bots.address = "127.0.0.1:" + std::to_string(proxy.port());
        std::printf("a slow link: %d ms, jitter %d ms, %zu bytes a second (0: no cap)\n", link.delay_ms, link.jitter_ms, link.bytes_per_second);
        if (listen != 0) std::printf("the link listens on 127.0.0.1:%u: a game joins the server through it\n", static_cast<unsigned>(proxy.port()));
    }
    // The link alone (--count 0 --listen): a game through it, no bots.
    if (bots.count == 0) {
        std::fflush(stdout);
        const auto opened = std::chrono::steady_clock::now();
        const auto open_for = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - opened).count(); };
        double next_line = 0.0;
        while (open_for() < seconds) {
            if (open_for() >= next_line) {
                next_line = open_for() + 5.0;
                std::printf("%5.1f s: the link: %zu connections, %llu bytes up, %llu down\n", open_for(), proxy.connections(),
                            static_cast<unsigned long long>(proxy.bytes_up()), static_cast<unsigned long long>(proxy.bytes_down()));
                std::fflush(stdout);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        proxy.stop();
        return 0;
    }
    std::printf("%zu bots to %s\n", bots.count, server.c_str());
    std::fflush(stdout);
    const auto begun = std::chrono::steady_clock::now();
    net::BotSwarm swarm(bots);
    swarm.start();
    const auto elapsed = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - begun).count(); };
    std::printf("logged in after %.1f s\n", elapsed());
    double next_line = 0.0;
    while (elapsed() < seconds) {
        swarm.step();
        if (elapsed() >= next_line) {
            next_line = elapsed() + 1.0;
            const auto r = swarm.report();
            std::printf("%5.1f s: logged in %zu (protocol 2: %zu), in the world %zu, gone %zu, failed %zu; ping %.1f ms median, %.1f worst; "
                        "structures %zu; packages %llu, messages %llu\n",
                        elapsed(), r.logged_in, r.protocol2, r.in_world, r.gone, r.failed, r.ping_median_ms, r.ping_worst_ms, r.structures,
                        static_cast<unsigned long long>(r.packages), static_cast<unsigned long long>(r.messages));
            if (r.by_world > 0 || r.clock_ready > 0)
                std::printf("         the world as one message %zu (%.2f s median, %.2f worst, %zu KB); the server's clock known %zu, "
                            "within %.1f ms, offset %.1f ms worst\n",
                            r.by_world, r.join_median_s, r.join_worst_s, (r.world_bytes + 1023) / 1024, r.clock_ready, r.clock_error_worst_ms,
                            r.clock_offset_worst_ms);
            if (bots.drive)
                std::printf("         driving %zu; hands %llu, cabs %llu, their trains' places %llu\n", r.driving,
                            static_cast<unsigned long long>(r.hands), static_cast<unsigned long long>(r.cabs),
                            static_cast<unsigned long long>(r.own_places));
            if (bots.camera)
                std::printf("         cameras %zu; their places sent %llu, looks asked for %llu\n", r.cameras,
                            static_cast<unsigned long long>(r.camera_places), static_cast<unsigned long long>(r.looks_asked));
            for (const auto& problem : r.problems) std::printf("  %s\n", problem.c_str());
            std::fflush(stdout);
            if (r.logged_in == 0 && r.failed + r.gone == bots.count) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    bool lost = false;
    if (bots.check) {
        const auto c = swarm.check();
        std::printf("check: %s; %zu bots, %zu trains; places %zu (moving %zu), lost %zu; trains missing %zu; looks %zu (out of range %zu), lost %zu\n",
                    !c.done ? "not done" : c.ok() ? "nothing lost" : "LOST", c.bots, c.trains, c.places, c.places_moving, c.places_lost,
                    c.trains_missing, c.looks, c.looks_far, c.looks_lost);
        for (const auto& problem : c.problems) std::printf("  %s\n", problem.c_str());
        std::fflush(stdout);
        lost = !c.ok();
    }
    swarm.stop();
    proxy.stop();
    const auto r = swarm.report();
    return r.failed == 0 && r.gone == 0 && !lost ? 0 : 1;
}
