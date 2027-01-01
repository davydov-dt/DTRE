// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A port of this computer (127.0.0.1 and nothing else) other programs talk
// to in lines: the cab's (cab_api.hpp). TCP and one JSON object a line, not
// HTTP or WebSocket: a page in a browser cannot speak it. What a browser
// sends begins with its method, never with "{", so a client whose first
// character is another is answered 403 and gone before a word of its is
// taken, whatever its Origin.
//
// No thread: the sockets do not wait, `poll` takes and gives what there is
// now (each frame, some microseconds).

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::viewer {

class LinePort {
public:
    LinePort();
    ~LinePort();
    LinePort(const LinePort&) = delete;
    LinePort& operator=(const LinePort&) = delete;

    // `port` 0: any free one. False: not listening, `error` says why.
    bool start(std::uint16_t port, std::string& error);
    void stop();
    [[nodiscard]] bool running() const noexcept;
    [[nodiscard]] std::uint16_t port() const noexcept;

    struct Event {
        enum class Kind : std::uint8_t { joined, line, left } kind = Kind::line;
        std::uint32_t client = 0;
        std::string line;
    };
    // What came since the last call; what is to go, sent.
    void poll(std::vector<Event>& out);
    // `text` with its line's end, to one client. One that does not take it
    // for long is dropped.
    void send(std::uint32_t client, std::string_view text);

    static constexpr std::size_t clients_most = 8;
    static constexpr std::size_t line_most = 16 * 1024;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::viewer
