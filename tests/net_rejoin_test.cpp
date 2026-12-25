// The way back after a broken connection (2026-12-20, docs/net.md
// "Keep-alive and drops"): the viewer's NetRejoin against the server over
// a link that stalls both ways; the server lets the silent player go, his
// game gives the server up, logs in again by itself once the link moves,
// and the world it gets has his train as his.
#include <atomic>
#include <chrono>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include <openrts/formats/track_database.hpp>
#include <openrts/formats/track_sections.hpp>
#include <openrts/net/bots.hpp>
#include <openrts/net/connection.hpp>
#include <openrts/net/packages.hpp>
#include <openrts/net/snapshot.hpp>
#include <openrts/server/console.hpp>
#include <openrts/server/game_server.hpp>
#include <openrts/server/transport.hpp>
#include <openrts/simulation/track_network.hpp>

#include "../viewer/src/net_session.hpp"

namespace {

using namespace openrts;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

// A straight 100 m between two ends.
std::unique_ptr<simulation::TrackNetwork> straight_track() {
    const char* sections = R"(SIMISA@@@@@@@@@@JINX0T0t______
_INFO ( header )
TrackSections ( 1
    TrackSection ( 1 SectionSize ( 1.5 100 ) )
)
TrackShapes ( 0
)
)";
    const std::string tdb = "SIMISA@@@@@@@@@@JINX0T0t______\nTrackDB ( Serial ( 1 ) TrackNodes ( 3\n"
                            "TrackNode ( 1 TrVectorNode ( TrVectorSections ( 1 1 0 0 0 0 1 1 00 0 0 0 0 0 0 0 0 ) ) TrPins ( 1 1 "
                            "TrPin ( 2 1 ) TrPin ( 3 1 ) ) )\n"
                            "TrackNode ( 2 TrEndNode ( 0 ) UiD ( 0 0 0 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 0 TrPin ( 1 1 ) ) )\n"
                            "TrackNode ( 3 TrEndNode ( 0 ) UiD ( 0 0 0 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 0 TrPin ( 1 0 ) ) )\n"
                            ") TrItemTable ( 0\n) )\n";
    auto s = formats::parse_track_sections(sections);
    auto db = formats::parse_track_database(tdb);
    check(s.ok() && db.ok(), "the track parses");
    return std::make_unique<simulation::TrackNetwork>(std::move(db), std::move(s));
}

server::NewTrain two_cars(const formats::WagonDefinition& car) {
    server::NewTrain t;
    for (std::uint32_t i = 0; i < 2; ++i) {
        t.cars.push_back({.definition = &car});
        net::TrainCar record;
        record.file = u"test\\car.wag";
        record.uid = (101u << 18) | i;
        record.mass = car.mass;
        record.width = car.width;
        record.length = car.length;
        record.height = car.height;
        t.records.push_back(record);
    }
    t.node = 1;
    t.offset = 45.0;
    t.forward = true;
    t.number = 101;
    t.top_speed = 30.0f;
    return t;
}

// The joined world has train `train` as ours.
bool ours(const viewer::NetRejoin::Joined& joined, const std::uint32_t train) {
    for (const auto& t : joined.snapshot.trains)
        if (t.id == train && t.mine()) return true;
    return false;
}

std::optional<viewer::NetRejoin::Joined> wait_joined(viewer::NetRejoin& rejoin, const double seconds) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (std::chrono::steady_clock::now() < until && !rejoin.failed()) {
        if (auto joined = rejoin.take()) return joined;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return std::nullopt;
}

} // namespace

int main() {
    auto network = straight_track();
    formats::WagonDefinition car;
    car.length = 16.0f;
    car.width = 3.0f;
    car.height = 4.5f;
    car.mass = 50000.0f;

    server::TcpServer tcp;
    tcp.set_protocol(2);
    std::string error;
    if (!tcp.listen(0, error, true)) {
        std::cerr << "FAIL: listen: " << error << '\n';
        return 1;
    }
    net::LinkProxy proxy;
    if (!proxy.start({.target = "127.0.0.1:" + std::to_string(tcp.port())}, error)) {
        std::cerr << "FAIL: the proxy: " << error << '\n';
        return 1;
    }
    server::ServerOptions options;
    options.route_id = "testroute";
    options.description = server::game_description("TestRoute", 1);
    options.counts = {3, 0, 0, 0};
    options.protocol = 2;
    options.silence_limit = 3.0; // the test's: 45 s by default
    server::GameServer game(tcp, options, *network, nullptr);
    std::mutex mutex; // the game, between the pump and the checks
    std::atomic<bool> done = false;
    std::atomic<std::uint32_t> train = 0;
    std::thread pump([&] {
        const auto start = std::chrono::steady_clock::now();
        while (!done) {
            {
                std::lock_guard lock(mutex);
                for (auto& e : tcp.take_events()) {
                    if (e.kind == server::NetEvent::Kind::connected) game.connected(e.connection, e.address);
                    if (e.kind == server::NetEvent::Kind::package) game.received(e.connection, e.id, e.body, {}, 0, e.datagram);
                    if (e.kind == server::NetEvent::Kind::message) game.received_message(e.connection, e.type, e.body);
                    if (e.kind == server::NetEvent::Kind::closed) game.closed(e.connection);
                }
                // The dispatcher gives Ann a train once she is in.
                if (train == 0) {
                    for (const auto& u : game.users()) {
                        if (u.nick != "Ann" || !u.connected) continue;
                        std::string why;
                        if (const auto id = game.add_train(two_cars(car), why); id && game.assign(*id, "Ann", why)) train = *id;
                        else check(false, "the train for Ann: " + why);
                    }
                }
                game.tick(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    });

    const viewer::NetRejoin::Ask ask{.address = "127.0.0.1:" + std::to_string(proxy.port()), .nick = "Ann", .program = "test", .seconds = 20.0};
    // The first join, as the game's.
    viewer::NetRejoin first(ask);
    auto joined = wait_joined(first, 15.0);
    check(joined && train != 0 && ours(*joined, train), "the first join: Ann's train in her world as hers");
    if (joined) {
        auto& connection = *joined->connection;
        connection.set_silence_limit_ms(2000);
        // The link stalls both ways: the server lets her go after its 3 s,
        // her game gives the server up after its 2 s.
        proxy.hold(true, true);
        bool down = false;
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!down && std::chrono::steady_clock::now() < until) {
            for (const auto& p : connection.receive()) down = down || p.id == net::id(net::Package::server_down);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        check(down && connection.drop() == net::RtsConnection::Drop::silence, "the link stalled: the game gave the server up (its silence)");
        bool let_go = false;
        for (int i = 0; i < 100 && !let_go; ++i) {
            {
                std::lock_guard lock(mutex);
                for (const auto& u : game.users()) let_go = let_go || (u.nick == "Ann" && !u.connected);
            }
            if (!let_go) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        if (!let_go) {
            std::lock_guard lock(mutex);
            for (const auto& line : game.take_log()) std::cerr << "  server: " << line << '\n';
        }
        check(let_go, "the link stalled: the server let her go");
        // The way back: tried while the link is still stuck, then it moves.
        viewer::NetRejoin again(ask);
        std::this_thread::sleep_for(std::chrono::seconds(3));
        proxy.hold(false, false);
        auto back = wait_joined(again, 20.0);
        check(back && again.attempt() >= 1, "logged in again by itself (attempt " + std::to_string(again.attempt()) + ")");
        check(back && ours(*back, train), "...and the world it got has her train as hers");
        bool owner = false;
        {
            std::lock_guard lock(mutex);
            for (const auto& u : game.users())
                if (u.nick == "Ann" && u.connected)
                    for (const auto t : u.trains) owner = owner || t == train;
        }
        check(owner, "...the server has her connected again, her train hers");
        if (back) back->connection->close();
        connection.close();
    }
    done = true;
    pump.join();
    tcp.stop();
    if (failures == 0) std::cout << "net rejoin tests passed\n";
    return failures == 0 ? 0 : 1;
}
