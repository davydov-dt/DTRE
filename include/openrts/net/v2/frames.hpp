// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>

#include <openrts/net/v2/codec.hpp>

// Protocol v2 on a TCP stream (docs/net.md, "Protocol v2").
//
// Both sides open with the same 14 bytes, the preamble. They are shaped as
// an RTS package (u16 id 0x526F "oR", u32 length 14, then "openRTS" and the
// byte 2), so a server that speaks only RTS's protocol (an older openRTS,
// or one set to protocol 1) takes them for a package that is not a login
// and answers RTS's code 0x4704 (two bytes, 04 47): the client then knows
// to log in the old way. After the preamble come frames: a varint size,
// then that many bytes, a varint message type and the message's fields.
namespace openrts::net::v2 {

inline constexpr std::array<std::uint8_t, 14> preamble = {0x6F, 0x52, 0x0E, 0x00, 0x00, 0x00, 'o', 'p', 'e', 'n', 'R', 'T', 'S', 0x02};
// RTS's "not a login" code as an RTS-only server sends it.
inline constexpr std::array<std::uint8_t, 2> legacy_refusal = {0x04, 0x47};
// The largest frame either side takes by default: the whole world for a
// joiner fits (15 000 cars, docs/net-protocol-v2.md "Scale"); a setting, not
// a limit of the format (a varint size has no ceiling).
inline constexpr std::size_t default_largest_frame = 64u << 20;

// A frame's message: its type and its fields.
struct Message {
    std::uint32_t type{};
    Bytes body;
};

void append_frame(Bytes& out, std::uint32_t type, ByteView body);
[[nodiscard]] Bytes make_frame(std::uint32_t type, ByteView body);

// Cuts a byte stream into frames as it comes in.
class FrameReader {
public:
    explicit FrameReader(std::size_t largest = default_largest_frame) noexcept : largest_(largest) {}

    void feed(ByteView data);
    // The next whole frame; nothing while it is still coming or once the
    // stream is broken (`error()` then says why: a frame over the limit, a
    // bad size or type).
    [[nodiscard]] std::optional<Message> next();
    [[nodiscard]] const std::string& error() const noexcept { return error_; }
    [[nodiscard]] std::size_t buffered() const noexcept { return buffer_.size() - at_; }

private:
    Bytes buffer_;
    std::size_t at_ = 0;
    std::size_t largest_;
    std::string error_;
};

} // namespace openrts::net::v2
