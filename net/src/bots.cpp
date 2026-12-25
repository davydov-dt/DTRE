#include <openrts/net/bots.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <random>
#include <thread>

#include <openrts/net/packages.hpp>
#include <openrts/net/play.hpp>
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
};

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
            b->connection.set_program("openRTS bots");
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
    for (auto& bot : bots_) {
        auto& b = *bot;
        if (b.state == Bot::State::idle || b.state == Bot::State::failed || b.state == Bot::State::gone) continue;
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
                if (b.collecting && p.id == id(Package::snapshot)) {
                    b.state = Bot::State::in_world;
                    b.join_s = seconds_now() - b.asked_time;
                }
            }
            if (!options_.drive) continue;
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
        if (b.state == Bot::State::gone) continue;
        if (options_.drive && b.driving != 0) {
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

void BotSwarm::stop() {
    for (auto& bot : bots_) bot->connection.close();
}

} // namespace openrts::net
