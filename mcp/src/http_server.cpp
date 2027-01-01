// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/mcp/http_server.hpp>

#include <atomic>
#include <cstring>
#include <thread>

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
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace openrts::mcp {

namespace {

#ifdef _WIN32
using Socket = SOCKET;
constexpr Socket no_socket = INVALID_SOCKET;
void close_socket(const Socket s) { closesocket(s); }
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
struct WinSock {
    bool ok = true;
};
#endif

constexpr std::size_t header_limit = 64 * 1024;
constexpr std::size_t body_limit = 16 * 1024 * 1024;

void set_timeouts(const Socket s, const int milliseconds) {
#ifdef _WIN32
    const DWORD value = static_cast<DWORD>(milliseconds);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&value), sizeof value);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&value), sizeof value);
#else
    timeval value{.tv_sec = milliseconds / 1000, .tv_usec = (milliseconds % 1000) * 1000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &value, sizeof value);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &value, sizeof value);
#endif
}

bool send_all(const Socket s, const std::string& bytes) {
    std::size_t sent = 0;
    while (sent < bytes.size()) {
        const auto n = ::send(s, bytes.data() + sent, static_cast<int>(bytes.size() - sent), 0);
        if (n <= 0) return false;
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

[[nodiscard]] std::string trim(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) text.remove_suffix(1);
    return std::string(text);
}

// Reads a message: its first line, headers and body (by Content-Length).
// `first_line` gets the request or status line.
bool read_message(const Socket s, std::string& first_line, std::vector<std::pair<std::string, std::string>>& headers, std::string& body) {
    std::string data;
    std::size_t end = std::string::npos;
    char buffer[8192];
    while ((end = data.find("\r\n\r\n")) == std::string::npos) {
        if (data.size() > header_limit) return false;
        const auto n = ::recv(s, buffer, sizeof buffer, 0);
        if (n <= 0) return false;
        data.append(buffer, static_cast<std::size_t>(n));
    }
    std::size_t length = 0;
    std::size_t at = 0;
    bool first = true;
    while (at < end) {
        const auto line_end = data.find("\r\n", at);
        const auto line = std::string_view(data).substr(at, line_end - at);
        at = line_end + 2;
        if (first) {
            first_line = std::string(line);
            first = false;
            continue;
        }
        const auto colon = line.find(':');
        if (colon == std::string_view::npos) continue;
        auto name = trim(line.substr(0, colon));
        auto value = trim(line.substr(colon + 1));
        std::string folded = name;
        for (auto& c : folded) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (folded == "content-length") length = static_cast<std::size_t>(std::strtoull(value.c_str(), nullptr, 10));
        headers.emplace_back(std::move(name), std::move(value));
    }
    if (length > body_limit) return false;
    body = data.substr(end + 4);
    while (body.size() < length) {
        const auto n = ::recv(s, buffer, sizeof buffer, 0);
        if (n <= 0) return false;
        body.append(buffer, static_cast<std::size_t>(n));
    }
    body.resize(length);
    return true;
}

[[nodiscard]] const char* reason(const int status) {
    switch (status) {
    case 200: return "OK";
    case 202: return "Accepted";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 413: return "Payload Too Large";
    default: return "Internal Server Error";
    }
}

[[nodiscard]] std::string format_response(const HttpResponse& response) {
    std::string out = "HTTP/1.1 " + std::to_string(response.status) + " " + reason(response.status) + "\r\n";
    if (!response.content_type.empty()) out += "Content-Type: " + response.content_type + "\r\n";
    out += "Content-Length: " + std::to_string(response.body.size()) + "\r\n";
    out += "Cache-Control: no-store\r\nConnection: close\r\n";
    for (const auto& [name, value] : response.headers) out += name + ": " + value + "\r\n";
    out += "\r\n";
    out += response.body;
    return out;
}

} // namespace

struct HttpServer::Impl {
    WinSock winsock;
    Socket listener = no_socket;
    std::thread thread;
    std::atomic<bool> running{false};
    std::uint16_t port = 0;
    Handler handler;

    void serve() {
        while (running) {
            sockaddr_in address{};
#ifdef _WIN32
            int size = sizeof address;
#else
            socklen_t size = sizeof address;
#endif
            const Socket s = ::accept(listener, reinterpret_cast<sockaddr*>(&address), &size);
            if (s == no_socket) {
                if (!running) return;
                continue;
            }
            set_timeouts(s, 10000);
            HttpRequest request;
            std::string first_line;
            if (read_message(s, first_line, request.headers, request.body)) {
                const auto space = first_line.find(' ');
                const auto second = first_line.find(' ', space + 1);
                request.method = first_line.substr(0, space);
                request.target = space == std::string::npos ? std::string{} : first_line.substr(space + 1, second - space - 1);
                HttpResponse response;
                try {
                    response = handler(request);
                } catch (const std::exception& e) {
                    response = {.status = 500, .content_type = "text/plain", .body = e.what()};
                }
                send_all(s, format_response(response));
            } else {
                send_all(s, format_response({.status = 400, .content_type = "text/plain", .body = "a request openRTS could not read\n"}));
            }
#ifdef _WIN32
            shutdown(s, SD_SEND);
#else
            shutdown(s, SHUT_WR);
#endif
            close_socket(s);
        }
    }
};

HttpServer::HttpServer() : impl_(std::make_unique<Impl>()) {}

HttpServer::~HttpServer() {
    stop();
}

bool HttpServer::start(const std::uint16_t port, Handler handler, std::string& error) {
    stop();
    if (!impl_->winsock.ok) {
        error = "sockets unavailable";
        return false;
    }
    const Socket s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == no_socket) {
        error = "no socket";
        return false;
    }
#ifdef _WIN32
    // Not two editors on one port.
    const BOOL exclusive = TRUE;
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof exclusive);
#endif
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::bind(s, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0 || ::listen(s, 8) != 0) {
        close_socket(s);
        error = "port " + std::to_string(port) + " is taken";
        return false;
    }
#ifdef _WIN32
    int size = sizeof address;
#else
    socklen_t size = sizeof address;
#endif
    getsockname(s, reinterpret_cast<sockaddr*>(&address), &size);
    impl_->listener = s;
    impl_->port = ntohs(address.sin_port);
    impl_->handler = std::move(handler);
    impl_->running = true;
    impl_->thread = std::thread([this] { impl_->serve(); });
    return true;
}

void HttpServer::stop() {
    if (!impl_->running.exchange(false)) return;
    close_socket(impl_->listener);
    impl_->listener = no_socket;
    if (impl_->thread.joinable()) impl_->thread.join();
}

bool HttpServer::running() const noexcept {
    return impl_->running;
}

std::uint16_t HttpServer::port() const noexcept {
    return impl_->port;
}

bool http_exchange(const std::uint16_t port, const HttpRequest& request, HttpResponse& response, std::string& error) {
    const WinSock winsock;
    if (!winsock.ok) {
        error = "sockets unavailable";
        return false;
    }
    const Socket s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == no_socket) {
        error = "no socket";
        return false;
    }
    set_timeouts(s, 10000);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::connect(s, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0) {
        close_socket(s);
        error = "could not connect";
        return false;
    }
    std::string text = request.method + " " + request.target + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) + "\r\n";
    for (const auto& [name, value] : request.headers) text += name + ": " + value + "\r\n";
    text += "Content-Length: " + std::to_string(request.body.size()) + "\r\n\r\n" + request.body;
    std::string status_line;
    std::vector<std::pair<std::string, std::string>> headers;
    const bool ok = send_all(s, text) && read_message(s, status_line, headers, response.body);
    close_socket(s);
    if (!ok) {
        error = "no answer";
        return false;
    }
    const auto space = status_line.find(' ');
    response.status = space == std::string::npos ? 0 : std::atoi(status_line.c_str() + space + 1);
    response.headers = std::move(headers);
    for (const auto& [name, value] : response.headers) {
        std::string folded = name;
        for (auto& c : folded) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (folded == "content-type") response.content_type = value;
    }
    return true;
}

} // namespace openrts::mcp
