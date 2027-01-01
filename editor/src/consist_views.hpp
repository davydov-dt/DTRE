// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The consist editor's pictures of its train in its windows
// (docs/consist-editor.md, "The 3D view"): the train from its side with its
// cars' own models, in the Consist window (a click chooses a car, a drag
// moves it, the wheel zooms), and the Studio window (the same train seen
// round, a car close up). The viewer draws the pictures
// (Bridge::consist_view); with no viewer the side picture is the cars as
// plain boxes, to the same scale. consist_scene.hpp places the cars.

#include <openrts/editor/consist.hpp>
#include <openrts/editor/consist_catalog.hpp>
#include <openrts/editor/consist_scene.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/mcp/endpoint.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace openrts::editor {

class ConsistViews {
public:
    // What was done to the train in a picture this frame.
    struct Done {
        // A car clicked; with Ctrl (toggle) or Shift (range) held.
        std::optional<std::size_t> clicked;
        bool toggle = false, range = false;
        // A car dragged: its index and the joint it was let go at (the car
        // it goes before; the cars' count: behind the last).
        std::optional<std::pair<std::size_t, std::size_t>> moved;
        // A car dragged here from a list (stock_payload: the catalogue's
        // cards, the Assets window): the car and the joint it was let go at.
        std::optional<std::pair<StockItem, std::size_t>> dropped;
        // The right button clicked on a car (not dragged): the window's
        // own menu for it.
        std::optional<std::size_t> context;
    };

    // The train from its side, `height` tall over the width there is;
    // `chosen`: the cars marked. Where a model's problem is shown: `errors`
    // and `warnings`, the cars' indices. Called after the section's title:
    // the picture's buttons stand at the right end of its row.
    Done side(ConsistModel& model, const Bridge* bridge, float height, std::span<const std::size_t> chosen, std::span<const std::size_t> errors = {},
              std::span<const std::size_t> warnings = {});
    // The Studio window, when it is open.
    Done studio_window(ConsistModel& model, const Bridge* bridge, std::span<const std::size_t> chosen);
    void open_studio(std::optional<std::size_t> car = std::nullopt);
    [[nodiscard]] bool studio_open() const noexcept { return studio_open_; }
    [[nodiscard]] bool take_studio_asked() noexcept { return std::exchange(studio_asked_, false); }
    // Once a frame after the windows: the pictures let go once neither was
    // shown for a while (their window behind another's tab), at once when
    // the Consist window is `closed` (the Studio closes with it).
    void end_frame(const Bridge* bridge, bool closed);

    // The side picture's height that suits the font and the room there is
    // for it and what is under it (`available`, px).
    [[nodiscard]] static float side_height(float available);
    // MCP's consist_view (the pictures' state; the zoom, the place, the
    // Studio's eye set).
    void add_tools(mcp::Endpoint& endpoint, ConsistModel& model);
    [[nodiscard]] std::string state_json() const;

private:
    void refresh(ConsistModel& model);
    void side_row(std::span<const std::size_t> chosen);
    void fit_whole();
    void focus_car(std::size_t index);
    void frame_train();

    ConsistScene scene_;
    bool scene_made_ = false;
    // The side picture.
    ConsistStrip strip_;
    bool whole_ = true;     // the zoom by itself: a car as large whatever the train
    float usual_ = 0.0f;    // that zoom, px a metre, as the picture was last drawn
    float side_height_ = 0.0f;
    std::optional<std::size_t> pressed_; // the car the button went down on
    bool dragging_ = false, panning_ = false;
    float press_x_ = 0.0f;
    std::optional<std::size_t> show_car_; // brought into the picture next frame
    std::optional<std::size_t> last_chosen_;
    // The studio.
    bool studio_open_ = false, studio_asked_ = false;
    float yaw_ = -0.62f, pitch_ = 0.22f, distance_ = 34.0f, target_ = 0.0f, target_height_ = 2.1f;
    bool studio_framed_ = false; // its eye was put somewhere for this train
    std::optional<std::size_t> studio_focus_;
    bool studio_dragged_ = false;
    // Shown this frame; the last answers.
    bool side_shown_ = false, studio_shown_ = false, held_ = false;
    int idle_frames_ = 0;
    int recheck_ = 0; // frames till what the pictures still hold is asked again
    double unseen_since_ = 0.0;
    std::uint64_t left_after_close_ = 0;
    ConsistViewShown side_last_, studio_last_;
    int studio_width_ = 0, studio_height_ = 0;
};

} // namespace openrts::editor
