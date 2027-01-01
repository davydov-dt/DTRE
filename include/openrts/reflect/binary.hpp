// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A JSON5 tree as bytes: the built scenes the game reads (docs/scene.md,
// "Source and built"), undo's snapshots. "ORTB" and its version, the
// strings once each in a table (keys, texts, choices' names), then the tree
// by tags: whole numbers as zigzag varints, a float's (json5::Value::single)
// as 4 bytes, other numbers as 8. Decoded it is the same tree, so JSON5 →
// binary → JSON5 loses nothing; members go by name, not by position, so a
// newer build reads an older one's bytes as it reads its text.

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <openrts/core/json5.hpp>

namespace openrts::reflect::binary {

inline constexpr std::uint8_t version = 1;

[[nodiscard]] std::vector<std::uint8_t> encode(const core::json5::Value& value);

struct Decoded {
    std::optional<core::json5::Value> value;
    std::string error; // at which byte, and why
    [[nodiscard]] bool ok() const noexcept { return value.has_value(); }
};
[[nodiscard]] Decoded decode(std::span<const std::uint8_t> bytes);

} // namespace openrts::reflect::binary
