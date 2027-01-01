// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// openRTS's own heap of an open store (docs/cargo.md, "Open stores"): loose
// cargo poured in cones side by side over a ground of width x length m, each
// at the slope it lies at. The renderer makes the model of it, the
// industry's library what it holds.

#include <vector>

namespace openrts::assets {

class StoreHeap {
public:
    StoreHeap(float width, float length);

    // Over the ground at (x, z) from the middle of it, m; less than 0 past the heap's foot.
    [[nodiscard]] float height(float x, float z) const noexcept;
    [[nodiscard]] float top() const noexcept { return top_; }       // m
    [[nodiscard]] double volume() const noexcept { return volume_; } // m³

private:
    struct Cone {
        float x{}, z{}, radius{};
    };
    float width_{}, length_{};
    float radius_{};
    std::vector<Cone> cones_;
    float top_{};
    double volume_{};
};

} // namespace openrts::assets
