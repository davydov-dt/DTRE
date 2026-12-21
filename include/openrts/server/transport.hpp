#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <openrts/net/wire.hpp>

// How the openRTS server's bytes reach its users (docs/server.md): a TCP
// listener, or a test's recorder. Raw bytes: the RTS login reply and the
// error codes have no length field (docs/reverse/multiplayer.md, "Login").
// A connection in protocol v2 (docs/net.md, "Protocol v2") takes the same
// RTS-format packages, carried in legacy envelopes, and messages of its own.
namespace openrts::server {

using ConnectionId = std::uint32_t;

class Transport {
public:
    virtual ~Transport() = default;
    virtual void send(ConnectionId to, net::Bytes bytes) = 0;
    // Closes once what was queued for it has gone out.
    virtual void close(ConnectionId to) = 0;
    // A protocol v2 message (net/v2/messages.hpp) to a connection that
    // speaks it; to one in RTS's protocol nothing.
    virtual void send_message(ConnectionId, std::uint32_t, net::Bytes) {}
    // openRTS's positions by UDP (net/datagram.hpp, experimental): the
    // token a connection's player says hello with (0: no more); a package
    // by UDP while that player says hello (false: send it by TCP); the UDP
    // port (0: none).
    virtual void offer_datagrams(ConnectionId, std::uint64_t) {}
    virtual bool send_datagram(ConnectionId, const net::Bytes&) { return false; }
    [[nodiscard]] virtual std::uint16_t datagram_port() const { return 0; }
};

// What came in, for the game's thread; `note`: the transport's word on a
// connection for the server's journal (its queue grows).
struct NetEvent {
    // message: a protocol v2 message of its own (not a legacy envelope:
    // those come as packages).
    enum class Kind : std::uint8_t { connected, package, closed, note, message };
    Kind kind = Kind::package;
    ConnectionId connection{};
    std::uint16_t id{};
    std::uint32_t type{}; // message: its type (net::v2::MessageType)
    net::Bytes body;
    // package: a per-car package's stamp from its v2 envelope (none: 0).
    std::uint32_t stamp_train{};
    std::uint64_t stamp_version{};
    // When it came off the socket: the server's steady clock, µs (the one
    // its pongs answer by: protocol v2's one clock, net/v2/clock.hpp).
    std::uint64_t at_us{};
    std::string address; // connected: "a.b.c.d:port"
    std::string why;     // closed: why (the other side, an error, a package over the limit); note: the note
};

// What went through the server's sockets, for its journal's status line.
struct TcpStats {
    std::uint64_t bytes_in{}, bytes_out{}; // since the start, TCP and UDP
    std::uint64_t packages_in{};
    std::size_t connections{};
    std::size_t waiting{};       // packages queued to be sent, all connections
    std::size_t waiting_bytes{};
    std::size_t most_waiting_bytes{}; // the longest queue's
    ConnectionId most_waiting{};
};

// RTS's limits on what a user sends (rts_server.exe `0x4436C8`): a login of
// at most 64 bytes, then packages of at most 0x3C00 bytes; a longer one ends
// the connection.
inline constexpr std::uint32_t login_limit = 64;
// openRTS's dispatcher console logs in (0x4500) with its password after the
// nick: longer than a player's 64 bytes.
inline constexpr std::uint32_t console_login_limit = 256;
inline constexpr std::uint32_t package_limit = 0x3C00;
// A protocol v2 client's largest frame: RTS's limit is not the format's
// (counts without protocol caps), a bound against a broken client is.
inline constexpr std::size_t client_frame_limit = 4u << 20;

// The server's TCP side (WinSock 2 / BSD sockets): a thread accepts, a thread
// per connection reads whole packages, a thread per connection sends. In
// protocol 2 a connection opening with the v2 preamble is answered with it
// and read as v2 frames from then on (its pings answered at once); one
// opening with an RTS login stays in RTS's protocol (the game refuses it).
// In protocol 1 every connection is RTS's.
class TcpServer final : public Transport {
public:
    TcpServer();
    ~TcpServer() override;
    TcpServer(const TcpServer&) = delete;
    TcpServer& operator=(const TcpServer&) = delete;

    // Listens on every interface, or on 127.0.0.1 alone (`local`: tests,
    // no firewall prompt); port 0 picks a free one.
    bool listen(std::uint16_t port, std::string& error, bool local = false);
    // 1 (RTS's protocol, as before) or 2 (openRTS's protocol v2); before
    // listen().
    void set_protocol(int protocol) noexcept;
    [[nodiscard]] int protocol() const noexcept;
    [[nodiscard]] std::uint16_t port() const noexcept;
    // What came in since the last call, in order.
    [[nodiscard]] std::vector<NetEvent> take_events();
    void send(ConnectionId to, net::Bytes bytes) override;
    void close(ConnectionId to) override;
    void send_message(ConnectionId to, std::uint32_t type, net::Bytes body) override;
    void offer_datagrams(ConnectionId to, std::uint64_t token) override;
    bool send_datagram(ConnectionId to, const net::Bytes& bytes) override;
    [[nodiscard]] std::uint16_t datagram_port() const override;
    [[nodiscard]] TcpStats stats() const;
    // Closes everything and waits for the threads.
    void stop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::server
