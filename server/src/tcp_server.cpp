// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/server/transport.hpp>

#include <openrts/core/crash_report.hpp>
#include <openrts/net/datagram.hpp>
#include <openrts/net/v2/messages.hpp>
#include <openrts/server/proxy_protocol.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <iterator>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>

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
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace openrts::server {

// The errors in the interface language (ui/src/text_console.cpp).
using ui::tr;
using ui::trf;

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
int socket_error() { return WSAGetLastError(); }
#else
using Socket = int;
constexpr Socket no_socket = -1;
bool network_ready() { return true; }
void close_socket(const Socket s) { ::close(s); }
void shut(const Socket s) { shutdown(s, SHUT_RDWR); }
int socket_error() { return errno; }
#endif

bool readable_within(Socket s, int timeout_ms);
bool writable_within(Socket s, int timeout_ms);

// Waits till there is something to read, false once the server has cut the
// connection (`cut`, a dropped one whose link does not move: on Windows
// shutdown() does not wake a recv waiting for a peer that reads nothing).
bool wait_to_read(const Socket s, const std::atomic<bool>* cut) {
    if (!cut) return true;
    while (!readable_within(s, 250)) {
        if (*cut) return false;
    }
    return !*cut;
}

// False at the end, `why` saying which (the journal: why a player left).
bool read_exact(const Socket s, std::uint8_t* out, std::size_t size, std::string& why, const std::atomic<bool>* cut = nullptr) {
    while (size > 0) {
        if (!wait_to_read(s, cut)) {
            why = tr("closed by the server");
            return false;
        }
        const auto got = ::recv(s, reinterpret_cast<char*>(out), static_cast<int>(std::min<std::size_t>(size, 1 << 16)), 0);
        if (got == 0) {
            why = tr("the other side closed the connection");
            return false;
        }
        if (got < 0) {
            why = trf("receive error %d", socket_error());
            return false;
        }
        out += got;
        size -= static_cast<std::size_t>(got);
    }
    return true;
}

// With `cut`: in pieces of 16 KB, each once the socket takes more, so a
// sender whose peer reads nothing waits here, not in send(), and ends once
// the server cuts the connection.
bool write_all(const Socket s, const std::uint8_t* data, std::size_t size, std::string& why, const std::atomic<bool>* cut = nullptr) {
    while (size > 0) {
        if (cut) {
            while (!writable_within(s, 250)) {
                if (*cut) break;
            }
            if (*cut) {
                why = tr("closed by the server");
                return false;
            }
        }
        const std::size_t piece = cut ? std::size_t{16} << 10 : std::size_t{1} << 20;
        const auto sent = ::send(s, reinterpret_cast<const char*>(data), static_cast<int>(std::min<std::size_t>(size, piece)), 0);
        if (sent <= 0) {
            why = trf("send error %d", socket_error());
            return false;
        }
        data += sent;
        size -= static_cast<std::size_t>(sent);
    }
    return true;
}

bool readable_within(const Socket s, const int timeout_ms) {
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

bool writable_within(const Socket s, const int timeout_ms) {
#ifdef _WIN32
    WSAPOLLFD fd{};
    fd.fd = s;
    fd.events = POLLWRNORM;
    return WSAPoll(&fd, 1, timeout_ms) > 0;
#else
    pollfd fd{};
    fd.fd = s;
    fd.events = POLLOUT;
    return poll(&fd, 1, timeout_ms) > 0;
#endif
}

double steady_seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::uint64_t steady_microseconds() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

std::string address_text(const sockaddr_storage& address) {
    char host[INET6_ADDRSTRLEN]{};
    std::uint16_t port = 0;
    if (address.ss_family == AF_INET) {
        const auto& a = reinterpret_cast<const sockaddr_in&>(address);
        inet_ntop(AF_INET, &a.sin_addr, host, sizeof host);
        port = ntohs(a.sin_port);
    } else if (address.ss_family == AF_INET6) {
        const auto& a = reinterpret_cast<const sockaddr_in6&>(address);
        inet_ntop(AF_INET6, &a.sin6_addr, host, sizeof host);
        port = ntohs(a.sin6_port);
    }
    return std::string(host) + ":" + std::to_string(port);
}

// A peer's address as ProxyTrust has addresses (IPv4 as IPv4-mapped IPv6).
ProxyTrust::Address peer_address(const sockaddr_storage& address) {
    ProxyTrust::Address out{};
    if (address.ss_family == AF_INET) {
        const auto& a = reinterpret_cast<const sockaddr_in&>(address);
        out[10] = out[11] = 0xFF;
        std::memcpy(out.data() + 12, &a.sin_addr, 4);
    } else if (address.ss_family == AF_INET6) {
        const auto& a = reinterpret_cast<const sockaddr_in6&>(address);
        std::memcpy(out.data(), &a.sin6_addr, 16);
    }
    return out;
}

// The PROXY header of a connection from a trusted proxy
// (proxy_protocol.hpp), read to its last byte and not one byte further (the
// client's own bytes follow it). False: none, a broken one, or the link
// gone (`why`).
bool read_proxy_header(const Socket s, const std::atomic<bool>* cut, ProxyHeader& header, std::string& why) {
    // Within 10 s of the connection (a proxy sends it at once): one held
    // open and silent from a trusted address does not keep its thread.
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    const auto read = [&](std::uint8_t* out, const std::size_t size) {
        for (;;) {
            if (cut && *cut) {
                why = tr("closed by the server");
                return false;
            }
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now()).count();
            if (left <= 0) {
                why = tr("no PROXY header within 10 s");
                return false;
            }
            if (readable_within(s, static_cast<int>(std::min<long long>(left, 250)))) break;
        }
        return read_exact(s, out, size, why, cut);
    };
    net::Bytes data(6);
    if (!read(data.data(), data.size())) return false;
    header = parse_proxy_header(data);
    if (header.status == ProxyHeader::Status::invalid) {
        why = header.error;
        return false;
    }
    if (data[0] == 'P') {
        // Version 1: one line, a byte at a time to its end.
        while (header.status == ProxyHeader::Status::incomplete) {
            std::uint8_t c = 0;
            if (!read(&c, 1)) return false;
            data.push_back(c);
            header = parse_proxy_header(data);
        }
    } else {
        // Version 2: 16 bytes, then as many as they say.
        data.resize(16);
        if (!read(data.data() + 6, 10)) return false;
        header = parse_proxy_header(data);
        if (header.status == ProxyHeader::Status::incomplete) {
            const std::size_t length = (static_cast<std::size_t>(data[14]) << 8) | data[15];
            data.resize(16 + length);
            if (length > 0 && !read(data.data() + 16, length)) return false;
            header = parse_proxy_header(data);
        }
    }
    if (header.status != ProxyHeader::Status::ok) {
        why = header.status == ProxyHeader::Status::invalid ? header.error : tr("a PROXY header cut short");
        return false;
    }
    return true;
}

// A package a newer one of the same key supersedes while still queued (a
// train's place, its fast motion, a helper's view of its cars; not a cab's,
// which carries its sound triggers):
// on a link slower than the stream (testers 2026-12-01, Radmin: the other
// player's train 100 m behind, put right minutes after it stopped) the
// newest goes, not minutes of old ones. 0: none.
std::uint64_t superseding_key(const net::Bytes& bytes) {
    if (bytes.size() < 6 + 4) return 0;
    const auto id = static_cast<std::uint16_t>(bytes[0] | (bytes[1] << 8));
    const auto u32_at = [&](const std::size_t at) {
        return static_cast<std::uint32_t>(bytes[at] | (bytes[at + 1] << 8) | (bytes[at + 2] << 16) | (static_cast<std::uint32_t>(bytes[at + 3]) << 24));
    };
    const std::uint64_t train = u32_at(6);
    switch (id) {
    case 0x4603: // train_pos
    case 0x45EE: // openrts_train_motion
    case 0x45E5: // openrts_helper_cars
        return (std::uint64_t{id} << 48) | train;
    case 0x463D: // sound_values: a car's (2026-12-20)
        if (bytes.size() < 6 + 8) return 0;
        return (std::uint64_t{id} << 48) | (std::uint64_t{u32_at(10) & 0xFFFF} << 32) | train;
    case 0x460A: // junction: its whole state, told again round and round (40 every 0.25 s; 2026-12-20)
        return (std::uint64_t{id} << 48) | train;
    default:
        return 0;
    }
}

// A v2 message a newer one of the same key supersedes while queued: a
// train's sound values (TrainSound, revision 4), by its train. 0: none.
std::uint64_t superseding_message_key(const std::uint32_t type, const net::Bytes& body) {
    if (type != static_cast<std::uint32_t>(net::v2::MessageType::train_sound)) return 0;
    net::v2::Reader r(body);
    while (r.next()) {
        if (r.field() == 1) return (std::uint64_t{0xFFFF} << 48) | (r.uint() & 0xFFFFFFFFull);
    }
    return 0;
}

// Dropped: the socket is shut this long after at the latest (its last
// message, a bye, has this long to go out on a link that still moves).
constexpr double drop_grace = 2.0;
// TLS's first bytes on the port (https, a scanner): one note in this long.
constexpr double tls_quiet = 600.0;

// One write takes queued packages up to this size together.
constexpr std::size_t send_batch = 64u << 10;

// A queue past these sizes is told to the journal once each (a player's link
// slower than what is sent to him: his queue only grows).
constexpr std::size_t queue_marks[] = {4u << 20, 16u << 20, 64u << 20, 256u << 20};

} // namespace

struct TcpServer::Impl {
    // What waits to be sent: its bytes as they go out, and the key a newer
    // package of the same kind supersedes it by (superseding_key).
    struct Queued {
        net::Bytes bytes;
        std::uint64_t key{};
    };
    struct Connection {
        Socket socket = no_socket;
        std::mutex mutex;
        std::condition_variable wake;
        std::deque<Queued> queue;
        bool v2 = false; // speaks protocol v2 (opened with its preamble)
        std::size_t queued_bytes = 0;
        std::size_t marks_told = 0; // queue_marks passed and told
        bool closing = false; // close once the queue is empty
        bool gone = false;    // the reader saw the end
        std::string why;      // why the sender ended (the reader's end then says it)
        double dropped_at = 0.0; // drop(): when (the socket shut drop_grace after)
        bool shut_done = false;
        std::atomic<bool> cut = false; // shut by the server: the reader ends
        std::string address;  // told to the game with the first bytes
        bool proxied = false; // from a trusted proxy: its PROXY header first (proxy_protocol.hpp)
        // Its traffic (ConnectionTraffic), TCP and UDP.
        std::atomic<std::uint64_t> in_bytes = 0, out_bytes = 0, in_packets = 0, out_packets = 0;
        ~Connection() {
            if (socket != no_socket) close_socket(socket);
        }
    };

    Socket listener = no_socket;
    std::uint16_t bound_port = 0;
    std::atomic<bool> running = false;
    std::thread acceptor;
    std::mutex mutex; // connections, events
    std::map<ConnectionId, std::shared_ptr<Connection>> connections;
    std::vector<NetEvent> events;
    std::atomic<int> live = 0; // connection threads still running
    ConnectionId next_id = 1;
    std::atomic<std::uint64_t> bytes_in = 0, bytes_out = 0, packages_in = 0;
    std::atomic<int> protocol = 1;
    // KindTraffic, by its way, whether a message, and its kind.
    mutable std::mutex kinds_mutex;
    std::unordered_map<std::uint32_t, std::pair<std::uint64_t, std::uint64_t>> kinds;
    void count(const KindTraffic::Way way, const bool message, std::uint32_t kind, const std::size_t bytes) {
        // The types this openRTS does not know are one kind: a client may
        // send any number, and the counts are kept while the server runs.
        if (message && net::v2::message_name(kind).empty()) kind = KindTraffic::other;
        const std::uint32_t key = (static_cast<std::uint32_t>(way) << 28) | (message ? 1u << 27 : 0u) | (kind & 0x07FFFFFFu);
        std::lock_guard lock(kinds_mutex);
        auto& k = kinds[key];
        ++k.first;
        k.second += bytes;
    }
    // A protocol v2 frame's bytes on the wire: its size, its type, its fields.
    [[nodiscard]] static std::size_t frame_bytes(const std::uint32_t type, const std::size_t body) {
        const auto varint = [](std::uint64_t v) {
            std::size_t n = 1;
            for (; v >= 0x80; v >>= 7) ++n;
            return n;
        };
        const auto inner = varint(type) + body;
        return varint(inner) + inner;
    }
    // TLS openings: when one was last told, how many since not told.
    double tls_told_at = -1.0e9;
    unsigned tls_untold = 0;
    // The proxies whose PROXY headers are read (set_proxy_trust; empty:
    // none, as by default); a connection from one without a header that
    // reads: when one was last told, how many since not told.
    ProxyTrust proxy_trust;
    double proxy_told_at = -1.0e9;
    unsigned proxy_untold = 0;

    // The positions by UDP (net/datagram.hpp): one socket on the TCP
    // port's number; each offered connection's token, its player's address
    // as its hello came from, and whether it gets through both ways.
    struct Peer {
        std::uint64_t token{};
        sockaddr_storage address{};
        socklen_t size = 0;
        net::DatagramPath path;
        std::shared_ptr<Connection> connection; // its traffic counted there
    };
    Socket udp = no_socket;
    std::thread udp_reader;
    std::mutex udp_mutex;
    std::map<ConnectionId, Peer> peers;

    void datagram_loop() {
        core::name_this_thread("network: UDP");
        std::vector<std::uint8_t> buffer(2048);
        while (running) {
            if (!readable_within(udp, 100)) continue;
            sockaddr_storage from{};
            socklen_t size = sizeof from;
            const auto got = ::recvfrom(udp, reinterpret_cast<char*>(buffer.data()), static_cast<int>(buffer.size()), 0,
                                        reinterpret_cast<sockaddr*>(&from), &size);
            if (got <= 0) continue;
            bytes_in += static_cast<std::uint64_t>(got);
            const auto datagram = net::read_datagram(net::ByteView(buffer.data(), static_cast<std::size_t>(got)));
            if (!datagram || datagram->token == 0 || datagram->kind == net::DatagramKind::answer) continue;
            ConnectionId connection = 0;
            {
                std::lock_guard lock(udp_mutex);
                for (auto& [id, peer] : peers) {
                    if (peer.token != datagram->token) continue;
                    connection = id;
                    peer.address = from;
                    peer.size = size;
                    peer.path.came(*datagram, steady_seconds());
                    if (peer.connection) {
                        peer.connection->in_bytes.fetch_add(static_cast<std::uint64_t>(got), std::memory_order_relaxed);
                        peer.connection->in_packets.fetch_add(1, std::memory_order_relaxed);
                    }
                    break;
                }
            }
            if (connection == 0) continue;
            if (datagram->kind == net::DatagramKind::hello) {
                const auto answer = net::make_datagram(net::DatagramKind::answer, datagram->token);
                ::sendto(udp, reinterpret_cast<const char*>(answer.data()), static_cast<int>(answer.size()), 0,
                         reinterpret_cast<const sockaddr*>(&from), size);
                continue;
            }
            // A package: only the trains' motion and the voice come this way.
            const auto frame = datagram->payload;
            if (frame.size() < 6) continue;
            const auto package = static_cast<std::uint16_t>(frame[0] | (frame[1] << 8));
            const auto length = static_cast<std::uint32_t>(frame[2]) | (static_cast<std::uint32_t>(frame[3]) << 8) |
                                (static_cast<std::uint32_t>(frame[4]) << 16) | (static_cast<std::uint32_t>(frame[5]) << 24);
            if (length != frame.size() || (package != 0x45EE && package != 0x45DE)) continue;
            NetEvent event{.kind = NetEvent::Kind::package, .connection = connection, .id = package};
            event.body.assign(frame.begin() + 6, frame.end());
            event.datagram = true;
            count(KindTraffic::Way::in_udp, false, package, static_cast<std::size_t>(got));
            push(std::move(event));
        }
    }

    // A connection thread: detached, counted so stop() can wait for it.
    template <class Body>
    void start(Body body) {
        ++live;
        std::thread([this, body = std::move(body)]() mutable {
            body();
            --live;
        }).detach();
    }

    void push(NetEvent event) {
        if (event.at_us == 0) event.at_us = steady_microseconds();
        std::lock_guard lock(mutex);
        events.push_back(std::move(event));
    }

    void reader(const ConnectionId id, const std::shared_ptr<Connection> connection) {
        core::name_this_thread(("network: reading connection " + std::to_string(id)).c_str());
        bool first = true;
        bool told = false; // `connected` pushed
        bool tls = false;
        const auto tell = [&] {
            if (told) return;
            told = true;
            push({.kind = NetEvent::Kind::connected, .connection = id, .address = connection->address});
        };
        std::string why;
        // Behind a trusted proxy its PROXY header comes first: the client's
        // own address from it (a loopback one, the proxy's own computer,
        // is not taken: such a client is no console of this computer).
        // Without one the connection is not let in: from that address
        // anyone could otherwise name any address.
        bool proxy_failed = false;
        if (connection->proxied) {
            ProxyHeader header;
            if (read_proxy_header(connection->socket, &connection->cut, header, why)) {
                if (!header.local && !header.loopback) connection->address = header.address;
            } else {
                proxy_failed = true;
            }
        }
        while (!proxy_failed) {
            std::uint8_t head[6];
            if (!read_exact(connection->socket, head, sizeof head, why, &connection->cut)) break;
            // TLS's record (0x16, version 3.x): https on the port, a scanner;
            // RTS's reading took it for a package 0x0316 of some 30 MB.
            if (first && head[0] == 0x16 && head[1] == 0x03) {
                tls = true;
                break;
            }
            tell();
            const auto package = static_cast<std::uint16_t>(head[0] | (head[1] << 8));
            const auto length = static_cast<std::uint32_t>(head[2]) | (static_cast<std::uint32_t>(head[3]) << 8) |
                                (static_cast<std::uint32_t>(head[4]) << 16) | (static_cast<std::uint32_t>(head[5]) << 24);
            // RTS drops a user whose package is too long or too short (0x47FF).
            const auto limit = !first ? package_limit : package == 0x4500 ? console_login_limit : login_limit;
            if (length < 6 || length > limit) {
                why = trf("package 0x%04X of %u bytes: not between 6 and %u", static_cast<unsigned>(package), static_cast<unsigned>(length),
                          static_cast<unsigned>(limit));
                break;
            }
            NetEvent event{.kind = NetEvent::Kind::package, .connection = id, .id = package};
            event.body.resize(length - 6);
            if (!event.body.empty() && !read_exact(connection->socket, event.body.data(), event.body.size(), why, &connection->cut)) break;
            bytes_in += length;
            connection->in_bytes.fetch_add(length, std::memory_order_relaxed);
            connection->in_packets.fetch_add(1, std::memory_order_relaxed);
            count(KindTraffic::Way::in_tcp, false, package, length);
            // Protocol v2's preamble (net/v2/frames.hpp): answered with the
            // same, then v2 frames both ways. In protocol 1 it goes to the
            // game as any first package that is not a login (0x4704).
            if (first && protocol == 2 && length == net::v2::preamble.size() &&
                std::equal(net::v2::preamble.begin() + 6, net::v2::preamble.end(), event.body.begin())) {
                {
                    std::lock_guard lock(connection->mutex);
                    connection->v2 = true;
                    connection->queue.push_front({net::Bytes(net::v2::preamble.begin(), net::v2::preamble.end()), 0});
                    connection->queued_bytes += net::v2::preamble.size();
                }
                connection->wake.notify_all();
                read_v2(id, connection, why);
                break;
            }
            first = false;
            ++packages_in;
            push(std::move(event));
        }
        {
            std::lock_guard lock(connection->mutex);
            // The sender's end (the server closed it, a send failed) is the
            // reason; the reader only saw the socket shut after it.
            if (!connection->why.empty()) why = connection->why;
            connection->gone = true;
            connection->closing = true;
        }
        connection->wake.notify_all();
        if (proxy_failed) {
            // Not a player either: one note in tls_quiet for them all.
            const double now = steady_seconds();
            std::string note;
            {
                std::lock_guard lock(mutex);
                if (now - proxy_told_at >= tls_quiet) {
                    note = proxy_untold == 0 ? trf("from the proxy %s: %s; closed (more such in 10 min not told)", connection->address.c_str(), why.c_str())
                                             : trf("from the proxy %s: %s; closed (%u such not told before it; more in 10 min not told)",
                                                   connection->address.c_str(), why.c_str(), proxy_untold);
                    proxy_told_at = now;
                    proxy_untold = 0;
                } else {
                    ++proxy_untold;
                }
            }
            if (!note.empty()) push({.kind = NetEvent::Kind::note, .connection = id, .why = std::move(note)});
            return;
        }
        if (tls) {
            // Not a player: neither opened nor closed for the game; one note
            // in tls_quiet for them all.
            const double now = steady_seconds();
            std::string note;
            {
                std::lock_guard lock(mutex);
                if (now - tls_told_at >= tls_quiet) {
                    note = tls_untold == 0
                               ? trf("from %s: looks like https, not openRTS (more such in 10 min not told)", connection->address.c_str())
                               : trf("from %s: looks like https, not openRTS (%u such not told before it; more in 10 min not told)",
                                     connection->address.c_str(), tls_untold);
                    tls_told_at = now;
                    tls_untold = 0;
                } else {
                    ++tls_untold;
                }
            }
            if (!note.empty()) push({.kind = NetEvent::Kind::note, .connection = id, .why = std::move(note)});
            return;
        }
        tell();
        push({.kind = NetEvent::Kind::closed, .connection = id, .why = std::move(why)});
    }

    // Puts bytes on a connection's queue (the reader's answers: a pong).
    static void enqueue(Connection& connection, net::Bytes bytes, const std::uint64_t key = 0) {
        {
            std::lock_guard lock(connection.mutex);
            if (connection.closing) return;
            connection.queued_bytes += bytes.size();
            connection.queue.push_back({std::move(bytes), key});
        }
        connection.wake.notify_all();
    }

    // A protocol v2 connection's reading after the preamble: frames cut
    // from what comes in; a legacy envelope goes to the game as its package,
    // a ping is answered here (the game's step may be slow, the round trip
    // should not seem so), the rest go as messages.
    void read_v2(const ConnectionId id, const std::shared_ptr<Connection>& connection, std::string& why) {
        net::v2::FrameReader frames(client_frame_limit);
        std::vector<std::uint8_t> buffer(64u << 10);
        for (;;) {
            if (!wait_to_read(connection->socket, &connection->cut)) {
                why = tr("closed by the server");
                return;
            }
            const auto got = ::recv(connection->socket, reinterpret_cast<char*>(buffer.data()), static_cast<int>(buffer.size()), 0);
            if (got == 0) {
                why = tr("the other side closed the connection");
                return;
            }
            if (got < 0) {
                why = trf("receive error %d", socket_error());
                return;
            }
            bytes_in += static_cast<std::uint64_t>(got);
            connection->in_bytes.fetch_add(static_cast<std::uint64_t>(got), std::memory_order_relaxed);
            frames.feed(net::ByteView(buffer.data(), static_cast<std::size_t>(got)));
            while (auto frame = frames.next()) {
                ++packages_in;
                connection->in_packets.fetch_add(1, std::memory_order_relaxed);
                using net::v2::MessageType;
                if (frame->type == static_cast<std::uint32_t>(MessageType::legacy)) {
                    const auto legacy = net::v2::decode_legacy(frame->body);
                    if (!legacy) {
                        why = tr("a legacy envelope that does not read");
                        return;
                    }
                    NetEvent event{.kind = NetEvent::Kind::package, .connection = id, .id = legacy->id};
                    event.body.assign(legacy->body.begin(), legacy->body.end());
                    event.stamp_train = legacy->stamp.train;
                    event.stamp_version = legacy->stamp.version;
                    count(KindTraffic::Way::in_tcp, false, legacy->id, frame_bytes(frame->type, frame->body.size()));
                    push(std::move(event));
                    continue;
                }
                count(KindTraffic::Way::in_tcp, true, frame->type, frame_bytes(frame->type, frame->body.size()));
                if (frame->type == static_cast<std::uint32_t>(MessageType::ping)) {
                    if (const auto ping = net::v2::decode_ping(frame->body)) {
                        const net::v2::Pong pong{.sequence = ping->sequence, .sent_us = ping->sent_us, .answered_us = steady_microseconds()};
                        auto answer = net::v2::frame_of(MessageType::pong, pong);
                        count(KindTraffic::Way::out_tcp, true, static_cast<std::uint32_t>(MessageType::pong), answer.size());
                        enqueue(*connection, std::move(answer));
                    }
                    // Handed on too: the game sees the TCP alive by it.
                    push({.kind = NetEvent::Kind::message, .connection = id, .type = frame->type, .body = std::move(frame->body)});
                    continue;
                }
                push({.kind = NetEvent::Kind::message, .connection = id, .type = frame->type, .body = std::move(frame->body)});
            }
            if (!frames.error().empty()) {
                why = frames.error();
                return;
            }
        }
    }

    void sender(const ConnectionId id, const std::shared_ptr<Connection> connection) {
        core::name_this_thread(("network: sending to connection " + std::to_string(id)).c_str());
        std::string why;
        for (;;) {
            net::Bytes next;
            std::uint64_t packets = 0;
            {
                std::unique_lock lock(connection->mutex);
                connection->wake.wait(lock, [&] { return !connection->queue.empty() || connection->closing; });
                if (connection->queue.empty() || connection->gone) {
                    if (!connection->gone) why = tr("closed by the server");
                    break;
                }
                while (!connection->queue.empty() && (next.empty() || next.size() + connection->queue.front().bytes.size() <= send_batch)) {
                    auto& front = connection->queue.front().bytes;
                    connection->queued_bytes -= std::min(connection->queued_bytes, front.size());
                    next.insert(next.end(), front.begin(), front.end());
                    connection->queue.pop_front();
                    ++packets;
                }
            }
            if (!write_all(connection->socket, next.data(), next.size(), why, &connection->cut)) break;
            bytes_out += next.size();
            connection->out_bytes.fetch_add(next.size(), std::memory_order_relaxed);
            connection->out_packets.fetch_add(packets, std::memory_order_relaxed);
        }
        if (!why.empty()) {
            std::lock_guard lock(connection->mutex);
            if (connection->why.empty()) connection->why = why;
        }
        // Ends the reader too (it may be waiting for data).
        shut(connection->socket);
    }

    void accept_loop() {
        core::name_this_thread("network: accepting");
        while (running) {
            sockaddr_storage address{};
            socklen_t size = sizeof address;
            const Socket s = ::accept(listener, reinterpret_cast<sockaddr*>(&address), &size);
            if (s == no_socket) {
                if (!running) break;
                continue;
            }
            int on = 1;
            setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof on);
            auto connection = std::make_shared<Connection>();
            connection->socket = s;
            connection->address = address_text(address);
            connection->proxied = !proxy_trust.empty() && proxy_trust.trusts(peer_address(address));
            std::lock_guard lock(mutex);
            const auto id = next_id++;
            connections[id] = connection;
            start([this, id, connection] { reader(id, connection); });
            start([this, id, connection] { sender(id, connection); });
        }
    }
};

TcpServer::TcpServer() : impl_(std::make_unique<Impl>()) {}

TcpServer::~TcpServer() { stop(); }

bool TcpServer::listen(const std::uint16_t port, std::string& error, const bool local) {
    if (!network_ready()) {
        error = tr("the network could not start");
        return false;
    }
    auto& impl = *impl_;
    // IPv6 with IPv4 mapped where it works, else IPv4 alone.
    Socket s = local ? no_socket : ::socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
    bool six = s != no_socket;
    if (six) {
        int off = 0;
        setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&off), sizeof off);
        sockaddr_in6 address{};
        address.sin6_family = AF_INET6;
        address.sin6_addr = in6addr_any;
        address.sin6_port = htons(port);
        if (::bind(s, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0) {
            close_socket(s);
            six = false;
        }
    }
    if (!six) {
        s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == no_socket) {
            error = tr("no socket");
            return false;
        }
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(local ? INADDR_LOOPBACK : INADDR_ANY);
        address.sin_port = htons(port);
        if (::bind(s, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0) {
            close_socket(s);
            error = trf("port %u is taken", static_cast<unsigned>(port));
            return false;
        }
    }
    if (::listen(s, 16) != 0) {
        close_socket(s);
        error = tr("cannot listen");
        return false;
    }
    sockaddr_storage bound{};
    socklen_t size = sizeof bound;
    getsockname(s, reinterpret_cast<sockaddr*>(&bound), &size);
    impl.bound_port = bound.ss_family == AF_INET6 ? ntohs(reinterpret_cast<const sockaddr_in6&>(bound).sin6_port)
                                                  : ntohs(reinterpret_cast<const sockaddr_in&>(bound).sin_port);
    impl.listener = s;
    impl.running = true;
    impl.acceptor = std::thread([&impl] { impl.accept_loop(); });
    // UDP on the same number (the positions by UDP); without it, TCP alone.
    {
        Socket u = local ? no_socket : ::socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
        bool bound = false;
        if (u != no_socket) {
            int off = 0;
            setsockopt(u, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&off), sizeof off);
            sockaddr_in6 address{};
            address.sin6_family = AF_INET6;
            address.sin6_addr = in6addr_any;
            address.sin6_port = htons(impl.bound_port);
            bound = ::bind(u, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0;
            if (!bound) close_socket(u);
        }
        if (!bound) {
            u = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            if (u != no_socket) {
                sockaddr_in address{};
                address.sin_family = AF_INET;
                address.sin_addr.s_addr = htonl(local ? INADDR_LOOPBACK : INADDR_ANY);
                address.sin_port = htons(impl.bound_port);
                bound = ::bind(u, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0;
                if (!bound) close_socket(u);
            }
        }
        if (bound) {
            impl.udp = u;
            impl.udp_reader = std::thread([&impl] { impl.datagram_loop(); });
        }
    }
    return true;
}

void TcpServer::offer_datagrams(const ConnectionId to, const std::uint64_t token) {
    std::shared_ptr<Impl::Connection> connection;
    if (token != 0) {
        std::lock_guard lock(impl_->mutex);
        if (const auto it = impl_->connections.find(to); it != impl_->connections.end()) connection = it->second;
    }
    std::lock_guard lock(impl_->udp_mutex);
    if (token == 0) {
        impl_->peers.erase(to);
    } else {
        impl_->peers[to] = Impl::Peer{.token = token, .connection = std::move(connection)};
    }
}

bool TcpServer::send_datagram(const ConnectionId to, const net::Bytes& bytes) {
    auto& impl = *impl_;
    if (impl.udp == no_socket) return false;
    std::lock_guard lock(impl.udp_mutex);
    const auto it = impl.peers.find(to);
    if (it == impl.peers.end() || !it->second.path.open(steady_seconds())) return false;
    const auto datagram = net::make_datagram(net::DatagramKind::package, it->second.token, bytes);
    if (datagram.size() > net::datagram_largest) return false;
    const bool sent = ::sendto(impl.udp, reinterpret_cast<const char*>(datagram.data()), static_cast<int>(datagram.size()), 0,
                               reinterpret_cast<const sockaddr*>(&it->second.address), it->second.size) == static_cast<int>(datagram.size());
    if (sent) {
        impl.bytes_out += datagram.size();
        if (bytes.size() >= 2) impl.count(KindTraffic::Way::out_udp, false, static_cast<std::uint16_t>(bytes[0] | (bytes[1] << 8)), datagram.size());
        if (const auto& c = it->second.connection) {
            c->out_bytes.fetch_add(datagram.size(), std::memory_order_relaxed);
            c->out_packets.fetch_add(1, std::memory_order_relaxed);
        }
    }
    return sent;
}

TcpStats TcpServer::stats() const {
    auto& impl = *impl_;
    TcpStats s{.bytes_in = impl.bytes_in.load(), .bytes_out = impl.bytes_out.load(), .packages_in = impl.packages_in.load()};
    std::lock_guard lock(impl.mutex);
    s.connections = impl.connections.size();
    for (const auto& [id, connection] : impl.connections) {
        std::lock_guard connection_lock(connection->mutex);
        s.waiting += connection->queue.size();
        s.waiting_bytes += connection->queued_bytes;
        if (connection->queued_bytes > s.most_waiting_bytes) {
            s.most_waiting_bytes = connection->queued_bytes;
            s.most_waiting = id;
        }
    }
    return s;
}

std::vector<ConnectionTraffic> TcpServer::traffic() const {
    auto& impl = *impl_;
    std::vector<ConnectionTraffic> out;
    std::lock_guard lock(impl.mutex);
    out.reserve(impl.connections.size());
    for (const auto& [id, c] : impl.connections) {
        out.push_back({.connection = id,
                       .bytes_in = c->in_bytes.load(std::memory_order_relaxed),
                       .bytes_out = c->out_bytes.load(std::memory_order_relaxed),
                       .packets_in = c->in_packets.load(std::memory_order_relaxed),
                       .packets_out = c->out_packets.load(std::memory_order_relaxed)});
    }
    return out;
}

std::vector<KindTraffic> TcpServer::kinds() const {
    auto& impl = *impl_;
    std::vector<KindTraffic> out;
    {
        std::lock_guard lock(impl.kinds_mutex);
        out.reserve(impl.kinds.size());
        for (const auto& [key, k] : impl.kinds) {
            out.push_back({.way = static_cast<KindTraffic::Way>(key >> 28),
                           .message = (key & (1u << 27)) != 0,
                           .kind = key & 0x07FFFFFFu,
                           .count = k.first,
                           .bytes = k.second});
        }
    }
    std::sort(out.begin(), out.end(), [](const KindTraffic& a, const KindTraffic& b) {
        if (a.way != b.way) return a.way < b.way;
        if (a.bytes != b.bytes) return a.bytes > b.bytes;
        if (a.message != b.message) return b.message;
        return a.kind < b.kind;
    });
    return out;
}

void TcpServer::reset_kinds() {
    std::lock_guard lock(impl_->kinds_mutex);
    impl_->kinds.clear();
}

std::uint16_t TcpServer::datagram_port() const {
    return impl_->udp != no_socket ? impl_->bound_port : std::uint16_t{0};
}

std::uint16_t TcpServer::port() const noexcept { return impl_->bound_port; }

std::vector<NetEvent> TcpServer::take_events() {
    std::lock_guard lock(impl_->mutex);
    auto events = std::move(impl_->events);
    impl_->events.clear();
    const double now = steady_seconds();
    // Connections whose reader has ended are no longer needed here.
    for (auto it = impl_->connections.begin(); it != impl_->connections.end();) {
        bool done = false;
        {
            std::lock_guard connection_lock(it->second->mutex);
            // Dropped: its last word may never go (the link stuck), gone all
            // the same once its reader ends.
            done = it->second->gone && (it->second->queue.empty() || it->second->dropped_at > 0.0);
            if (done) {
                it->second->queue.clear();
                it->second->queued_bytes = 0;
            }
            // Dropped and still open: its link does not move (the sender
            // waits in send()); shut, the threads end.
            if (!done && it->second->dropped_at > 0.0 && !it->second->shut_done && now - it->second->dropped_at >= drop_grace) {
                it->second->shut_done = true;
                if (it->second->why.empty()) it->second->why = tr("closed by the server");
                it->second->cut = true;
                shut(it->second->socket);
            }
        }
        if (done) {
            std::lock_guard udp_lock(impl_->udp_mutex);
            impl_->peers.erase(it->first);
        }
        it = done ? impl_->connections.erase(it) : std::next(it);
    }
    return events;
}

void TcpServer::send(const ConnectionId to, net::Bytes bytes) {
    std::shared_ptr<Impl::Connection> connection;
    {
        std::lock_guard lock(impl_->mutex);
        const auto it = impl_->connections.find(to);
        if (it == impl_->connections.end()) return;
        connection = it->second;
    }
    // A v2 connection takes each RTS-format package in a legacy envelope,
    // each queued on its own (its own key); what is not packages (the RTS
    // login reply, a code alone) has no place in v2.
    std::vector<Impl::Queued> items;
    bool v2 = false;
    {
        std::lock_guard lock(connection->mutex);
        if (connection->closing) return;
        v2 = connection->v2;
    }
    if (v2) {
        const auto frames = net::split_frames(bytes);
        if (!frames.error.empty() || frames.frames.empty()) {
            impl_->push({.kind = NetEvent::Kind::note, .connection = to,
                         .why = trf("%zu bytes that are not RTS packages for a protocol 2 connection: not sent", bytes.size())});
            return;
        }
        for (const auto& f : frames.frames) {
            const auto whole = net::ByteView(bytes).subspan(f.offset, f.body.size() + 6);
            const net::Bytes rts(whole.begin(), whole.end());
            items.push_back({net::v2::frame_of(net::v2::MessageType::legacy, net::v2::Legacy{.id = f.id, .body = f.body}), superseding_key(rts)});
            impl_->count(KindTraffic::Way::out_tcp, false, f.id, items.back().bytes.size());
        }
    } else {
        // By its packages; what is none (the RTS login reply, a code
        // alone): by its first two bytes.
        const auto frames = net::split_frames(bytes);
        std::size_t counted = 0;
        for (const auto& f : frames.frames) {
            impl_->count(KindTraffic::Way::out_tcp, false, f.id, f.body.size() + 6);
            counted += f.body.size() + 6;
        }
        if (counted < bytes.size() && bytes.size() - counted >= 2)
            impl_->count(KindTraffic::Way::out_tcp, false, static_cast<std::uint16_t>(bytes[counted] | (bytes[counted + 1] << 8)), bytes.size() - counted);
        const auto key = superseding_key(bytes);
        items.push_back({std::move(bytes), key});
    }
    std::string note;
    {
        std::lock_guard lock(connection->mutex);
        if (connection->closing) return;
        for (auto& item : items) {
            // The older one goes, the newer one is queued in its own turn:
            // put in the older one's place it could come before what was
            // sent between (a world sent whole lost its train's place to
            // before its start).
            if (item.key != 0) {
                for (auto it = connection->queue.begin(); it != connection->queue.end(); ++it) {
                    if (it->key == item.key) {
                        connection->queued_bytes -= std::min(connection->queued_bytes, it->bytes.size());
                        connection->queue.erase(it);
                        break;
                    }
                }
            }
            connection->queued_bytes += item.bytes.size();
            connection->queue.push_back(std::move(item));
        }
        if (connection->marks_told < std::size(queue_marks) && connection->queued_bytes >= queue_marks[connection->marks_told]) {
            ++connection->marks_told;
            note = trf("%.0f MB in %zu packages wait to be sent: the player's link is slower than what goes to him",
                       connection->queued_bytes / 1048576.0, connection->queue.size());
        }
    }
    connection->wake.notify_all();
    if (!note.empty()) impl_->push({.kind = NetEvent::Kind::note, .connection = to, .why = std::move(note)});
}

void TcpServer::send_message(const ConnectionId to, const std::uint32_t type, net::Bytes body) {
    std::shared_ptr<Impl::Connection> connection;
    {
        std::lock_guard lock(impl_->mutex);
        const auto it = impl_->connections.find(to);
        if (it == impl_->connections.end()) return;
        connection = it->second;
    }
    const auto key = superseding_message_key(type, body);
    auto frame = net::v2::make_frame(type, body);
    {
        std::lock_guard lock(connection->mutex);
        if (connection->closing || !connection->v2) return;
        impl_->count(KindTraffic::Way::out_tcp, true, type, frame.size());
        if (key != 0) {
            for (auto it = connection->queue.begin(); it != connection->queue.end(); ++it) {
                if (it->key == key) {
                    connection->queued_bytes -= std::min(connection->queued_bytes, it->bytes.size());
                    connection->queue.erase(it);
                    break;
                }
            }
        }
        connection->queued_bytes += frame.size();
        connection->queue.push_back({std::move(frame), key});
    }
    connection->wake.notify_all();
}

void TcpServer::drop(const ConnectionId to, net::Bytes last, const std::uint32_t type) {
    std::shared_ptr<Impl::Connection> connection;
    {
        std::lock_guard lock(impl_->mutex);
        const auto it = impl_->connections.find(to);
        if (it == impl_->connections.end()) return;
        connection = it->second;
    }
    {
        std::lock_guard lock(connection->mutex);
        if (connection->dropped_at > 0.0) return;
        connection->queue.clear();
        connection->queued_bytes = 0;
        if (!connection->gone) {
            if (type != 0 && connection->v2) {
                auto frame = net::v2::make_frame(type, last);
                connection->queued_bytes = frame.size();
                connection->queue.push_back({std::move(frame), 0});
            } else if (type == 0 && !connection->v2 && !last.empty()) {
                connection->queued_bytes = last.size();
                connection->queue.push_back({std::move(last), 0});
            }
        }
        connection->closing = true;
        connection->dropped_at = steady_seconds();
    }
    connection->wake.notify_all();
}

void TcpServer::set_protocol(const int protocol) noexcept { impl_->protocol = protocol == 2 ? 2 : 1; }

void TcpServer::set_proxy_trust(ProxyTrust trust) {
    impl_->proxy_trust = std::move(trust);
}

int TcpServer::protocol() const noexcept { return impl_->protocol; }

void TcpServer::close(const ConnectionId to) {
    std::shared_ptr<Impl::Connection> connection;
    {
        std::lock_guard lock(impl_->mutex);
        const auto it = impl_->connections.find(to);
        if (it == impl_->connections.end()) return;
        connection = it->second;
    }
    {
        std::lock_guard lock(connection->mutex);
        connection->closing = true;
    }
    connection->wake.notify_all();
}

void TcpServer::stop() {
    auto& impl = *impl_;
    if (impl.running.exchange(false)) {
        close_socket(impl.listener);
        impl.listener = no_socket;
    }
    if (impl.acceptor.joinable()) impl.acceptor.join();
    if (impl.udp_reader.joinable()) impl.udp_reader.join();
    if (impl.udp != no_socket) {
        close_socket(impl.udp);
        impl.udp = no_socket;
    }
    {
        std::lock_guard lock(impl.mutex);
        for (auto& [_, connection] : impl.connections) {
            {
                std::lock_guard connection_lock(connection->mutex);
                connection->closing = true;
                connection->gone = true;
            }
            connection->wake.notify_all();
            shut(connection->socket);
        }
    }
    // The threads end once their sockets are shut (at most a few seconds).
    for (int i = 0; i < 500 && impl.live > 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    std::lock_guard lock(impl.mutex);
    impl.connections.clear();
}

} // namespace openrts::server
