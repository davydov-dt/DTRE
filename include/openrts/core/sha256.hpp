// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// SHA-256 (FIPS 180-4) of bytes in memory: the name a program file is
// confirmed by (a mod's native module, docs/mods-api.md "Native modules").
// Content keys and checksums stay xxHash (hash.hpp): this one is for the
// places where a person agrees to exactly these bytes.

#include <string>
#include <string_view>

namespace openrts::core {

// 64 lowercase hex digits.
[[nodiscard]] std::string sha256_hex(std::string_view data);

} // namespace openrts::core
