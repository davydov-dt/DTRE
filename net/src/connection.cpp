// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/net/connection.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <utility>

#include <openrts/core/core.hpp>
#include <openrts/net/datagram.hpp>
#include <openrts/net/packages.hpp>
#include <openrts/net/play.hpp>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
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
#else
using Socket = int;
constexpr Socket no_socket = -1;
bool network_ready() { return true; }
void close_socket(const Socket s) { ::close(s); }
#endif

Socket as_socket(const std::uintptr_t value) { return static_cast<Socket>(value); }

// Waits until the socket can be read, up to `timeout_ms`; -1 waits for ever.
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

// Reads exactly `size` bytes; false on a closed socket, an error or (with a
// timeout) when nothing comes in time.
bool read_exact(const Socket s, std::uint8_t* out, std::size_t size, const int timeout_ms = -1) {
    while (size > 0) {
        if (timeout_ms >= 0 && !wait_readable(s, timeout_ms)) return false;
        const auto chunk = static_cast<int>(std::min<std::size_t>(size, 1 << 20));
        const auto got = ::recv(s, reinterpret_cast<char*>(out), chunk, 0);
        if (got <= 0) return false;
        out += got;
        size -= static_cast<std::size_t>(got);
    }
    return true;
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

std::uint16_t le16(const std::uint8_t* p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }

std::uint32_t le32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

// A reply string: u16 n, then n units and a zero unit.
bool read_reply_text(const Socket s, std::u16string& text, const int timeout_ms) {
    std::uint8_t head[2];
    if (!read_exact(s, head, 2, timeout_ms)) return false;
    const auto count = le16(head);
    std::vector<std::uint8_t> units(2u * count + 2u);
    if (!read_exact(s, units.data(), units.size(), timeout_ms)) return false;
    text.resize(count);
    for (std::size_t i = 0; i < count; ++i) text[i] = static_cast<char16_t>(le16(units.data() + 2 * i));
    return true;
}

// The largest package the client takes from a server (the startup snapshot,
// rts1.exe: 0x1388000).
constexpr std::uint32_t largest_package = 0x1388000;

long long steady_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::uint64_t steady_us() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

// Protocol v2's keep-alive: a ping every 2 s. A server from which nothing
// came for the silence limit is taken for gone (the connection shut): 45 s,
// or the server's own from its welcome when longer (15 s before 2026-12-20,
// when a few seconds of loss and TCP's backoff dropped players). Nothing by
// TCP for 15 s while the server's datagrams still come: TCP is stuck in its
// retries (the event of 2026-12-19 saw 119 s of it), a new connection is
// quicker.
constexpr long long ping_period_ms = 2000;
constexpr long long default_silence_ms = 45000;
constexpr long long tcp_stall_ms = 15000;
// The server's clock (revision 3) from the start: the first ping at once,
// then a few a quarter of a second apart before the 2 s.
constexpr std::uint64_t quick_pings = 5;
constexpr long long quick_ping_ms = 250;

} // namespace

std::optional<ServerAddress> parse_address(const std::string& address) {
    if (address.empty()) return std::nullopt;
    ServerAddress out;
    const auto colon = address.rfind(':');
    // A bare IPv6 address has several colons and no port.
    if (colon != std::string::npos && address.find(':') == colon) {
        out.host = address.substr(0, colon);
        const auto port = address.substr(colon + 1);
        if (port.empty() || port.size() > 5 || port.find_first_not_of("0123456789") != std::string::npos) return std::nullopt;
        const auto value = std::stoul(port);
        if (value == 0 || value > 65535) return std::nullopt;
        out.port = static_cast<std::uint16_t>(value);
    } else {
        out.host = address;
    }
    if (out.host.empty()) return std::nullopt;
    return out;
}

RtsConnection::RtsConnection() : socket_(static_cast<std::uintptr_t>(no_socket)), udp_(static_cast<std::uintptr_t>(no_socket)) {}

RtsConnection::~RtsConnection() { close(); }

namespace {

// A user-hosted room's way through the relay: JOIN <room> <ticket> and the
// relay's OK line before the game protocol starts.
bool relay_handshake(const Socket s, const std::string_view room, const std::string_view ticket, const int timeout_ms, std::string& error) {
    if (room.empty()) return true;
    const std::string line = "JOIN " + std::string(room) + " " + std::string(ticket) + "\n";
    if (!write_all(s, reinterpret_cast<const std::uint8_t*>(line.data()), line.size())) {
        error = "the relay closed the connection";
        return false;
    }
    std::string reply;
    for (std::size_t i = 0; i < 128; ++i) {
        std::uint8_t c = 0;
        if (!read_exact(s, &c, 1, timeout_ms)) {
            error = "the relay did not answer";
            return false;
        }
        if (c == '\n') break;
        if (c != '\r') reply.push_back(static_cast<char>(c));
    }
    if (reply == "OK") return true;
    error = "the relay refused the room: " + (reply.empty() ? std::string("no answer") : reply);
    return false;
}

// Resolves and connects (TCP_NODELAY on); no_socket and `error` when not.
Socket open_tcp(const ServerAddress& where, const std::string& address, std::string& error) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* found = nullptr;
    const auto port = std::to_string(where.port);
    if (getaddrinfo(where.host.c_str(), port.c_str(), &hints, &found) != 0 || !found) {
        error = "cannot resolve " + where.host;
        return no_socket;
    }
    Socket s = no_socket;
    for (auto* a = found; a; a = a->ai_next) {
        s = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s == no_socket) continue;
        if (::connect(s, a->ai_addr, static_cast<int>(a->ai_addrlen)) == 0) break;
        close_socket(s);
        s = no_socket;
    }
    freeaddrinfo(found);
    if (s == no_socket) {
        error = "cannot connect to " + address;
        return no_socket;
    }
    int on = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof on);
    return s;
}

// A v2 refusal as RTS's code for it, so the messages for those stay one.
std::uint16_t refusal_code(const v2::RefuseReason reason) {
    switch (reason) {
    case v2::RefuseReason::nick_busy: return id(Package::nick_busy);
    case v2::RefuseReason::not_admitted:
    case v2::RefuseReason::full:
    case v2::RefuseReason::consoles_off:
    case v2::RefuseReason::not_a_dispatcher: return id(Package::not_admitted);
    case v2::RefuseReason::wrong_password: return id(Package::wrong_password);
    case v2::RefuseReason::revision: return id(Package::bad_version);
    case v2::RefuseReason::not_a_hello: return id(Package::not_a_login);
    default: return id(Package::drop_bad);
    }
}

} // namespace

LoginResult RtsConnection::connect(const std::string& address, const std::u16string_view nick, const int timeout_ms, const bool console,
                                   const std::u16string_view password, const Protocol protocol, const std::string_view relay_room,
                                   const std::string_view relay_ticket) {
    LoginResult result;
    close();
    if (!network_ready()) {
        result.error = "the network is not available";
        return result;
    }
    const auto where = parse_address(address);
    if (!where) {
        result.error = "bad server address " + address;
        return result;
    }
    if (nick.empty() || nick.size() > 15) {
        result.error = "a nickname has 1 to 15 characters";
        return result;
    }
    host_ = where->host;
    console_ = console;
    voice_ = {};
    frames_ = v2::FrameReader(v2::default_largest_frame);
    messages_.clear();
    bye_.reset();
    clock_ = {};
    world_.reset();
    round_trip_us_ = -1;
    v2_ = false;
    revision_ = 0;
    drop_ = Drop::none;
    silence_limit_ms_ = default_silence_ms;

    // Protocol v2 first: the preamble alone, the server's answer, then the
    // hello and its welcome or refusal. The preamble goes by itself so that
    // a server of RTS's protocol alone reads one package and answers "not a
    // login" (0x4704) before anything else arrives: with the hello behind
    // it, it read the hello as a broken package and dropped the connection,
    // the answer often lost. Only that answer leads to RTS's login: no
    // answer at all is tried once more on a new connection, then said as
    // such (2026-12-20: taken for an RTS server before, the login of RTS's
    // protocol then refused by the v2 server as "another version").
    if (protocol != Protocol::rts) {
        Socket s = no_socket;
        std::uint8_t head[2]{};
        bool answered = false;
        for (int attempt = 0; attempt < 2 && !answered; ++attempt) {
            if (s != no_socket) close_socket(s);
            s = open_tcp(*where, address, result.error);
            if (s == no_socket) return result;
            if (!relay_handshake(s, relay_room, relay_ticket, timeout_ms, result.error)) {
                close_socket(s);
                return result;
            }
            answered = write_all(s, v2::preamble.data(), v2::preamble.size()) && read_exact(s, head, 2, timeout_ms);
        }
        const bool rts_only = answered && head[0] == v2::legacy_refusal[0] && head[1] == v2::legacy_refusal[1];
        if (!answered) {
            close_socket(s);
            result.error = "no reply to the login";
            result.no_answer = true;
            return result;
        }
        if (rts_only) {
            close_socket(s);
            if (protocol == Protocol::v2) {
                result.error = "the server speaks only RTS's protocol (an openRTS server older than v0.72.0, or set to protocol 1)";
                result.refused = id(Package::bad_version);
                return result;
            }
            // Down to RTS's login below, on a new connection.
        } else {
            std::uint8_t rest[12]{};
            if (head[0] != v2::preamble[0] || head[1] != v2::preamble[1] || !read_exact(s, rest, sizeof rest, timeout_ms) ||
                !std::equal(v2::preamble.begin() + 2, v2::preamble.end(), rest)) {
                close_socket(s);
                result.error = "the server answered something that is not a protocol it speaks";
                return result;
            }
            result.protocol = 2;
            const v2::Hello hello{.newest = newest_revision_,
                                  .program = program_.empty() ? "openRTS " + core::version_text() : program_,
                                  .nick = to_utf8(nick),
                                  .role = console ? v2::Role::console : v2::Role::player,
                                  .password = to_utf8(password)};
            const auto hello_frame = v2::frame_of(v2::MessageType::hello, hello);
            if (!write_all(s, hello_frame.data(), hello_frame.size())) {
                close_socket(s);
                result.error = "the server closed the connection";
                return result;
            }
            std::vector<std::uint8_t> buffer(64u << 10);
            for (;;) {
                if (auto frame = frames_.next()) {
                    using v2::MessageType;
                    if (frame->type == static_cast<std::uint32_t>(MessageType::welcome)) {
                        const auto welcome = v2::decode_welcome(frame->body);
                        if (!welcome) {
                            close_socket(s);
                            result.error = "the welcome does not read";
                            return result;
                        }
                        LoginReply reply;
                        reply.version = static_cast<std::uint16_t>(welcome->revision);
                        reply.description = from_utf8(welcome->description);
                        reply.season = welcome->season;
                        reply.weather = welcome->weather;
                        reply.route = from_utf8(welcome->route);
                        reply.counts = welcome->counts;
                        result.reply = std::move(reply);
                        revision_ = welcome->revision;
                        server_program_ = welcome->program;
                        if (welcome->silence_ms > default_silence_ms) silence_limit_ms_ = welcome->silence_ms;
                        v2_ = true;
                        start_threads(static_cast<std::uintptr_t>(s));
                        return result;
                    }
                    if (frame->type == static_cast<std::uint32_t>(MessageType::refuse)) {
                        close_socket(s);
                        result.refusal = v2::decode_refuse(frame->body).value_or(v2::Refuse{});
                        result.refused = refusal_code(result.refusal->reason);
                        result.error = "the server refused the login" + (result.refusal->text.empty() ? std::string() : ": " + result.refusal->text);
                        return result;
                    }
                    continue; // nothing else comes before the welcome
                }
                if (!frames_.error().empty()) {
                    close_socket(s);
                    result.error = "the server's frames do not read: " + frames_.error();
                    return result;
                }
                if (!wait_readable(s, timeout_ms)) {
                    close_socket(s);
                    result.error = "no reply to the login";
                    return result;
                }
                const auto got = ::recv(s, reinterpret_cast<char*>(buffer.data()), static_cast<int>(buffer.size()), 0);
                if (got <= 0) {
                    close_socket(s);
                    result.error = "the server closed the connection";
                    return result;
                }
                frames_.feed(ByteView(buffer.data(), static_cast<std::size_t>(got)));
            }
        }
    }

    Socket s = open_tcp(*where, address, result.error);
    if (s == no_socket) return result;
    if (!relay_handshake(s, relay_room, relay_ticket, timeout_ms, result.error)) {
        close_socket(s);
        return result;
    }

    // The login: 0x4600 (a console 0x4500), length 12 + 2n, version 101, n,
    // the nick and a zero; a console then its password (openRTS's server).
    WireWriter login;
    login.begin(id(console ? Package::console_login : Package::login));
    login.u16(101);
    login.text_u16(nick);
    if (console) login.text_u16(password);
    login.end();
    if (!write_all(s, login.data().data(), login.data().size())) {
        close_socket(s);
        result.error = "the server closed the connection";
        return result;
    }
    // The reply has no length field: 0x4600 and its fields, or a code alone.
    std::uint8_t head[2];
    if (!read_exact(s, head, 2, timeout_ms)) {
        close_socket(s);
        result.error = "no reply to the login";
        return result;
    }
    if (le16(head) != id(Package::login)) {
        close_socket(s);
        result.refused = le16(head);
        result.error = "the server refused the login";
        // RTS's login refused as another version where it was asked for:
        // a server in protocol 2 answers v2's opening with its own.
        if (result.refused == id(Package::bad_version) && protocol == Protocol::rts) {
            const Socket probe = open_tcp(*where, address, result.error);
            std::uint8_t answer[2]{};
            if (probe != no_socket) {
                if (relay_handshake(probe, relay_room, relay_ticket, timeout_ms, result.error))
                    result.rts_on_v2 = write_all(probe, v2::preamble.data(), v2::preamble.size()) && read_exact(probe, answer, 2, timeout_ms) &&
                                       answer[0] == v2::preamble[0] && answer[1] == v2::preamble[1];
                close_socket(probe);
            }
            result.error = result.rts_on_v2 ? "the server speaks openRTS's protocol 2 alone: RTS's login is not taken there"
                                            : "the server refused the login";
        }
        return result;
    }
    LoginReply reply;
    std::uint8_t version[2];
    std::uint8_t flags[2];
    std::uint8_t counts[16];
    if (!read_exact(s, version, 2, timeout_ms) || !read_reply_text(s, reply.description, timeout_ms) ||
        !read_exact(s, flags, 2, timeout_ms) || !read_reply_text(s, reply.route, timeout_ms) ||
        !read_exact(s, counts, 16, timeout_ms)) {
        close_socket(s);
        result.error = "the login reply was cut short";
        return result;
    }
    reply.version = le16(version);
    reply.season = flags[0];
    reply.weather = flags[1];
    for (std::size_t i = 0; i < 4; ++i) reply.counts[i] = le32(counts + 4 * i);
    result.reply = std::move(reply);
    start_threads(static_cast<std::uintptr_t>(s));
    return result;
}

void RtsConnection::start_threads(const std::uintptr_t socket) {
    socket_ = socket;
    {
        std::lock_guard lock(out_mutex_);
        out_.clear();
        out_bytes_ = 0;
        out_stop_ = false;
        out_failed_ = false;
        out_idle_ = true;
        replaced_ = expired_ = written_ = 0;
    }
    tcp_heard_ms_ = steady_ms();
    pong_heard_ms_ = steady_ms();
    player_names_.clear();
    ping_at_ms_ = steady_ms() - ping_period_ms; // the first at once
    ping_sequence_ = 0;
    writer_ = std::thread([this] { write_loop(); });
    connected_ = true;
    reader_ = std::thread([this] { v2_ ? read_loop_v2() : read_loop(); });
}

void RtsConnection::read_loop_v2() {
    const auto s = as_socket(socket_);
    std::vector<std::uint8_t> buffer(64u << 10);
    const auto take = [&] {
        while (auto frame = frames_.next()) {
            tcp_heard_ms_ = steady_ms();
            using v2::MessageType;
            switch (static_cast<MessageType>(frame->type)) {
            case MessageType::legacy: {
                const auto legacy = v2::decode_legacy(frame->body);
                if (!legacy) return false;
                // Another player's place with his name: the name kept for
                // the places that come without it (PlayerAt).
                if (legacy->id == id(Package::player_pos) && legacy->body.size() > 4 + v2::player_at_bytes) {
                    std::uint32_t user = 0;
                    std::memcpy(&user, legacy->body.data(), 4);
                    const auto name = legacy->body.subspan(4 + v2::player_at_bytes);
                    player_names_[user].assign(name.begin(), name.end());
                }
                std::lock_guard lock(queue_mutex_);
                queue_.push_back({legacy->id, Bytes(legacy->body.begin(), legacy->body.end())});
                break;
            }
            case MessageType::junctions: {
                // The switches told again, several in one (revision 5):
                // handed on as the package each stands for.
                const auto told = v2::decode_junctions(frame->body);
                if (!told) break;
                std::lock_guard lock(queue_mutex_);
                for (const auto& j : told->junctions) {
                    WireWriter w;
                    w.u32(j.index);
                    w.u32(j.branch);
                    w.u8(j.lock);
                    queue_.push_back({id(Package::junction), w.take()});
                }
                break;
            }
            case MessageType::player_at: {
                // Another player's place without his name (revision 5):
                // handed on as the package it stands for, the name as his
                // last whole one had it.
                const auto at = v2::decode_player_at(frame->body);
                if (!at) break;
                const auto name = player_names_.find(at->user);
                if (name == player_names_.end()) break;
                WireWriter w;
                w.u32(at->user);
                w.bytes(ByteView(at->place.data(), at->place.size()));
                w.bytes(name->second);
                std::lock_guard lock(queue_mutex_);
                queue_.push_back({id(Package::player_pos), w.take()});
                break;
            }
            case MessageType::ping:
                if (const auto ping = v2::decode_ping(frame->body)) {
                    const v2::Pong pong{.sequence = ping->sequence, .sent_us = ping->sent_us, .answered_us = steady_us()};
                    enqueue(0, 0, v2::frame_of(MessageType::pong, pong));
                }
                break;
            case MessageType::pong:
                if (const auto pong = v2::decode_pong(frame->body)) {
                    pong_heard_ms_ = steady_ms();
                    const auto back = steady_us();
                    if (pong->sequence == ping_sequence_) round_trip_us_ = static_cast<long long>(back - pong->sent_us);
                    // Every pong a sample of the server's clock (an older
                    // one too: it says as much).
                    if (pong->answered_us != 0) {
                        std::lock_guard lock(queue_mutex_);
                        (void)clock_.sample(pong->sent_us, pong->answered_us, back);
                    }
                }
                break;
            case MessageType::world: {
                // The world as one message: its parts handed on as if they
                // had come one by one (the packages, the structures, the
                // looks), so the game takes it as before.
                const auto world = v2::decode_world(frame->body);
                if (!world) return false;
                std::lock_guard lock(queue_mutex_);
                for (const auto& p : world->packages) queue_.push_back({p.id, Bytes(p.body.begin(), p.body.end())});
                for (const auto& st : world->structures)
                    messages_.push_back({static_cast<std::uint32_t>(MessageType::train_structure), v2::encode(st)});
                for (const auto& l : world->looks) queue_.push_back({l.id, Bytes(l.body.begin(), l.body.end())});
                world_ = WorldTaken{.bytes = frame->body.size(),
                                    .packages = world->packages.size(),
                                    .structures = world->structures.size(),
                                    .looks = world->looks.size(),
                                    .server_us = world->server_us};
                break;
            }
            case MessageType::bye: {
                std::lock_guard lock(queue_mutex_);
                bye_ = v2::decode_bye(frame->body).value_or(v2::Bye{});
                break;
            }
            case MessageType::train_sound: {
                // A train's sound values in one (revision 4): handed on as
                // the package a car they stand for, as an older server sends.
                const auto sound = v2::decode_train_sound(frame->body);
                if (!sound) break;
                std::lock_guard lock(queue_mutex_);
                for (const auto& c : sound->cars) {
                    const SoundValues values{.train = sound->train, .car = c.car, .slot = c.slot, .vars = c.vars, .travelled = c.travelled,
                                             .volume = c.volume};
                    queue_.push_back({id(Package::sound_values), encode_sound_values(values)});
                }
                break;
            }
            default: {
                std::lock_guard lock(queue_mutex_);
                messages_.push_back(std::move(*frame));
                break;
            }
            }
        }
        return frames_.error().empty();
    };
    // The server given up (the silence, TCP stuck while UDP comes): the
    // socket shut, the writer's send() let go, the reader ends below. Here
    // and not in the writer: that one waits in send() on a stuck link.
    long long bytes_heard_ms = steady_ms();
    const auto watch = [&](const long long now) {
        if (drop_ != Drop::none) return;
        Drop drop = Drop::none;
        if (now - bytes_heard_ms > silence_limit_ms_) drop = Drop::silence;
        // A console waits its TCP out: its voice alone goes by UDP, and the
        // АРМ does not log in again by itself.
        else if (!console_ && now - bytes_heard_ms > tcp_stall_ms && datagrams_live()) drop = Drop::tcp_stalled;
        if (drop == Drop::none) return;
        drop_ = drop;
#ifdef _WIN32
        shutdown(s, SD_BOTH);
#else
        shutdown(s, SHUT_RDWR);
#endif
    };
    // Frames read with the welcome.
    if (take()) {
        for (;;) {
            if (!wait_readable(s, 500)) {
                watch(steady_ms());
                if (drop_ != Drop::none) break;
                continue;
            }
            const auto got = ::recv(s, reinterpret_cast<char*>(buffer.data()), static_cast<int>(buffer.size()), 0);
            if (got <= 0) break;
            // Bytes, not whole frames: a world of megabytes on a slow link
            // is no silence.
            bytes_heard_ms = steady_ms();
            frames_.feed(ByteView(buffer.data(), static_cast<std::size_t>(got)));
            if (!take()) break;
        }
    }
    connected_ = false;
    std::lock_guard lock(queue_mutex_);
    queue_.push_back({id(Package::server_down), {}});
}

void RtsConnection::read_loop() {
    const auto s = as_socket(socket_);
    for (;;) {
        std::uint8_t head[6];
        if (!read_exact(s, head, 6)) break;
        const auto package = le16(head);
        const auto length = le32(head + 2);
        if (length < 6 || length > largest_package) break;
        ReceivedPackage received{package, Bytes(length - 6)};
        if (!received.body.empty() && !read_exact(s, received.body.data(), received.body.size())) break;
        std::lock_guard lock(queue_mutex_);
        queue_.push_back(std::move(received));
    }
    connected_ = false;
    std::lock_guard lock(queue_mutex_);
    queue_.push_back({id(Package::server_down), {}});
}

namespace {

// Queued and not written (the link stalls): past this, the packages a newer
// one would supersede go first, oldest first; those without a key stay.
constexpr std::size_t send_queue_cap = 4u << 20;
// One write takes queued packages up to this size together (each was its
// own send() before: thousands of tiny segments a second with TCP_NODELAY).
constexpr std::size_t send_batch = 64u << 10;

} // namespace

bool RtsConnection::send(const std::uint16_t package, const ByteView body, const std::uint64_t replace, const v2::Stamp stamp) {
    if (!connected_) return false;
    Bytes bytes;
    if (v2_) {
        bytes = v2::frame_of(v2::MessageType::legacy, v2::Legacy{.id = package, .body = body, .stamp = stamp});
    } else {
        WireWriter w;
        w.frame(package, body);
        bytes = w.take();
    }
    return queue_out(package, replace, std::move(bytes));
}

// Queued for the writer: in the place of a queued one of the same id and
// key (`replace`, 0 none: the newer value alone goes, where the older
// waited); the expired dropped; past the cap the replaceable ones first.
bool RtsConnection::queue_out(const std::uint32_t kind, const std::uint64_t replace, Bytes bytes) {
    {
        std::lock_guard lock(out_mutex_);
        if (out_stop_ || out_failed_) return false;
        const auto now = steady_ms();
        if (replace != 0) {
            for (auto& queued : out_) {
                if (queued.id == kind && queued.replace == replace) {
                    out_bytes_ = out_bytes_ - queued.bytes.size() + bytes.size();
                    queued.bytes = std::move(bytes);
                    ++replaced_;
                    return true;
                }
            }
        }
        long long expires = 0;
        for (const auto& [package, ms] : expiry_) {
            if (package == kind && ms > 0) expires = now + ms;
        }
        // The expired go now and then (a stalled link: the writer waits).
        if (out_.size() > 16) {
            for (auto it = out_.begin(); it != out_.end();) {
                if (it->expires_ms != 0 && it->expires_ms < now) {
                    out_bytes_ -= it->bytes.size();
                    it = out_.erase(it);
                    ++expired_;
                } else {
                    ++it;
                }
            }
        }
        out_bytes_ += bytes.size();
        out_.push_back({kind, replace, std::move(bytes), expires});
        out_idle_ = false;
        for (auto it = out_.begin(); out_bytes_ > send_queue_cap && it != out_.end();) {
            if (it->replace != 0 && std::next(it) != out_.end()) {
                out_bytes_ -= it->bytes.size();
                it = out_.erase(it);
            } else {
                ++it;
            }
        }
    }
    out_wake_.notify_one();
    return true;
}

void RtsConnection::enqueue(const std::uint16_t package, const std::uint64_t replace, Bytes bytes) {
    {
        std::lock_guard lock(out_mutex_);
        if (out_stop_ || out_failed_) return;
        out_bytes_ += bytes.size();
        out_.push_back({package, replace, std::move(bytes)});
        out_idle_ = false;
    }
    out_wake_.notify_one();
}

bool RtsConnection::send_message(const v2::MessageType type, const ByteView body, const std::uint64_t replace) {
    if (!connected_ || !v2_) return false;
    // A message's kind apart from the packages' ids (those are 16 bits).
    return queue_out(0x10000u | static_cast<std::uint32_t>(type), replace, v2::make_frame(static_cast<std::uint32_t>(type), body));
}

void RtsConnection::set_expiry(const std::uint16_t package, const int ms) {
    std::lock_guard lock(out_mutex_);
    std::erase_if(expiry_, [&](const auto& e) { return e.first == package; });
    if (ms > 0) expiry_.emplace_back(package, ms);
}

RtsConnection::QueueStats RtsConnection::queue_stats() const {
    std::lock_guard lock(out_mutex_);
    return {.bytes = out_bytes_, .packages = out_.size(), .replaced = replaced_, .expired = expired_, .written = written_};
}

std::vector<v2::Message> RtsConnection::messages() {
    std::lock_guard lock(queue_mutex_);
    return std::exchange(messages_, {});
}

std::optional<v2::Bye> RtsConnection::bye() const {
    std::lock_guard lock(queue_mutex_);
    return bye_;
}

v2::ClockReading RtsConnection::server_clock() const {
    std::lock_guard lock(queue_mutex_);
    return clock_.reading();
}

std::optional<RtsConnection::WorldTaken> RtsConnection::world_taken() const {
    std::lock_guard lock(queue_mutex_);
    return world_;
}

std::size_t RtsConnection::queued_bytes() const {
    std::lock_guard lock(out_mutex_);
    return out_bytes_;
}

void RtsConnection::write_loop() {
    const auto s = as_socket(socket_);
    std::vector<std::uint8_t> batch;
    std::unique_lock lock(out_mutex_);
    for (;;) {
        // In v2 it wakes at least every half second for the pings and the
        // server's silence.
        if (v2_) {
            const auto period = ping_sequence_ < quick_pings ? quick_ping_ms : ping_period_ms;
            const auto until_ping = std::clamp(ping_at_ms_ + period - steady_ms(), 1LL, 500LL);
            out_wake_.wait_for(lock, std::chrono::milliseconds(until_ping), [&] { return !out_.empty() || out_stop_; });
            const auto now = steady_ms();
            if (!out_stop_ && now - ping_at_ms_ >= period) {
                ping_at_ms_ = now;
                const v2::Ping ping{.sequence = ++ping_sequence_, .sent_us = steady_us()};
                auto bytes = v2::frame_of(v2::MessageType::ping, ping);
                out_bytes_ += bytes.size();
                out_.push_back({0, 0, std::move(bytes)});
            }
            if (out_.empty()) {
                if (out_stop_) break;
                continue;
            }
        } else {
            out_wake_.wait(lock, [&] { return !out_.empty() || out_stop_; });
        }
        if (out_.empty()) break; // closing, all written
        batch.clear();
        const auto now = steady_ms();
        while (!out_.empty() && (batch.empty() || batch.size() + out_.front().bytes.size() <= send_batch)) {
            auto& front = out_.front();
            if (front.expires_ms != 0 && front.expires_ms < now) {
                ++expired_;
            } else {
                batch.insert(batch.end(), front.bytes.begin(), front.bytes.end());
                ++written_;
            }
            out_bytes_ -= front.bytes.size();
            out_.pop_front();
        }
        if (batch.empty()) {
            if (out_.empty()) {
                out_idle_ = true;
                out_drained_.notify_all();
            }
            continue;
        }
        lock.unlock();
        const bool ok = write_all(s, batch.data(), batch.size());
        lock.lock();
        if (!ok) {
            out_failed_ = true;
            out_.clear();
            out_bytes_ = 0;
            break;
        }
        if (out_.empty()) {
            out_idle_ = true;
            out_drained_.notify_all();
        }
    }
    out_idle_ = true;
    out_drained_.notify_all();
}

std::vector<ReceivedPackage> RtsConnection::receive() {
    std::lock_guard lock(queue_mutex_);
    return std::exchange(queue_, {});
}

bool RtsConnection::open_datagrams(const std::uint64_t token, const std::uint16_t port) {
    close_datagrams();
    if (!connected_ || host_.empty() || token == 0) return false;
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_protocol = IPPROTO_UDP;
    addrinfo* found = nullptr;
    if (getaddrinfo(host_.c_str(), std::to_string(port).c_str(), &hints, &found) != 0 || !found) return false;
    Socket s = no_socket;
    for (auto* a = found; a; a = a->ai_next) {
        s = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s == no_socket) continue;
        // Connected: only the server's datagrams come in, send() goes to it.
        if (::connect(s, a->ai_addr, static_cast<int>(a->ai_addrlen)) == 0) break;
        close_socket(s);
        s = no_socket;
    }
    freeaddrinfo(found);
    if (s == no_socket) return false;
    udp_ = static_cast<std::uintptr_t>(s);
    token_ = token;
    heard_ms_ = -1000000;
    udp_running_ = true;
    udp_reader_ = std::thread([this] { datagram_loop(); });
    return true;
}

void RtsConnection::datagram_loop() {
    const auto s = as_socket(udp_);
    long long hello_at = 0;
    bool told = false; // the last hello: whether the server's datagrams come
    const auto hello = [&](const bool hears) {
        const auto datagram = make_hello(token_, hears);
        ::send(s, reinterpret_cast<const char*>(datagram.data()), static_cast<int>(datagram.size()), 0);
        told = hears;
        hello_at = steady_ms() + datagram_hello_ms;
    };
    std::vector<std::uint8_t> buffer(2048);
    while (udp_running_) {
        // At once when they come no longer: the server is back on TCP the sooner.
        if (const bool hears = datagrams_live(); steady_ms() >= hello_at || hears != told) hello(hears);
        if (!wait_readable(s, 100)) continue;
        const auto got = ::recv(s, reinterpret_cast<char*>(buffer.data()), static_cast<int>(buffer.size()), 0);
        // An ICMP "unreachable" shows as an error on Windows: keep waiting.
        if (got <= 0) continue;
        const auto datagram = read_datagram(ByteView(buffer.data(), static_cast<std::size_t>(got)));
        if (!datagram || datagram->token != token_) continue;
        // The first one: the server hears of it before anything of ours that
        // goes by UDP from here on.
        if (!told) hello(true);
        heard_ms_ = steady_ms();
        if (datagram->kind != DatagramKind::package) continue;
        const auto frame = datagram->payload;
        if (frame.size() < 6) continue;
        const auto length = le32(frame.data() + 2);
        if (length != frame.size()) continue;
        ReceivedPackage received{le16(frame.data()), Bytes(frame.begin() + 6, frame.end())};
        std::lock_guard lock(queue_mutex_);
        queue_.push_back(std::move(received));
    }
}

bool RtsConnection::datagrams_live() const noexcept {
    return udp_running_ && steady_ms() - heard_ms_ < static_cast<long long>(datagram_silence * 1000.0);
}

bool RtsConnection::send_datagram(const std::uint16_t package, const ByteView body) {
    if (!datagrams_live()) return false;
    WireWriter w;
    w.frame(package, body);
    const auto datagram = make_datagram(DatagramKind::package, token_, w.data());
    if (datagram.size() > datagram_largest) return false;
    return ::send(as_socket(udp_), reinterpret_cast<const char*>(datagram.data()), static_cast<int>(datagram.size()), 0) ==
           static_cast<int>(datagram.size());
}

void RtsConnection::send_voice(VoiceFrame frame) {
    const auto package = id(Package::openrts_voice);
    voice_.send(std::move(frame), revision() >= v2::voice_repeats_revision, [&](const Bytes& body) { return send_datagram(package, body); },
                [&](const Bytes& body) { (void)send(package, body); });
}

void RtsConnection::close_datagrams() {
    udp_running_ = false;
    if (udp_reader_.joinable()) udp_reader_.join();
    if (as_socket(udp_) != no_socket) close_socket(as_socket(udp_));
    udp_ = static_cast<std::uintptr_t>(no_socket);
}

void RtsConnection::close() {
    close_datagrams();
    // Protocol v2: a goodbye before the end, so the server's journal says
    // the player left rather than the link broke.
    if (v2_ && connected_) enqueue(0, 0, v2::frame_of(v2::MessageType::bye, v2::Bye{.reason = v2::ByeReason::other, .text = "closed"}));
    // What is queued goes out first (an orderly close), a second at most:
    // on a dead link the writer waits in send() till the shutdown below.
    {
        std::unique_lock lock(out_mutex_);
        out_stop_ = true;
        out_wake_.notify_all();
        if (writer_.joinable()) out_drained_.wait_for(lock, std::chrono::seconds(1), [&] { return out_idle_ || out_failed_; });
    }
    const auto s = as_socket(socket_);
    if (s != no_socket) {
#ifdef _WIN32
        shutdown(s, SD_BOTH);
#else
        shutdown(s, SHUT_RDWR);
#endif
    }
    if (writer_.joinable()) writer_.join();
    if (reader_.joinable()) reader_.join();
    if (s != no_socket) close_socket(s);
    socket_ = static_cast<std::uintptr_t>(no_socket);
    connected_ = false;
}

} // namespace openrts::net
