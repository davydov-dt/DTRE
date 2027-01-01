// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A small HTTP/1.1 server for the editor's MCP endpoint: 127.0.0.1 only,
// a thread that takes one connection at a time (a request, its answer,
// the connection closed), each request handed to a handler.

#include <openrts/mcp/endpoint.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace openrts::mcp {

class HttpServer {
public:
    using Handler = std::function<HttpResponse(const HttpRequest&)>;

    HttpServer();
    ~HttpServer();
    HttpServer(const HttpServer&) = delete;
    HttpServer& operator=(const HttpServer&) = delete;

    // Listens on 127.0.0.1:port (0: a free one); false with `error` when it
    // cannot (the port taken).
    bool start(std::uint16_t port, Handler handler, std::string& error);
    void stop();
    [[nodiscard]] bool running() const noexcept;
    [[nodiscard]] std::uint16_t port() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// One request to 127.0.0.1:port and its answer (tests): false when it
// could not connect or the answer did not come.
[[nodiscard]] bool http_exchange(std::uint16_t port, const HttpRequest& request, HttpResponse& response, std::string& error);

} // namespace openrts::mcp
