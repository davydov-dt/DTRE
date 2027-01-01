// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/net/wire.hpp>

// The PROXY protocol (versions 1 and 2, as HAProxy defines it): a TCP proxy
// in front of the server (a VPS forwarding the port to it) tells the
// client's own address in a header before the client's first byte. Behind
// such a proxy the server saw every player at the proxy's address
// (2026-12-21: the community server saw everyone as its tunnel's
// 10.97.0.1). Off by default; on, it is read only from the addresses the
// admin names (--proxy-protocol), so nobody else can give an address that
// way, and from those it is required (docs/server.md, "Behind a proxy").
namespace openrts::server {

// A version 1 header is one line of at most this many bytes, its CR LF
// included; a version 2 header 16 bytes and at most this many after them
// (its addresses and the proxy's TLVs, which are skipped).
inline constexpr std::size_t proxy_v1_longest = 107;
inline constexpr std::size_t proxy_v2_body_longest = 1024;

struct ProxyHeader {
    enum class Status : std::uint8_t { incomplete, ok, invalid };
    Status status = Status::incomplete;
    std::uint8_t version{}; // 1 or 2 (ok)
    std::size_t size{};     // its bytes: the client's own start after them (ok)
    // The proxy's own connection (v2 LOCAL, v1 UNKNOWN, a v2 address family
    // without an address, a Unix socket): no client's address in it.
    bool local = false;
    // The client's address as the header gives it ("a.b.c.d:port", as the
    // server writes a socket's), and whether it is a loopback one (the
    // proxy's own computer: never taken for this one, whose consoles need
    // no password).
    std::string address;
    bool loopback = false;
    std::string error; // invalid: why
};

// Reads a header at the start of `data` (as much of it as has come):
// incomplete while it could still become one.
[[nodiscard]] ProxyHeader parse_proxy_header(net::ByteView data);

// The proxies trusted to send the header: IPv4 and IPv6 addresses, each as
// 16 bytes (an IPv4 one as IPv4-mapped IPv6, so a peer on a dual-stack
// socket matches it either way).
class ProxyTrust {
public:
    using Address = std::array<std::uint8_t, 16>;
    // "10.97.0.1" or several by commas or spaces; false with `error` for one
    // that does not read (nothing is set then).
    bool set(std::string_view list, std::string& error);
    [[nodiscard]] bool empty() const noexcept { return trusted_.empty(); }
    [[nodiscard]] bool trusts(const Address& peer) const;
    // The addresses as given, for the journal.
    [[nodiscard]] const std::string& text() const noexcept { return text_; }
    // An address's text as an Address (IPv4 mapped), none when it is none.
    [[nodiscard]] static bool read_address(std::string_view text, Address& out);

private:
    std::vector<Address> trusted_;
    std::string text_;
};

} // namespace openrts::server
