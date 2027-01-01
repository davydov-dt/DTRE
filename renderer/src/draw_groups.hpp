// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The main pass's draws kept between frames (ModelRenderer::prepare). A group
// is a primitive with its pipeline, binding and place in the pass: every
// instance of it in view is one instanced draw. A frame made its groups anew
// (each primitive's group found by hashing, the groups sorted): some 4000
// primitives and 1600 groups over a big station, a third of the frame's work
// on the CPU, though hardly a group differs from the last frame's. Now a
// group is made when a model is first drawn so and keeps its number and its
// place in the order; a frame counts the instances and walks the groups it
// met in that order.
//
// Used by the thread that prepares the frame alone, but let_go(), which a
// model's end calls on whatever thread lets go of it.

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

namespace openrts::renderer::detail {

// What a group is, in the order the groups are drawn: by the phase of the
// pass, by the part of the scene (the main pass's split, 0 without it), by
// the pipeline; then by the buffers and the binding, so the draws that share
// them follow one another and are one multi-draw; then by the model and the
// primitive's place in it.
struct DrawGroupKey {
    std::uint8_t phase = 0;
    std::uint8_t kind = 0;
    std::uint8_t pipeline = 0;
    const void* buffers = nullptr;
    const void* binding = nullptr;
    const void* model = nullptr;
    std::uint32_t draw = 0;

    [[nodiscard]] friend bool operator<(const DrawGroupKey& x, const DrawGroupKey& y) noexcept {
        if (x.phase != y.phase) return x.phase < y.phase;
        if (x.kind != y.kind) return x.kind < y.kind;
        if (x.pipeline != y.pipeline) return x.pipeline < y.pipeline;
        // The addresses are compared, never followed: a model gone may have
        // left its own here till the next merge.
        if (x.buffers != y.buffers) return std::less<const void*>{}(x.buffers, y.buffers);
        if (x.binding != y.binding) return std::less<const void*>{}(x.binding, y.binding);
        if (x.model != y.model) return std::less<const void*>{}(x.model, y.model);
        return x.draw < y.draw;
    }
};

class DrawGroups {
public:
    static constexpr std::uint32_t none = UINT32_MAX;

    // Every group forgotten (the frame draws another way: another shading
    // path, another split of the pass): the numbers given before are void.
    void clear() {
        const std::lock_guard lock(gone_mutex_);
        gone_.clear();
        ++epoch_;
        keys_.clear();
        live_.clear();
        counts_.clear();
        ranks_.clear();
        order_.clear();
        fresh_.clear();
        free_.clear();
        met_.clear();
        dead_ = 0;
    }
    // Numbers given in another epoch are void. Read under no lock: only the
    // preparing thread changes it.
    [[nodiscard]] std::uint64_t epoch() const noexcept { return epoch_; }
    // Every number is below it.
    [[nodiscard]] std::size_t size() const noexcept { return keys_.size(); }

    // A new group; the caller keeps its number and gives it back (let_go).
    [[nodiscard]] std::uint32_t add(const DrawGroupKey& key) {
        std::uint32_t id;
        if (!free_.empty()) {
            id = free_.back();
            free_.pop_back();
            keys_[id] = key;
            live_[id] = 1;
            counts_[id] = 0;
        } else {
            id = static_cast<std::uint32_t>(keys_.size());
            keys_.push_back(key);
            live_.push_back(1);
            counts_.push_back(0);
            ranks_.push_back(0);
        }
        fresh_.push_back(id);
        return id;
    }
    // The groups of a model that is gone, given in `epoch`. Any thread.
    void let_go(const std::uint64_t epoch, const std::vector<std::uint32_t>& ids) {
        if (ids.empty()) return;
        const std::lock_guard lock(gone_mutex_);
        if (epoch == epoch_) gone_.insert(gone_.end(), ids.begin(), ids.end());
    }

    // A frame: begin(), meet() for every primitive of every instance, then
    // walk() once.
    void begin() {
        const std::lock_guard lock(gone_mutex_);
        for (const auto id : gone_) {
            live_[id] = 0;
            ++dead_;
        }
        gone_.clear();
    }
    void meet(const std::uint32_t id) {
        if (counts_[id]++ == 0) met_.push_back(id);
    }
    // The groups met, in their order: `each(id, key, count)`.
    template <typename Each>
    void walk(Each&& each) {
        // The new ones take their places; the dead ones' are taken away with
        // them, or alone once they are many.
        if (!fresh_.empty() || dead_ > 4096) merge();
        met_bits_.assign((order_.size() + 63) / 64, 0);
        for (const auto id : met_) met_bits_[ranks_[id] / 64] |= std::uint64_t{1} << (ranks_[id] % 64);
        met_.clear();
        for (std::size_t word = 0; word < met_bits_.size(); ++word) {
            for (auto bits = met_bits_[word]; bits != 0; bits &= bits - 1) {
                const auto id = order_[word * 64 + static_cast<std::size_t>(std::countr_zero(bits))];
                const auto count = counts_[id];
                counts_[id] = 0;
                each(id, keys_[id], count);
            }
        }
    }

private:
    void merge() {
        const auto before = [this](const std::uint32_t x, const std::uint32_t y) { return keys_[x] < keys_[y]; };
        std::sort(fresh_.begin(), fresh_.end(), before);
        merged_.clear();
        merged_.reserve(order_.size() + fresh_.size());
        std::size_t f = 0;
        const auto keep = [this](const std::uint32_t id) {
            if (live_[id]) {
                ranks_[id] = static_cast<std::uint32_t>(merged_.size());
                merged_.push_back(id);
            } else {
                free_.push_back(id);
            }
        };
        for (const auto id : order_) {
            while (f < fresh_.size() && before(fresh_[f], id)) keep(fresh_[f++]);
            keep(id);
        }
        while (f < fresh_.size()) keep(fresh_[f++]);
        order_.swap(merged_);
        fresh_.clear();
        dead_ = 0;
    }

    std::uint64_t epoch_ = 1;
    // By number.
    std::vector<DrawGroupKey> keys_;
    std::vector<std::uint8_t> live_;
    std::vector<std::uint32_t> counts_; // instances met this frame (0 between frames)
    std::vector<std::uint32_t> ranks_;  // its place in order_
    std::vector<std::uint32_t> order_;  // the numbers in the drawing's order; dead ones till the next merge
    std::vector<std::uint32_t> fresh_;  // added since the last merge
    std::vector<std::uint32_t> free_;   // numbers to give again
    std::vector<std::uint32_t> met_;
    std::vector<std::uint64_t> met_bits_; // by place in order_
    std::vector<std::uint32_t> merged_;
    std::size_t dead_ = 0;
    std::mutex gone_mutex_;
    std::vector<std::uint32_t> gone_; // guarded by gone_mutex_, as epoch_ is changed under it
};

} // namespace openrts::renderer::detail
