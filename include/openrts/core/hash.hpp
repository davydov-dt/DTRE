// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Hashes of content (xxHash): the keys of built and cached assets and the
// checksums of an .orc container's sections (docs/editor.md, 2.2).

#include <array>
#include <cstdint>
#include <string_view>

namespace openrts::core {

// xxh3-128 as {low, high}.
using Hash128 = std::array<std::uint64_t, 2>;

[[nodiscard]] Hash128 hash128(std::string_view data, std::uint64_t seed = 0) noexcept;
[[nodiscard]] std::uint64_t hash64(std::string_view data, std::uint64_t seed = 0) noexcept;

// A key made of parts in order: each part's length and bytes go in, so
// ("ab", "c") and ("a", "bc") differ.
class HashBuilder {
public:
    HashBuilder();
    ~HashBuilder();
    HashBuilder(const HashBuilder&) = delete;
    HashBuilder& operator=(const HashBuilder&) = delete;
    HashBuilder& add(std::string_view part);
    HashBuilder& add(std::uint64_t value);
    HashBuilder& add(const Hash128& value);
    [[nodiscard]] Hash128 digest() const;

private:
    void* state_;
};

} // namespace openrts::core
