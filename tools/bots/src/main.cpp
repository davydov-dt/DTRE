// openrts-bots: headless players against a server (docs/net.md, "Bots"):
// they log in (protocol 2 by default, RTS's when the server speaks only
// that), come in without a train, take the world and keep reading,
// answering pings and keeping the trains' structures. A line a second says
// how they fare. Through a slow link if asked: --delay, --jitter, --rate.
//
//   openrts-bots --server <host:port> [--count 16] [--prefix bot] [--seconds 60]
//                [--delay <ms>] [--jitter <ms>] [--rate <bytes a second>] [--protocol auto|1|2]
//                [--drive [--hand <ms>]]
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include <openrts/net/bots.hpp>

namespace {

constexpr const char* usage =
    "usage: openrts-bots --server <host:port> [--count 16] [--prefix bot] [--seconds 60]\n"
    "                    [--delay <ms>] [--jitter <ms>] [--rate <bytes a second>] [--protocol auto|1|2]\n"
    "                    [--drive [--hand <ms>]]\n"
    "  headless players: each logs in as <prefix><n>, comes in without a train, takes the world and keeps reading;\n"
    "  a line a second: logged in, by protocol 2, in the world, gone, failed, the pings, the structures held;\n"
    "  the world as one message (revision 3: how many, from asking to having it, its size) and the server's clock\n"
    "  (how many know it, how far off it may be at most, the worst offset: its error against a server on this computer).\n"
    "  --delay/--jitter/--rate put a slow link of their own between the bots and the server.\n"
    "  --drive: a bot given a train the server runs sits at its controls, says its car every second and puts its\n"
    "  hand on a control no cab has every --hand ms (200); the line adds the bots driving, their hands, the cabs\n"
    "  and the places of their trains that came back.\n";

} // namespace

int main(int argc, char** argv) {
    using namespace openrts;
    std::string server;
    net::BotOptions bots;
    bots.count = 16;
    double seconds = 60.0;
    net::LinkProxy::Options link;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool has_value = i + 1 < argc;
        if (a == "--server" && has_value) server = argv[++i];
        else if (a == "--count" && has_value) bots.count = static_cast<std::size_t>(std::strtoul(argv[++i], nullptr, 10));
        else if (a == "--prefix" && has_value) bots.prefix = argv[++i];
        else if (a == "--drive") bots.drive = true;
        else if (a == "--hand" && has_value) bots.hand_every_ms = (std::max)(std::atoi(argv[++i]), 10);
        else if (a == "--seconds" && has_value) seconds = std::strtod(argv[++i], nullptr);
        else if (a == "--delay" && has_value) link.delay_ms = std::atoi(argv[++i]);
        else if (a == "--jitter" && has_value) link.jitter_ms = std::atoi(argv[++i]);
        else if (a == "--rate" && has_value) link.bytes_per_second = static_cast<std::size_t>(std::strtoull(argv[++i], nullptr, 10));
        else if (a == "--protocol" && has_value) {
            const std::string p = argv[++i];
            bots.protocol = p == "1" ? net::Protocol::rts : p == "2" ? net::Protocol::v2 : net::Protocol::automatic;
        } else {
            std::fputs(usage, stderr);
            return 2;
        }
    }
    if (server.empty() || bots.count == 0 || bots.prefix.size() + std::to_string(bots.count).size() > 15) {
        std::fputs(usage, stderr);
        return 2;
    }
    net::LinkProxy proxy;
    bots.address = server;
    if (link.delay_ms > 0 || link.jitter_ms > 0 || link.bytes_per_second > 0) {
        link.target = server;
        std::string error;
        if (!proxy.start(link, error)) {
            std::fprintf(stderr, "the slow link: %s\n", error.c_str());
            return 1;
        }
        bots.address = "127.0.0.1:" + std::to_string(proxy.port());
        std::printf("a slow link: %d ms, jitter %d ms, %zu bytes a second (0: no cap)\n", link.delay_ms, link.jitter_ms, link.bytes_per_second);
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
            for (const auto& problem : r.problems) std::printf("  %s\n", problem.c_str());
            std::fflush(stdout);
            if (r.logged_in == 0 && r.failed + r.gone == bots.count) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    swarm.stop();
    proxy.stop();
    const auto r = swarm.report();
    return r.failed == 0 && r.gone == 0 ? 0 : 1;
}
