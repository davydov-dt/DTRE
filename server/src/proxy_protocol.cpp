// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/server/proxy_protocol.hpp>

#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cstring>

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
#endif

namespace openrts::server {

using ui::tr;
using ui::trf;

namespace {

// Version 2's first 12 bytes.
constexpr std::uint8_t v2_signature[12] = {0x0D, 0x0A, 0x0D, 0x0A, 0x00, 0x0D, 0x0A, 0x51, 0x55, 0x49, 0x54, 0x0A};
constexpr std::string_view v1_start = "PROXY ";

bool loopback_v4(const std::uint8_t* a) { return a[0] == 127; }
bool loopback_v6(const std::uint8_t* a) {
    static constexpr std::uint8_t one[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    if (std::memcmp(a, one, 16) == 0) return true;
    // IPv4-mapped: ::ffff:127.x.x.x
    static constexpr std::uint8_t mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
    return std::memcmp(a, mapped, 12) == 0 && a[12] == 127;
}

std::string text_of(const int family, const void* address, const unsigned port) {
    char host[INET6_ADDRSTRLEN]{};
    if (!inet_ntop(family, const_cast<void*>(address), host, sizeof host)) return {};
    return std::string(host) + ":" + std::to_string(port);
}

// A decimal port as v1 writes it: 1 to 5 digits, no sign, at most 65535.
bool read_port(const std::string_view text, unsigned& port) {
    if (text.empty() || text.size() > 5) return false;
    unsigned value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') return false;
        value = value * 10 + static_cast<unsigned>(c - '0');
    }
    if (value > 65535) return false;
    port = value;
    return true;
}

ProxyHeader invalid(std::string why) {
    ProxyHeader h;
    h.status = ProxyHeader::Status::invalid;
    h.error = std::move(why);
    return h;
}

ProxyHeader parse_v1(const net::ByteView data) {
    // "PROXY TCP4 <source> <destination> <source port> <destination port>\r\n",
    // TCP6 alike, or "PROXY UNKNOWN<anything>\r\n"; one space between.
    const auto end = std::find(data.begin(), data.end(), static_cast<std::uint8_t>('\n'));
    if (end == data.end()) {
        if (data.size() >= proxy_v1_longest) return invalid(tr("a PROXY header line longer than 107 bytes"));
        return {};
    }
    const auto size = static_cast<std::size_t>(end - data.begin()) + 1;
    if (size > proxy_v1_longest) return invalid(tr("a PROXY header line longer than 107 bytes"));
    if (size < 2 || data[size - 2] != '\r') return invalid(tr("a PROXY header line not ended by CR LF"));
    const std::string_view line(reinterpret_cast<const char*>(data.data()), size - 2);
    ProxyHeader h;
    h.version = 1;
    h.size = size;
    std::vector<std::string_view> words;
    for (std::size_t at = 0; at <= line.size();) {
        const auto space = line.find(' ', at);
        words.push_back(line.substr(at, space == std::string_view::npos ? std::string_view::npos : space - at));
        if (space == std::string_view::npos) break;
        at = space + 1;
    }
    if (words.size() >= 2 && words[1] == "UNKNOWN") {
        h.status = ProxyHeader::Status::ok;
        h.local = true;
        return h;
    }
    if (words.size() != 6 || words[0] != "PROXY") return invalid(tr("a PROXY header line that does not read"));
    const bool four = words[1] == "TCP4";
    if (!four && words[1] != "TCP6") return invalid(tr("a PROXY header line that does not read"));
    unsigned source_port = 0, destination_port = 0;
    if (!read_port(words[4], source_port) || !read_port(words[5], destination_port)) return invalid(tr("a PROXY header line that does not read"));
    std::uint8_t source[16]{}, destination[16]{};
    const std::string from(words[2]), to(words[3]);
    if (inet_pton(four ? AF_INET : AF_INET6, from.c_str(), source) != 1 || inet_pton(four ? AF_INET : AF_INET6, to.c_str(), destination) != 1)
        return invalid(tr("a PROXY header line that does not read"));
    h.status = ProxyHeader::Status::ok;
    h.address = text_of(four ? AF_INET : AF_INET6, source, source_port);
    h.loopback = four ? loopback_v4(source) : loopback_v6(source);
    return h;
}

ProxyHeader parse_v2(const net::ByteView data) {
    if (data.size() < 16) return {};
    const std::uint8_t version = data[12] >> 4, command = data[12] & 0x0F;
    if (version != 2) return invalid(trf("a PROXY header of version %u", static_cast<unsigned>(version)));
    if (command > 1) return invalid(trf("a PROXY header's command %u", static_cast<unsigned>(command)));
    const std::size_t length = (static_cast<std::size_t>(data[14]) << 8) | data[15];
    if (length > proxy_v2_body_longest) return invalid(trf("a PROXY header of %zu bytes", length + 16));
    if (data.size() < 16 + length) return {};
    ProxyHeader h;
    h.version = 2;
    h.size = 16 + length;
    h.status = ProxyHeader::Status::ok;
    const std::uint8_t family = data[13] >> 4;
    const auto* body = data.data() + 16;
    // LOCAL: the proxy's own (a health check); the address block, if any, is not the client's.
    if (command == 0) {
        h.local = true;
        return h;
    }
    if (family == 1) { // IPv4: source, destination, their ports
        if (length < 12) return invalid(tr("a PROXY header too short for its addresses"));
        const unsigned port = (static_cast<unsigned>(body[8]) << 8) | body[9];
        h.address = text_of(AF_INET, body, port);
        h.loopback = loopback_v4(body);
        return h;
    }
    if (family == 2) { // IPv6
        if (length < 36) return invalid(tr("a PROXY header too short for its addresses"));
        const unsigned port = (static_cast<unsigned>(body[32]) << 8) | body[33];
        h.address = text_of(AF_INET6, body, port);
        h.loopback = loopback_v6(body);
        return h;
    }
    // Unspecified, a Unix socket or a family yet unknown: no address of the client's.
    h.local = true;
    return h;
}

} // namespace

ProxyHeader parse_proxy_header(const net::ByteView data) {
    if (data.empty()) return {};
    // Which one it starts as, as far as it has come.
    const auto starts = [&](const std::uint8_t* sig, const std::size_t size) {
        const auto n = (std::min)(size, data.size());
        return std::memcmp(data.data(), sig, n) == 0;
    };
    if (starts(reinterpret_cast<const std::uint8_t*>(v1_start.data()), v1_start.size())) {
        if (data.size() < v1_start.size()) return {};
        return parse_v1(data);
    }
    if (starts(v2_signature, sizeof v2_signature)) {
        if (data.size() < sizeof v2_signature) return {};
        return parse_v2(data);
    }
    return invalid(tr("no PROXY header"));
}

bool ProxyTrust::read_address(const std::string_view text, Address& out) {
    const std::string s(text);
    std::uint8_t four[4]{};
    if (inet_pton(AF_INET, s.c_str(), four) == 1) {
        out = {};
        out[10] = out[11] = 0xFF;
        std::memcpy(out.data() + 12, four, 4);
        return true;
    }
    std::uint8_t six[16]{};
    if (inet_pton(AF_INET6, s.c_str(), six) == 1) {
        std::memcpy(out.data(), six, 16);
        return true;
    }
    return false;
}

bool ProxyTrust::set(const std::string_view list, std::string& error) {
    std::vector<Address> trusted;
    std::string text;
    std::size_t at = 0;
    while (at < list.size()) {
        const auto end = list.find_first_of(", ;", at);
        const auto word = list.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at);
        at = end == std::string_view::npos ? list.size() : end + 1;
        if (word.empty()) continue;
        Address a{};
        if (!read_address(word, a)) {
            error = trf("\"%s\" is no IPv4 or IPv6 address", std::string(word).c_str());
            return false;
        }
        trusted.push_back(a);
        text += (text.empty() ? "" : ", ") + std::string(word);
    }
    trusted_ = std::move(trusted);
    text_ = std::move(text);
    return true;
}

bool ProxyTrust::trusts(const Address& peer) const {
    return std::find(trusted_.begin(), trusted_.end(), peer) != trusted_.end();
}

} // namespace openrts::server
