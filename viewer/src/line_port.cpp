// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "line_port.hpp"

#include <algorithm>
#include <chrono>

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
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "ui_text.hpp"

namespace openrts::viewer {

namespace {

#ifdef _WIN32
using Socket = SOCKET;
constexpr Socket no_socket = INVALID_SOCKET;
void close_socket(const Socket s) { closesocket(s); }
[[nodiscard]] bool would_wait() { return WSAGetLastError() == WSAEWOULDBLOCK; }
void do_not_wait(const Socket s) {
    u_long on = 1;
    ioctlsocket(s, FIONBIO, &on);
}
constexpr int send_flags = 0;
struct WinSock {
    bool ok = false;
    WinSock() {
        WSADATA data{};
        ok = WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }
    ~WinSock() {
        if (ok) WSACleanup();
    }
};
#else
using Socket = int;
constexpr Socket no_socket = -1;
void close_socket(const Socket s) { ::close(s); }
[[nodiscard]] bool would_wait() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
void do_not_wait(const Socket s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
#ifdef MSG_NOSIGNAL
constexpr int send_flags = MSG_NOSIGNAL;
#else
constexpr int send_flags = 0;
#endif
struct WinSock {
    bool ok = true;
};
#endif

constexpr std::size_t unsent_most = 1024 * 1024; // a client that takes nothing
constexpr std::size_t read_most = 256 * 1024;    // of one client in one poll
constexpr auto first_word_within = std::chrono::seconds(10);
constexpr std::string_view refusal =
    "HTTP/1.1 403 Forbidden\r\nContent-Type: text/plain\r\nConnection: close\r\n\r\nopenRTS: not for a browser\n";

} // namespace

struct LinePort::Impl {
    WinSock winsock;
    Socket listener = no_socket;
    std::uint16_t port = 0;
    struct Client {
        std::uint32_t id = 0;
        Socket socket = no_socket;
        std::string in, out;
        bool joined = false; // its first line begins as one of ours
        bool gone = false;
        std::chrono::steady_clock::time_point since;
    };
    std::vector<Client> clients;
    std::uint32_t last = 0;

    void flush(Client& c) const {
        std::size_t sent = 0;
        while (sent < c.out.size()) {
            const auto n = ::send(c.socket, c.out.data() + sent, static_cast<int>((std::min)(c.out.size() - sent, std::size_t{64} * 1024)), send_flags);
            if (n <= 0) {
                if (!would_wait()) c.gone = true;
                break;
            }
            sent += static_cast<std::size_t>(n);
        }
        c.out.erase(0, sent);
        if (c.out.size() > unsent_most) c.gone = true;
    }

    void take(Client& c, std::vector<Event>& events) const {
        char buffer[8192];
        std::size_t taken = 0;
        bool ended = false;
        while (taken < read_most) {
            const auto n = ::recv(c.socket, buffer, sizeof buffer, 0);
            if (n > 0) {
                c.in.append(buffer, static_cast<std::size_t>(n));
                taken += static_cast<std::size_t>(n);
                continue;
            }
            if (n == 0 || !would_wait()) ended = true;
            break;
        }
        if (!c.joined) {
            c.in.erase(0, c.in.find_first_not_of(" \t\r\n"));
            if (!c.in.empty() && c.in.front() != '{') {
                (void)::send(c.socket, refusal.data(), static_cast<int>(refusal.size()), send_flags);
                c.gone = true;
                return;
            }
            if (!c.in.empty()) {
                c.joined = true;
                events.push_back({.kind = Event::Kind::joined, .client = c.id});
            }
        }
        std::size_t from = 0;
        for (auto end = c.in.find('\n'); end != std::string::npos; end = c.in.find('\n', from)) {
            auto line = c.in.substr(from, end - from);
            from = end + 1;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.size() > line_most) c.gone = true;
            else if (!line.empty()) events.push_back({.kind = Event::Kind::line, .client = c.id, .line = std::move(line)});
        }
        c.in.erase(0, from);
        if (ended || c.in.size() > line_most) c.gone = true;
    }
};

LinePort::LinePort() : impl_(std::make_unique<Impl>()) {}

LinePort::~LinePort() { stop(); }

bool LinePort::start(const std::uint16_t port, std::string& error) {
    stop();
    const Socket s = impl_->winsock.ok ? ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP) : no_socket;
    if (s == no_socket) {
        error = tr("no network sockets here");
        return false;
    }
#ifdef _WIN32
    // Not two games on one port.
    const BOOL exclusive = TRUE;
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof exclusive);
#else
    const int again = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &again, sizeof again);
#endif
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::bind(s, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0 || ::listen(s, 16) != 0) {
        close_socket(s);
        error = trf("port %d is taken", static_cast<int>(port));
        return false;
    }
#ifdef _WIN32
    int size = sizeof address;
#else
    socklen_t size = sizeof address;
#endif
    getsockname(s, reinterpret_cast<sockaddr*>(&address), &size);
    do_not_wait(s);
    impl_->listener = s;
    impl_->port = ntohs(address.sin_port);
    return true;
}

void LinePort::stop() {
    for (const auto& c : impl_->clients) close_socket(c.socket);
    impl_->clients.clear();
    if (impl_->listener != no_socket) close_socket(impl_->listener);
    impl_->listener = no_socket;
    impl_->port = 0;
}

bool LinePort::running() const noexcept { return impl_->listener != no_socket; }

std::uint16_t LinePort::port() const noexcept { return impl_->port; }

void LinePort::poll(std::vector<Event>& out) {
    out.clear();
    if (!running()) return;
    const auto now = std::chrono::steady_clock::now();
    for (;;) {
        const Socket s = ::accept(impl_->listener, nullptr, nullptr);
        if (s == no_socket) break;
        if (impl_->clients.size() >= clients_most) {
            close_socket(s);
            continue;
        }
        do_not_wait(s);
        const int at_once = 1; // short lines, wanted now
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&at_once), sizeof at_once);
        impl_->clients.push_back({.id = ++impl_->last, .socket = s, .since = now});
    }
    for (auto& c : impl_->clients) {
        if (!c.gone) impl_->take(c, out);
        if (!c.gone && !c.out.empty()) impl_->flush(c);
        if (!c.joined && now - c.since > first_word_within) c.gone = true;
    }
    std::erase_if(impl_->clients, [&](const Impl::Client& c) {
        if (!c.gone) return false;
        if (c.joined) out.push_back({.kind = Event::Kind::left, .client = c.id});
#ifdef _WIN32
        shutdown(c.socket, SD_SEND);
#else
        shutdown(c.socket, SHUT_WR);
#endif
        close_socket(c.socket);
        return true;
    });
}

void LinePort::send(const std::uint32_t client, const std::string_view text) {
    for (auto& c : impl_->clients) {
        if (c.id != client || c.gone) continue;
        c.out += text;
        impl_->flush(c);
        return;
    }
}

} // namespace openrts::viewer
