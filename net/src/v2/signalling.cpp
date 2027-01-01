// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The consoles' messages in protocol v2 (include/openrts/net/v2/signalling.hpp).

#include <openrts/net/v2/signalling.hpp>

namespace openrts::net::v2 {

Bytes encode_signalling(const std::string_view text) {
    Writer w;
    w.text(1, text);
    return w.take();
}

std::optional<std::string> decode_signalling(const ByteView body) {
    Reader r(body);
    std::string text;
    while (r.next()) {
        if (r.field() == 1) text = r.text();
    }
    if (!r.ok()) return std::nullopt;
    return text;
}

} // namespace openrts::net::v2
