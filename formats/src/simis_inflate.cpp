// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "simis_inflate.hpp"

#include <algorithm>

#include <zlib.h>

namespace openrts::formats {

std::optional<std::string> inflate_simis(const std::string_view packed, const std::uint32_t declared, std::string& error) {
    // zlib packs a byte into no less than 1/1032; a file's own bound.
    constexpr std::size_t most_ratio = 1032;
    constexpr std::size_t most = std::size_t{512} << 20;
    const auto possible = (std::min)(most, packed.size() * most_ratio + 64);
    std::string body;
    body.resize(declared > 0 && declared <= possible ? declared : (std::min)(possible, (std::max)(packed.size() * 4, std::size_t{4096})));

    z_stream stream{};
    if (inflateInit(&stream) != Z_OK) {
        error = "zlib would not start";
        return std::nullopt;
    }
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(packed.data()));
    stream.avail_in = static_cast<uInt>(packed.size());
    std::size_t made = 0;
    int status = Z_OK;
    while (status == Z_OK) {
        if (made == body.size()) { // the size given was too small
            if (body.size() >= possible) break;
            body.resize((std::min)(possible, body.size() + (std::max)(body.size() / 2, std::size_t{64})));
        }
        stream.next_out = reinterpret_cast<Bytef*>(body.data() + made);
        stream.avail_out = static_cast<uInt>(body.size() - made);
        status = inflate(&stream, Z_FINISH);
        made = stream.total_out;
        // Z_FINISH with no room left says Z_BUF_ERROR: more room, unless the input is out.
        if (status == Z_BUF_ERROR && stream.avail_out == 0) status = Z_OK;
    }
    inflateEnd(&stream);
    if (status != Z_STREAM_END) {
        error = "status " + std::to_string(status);
        return std::nullopt;
    }
    body.resize(made);
    return body;
}

} // namespace openrts::formats
