// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The zlib body of a packed SIMIS file (SIMISA@F: textures, shapes, world
// files; docs/reverse/ace.md, "Envelope").

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace openrts::formats {

// `packed`: what follows the 16-byte envelope; `declared`: the size the
// envelope gives. RTS never reads that size (rts1.exe 0x4505E8), and files
// go round with a wrong one (a texture with "@@@@" for it: a gigabyte), so
// it is only a hint of how much to set aside. nullopt with `error` ("status
// -3") when the body is damaged, cut short or unreasonably large.
[[nodiscard]] std::optional<std::string> inflate_simis(std::string_view packed, std::uint32_t declared, std::string& error);

} // namespace openrts::formats
