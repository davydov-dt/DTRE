// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/net/bots.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <iterator>
#include <optional>
#include <map>
#include <mutex>
#include <random>
#include <thread>

#include <openrts/core/core.hpp>
#include <openrts/net/packages.hpp>
#include <openrts/net/play.hpp>
#include <openrts/net/snapshot.hpp>
#include <openrts/net/v2/messages.hpp>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace openrts::net {

namespace {

#ifdef _WIN32
using Socket = SOCKET;
constexpr Socket no_socket = INVALID_SOCKET;
struct WinsockInit {
    bool ok = false;
    WinsockInit() {
        WSADATA data{};
        ok = WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }
    ~WinsockInit() {
        if (ok) WSACleanup();
    }
};
bool network_ready() {
    static WinsockInit init;
    return init.ok;
}
void close_socket(const Socket s) { closesocket(s); }
void shut(const Socket s) { shutdown(s, SD_BOTH); }
void shut_sending(const Socket s) { shutdown(s, SD_SEND); }
#else
using Socket = int;
constexpr Socket no_socket = -1;
bool network_ready() { return true; }
void close_socket(const Socket s) { ::close(s); }
void shut(const Socket s) { shutdown(s, SHUT_RDWR); }
void shut_sending(const Socket s) { shutdown(s, SHUT_WR); }
#endif

bool wait_readable(const Socket s, const int timeout_ms) {
#ifdef _WIN32
    WSAPOLLFD fd{};
    fd.fd = s;
    fd.events = POLLRDNORM;
    return WSAPoll(&fd, 1, timeout_ms) > 0;
#else
    pollfd fd{};
    fd.fd = s;
    fd.events = POLLIN;
    return poll(&fd, 1, timeout_ms) > 0;
#endif
}

bool write_all(const Socket s, const std::uint8_t* data, std::size_t size) {
    while (size > 0) {
        const auto sent = ::send(s, reinterpret_cast<const char*>(data), static_cast<int>(size), 0);
        if (sent <= 0) return false;
        data += sent;
        size -= static_cast<std::size_t>(sent);
    }
    return true;
}

Socket connect_to(const ServerAddress& where) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* found = nullptr;
    if (getaddrinfo(where.host.c_str(), std::to_string(where.port).c_str(), &hints, &found) != 0 || !found) return no_socket;
    Socket s = no_socket;
    for (auto* a = found; a; a = a->ai_next) {
        s = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s == no_socket) continue;
        if (::connect(s, a->ai_addr, static_cast<int>(a->ai_addrlen)) == 0) break;
        close_socket(s);
        s = no_socket;
    }
    freeaddrinfo(found);
    if (s != no_socket) {
        int on = 1;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof on);
    }
    return s;
}

using Clock = std::chrono::steady_clock;

double seconds_now() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }

} // namespace

// ---- the link ------------------------------------------------------------

struct LinkProxy::Impl {
    Options options;
    ServerAddress target;
    Socket listener = no_socket;
    std::uint16_t port = 0;
    std::atomic<bool> running = false;
    std::thread acceptor;
    std::mutex mutex;
    std::vector<std::thread> pumps;
    std::vector<Socket> sockets;
    std::atomic<std::size_t> connections = 0;
    std::atomic<std::uint64_t> up = 0, down = 0;
    // A stalled link (hold()): nothing read nor passed on that way.
    std::atomic<bool> held_up = false, held_down = false;

    // One way of one connection: what `from` sends goes to `to` when due.
    void pump(const Socket from, const Socket to, std::atomic<std::uint64_t>& counter, const unsigned seed, const std::atomic<bool>& held) const {
        struct Chunk {
            Clock::time_point due;
            std::vector<std::uint8_t> bytes;
        };
        std::deque<Chunk> queue;
        std::mt19937 random(seed);
        std::uniform_int_distribution<int> jitter(0, std::max(0, options.jitter_ms));
        auto last_due = Clock::now();
        std::vector<std::uint8_t> buffer(64u << 10);
        bool open = true;
        while (running && (open || !queue.empty())) {
            // Held: the sender's buffers fill and its writes wait, as on a
            // link that lost its way for a while (TCP retries, nothing gets through).
            if (held) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            const auto now = Clock::now();
            int wait = 100;
            if (!queue.empty()) {
                wait = static_cast<int>(std::max<long long>(0, std::chrono::duration_cast<std::chrono::milliseconds>(queue.front().due - now).count()));
            }
            if (open && wait_readable(from, wait)) {
                const auto got = ::recv(from, reinterpret_cast<char*>(buffer.data()), static_cast<int>(buffer.size()), 0);
                if (got <= 0) {
                    open = false;
                } else {
                    auto due = Clock::now() + std::chrono::milliseconds(options.delay_ms + jitter(random));
                    if (due < last_due) due = last_due; // never out of order
                    if (options.bytes_per_second > 0) {
                        due += std::chrono::microseconds(static_cast<long long>(got) * 1000000ll /
                                                         static_cast<long long>(options.bytes_per_second));
                    }
                    last_due = due;
                    queue.push_back({due, std::vector<std::uint8_t>(buffer.begin(), buffer.begin() + got)});
                }
            } else if (!open && !queue.empty()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(std::min(wait, 50)));
            }
            while (!queue.empty() && queue.front().due <= Clock::now()) {
                if (!write_all(to, queue.front().bytes.data(), queue.front().bytes.size())) {
                    queue.clear();
                    open = false;
                    break;
                }
                counter += queue.front().bytes.size();
                queue.pop_front();
            }
        }
        shut_sending(to);
    }

    void accept_loop() {
        unsigned seed = 1;
        while (running) {
            if (!wait_readable(listener, 100)) continue;
            const Socket client = ::accept(listener, nullptr, nullptr);
            if (client == no_socket) continue;
            const Socket server = connect_to(target);
            if (server == no_socket) {
                close_socket(client);
                continue;
            }
            int on = 1;
            setsockopt(client, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof on);
            ++connections;
            std::lock_guard lock(mutex);
            sockets.push_back(client);
            sockets.push_back(server);
            pumps.emplace_back([this, client, server, seed] { pump(client, server, up, seed, held_up); });
            pumps.emplace_back([this, client, server, seed] { pump(server, client, down, seed + 1, held_down); });
            seed += 2;
        }
    }
};

LinkProxy::LinkProxy() : impl_(std::make_unique<Impl>()) {}
LinkProxy::~LinkProxy() { stop(); }

bool LinkProxy::start(const Options& options, std::string& error) {
    stop();
    auto& impl = *impl_;
    if (!network_ready()) {
        error = "the network is not available";
        return false;
    }
    const auto target = parse_address(options.target);
    if (!target) {
        error = "bad address " + options.target;
        return false;
    }
    impl.options = options;
    impl.target = *target;
    impl.listener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (impl.listener == no_socket) {
        error = "no socket";
        return false;
    }
    sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_port = htons(options.port);
    at.sin_addr.s_addr = htonl(options.local ? INADDR_LOOPBACK : INADDR_ANY);
    socklen_t size = sizeof at;
    if (::bind(impl.listener, reinterpret_cast<const sockaddr*>(&at), sizeof at) != 0 || ::listen(impl.listener, 64) != 0 ||
        getsockname(impl.listener, reinterpret_cast<sockaddr*>(&at), &size) != 0) {
        close_socket(impl.listener);
        impl.listener = no_socket;
        error = "cannot listen on port " + std::to_string(options.port);
        return false;
    }
    impl.port = ntohs(at.sin_port);
    impl.running = true;
    impl.acceptor = std::thread([&impl] { impl.accept_loop(); });
    return true;
}

std::uint16_t LinkProxy::port() const noexcept { return impl_->port; }
std::size_t LinkProxy::connections() const noexcept { return impl_->connections; }
std::uint64_t LinkProxy::bytes_up() const noexcept { return impl_->up; }
std::uint64_t LinkProxy::bytes_down() const noexcept { return impl_->down; }
void LinkProxy::hold(const bool up, const bool down) noexcept {
    impl_->held_up = up;
    impl_->held_down = down;
}

void LinkProxy::stop() {
    auto& impl = *impl_;
    if (!impl.running.exchange(false)) return;
    if (impl.acceptor.joinable()) impl.acceptor.join();
    close_socket(impl.listener);
    impl.listener = no_socket;
    std::vector<std::thread> pumps;
    {
        std::lock_guard lock(impl.mutex);
        for (const auto s : impl.sockets) shut(s);
        pumps = std::move(impl.pumps);
    }
    for (auto& t : pumps)
        if (t.joinable()) t.join();
    std::lock_guard lock(impl.mutex);
    for (const auto s : impl.sockets) close_socket(s);
    impl.sockets.clear();
}

// ---- the bots ------------------------------------------------------------

struct BotSwarm::Bot {
    enum class State { idle, waiting_hello, asked, in_world, gone, failed };
    std::string nick;
    RtsConnection connection;
    State state = State::idle;
    int protocol = 0;
    bool collecting = false;
    std::map<std::uint32_t, std::uint64_t> structures; // train, version
    std::map<std::uint32_t, double> asked_at;
    std::uint64_t packages = 0, messages = 0;
    // BotOptions::drive: the train at whose controls it sits (0: none).
    std::uint32_t driving = 0;
    double next_watch = 0.0, next_hand = 0.0;
    std::uint64_t hands = 0, cabs = 0, own_places = 0;
    // When it asked for the world and how long it took to have it (s, -1 not yet).
    double asked_time = 0.0, join_s = -1.0;
    std::string problem;
    // BotOptions::check and camera: the world as it came, then each train's
    // place and its cars' looks as they come. A look by its package, car
    // and light, as the server keeps them (GameServer::keep_look); the
    // serials grow with each change.
    struct Look {
        Bytes body;
        std::uint64_t serial = 0;
    };
    using LookKey = std::array<std::uint32_t, 3>;
    struct TrainSeen {
        bool placed = false;
        std::uint32_t node = 0;
        float offset = 0.0f;
        std::uint8_t direction = 0;
        float speed = 0.0f;
        std::uint64_t serial = 0;
        bool beyond = false; // its camera: beyond the looks' range (3 km; near again under 2.9 km)
        std::map<LookKey, Look> looks;
    };
    std::map<std::uint32_t, TrainSeen> trains;
    WireWriter world;
    bool world_read = false;
    // A bot of the check's: a player joining, no camera, no hands.
    bool plain = false;
    // Its camera: where, where it last said, the train it is at.
    std::optional<BotOptions::WorldPlace> camera_sent;
    std::uint32_t watching = 0;
    double next_place = 0.0, place_due = 0.0, next_range = 0.0;
    bool riding_sent = false;
    std::uint64_t camera_places = 0, looks_asked = 0;

    void place(const std::uint32_t train, const std::uint32_t node, const float offset, const std::uint8_t direction, const float speed) {
        auto& t = trains[train];
        t.placed = true;
        t.node = node;
        t.offset = offset;
        t.direction = direction;
        t.speed = speed;
        ++t.serial;
    }
    // Its cars changed: what it had of their looks dropped, the look asked
    // for again.
    void look_again(const std::uint32_t train) {
        const auto t = trains.find(train);
        if (t == trains.end()) return;
        t->second.looks.clear();
        connection.send(id(Package::state_request), encode_state_request(2, train));
        ++looks_asked;
    }
    // A package of the game: the world to its end, then the trains' places
    // and their cars' looks.
    void take(const std::uint16_t package, const ByteView body) {
        if (collecting && !world_read) {
            world.frame(package, body);
            if (package != id(Package::snapshot)) return;
            world_read = true;
            const auto read = read_snapshot(world.take());
            for (const auto& t : read.snapshot.trains) {
                if (t.pos) place(t.id, t.pos->node, t.pos->offset, t.pos->direction, t.stands ? 0.0f : t.pos->speed);
                else trains[t.id];
            }
            return;
        }
        switch (package) {
        case id(Package::train_add):
            if (const auto t = decode_train_add(body)) {
                trains.erase(t->id);
                if (t->pos) place(t->id, t->pos->node, t->pos->offset, t->pos->direction, t->stands ? 0.0f : t->pos->speed);
                else trains[t->id];
            }
            return;
        case id(Package::train_remove):
            if (const auto r = decode_train_remove(body)) trains.erase(r->train);
            return;
        // A coupling or a cut: other cars at the cars' places. As the game,
        // which lays the train out anew and asks for its look (the server
        // answers from the looks it keeps by the cars).
        case id(Package::couple):
            if (const auto c = decode_couple(body)) {
                trains.erase(c->b);
                look_again(c->a);
            }
            return;
        case id(Package::uncouple):
            if (const auto u = decode_uncouple(body)) {
                trains[u->part];
                look_again(u->train);
                look_again(u->part);
            }
            return;
        case id(Package::train_pos):
        case id(Package::train_pos_forced):
            if (const auto p = decode_train_pos(body); p && trains.contains(p->train))
                place(p->train, p->pos.node, p->pos.offset, p->pos.direction, p->pos.speed);
            return;
        case id(Package::openrts_train_motion):
            if (const auto m = decode_openrts_motion(body); m && trains.contains(m->train)) place(m->train, m->node, m->offset, m->direction, m->speed);
            return;
        case id(Package::train_stands):
            if (const auto train = decode_train_id(body)) {
                if (const auto t = trains.find(*train); t != trains.end()) {
                    t->second.speed = 0.0f;
                    ++t->second.serial;
                }
            }
            return;
        case id(Package::car_state):
        case id(Package::openrts_car_view):
        case id(Package::car_light):
        case id(Package::sound_state):
        case id(Package::sound_values):
        case id(Package::openrts_doors): {
            WireReader r(body);
            const auto train = r.u32();
            LookKey key{package, 0, 0};
            if (package != id(Package::openrts_doors)) {
                key[1] = r.u32();
                // The exterior's sound (slot 3) alone, as the server keeps it.
                if ((package == id(Package::sound_values) || package == id(Package::sound_state)) && r.u16() != 3) return;
                if (package == id(Package::car_light)) key[2] = r.u32();
            }
            const auto t = trains.find(train);
            if (!r.ok() || t == trains.end()) return;
            Bytes bytes(body.begin(), body.end());
            // A view's flag "the periodic whole": no part of what is shown.
            if (package == id(Package::openrts_car_view) && bytes.size() > 8) bytes[8] &= 0xFEu;
            auto& look = t->second.looks[key];
            if (look.serial == 0 || look.body != bytes) {
                look.body = std::move(bytes);
                ++look.serial;
            }
            return;
        }
        default:
            return;
        }
    }
};

namespace {

double metres_between(const BotOptions::WorldPlace& a, const BotOptions::WorldPlace& b) {
    const double dx = (a.tile_x - b.tile_x) * 2048.0 + a.x - b.x;
    const double dz = (a.tile_z - b.tile_z) * 2048.0 + a.z - b.z;
    return std::sqrt(dx * dx + dz * dz + (a.y - b.y) * (a.y - b.y));
}

// The looks' range of a camera (the server's 3 km; the game asks again
// under 2.9 km).
constexpr double look_far = 3000.0;
constexpr double look_near = 2900.0;

} // namespace

BotSwarm::BotSwarm(BotOptions options) : options_(std::move(options)) {
    for (std::size_t i = 0; i < options_.count; ++i) {
        auto bot = std::make_unique<Bot>();
        bot->nick = options_.prefix + std::to_string(i + 1);
        bots_.push_back(std::move(bot));
    }
}

BotSwarm::~BotSwarm() { stop(); }

void BotSwarm::start() {
    std::vector<std::thread> logins;
    for (auto& bot : bots_) {
        logins.emplace_back([this, b = bot.get()] {
            b->connection.set_program("openRTS bots " + core::version_text());
            const auto login = b->connection.connect(options_.address, from_utf8(b->nick), options_.timeout_ms, false, {}, options_.protocol);
            if (!login.ok()) {
                b->state = Bot::State::failed;
                b->problem = login.error;
                return;
            }
            b->protocol = login.protocol;
            // An openRTS server lets an openRTS player in without a train.
            b->connection.send(id(Package::openrts_hello), encode_openrts_hello(openrts_player_features));
            b->state = Bot::State::waiting_hello;
        });
    }
    for (auto& t : logins) t.join();
}

void BotSwarm::step() {
    const double now = seconds_now();
    for (std::size_t i = 0; i < bots_.size(); ++i) advance(*bots_[i], now, i);
}

void BotSwarm::advance(Bot& b, const double now, const std::size_t index) {
    {
        if (b.state == Bot::State::idle || b.state == Bot::State::failed || b.state == Bot::State::gone) return;
        const bool keeps = options_.check || options_.camera || b.plain;
        for (const auto& p : b.connection.receive()) {
            ++b.packages;
            if (p.id == id(Package::server_down)) {
                b.state = Bot::State::gone;
                if (b.problem.empty()) b.problem = "the connection closed";
                break;
            }
            if (b.state == Bot::State::waiting_hello && p.id == id(Package::openrts_hello)) {
                b.connection.send(id(Package::snapshot), {});
                b.state = Bot::State::asked;
                b.asked_time = now;
                continue;
            }
            if (b.state == Bot::State::asked) {
                if (p.id == id(Package::login) && p.body.empty()) b.collecting = true;
                if (keeps) b.take(p.id, p.body);
                if (b.collecting && p.id == id(Package::snapshot)) {
                    b.state = Bot::State::in_world;
                    b.join_s = seconds_now() - b.asked_time;
                }
            } else if (keeps) {
                b.take(p.id, p.body);
            }
            if (!options_.drive || b.plain) continue;
            // At the controls of a train the server runs (the note with
            // user 0, «сервер»), or no longer.
            if (p.id == id(Package::helper)) {
                if (const auto note = decode_helper_note(p.body); note && note->kind == HelperKind::helping) {
                    const auto state = static_cast<HelperState>(note->value);
                    if (state == HelperState::owner || state == HelperState::helping) {
                        b.driving = note->train;
                        b.next_watch = b.next_hand = 0.0;
                    } else if (note->train == b.driving) {
                        b.driving = 0;
                    }
                }
            } else if (p.id == id(Package::helper_cab)) {
                ++b.cabs;
            } else if (b.driving != 0 && (p.id == id(Package::openrts_train_motion) || p.id == id(Package::train_pos))) {
                if (p.body.size() >= 4) {
                    std::uint32_t train = 0;
                    std::memcpy(&train, p.body.data(), 4);
                    if (train == b.driving) ++b.own_places;
                }
            }
        }
        if (b.state == Bot::State::gone) return;
        // Its camera: at the train it drives, else at one of the world's,
        // the trains shared out in turn; said as the game says its own.
        if (options_.camera && options_.place && !b.plain && b.state == Bot::State::in_world && !b.trains.empty()) {
            if (b.driving != 0) {
                b.watching = b.driving;
            } else if (b.watching == 0 || !b.trains.contains(b.watching)) {
                auto it = b.trains.begin();
                std::advance(it, static_cast<std::ptrdiff_t>(index % b.trains.size()));
                b.watching = it->first;
            }
            const auto at_train = b.trains.find(b.watching);
            if (now >= b.next_place && at_train != b.trains.end() && at_train->second.placed) {
                b.next_place = now + 0.25;
                if (const auto at = options_.place(at_train->second.node, at_train->second.offset)) {
                    if (!b.camera_sent || metres_between(*at, *b.camera_sent) > 0.5 || now >= b.place_due) {
                        PlayerPosition p;
                        p.tile_x = static_cast<std::int16_t>(at->tile_x);
                        p.tile_z = static_cast<std::int16_t>(at->tile_z);
                        p.x = static_cast<float>(at->x);
                        p.y = static_cast<float>(at->y);
                        p.z = static_cast<float>(at->z);
                        p.train = b.driving;
                        b.connection.send(id(Package::player_pos), encode_player_pos(p), 1);
                        b.camera_sent = at;
                        b.place_due = now + 5.0;
                        ++b.camera_places;
                        // Riding: its place in the car too (revision 4), once more when it leaves.
                        if (b.connection.revision() >= v2::player_place_revision) {
                            v2::PlayerPlace place;
                            if (b.driving != 0) {
                                place.train = b.driving;
                                place.y = 2.5f;
                            }
                            if (place.train != 0 || b.riding_sent) {
                                b.connection.send_message(v2::MessageType::player_place, v2::encode(place), 1);
                                // And its figure at the desk, on the ground without a train (revision 8).
                                if (b.connection.revision() >= v2::player_body_revision) {
                                    v2::PlayerBody figure{.stance = v2::PlayerBody::Stance::standing, .train = place.train};
                                    if (place.train == 0) {
                                        figure.tile_x = at->tile_x;
                                        figure.tile_z = at->tile_z;
                                        figure.x = p.x;
                                        figure.y = p.y;
                                        figure.z = p.z;
                                    } else {
                                        figure.stance = v2::PlayerBody::Stance::seated;
                                        figure.y = 1.7f;
                                    }
                                    b.connection.send_message(v2::MessageType::player_body, v2::encode(figure), 1);
                                }
                                b.riding_sent = place.train != 0;
                            }
                        }
                    }
                }
            }
            // A train near again: its look asked for, as the game asks.
            if (b.camera_sent && now >= b.next_range) {
                b.next_range = now + 1.0;
                for (auto& [train, t] : b.trains) {
                    if (!t.placed) continue;
                    const auto at = options_.place(t.node, t.offset);
                    if (!at) continue;
                    const double distance = metres_between(*at, *b.camera_sent);
                    if (!t.beyond && distance > look_far) {
                        t.beyond = true;
                    } else if (t.beyond && distance < look_near) {
                        t.beyond = false;
                        b.connection.send(id(Package::state_request), encode_state_request(2, train));
                        ++b.looks_asked;
                    }
                }
            }
        }
        if (options_.drive && !b.plain && b.driving != 0) {
            if (now >= b.next_watch) {
                b.next_watch = now + 1.0;
                b.connection.send(id(Package::helper_input), encode_helper_input({.kind = HelperInputKind::watch, .train = b.driving, .car = 0}));
            }
            if (now >= b.next_hand) {
                b.next_hand = now + options_.hand_every_ms / 1000.0;
                b.connection.send(id(Package::helper_input), encode_helper_input({.kind = HelperInputKind::operate,
                                                                                  .train = b.driving,
                                                                                  .car = 0,
                                                                                  .id = 0xFFFFFFF0u,
                                                                                  .state = static_cast<std::uint32_t>(b.hands & 1u)}));
                ++b.hands;
            }
        }
        using v2::MessageType;
        for (const auto& m : b.connection.messages()) {
            ++b.messages;
            switch (static_cast<MessageType>(m.type)) {
            case MessageType::train_structure:
                if (const auto s = v2::decode_train_structure(m.body)) {
                    const auto train = static_cast<std::uint32_t>(v2::value(s->train));
                    auto& version = b.structures[train];
                    version = std::max(version, s->version);
                    b.asked_at.erase(train);
                }
                break;
            case MessageType::train_gone:
                if (const auto g = v2::decode_train_gone(m.body)) b.structures.erase(static_cast<std::uint32_t>(v2::value(g->train)));
                break;
            case MessageType::structure_digest:
                if (const auto d = v2::decode_structure_digest(m.body)) {
                    v2::StructureAsk ask;
                    for (std::size_t i = 0; i < d->trains.size() && i < d->versions.size(); ++i) {
                        const auto train = static_cast<std::uint32_t>(v2::value(d->trains[i]));
                        const auto held = b.structures.find(train);
                        if (held != b.structures.end() && held->second == d->versions[i]) continue;
                        auto& at = b.asked_at[train];
                        if (at != 0.0 && now - at < 4.0) continue;
                        at = now;
                        ask.trains.push_back(d->trains[i]);
                    }
                    if (!ask.trains.empty()) b.connection.send_message(MessageType::structure_ask, v2::encode(ask));
                }
                break;
            default:
                break;
            }
        }
    }
}

BotReport BotSwarm::report() const {
    BotReport r;
    std::vector<double> pings, joins;
    for (const auto& bot : bots_) {
        const auto& b = *bot;
        r.packages += b.packages;
        r.messages += b.messages;
        r.hands += b.hands;
        r.cabs += b.cabs;
        r.own_places += b.own_places;
        r.camera_places += b.camera_places;
        r.looks_asked += b.looks_asked;
        if (b.camera_sent) ++r.cameras;
        if (!b.problem.empty() && r.problems.size() < 8) r.problems.push_back(b.nick + ": " + b.problem);
        switch (b.state) {
        case Bot::State::failed: ++r.failed; continue;
        case Bot::State::gone: ++r.gone; continue;
        case Bot::State::idle: continue;
        default: break;
        }
        ++r.logged_in;
        if (b.protocol == 2) ++r.protocol2;
        if (b.state == Bot::State::in_world) ++r.in_world;
        if (b.driving != 0) ++r.driving;
        r.structures += b.structures.size();
        if (const auto ping = b.connection.round_trip_ms(); ping >= 0.0) pings.push_back(ping);
        if (b.join_s >= 0.0) joins.push_back(b.join_s);
        if (const auto w = b.connection.world_taken()) {
            ++r.by_world;
            r.world_bytes = std::max(r.world_bytes, w->bytes);
        }
        if (const auto clock = b.connection.server_clock(); clock.ready) {
            ++r.clock_ready;
            r.clock_error_worst_ms = std::max(r.clock_error_worst_ms, clock.error_us / 1000.0);
            r.clock_offset_worst_ms = std::max(r.clock_offset_worst_ms, std::abs(static_cast<double>(clock.offset_us)) / 1000.0);
        }
    }
    if (!pings.empty()) {
        std::sort(pings.begin(), pings.end());
        r.ping_median_ms = pings[pings.size() / 2];
        r.ping_worst_ms = pings.back();
    }
    if (!joins.empty()) {
        std::sort(joins.begin(), joins.end());
        r.join_median_s = joins[joins.size() / 2];
        r.join_worst_s = joins.back();
    }
    return r;
}

BotCheck BotSwarm::check() {
    BotCheck out;
    using Trains = std::map<std::uint32_t, Bot::TrainSeen>;
    // The world as a player joining now is given it (the looks the server
    // keeps with it): a bot of its own, gone once it has it. The bots are
    // stepped meanwhile and half a second more (what was on its way to them).
    const auto world = [&](const int round) -> std::optional<Trains> {
        Bot fresh;
        fresh.plain = true;
        fresh.nick = options_.prefix.substr(0, 10) + "chk" + std::to_string(round);
        fresh.connection.set_program("openRTS bots " + core::version_text());
        const auto login = fresh.connection.connect(options_.address, from_utf8(fresh.nick), options_.timeout_ms, false, {}, options_.protocol);
        if (!login.ok()) {
            out.problems.push_back("the check's own bot could not log in: " + login.error);
            return std::nullopt;
        }
        fresh.protocol = login.protocol;
        fresh.connection.send(id(Package::openrts_hello), encode_openrts_hello(openrts_player_features));
        fresh.state = Bot::State::waiting_hello;
        const double until = seconds_now() + options_.timeout_ms / 1000.0;
        double taken_at = -1.0;
        while (seconds_now() < until) {
            const double now = seconds_now();
            step();
            advance(fresh, now, 0);
            if (fresh.state == Bot::State::gone) break;
            if (taken_at < 0.0 && fresh.world_read) taken_at = now;
            if (taken_at >= 0.0 && now - taken_at >= 0.5) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        const bool whole = fresh.world_read && fresh.connection.world_taken().has_value();
        fresh.connection.close();
        if (!whole) {
            out.problems.push_back(fresh.world_read ? "the server gave the world in parts (no looks with it: protocol v2 revision 3 needed)"
                                                    : "the check's own bot got no world");
            return std::nullopt;
        }
        return std::move(fresh.trains);
    };
    // What is off: by bot, train and look (none: the place, or the train itself).
    struct Off {
        std::size_t bot{};
        std::uint32_t train{};
        Bot::LookKey key{};
        int kind = 0; // 0 the train missing, 1 its place, 2 a look
        std::uint64_t serial{};
        std::string what;
        [[nodiscard]] bool same(const Off& o) const { return bot == o.bot && train == o.train && key == o.key && kind == o.kind && serial == o.serial; }
    };
    const auto compare = [&](const Trains& truth, const bool count) {
        std::vector<Off> offs;
        for (std::size_t i = 0; i < bots_.size(); ++i) {
            const auto& b = *bots_[i];
            if (b.state != Bot::State::in_world) continue;
            if (count) ++out.bots;
            for (const auto& [train, want] : truth) {
                const auto found = b.trains.find(train);
                if (found == b.trains.end() || (want.placed && !found->second.placed)) {
                    offs.push_back({.bot = i, .train = train, .kind = 0, .what = "the train is not there"});
                    continue;
                }
                const auto& have = found->second;
                std::optional<BotOptions::WorldPlace> here, there;
                if (options_.place && want.placed) {
                    here = options_.place(have.node, have.offset);
                    there = options_.place(want.node, want.offset);
                }
                if (want.placed) {
                    if (count) ++out.places;
                    const float fastest = (std::max)(std::abs(want.speed), std::abs(have.speed));
                    bool off = false;
                    double by = 0.0;
                    if (fastest <= 0.01f) {
                        by = std::abs(static_cast<double>(have.offset) - want.offset);
                        off = have.node != want.node || have.direction != want.direction || by > 0.05;
                    } else {
                        if (count) ++out.places_moving;
                        if (here && there) {
                            by = metres_between(*here, *there);
                            off = by > fastest * 2.0 + 10.0;
                        }
                    }
                    if (off) {
                        char text[160];
                        std::snprintf(text, sizeof text, "its place: node %u, %.2f m, %.1f m/s here; node %u, %.2f m, %.1f m/s at the server (%.1f m off)",
                                      static_cast<unsigned>(have.node), have.offset, have.speed, static_cast<unsigned>(want.node), want.offset, want.speed, by);
                        offs.push_back({.bot = i, .train = train, .kind = 1, .serial = have.serial, .what = text});
                    }
                }
                // Its looks: the server sends them to a camera within 3 km
                // (one with no camera gets them all).
                const bool out_of_range = options_.camera && b.camera_sent &&
                                          (have.beyond || !there || metres_between(*there, *b.camera_sent) > look_near);
                for (const auto& [key, look] : want.looks) {
                    if (out_of_range) {
                        if (count) ++out.looks_far;
                        continue;
                    }
                    if (count) ++out.looks;
                    const auto mine = have.looks.find(key);
                    if (mine != have.looks.end() && mine->second.body == look.body) continue;
                    char text[120];
                    std::snprintf(text, sizeof text, "the look 0x%04X of car %u%s", static_cast<unsigned>(key[0]), static_cast<unsigned>(key[1]),
                                  mine == have.looks.end() ? " never came" : " differs from the server's");
                    offs.push_back({.bot = i, .train = train, .key = key, .kind = 2, .serial = mine == have.looks.end() ? 0 : mine->second.serial, .what = text});
                }
            }
        }
        return offs;
    };
    const auto first = world(1);
    if (!first) return out;
    const auto before = compare(*first, false);
    const double wait_until = seconds_now() + 2.0;
    while (seconds_now() < wait_until) {
        step();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const auto second = world(2);
    if (!second) return out;
    out.done = true;
    out.trains = second->size();
    for (const auto& off : compare(*second, true)) {
        // Off both times, the bot's own the same: lost, not on its way.
        if (std::none_of(before.begin(), before.end(), [&](const Off& o) { return o.same(off); })) continue;
        (off.kind == 0 ? out.trains_missing : off.kind == 1 ? out.places_lost : out.looks_lost) += 1;
        if (out.problems.size() < 12) out.problems.push_back(bots_[off.bot]->nick + ": train " + std::to_string(off.train) + ": " + off.what);
    }
    return out;
}

void BotSwarm::stop() {
    for (auto& bot : bots_) bot->connection.close();
}

} // namespace openrts::net
