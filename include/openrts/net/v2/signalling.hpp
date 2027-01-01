// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <openrts/net/v2/codec.hpp>

// Protocol v2's messages of the dispatchers' consoles
// (docs/native-signalling-implementation.md, "Network"): the numbers 48 to
// 79, the session of include/openrts/signalling/wire.hpp. This library does
// not know what they say: each carries a text (the session's canonical
// JSON5 on one line) in field 1, written and read by the interlocking's
// library at both ends. A side that does not know a number leaves the
// message, as it does any message it does not know: no revision of the
// protocol is needed for them.
namespace openrts::net::v2 {

inline constexpr std::uint32_t signalling_first = 48;
inline constexpr std::uint32_t signalling_last = 79;

[[nodiscard]] constexpr bool is_signalling(const std::uint32_t type) noexcept {
    return type >= signalling_first && type <= signalling_last;
}

[[nodiscard]] Bytes encode_signalling(std::string_view text);
// Nothing: the message does not read.
[[nodiscard]] std::optional<std::string> decode_signalling(ByteView body);

} // namespace openrts::net::v2
