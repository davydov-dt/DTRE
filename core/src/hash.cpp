// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/core/hash.hpp>

#define XXH_INLINE_ALL
#include <xxhash.h>

namespace openrts::core {

Hash128 hash128(const std::string_view data, const std::uint64_t seed) noexcept {
    const auto h = XXH3_128bits_withSeed(data.data(), data.size(), seed);
    return {h.low64, h.high64};
}

std::uint64_t hash64(const std::string_view data, const std::uint64_t seed) noexcept {
    return XXH64(data.data(), data.size(), seed);
}

HashBuilder::HashBuilder() : state_(XXH3_createState()) {
    XXH3_128bits_reset(static_cast<XXH3_state_t*>(state_));
}

HashBuilder::~HashBuilder() { XXH3_freeState(static_cast<XXH3_state_t*>(state_)); }

HashBuilder& HashBuilder::add(const std::string_view part) {
    const std::uint64_t size = part.size();
    XXH3_128bits_update(static_cast<XXH3_state_t*>(state_), &size, sizeof(size));
    XXH3_128bits_update(static_cast<XXH3_state_t*>(state_), part.data(), part.size());
    return *this;
}

HashBuilder& HashBuilder::add(const std::uint64_t value) {
    return add(std::string_view(reinterpret_cast<const char*>(&value), sizeof(value)));
}

HashBuilder& HashBuilder::add(const Hash128& value) {
    return add(std::string_view(reinterpret_cast<const char*>(value.data()), sizeof(value)));
}

Hash128 HashBuilder::digest() const {
    const auto h = XXH3_128bits_digest(static_cast<XXH3_state_t*>(state_));
    return {h.low64, h.high64};
}

} // namespace openrts::core
