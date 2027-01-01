// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <openrts/net/v2/clock.hpp>
#include <openrts/net/v2/frames.hpp>
#include <openrts/net/v2/messages.hpp>
#include <openrts/net/voice.hpp>
#include <openrts/net/wire.hpp>

// A TCP connection to an RTS server as a player (docs/net.md;
// docs/reverse/multiplayer.md, "Login"): the login and its reply, then
// packages both ways. A thread reads the server and queues whole packages
// for the main loop; when the socket closes it queues a 0x4612 server_down
// of its own, as rts1.exe does (0x4CB390).
//
// openRTS's protocol v2 (docs/net.md, "Protocol v2"): by default the
// connection opens with v2's preamble and hello; a server that speaks only
// RTS's protocol answers "not a login" (0x4704) and the connection logs in
// again the old way. In v2 the packages go both ways in legacy envelopes
// (send() and receive() as before), the pings are answered and sent by the
// connection's threads, and the messages of v2's own come by messages().
// Revision 3 (step 2 of docs/net-protocol-v2.md): the world comes as one
// message (v2::World), handed on as its parts (receive() its packages and
// then its looks, messages() its structures); the pongs give the server's
// clock (v2::ServerClock): a ping at once, a few quick ones, then every 2 s.
namespace openrts::net {

// The server's reply to a login (no length field on the wire).
struct LoginReply {
    std::uint16_t version{};
    std::u16string description; // route title, "Сценарий: …", "Сезон: …"
    std::uint8_t season{};
    std::uint8_t weather{};
    std::u16string route;       // the route id, lower case
    std::array<std::uint32_t, 4> counts{}; // junctions, signals and two more
};

struct LoginResult {
    std::optional<LoginReply> reply;
    std::uint16_t refused{}; // 0x4701..0x47FF when the server refused (a v2 refusal as its RTS code)
    std::string error;       // a connection problem
    int protocol = 1;        // the protocol logged in by (or refused in)
    // A v2 server's refusal as it came: its reason and its words.
    std::optional<v2::Refuse> refusal;
    // The server took the connection and said nothing to the opening, twice
    // (2026-12-20: after a drop the automatic mode took that for a server of
    // RTS's protocol, logged in by it and was refused by the v2 server as
    // "another protocol version"); only its explicit "RTS's protocol alone"
    // answer leads to RTS's login now.
    bool no_answer = false;
    // RTS's login (version 101) refused as another version: a server in
    // protocol 2 (RTS's own takes 101).
    bool rts_on_v2 = false;
    [[nodiscard]] bool ok() const noexcept { return reply.has_value(); }
};

// Which protocol a connection logs in by: v2 and else RTS's (automatic), or
// one of them alone.
enum class Protocol : std::uint8_t { automatic, rts, v2 };

// A package taken from the connection.
struct ReceivedPackage {
    std::uint16_t id{};
    Bytes body;
};

class RtsConnection {
public:
    RtsConnection();
    ~RtsConnection();
    RtsConnection(const RtsConnection&) = delete;
    RtsConnection& operator=(const RtsConnection&) = delete;

    // Connects to "host:port" (port 800 when none is given), logs in with
    // the protocol version 101 and reads the reply; then starts reading.
    // `timeout_ms` bounds the connect and the reply. `console`: as a
    // dispatcher console (0x4500; an openRTS server answers it as a player),
    // with the server's dispatcher password after the nick (openRTS's own:
    // needed from another computer, docs/server.md).
    // `relay_room`/`relay_ticket`: the address is the relay's data port; before
    // the protocol's own login the connection says JOIN <room> <ticket>\n and
    // waits for the relay's OK (user-hosted rooms, relay/README.md).
    LoginResult connect(const std::string& address, std::u16string_view nick, int timeout_ms = 10000, bool console = false,
                        std::u16string_view password = {}, Protocol protocol = Protocol::automatic,
                        std::string_view relay_room = {}, std::string_view relay_ticket = {});
    // Sends one package (any thread): queued for the connection's writer
    // thread, so a slow or dead link never stalls the caller (2026-11-28:
    // a frame waited in send() as the link choked, 80 fps down to 10, then
    // froze till TCP gave up). A package with a `replace` key takes the
    // place of a queued one of the same id and key not yet sent (a newer
    // cab, motion or camera supersedes it); false when not connected.
    // `stamp` (protocol v2 only): a per-car package's train and the
    // structure version its cars were written for (net/v2/messages.hpp).
    bool send(std::uint16_t id, ByteView body, std::uint64_t replace = 0, v2::Stamp stamp = {});
    // Packages of `id` that waited longer than `ms` to be written are
    // dropped instead (2026-12-20: a minute of a train's sound triggers or
    // voice is worth nothing once the link comes back); 0: kept however long.
    void set_expiry(std::uint16_t id, int ms);
    // Bytes and packages queued and not yet written (for the network
    // report); those replaced by a newer one of their key and those
    // dropped as expired since the connection began.
    [[nodiscard]] std::size_t queued_bytes() const;
    struct QueueStats {
        std::size_t bytes{}, packages{};
        std::uint64_t replaced{}, expired{};
        std::uint64_t written{}; // packages and messages written since the connection began
    };
    [[nodiscard]] QueueStats queue_stats() const;
    // The packages the server sent since the last call, in order.
    [[nodiscard]] std::vector<ReceivedPackage> receive();
    [[nodiscard]] bool connected() const noexcept { return connected_; }
    void close();

    // Protocol v2: logged in by it (2) or by RTS's (1); a message of v2's
    // own to the server; those that came (not the legacy envelopes, pings
    // and pongs: the connection takes those itself); the round trip of the
    // last ping answered (ms, -1 none yet); the server's goodbye when it
    // said one before it closed.
    [[nodiscard]] int protocol() const noexcept { return v2_ ? 2 : 1; }
    // The v2 revision the server agreed to (0: RTS's protocol).
    [[nodiscard]] std::uint32_t revision() const noexcept { return v2_ ? revision_.load() : 0; }
    // The server's program as its welcome names it ("openRTS 0.75.1"; empty:
    // RTS's protocol). Set before connect() returns.
    [[nodiscard]] const std::string& server_program() const noexcept { return server_program_; }
    // `replace`: as send()'s, among the messages (a newer train_sound of a
    // train takes a queued one's place).
    bool send_message(v2::MessageType type, ByteView body, std::uint64_t replace = 0);
    // The newest revision the hello offers (tests: an older client), before connect().
    void set_newest_revision(std::uint32_t revision) { newest_revision_ = revision; }
    // Why the connection ended on our side (none: the server closed it, or
    // it is open): the server silent too long, or the TCP silent while UDP
    // still came from it (its pongs stopped coming for tcp_stall_ms with the
    // datagrams alive: TCP stuck in its retries, a new connection is quicker;
    // not a dispatcher's console, which has its voice alone by UDP).
    enum class Drop : std::uint8_t { none, silence, tcp_stalled };
    [[nodiscard]] Drop drop() const noexcept { return drop_; }
    // A server silent this long is given up (ms; 45 s, or the server's own
    // limit from its welcome when longer).
    [[nodiscard]] long long silence_limit_ms() const noexcept { return silence_limit_ms_; }
    void set_silence_limit_ms(long long ms) noexcept { silence_limit_ms_ = ms; }
    // The program's name for v2's hello ("openRTS 0.72.0"), before connect().
    void set_program(std::string program) { program_ = std::move(program); }
    [[nodiscard]] std::vector<v2::Message> messages();
    [[nodiscard]] double round_trip_ms() const noexcept { return round_trip_us_ < 0 ? -1.0 : static_cast<double>(round_trip_us_) / 1000.0; }
    [[nodiscard]] std::optional<v2::Bye> bye() const;
    // The server's clock as the pongs give it (v2::ServerClock; RTS's
    // protocol: never ready). Ours is std::chrono::steady_clock's in µs
    // since its epoch.
    [[nodiscard]] v2::ClockReading server_clock() const;
    // The last world taken as one message (revision 3): its size, how many
    // packages, structures and looks it held, the server's clock at its cut;
    // none before one came.
    struct WorldTaken {
        std::size_t bytes{}, packages{}, structures{}, looks{};
        std::uint64_t server_us{};
    };
    [[nodiscard]] std::optional<WorldTaken> world_taken() const;

    // openRTS's positions by UDP (net/datagram.hpp, experimental): a UDP
    // socket to the server's host on `port`, saying hello with `token` twice
    // a second and whether the server's datagrams come; the packages it
    // brings come with receive()'s.
    bool open_datagrams(std::uint64_t token, std::uint16_t port);
    // One package by UDP while the server answers (false: not open or
    // silent for 3 s: send it by TCP).
    bool send_datagram(std::uint16_t id, ByteView body);
    [[nodiscard]] bool datagrams_live() const noexcept;
    // A frame of our talk (net/voice.hpp; one thread's): by UDP while the
    // server answers there, with the frames before it to a server that takes
    // them (revision 6), else by TCP.
    void send_voice(VoiceFrame frame);

private:
    void read_loop();
    void read_loop_v2();
    void start_threads(std::uintptr_t socket);
    void enqueue(std::uint16_t id, std::uint64_t replace, Bytes bytes);
    bool queue_out(std::uint32_t kind, std::uint64_t replace, Bytes bytes);
    void write_loop();
    void datagram_loop();
    void close_datagrams();
    struct Outgoing {
        std::uint32_t id{};     // the RTS package's; 0x10000 + its type a message of v2's own (0 a ping, a pong, a bye)
        std::uint64_t replace{};
        Bytes bytes; // framed
        long long expires_ms = 0; // dropped unwritten after this (steady ms; 0 never)
    };
    std::vector<std::pair<std::uint16_t, int>> expiry_; // set_expiry, under out_mutex_
    std::uint64_t replaced_ = 0, expired_ = 0, written_ = 0; // under out_mutex_
    mutable std::mutex out_mutex_;
    std::condition_variable out_wake_;
    std::condition_variable out_drained_;
    std::deque<Outgoing> out_;
    std::size_t out_bytes_ = 0;
    bool out_stop_ = false;   // close(): write what is queued, then end
    bool out_failed_ = false; // the socket refused a write
    bool out_idle_ = true;    // nothing queued nor being written
    std::thread writer_;
    VoiceSender voice_;
    std::string host_; // the server's, as connected to
    bool console_ = false; // logged in as a dispatcher's console
    std::uintptr_t udp_;
    std::uint64_t token_{};
    std::atomic<bool> udp_running_ = false;
    std::atomic<long long> heard_ms_ = -1000000; // the server's last datagram (steady clock)
    std::thread udp_reader_;

    std::uintptr_t socket_;
    std::atomic<bool> connected_ = false;
    mutable std::mutex queue_mutex_;
    std::vector<ReceivedPackage> queue_;
    std::thread reader_;

    // Protocol v2: logged in by it; the frames read past the welcome; the
    // messages of its own that came; the pings sent (the next one's time,
    // its number), the last round trip (µs, -1 none) and when the server
    // was last heard from (steady ms); its goodbye.
    std::atomic<bool> v2_ = false;
    std::atomic<std::uint32_t> revision_ = 0;
    v2::FrameReader frames_;
    std::vector<v2::Message> messages_;
    long long ping_at_ms_ = 0;
    std::atomic<std::uint64_t> ping_sequence_ = 0;
    std::atomic<long long> round_trip_us_ = -1;
    std::atomic<long long> tcp_heard_ms_ = 0;
    std::atomic<long long> pong_heard_ms_ = 0; // the last pong (TCP alive both ways)
    std::atomic<long long> silence_limit_ms_ = 45000;
    std::atomic<Drop> drop_ = Drop::none;
    std::uint32_t newest_revision_ = v2::revision;
    std::optional<v2::Bye> bye_;
    std::string program_; // empty: "openRTS <its version>"
    std::string server_program_; // the welcome's (server_program())
    // Revision 3: the server's clock (under queue_mutex_), the last world.
    v2::ServerClock clock_;
    std::optional<WorldTaken> world_;
    // Revision 5: each player's name as his last whole player_pos had it
    // (the bytes after his place), put back into the places that come without it
    // (v2::PlayerAt); the reader's own.
    std::unordered_map<std::uint32_t, Bytes> player_names_;
};

// Splits "host:port"; the port defaults to 800 (RTS's).
struct ServerAddress {
    std::string host;
    std::uint16_t port = 800;
};
[[nodiscard]] std::optional<ServerAddress> parse_address(const std::string& address);

} // namespace openrts::net
