// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

// Names on a map kept apart (2026-12-21, testers: on a big route the trains'
// and the stations' names piled up into a mess that could not be read). Each
// name brings its places on the screen, best first (the first its own, by
// its thing); the layout puts the most important first, each at the first of
// its places that covers no name put before it, and leaves out a name with
// no room. A name moved off its own place keeps the place it had in the last
// frame while that still covers none (and its own is not clearly free), so
// the names do not jump about as the map pans, zooms or the trains move. No ImGui here: the track map (track_map.hpp) builds the
// places and draws the names.
namespace openrts::trackmap {

// A name's box on the screen: its centre, the way its text runs (a unit
// vector; (1, 0) level) and half its length and height, px.
struct LabelBox {
    float x{}, y{};
    float along_x = 1.0f, along_y = 0.0f;
    float half_length{}, half_height{};
};

// Whether two boxes come within `gap` px of each other (turned boxes too:
// tested along each one's sides).
[[nodiscard]] bool labels_overlap(const LabelBox& a, const LabelBox& b, float gap = 0.0f);

class LabelLayout {
public:
    // A new frame: its names forgotten, the places they had kept.
    void begin();
    // A name: `key` the same from frame to frame, the higher `priority`
    // put first, its places best first. Its number this frame.
    std::size_t add(std::uint64_t key, int priority, std::span<const LabelBox> places);
    // Puts every name added since begin(): by priority, then those shown in
    // the last frame before those that were not, then by key; each at its
    // own place (the first) while that covers none put (`gap` px kept); one
    // moved off it goes back only once its own is clearly free (4 px more),
    // else it stays at its last frame's place while that covers none, else
    // it takes the first of its places that covers none; else it is left
    // out. Keeps the choices for the next frame.
    void solve(float gap = 2.0f);
    // The place chosen for a name (an index in its places); none: left out.
    [[nodiscard]] std::optional<std::size_t> chosen(std::size_t label) const;
    [[nodiscard]] const LabelBox& place(std::size_t label, std::size_t index) const;
    [[nodiscard]] std::size_t size() const noexcept { return labels_.size(); }

private:
    struct Label {
        std::uint64_t key{};
        int priority{};
        std::uint32_t first{}, count{};
        int chosen = -1;
        int last = -2; // its place in the last frame; -1 left out, -2 not there
    };
    // The boxes put, in cells of `cell_` px from (`left_`, `top_`), so a
    // place is tested against the few near it.
    void grid(float left, float top, float right, float bottom);
    [[nodiscard]] bool free(const LabelBox& box, float gap);
    void put(const LabelBox& box);

    std::vector<Label> labels_;
    std::vector<LabelBox> places_;
    std::unordered_map<std::uint64_t, int> last_;
    std::vector<LabelBox> put_;
    std::vector<std::vector<std::uint32_t>> cells_;
    std::vector<std::uint32_t> seen_; // by box put: the test that last looked at it
    std::uint32_t test_ = 0;
    float left_ = 0.0f, top_ = 0.0f, cell_ = 64.0f;
    int columns_ = 1, rows_ = 1;
};

} // namespace openrts::trackmap
