// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// SHA-1 (FIPS 180-4) of bytes in memory: how a map's signalling file names the map's files it was made for
// (docs/signalling-file.md), as git and other programs count it. It tells an updated file, it guards nothing:
// what a person agrees to is named by sha256.hpp, content keys and checksums by hash.hpp.

#include <string>
#include <string_view>

namespace openrts::core {

// 40 lowercase hex digits.
[[nodiscard]] std::string sha1_hex(std::string_view data);

} // namespace openrts::core
