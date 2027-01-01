// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/trackmap/label_layout.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace openrts::trackmap {
namespace {

// Half a box's extent across the screen's x and y.
[[nodiscard]] float reach_x(const LabelBox& b) {
    return std::abs(b.along_x) * b.half_length + std::abs(b.along_y) * b.half_height;
}

[[nodiscard]] float reach_y(const LabelBox& b) {
    return std::abs(b.along_y) * b.half_length + std::abs(b.along_x) * b.half_height;
}

// Half a box's extent along a unit axis.
[[nodiscard]] float extent(const LabelBox& b, const float ux, const float uy) {
    const float along = std::abs(b.along_x * ux + b.along_y * uy);
    const float across = std::abs(-b.along_y * ux + b.along_x * uy);
    return b.half_length * along + b.half_height * across;
}

} // namespace

bool labels_overlap(const LabelBox& a, const LabelBox& b, const float gap) {
    const float dx = b.x - a.x, dy = b.y - a.y;
    // The screen's axes first: most names are level, and it is cheap.
    if (std::abs(dx) > reach_x(a) + reach_x(b) + gap || std::abs(dy) > reach_y(a) + reach_y(b) + gap) return false;
    const bool level = std::abs(a.along_y) < 1e-6f && std::abs(b.along_y) < 1e-6f;
    if (level) return true;
    // Two turned rectangles: apart when some side of either separates them.
    const float axes[4][2] = {{a.along_x, a.along_y}, {-a.along_y, a.along_x}, {b.along_x, b.along_y}, {-b.along_y, b.along_x}};
    for (const auto& u : axes) {
        const float distance = std::abs(dx * u[0] + dy * u[1]);
        if (distance > extent(a, u[0], u[1]) + extent(b, u[0], u[1]) + gap) return false;
    }
    return true;
}

void LabelLayout::begin() {
    labels_.clear();
    places_.clear();
}

std::size_t LabelLayout::add(const std::uint64_t key, const int priority, const std::span<const LabelBox> places) {
    Label label{.key = key,
                .priority = priority,
                .first = static_cast<std::uint32_t>(places_.size()),
                .count = static_cast<std::uint32_t>(places.size())};
    if (const auto it = last_.find(key); it != last_.end()) label.last = it->second;
    places_.insert(places_.end(), places.begin(), places.end());
    labels_.push_back(label);
    return labels_.size() - 1;
}

std::optional<std::size_t> LabelLayout::chosen(const std::size_t label) const {
    if (label >= labels_.size() || labels_[label].chosen < 0) return std::nullopt;
    return static_cast<std::size_t>(labels_[label].chosen);
}

const LabelBox& LabelLayout::place(const std::size_t label, const std::size_t index) const {
    return places_[labels_[label].first + index];
}

void LabelLayout::grid(const float left, const float top, const float right, const float bottom) {
    const float width = (std::max)(right - left, 1.0f), height = (std::max)(bottom - top, 1.0f);
    // 64 px cells, larger when the names spread far (at most 4096 cells).
    cell_ = (std::max)(64.0f, std::sqrt(width * height / 4096.0f));
    columns_ = (std::max)(1, static_cast<int>(std::ceil(width / cell_)));
    rows_ = (std::max)(1, static_cast<int>(std::ceil(height / cell_)));
    left_ = left;
    top_ = top;
    const auto cells = static_cast<std::size_t>(columns_) * static_cast<std::size_t>(rows_);
    if (cells_.size() < cells) cells_.resize(cells);
    for (std::size_t i = 0; i < cells; ++i) cells_[i].clear();
    put_.clear();
    seen_.clear();
    test_ = 0;
}

bool LabelLayout::free(const LabelBox& box, const float gap) {
    const float rx = reach_x(box) + gap, ry = reach_y(box) + gap;
    const int c0 = std::clamp(static_cast<int>((box.x - rx - left_) / cell_), 0, columns_ - 1);
    const int c1 = std::clamp(static_cast<int>((box.x + rx - left_) / cell_), 0, columns_ - 1);
    const int r0 = std::clamp(static_cast<int>((box.y - ry - top_) / cell_), 0, rows_ - 1);
    const int r1 = std::clamp(static_cast<int>((box.y + ry - top_) / cell_), 0, rows_ - 1);
    ++test_;
    for (int r = r0; r <= r1; ++r) {
        for (int c = c0; c <= c1; ++c) {
            for (const auto i : cells_[static_cast<std::size_t>(r) * static_cast<std::size_t>(columns_) + static_cast<std::size_t>(c)]) {
                if (seen_[i] == test_) continue; // in several cells
                seen_[i] = test_;
                if (labels_overlap(box, put_[i], gap)) return false;
            }
        }
    }
    return true;
}

void LabelLayout::put(const LabelBox& box) {
    const auto index = static_cast<std::uint32_t>(put_.size());
    put_.push_back(box);
    seen_.push_back(0);
    const float rx = reach_x(box), ry = reach_y(box);
    const int c0 = std::clamp(static_cast<int>((box.x - rx - left_) / cell_), 0, columns_ - 1);
    const int c1 = std::clamp(static_cast<int>((box.x + rx - left_) / cell_), 0, columns_ - 1);
    const int r0 = std::clamp(static_cast<int>((box.y - ry - top_) / cell_), 0, rows_ - 1);
    const int r1 = std::clamp(static_cast<int>((box.y + ry - top_) / cell_), 0, rows_ - 1);
    for (int r = r0; r <= r1; ++r)
        for (int c = c0; c <= c1; ++c)
            cells_[static_cast<std::size_t>(r) * static_cast<std::size_t>(columns_) + static_cast<std::size_t>(c)].push_back(index);
}

void LabelLayout::solve(const float gap) {
    // The grid over every place there is.
    float left = 0.0f, top = 0.0f, right = 0.0f, bottom = 0.0f;
    bool any = false;
    for (const auto& b : places_) {
        if (!std::isfinite(b.x) || !std::isfinite(b.y)) continue;
        const float rx = reach_x(b), ry = reach_y(b);
        if (!any) {
            left = b.x - rx;
            right = b.x + rx;
            top = b.y - ry;
            bottom = b.y + ry;
            any = true;
            continue;
        }
        left = (std::min)(left, b.x - rx);
        right = (std::max)(right, b.x + rx);
        top = (std::min)(top, b.y - ry);
        bottom = (std::max)(bottom, b.y + ry);
    }
    grid(left - gap, top - gap, right + gap, bottom + gap);
    std::vector<std::uint32_t> order(labels_.size());
    std::iota(order.begin(), order.end(), 0u);
    std::sort(order.begin(), order.end(), [&](const std::uint32_t a, const std::uint32_t b) {
        const auto& x = labels_[a];
        const auto& y = labels_[b];
        if (x.priority != y.priority) return x.priority > y.priority;
        const bool x_shown = x.last >= 0, y_shown = y.last >= 0;
        if (x_shown != y_shown) return x_shown;
        if (x.key != y.key) return x.key < y.key;
        return a < b;
    });
    const auto fits = [&](const Label& label, const int index, const float room) {
        if (index < 0 || static_cast<std::uint32_t>(index) >= label.count) return false;
        const auto& box = places_[label.first + static_cast<std::uint32_t>(index)];
        return std::isfinite(box.x) && std::isfinite(box.y) && free(box, room);
    };
    for (const auto i : order) {
        auto& label = labels_[i];
        label.chosen = -1;
        // Its own place while it fits; moved off it, back to it only once it
        // is clearly free (4 px more), else the place it had while that
        // fits, else the first that does.
        if (label.last <= 0) {
            if (fits(label, 0, gap)) label.chosen = 0;
        } else if (fits(label, 0, gap + 4.0f)) {
            label.chosen = 0;
        } else if (fits(label, label.last, gap)) {
            label.chosen = label.last;
        }
        for (std::uint32_t k = 0; label.chosen < 0 && k < label.count; ++k)
            if (fits(label, static_cast<int>(k), gap)) label.chosen = static_cast<int>(k);
        if (label.chosen >= 0) put(places_[label.first + static_cast<std::uint32_t>(label.chosen)]);
    }
    last_.clear();
    for (const auto& label : labels_) last_[label.key] = label.chosen;
}

} // namespace openrts::trackmap
