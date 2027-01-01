// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/net/wire.hpp>
#include <openrts/server/transport.hpp>

// The server's packet dump (2026-12-12, the user runs the community's server:
// to take apart what went wrong in a game, coupling first): every package in
// and out, as it was, with its time and connection, in the capture format of
// tools/mp-capture (mp_dump.py reads it):
//
//   "MPDUMP1\0", then per frame: f64 time (s since the dump began), u8 kind,
//   u32 connection, u32 n, n bytes (u16 id, u32 length counting these 6
//   bytes, the body; the RTS login reply has no length field).
//
// Kinds: 0 client -> server (TCP or UDP), 1 server -> client by TCP, 4 server
// -> client by UDP, 6 a note (id 0, the body UTF-8: the dump's start, a
// connection opened or closed and why), 7 a protocol v2 message client ->
// server and 8 server -> client (n bytes: its varint type, its fields; the
// legacy envelopes are written as the packages they carry, kinds 0 and 1).
// What goes out several packages at once is written one frame per package.
//
// Not kept: the bodies of the logins coming in (0x4600, 0x4500, v2's hello:
// a dispatcher's password), of the voice (0x45DE) and of the chat (0x45DF,
// RTS's messages 0x4611; the journal keeps no chat text either): their id
// and length only (the length field says how long the body was; n is 6).
// The rest stays: nicks, addresses, trains, names and notes. It is for its
// server's owner and those he hands it to, not to be published. At its size
// limit (4 GiB by default) it goes on in a new file, <first>_2.mpdump, _3 and
// so on, and keeps the newest few of its own (4 by default; the oldest of
// this dump's files deleted, never another's); with none to keep it stops
// there (2026-12-20: the event's dump stopped at 4 GiB mid-game).
namespace openrts::server {

class PacketDump {
public:
    // `folder`: where a dump with no file named goes, as
    // <folder>/<YYYY-MM-DD_HH-MM-SS>.mpdump.
    explicit PacketDump(std::filesystem::path folder);
    ~PacketDump();
    PacketDump(const PacketDump&) = delete;
    PacketDump& operator=(const PacketDump&) = delete;

    bool start(std::filesystem::path file, std::string& error);
    [[nodiscard]] const std::filesystem::path& folder() const noexcept { return folder_; }
    // Stops (`why` into the dump as its last note); what it wrote.
    void stop(std::string_view why = {});
    [[nodiscard]] bool active() const;
    [[nodiscard]] std::filesystem::path file() const;
    [[nodiscard]] std::uint64_t bytes() const;
    [[nodiscard]] std::uint64_t frames() const;
    // The size a file goes to.
    void set_limit(std::uint64_t bytes);
    // How many of its files it keeps as it goes on past the limit (0: it
    // stops at the limit).
    void set_keep(unsigned files);
    // Why it stopped by itself (a write error, the limit with nothing to
    // keep) or went on in a new file, once; empty: neither.
    [[nodiscard]] std::string take_stopped();

    void received(ConnectionId connection, std::uint16_t id, const net::Bytes& body);
    void sent(ConnectionId connection, const net::Bytes& bytes, bool datagram = false);
    void note(ConnectionId connection, std::string_view text);
    // A protocol v2 message of its own (`incoming`: from the client).
    void message(ConnectionId connection, std::uint32_t type, const net::Bytes& body, bool incoming);

private:
    // `closing`: the last note, written while it stops.
    void frame(std::uint8_t kind, ConnectionId connection, std::uint16_t id, std::uint32_t length, const std::uint8_t* body,
               std::size_t body_size, bool closing = false);
    void raw(std::uint8_t kind, ConnectionId connection, const std::uint8_t* data, std::size_t size, bool closing = false);
    [[nodiscard]] double seconds() const;
    void stop_locked(std::string_view why);
    // At the limit: a new file, the oldest of its own past `keep_` deleted.
    void next_file_locked();

    mutable std::mutex mutex_;
    std::filesystem::path folder_;
    std::filesystem::path file_;
    std::ofstream out_;
    bool active_ = false;
    std::uint64_t bytes_ = 0;
    std::uint64_t frames_ = 0;
    std::uint64_t limit_ = 4ull << 30;
    unsigned keep_ = 4;
    std::vector<std::filesystem::path> files_; // this dump's, oldest first
    std::filesystem::path first_;              // its first file (the next ones' names)
    unsigned next_number_ = 2;                 // the next one's: <first>_<n>
    std::string stopped_;
    std::int64_t began_ns_ = 0;
};

// A transport that writes what goes out into a dump while it records.
class DumpingTransport final : public Transport {
public:
    DumpingTransport(Transport& inner, PacketDump& dump) : inner_(inner), dump_(dump) {}
    void send(ConnectionId to, net::Bytes bytes) override;
    void close(ConnectionId to) override;
    void send_message(ConnectionId to, std::uint32_t type, net::Bytes body) override;
    void drop(ConnectionId to, net::Bytes last = {}, std::uint32_t type = 0) override;
    void offer_datagrams(ConnectionId to, std::uint64_t token) override { inner_.offer_datagrams(to, token); }
    bool send_datagram(ConnectionId to, const net::Bytes& bytes) override;
    [[nodiscard]] std::uint16_t datagram_port() const override { return inner_.datagram_port(); }

private:
    Transport& inner_;
    PacketDump& dump_;
};

} // namespace openrts::server
