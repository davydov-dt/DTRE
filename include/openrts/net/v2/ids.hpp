// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <functional>

// Lasting identities (docs/net-protocol-v2.md, item 1 and refinement 7): a
// train's and a car's number for good, 64-bit at once, never given twice in
// a world's life (kept in its saves), so a package in flight never lands on
// another train or car that took over the number. Arrays inside keep their
// 32-bit indices; on the wire the numbers go as varints, so a small one
// costs a byte or two.
namespace openrts::net::v2 {

enum class TrainId : std::uint64_t { none = 0 };
enum class CarId : std::uint64_t { none = 0 };

[[nodiscard]] constexpr std::uint64_t value(const TrainId id) noexcept { return static_cast<std::uint64_t>(id); }
[[nodiscard]] constexpr std::uint64_t value(const CarId id) noexcept { return static_cast<std::uint64_t>(id); }

// Hands out numbers from 1 up and never one twice; `next()` is what a save
// keeps, and a world loaded again goes on from there (and past any number
// it meets in the save, `seen()`).
template <class Id>
class IdCounter {
public:
    explicit IdCounter(const std::uint64_t next = 1) noexcept : next_(next < 1 ? 1 : next) {}
    [[nodiscard]] Id take() noexcept { return static_cast<Id>(next_++); }
    void seen(const Id id) noexcept {
        if (static_cast<std::uint64_t>(id) >= next_) next_ = static_cast<std::uint64_t>(id) + 1;
    }
    [[nodiscard]] std::uint64_t next() const noexcept { return next_; }

private:
    std::uint64_t next_;
};

} // namespace openrts::net::v2
