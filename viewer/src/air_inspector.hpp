// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <openrts/simulation/air_inspection.hpp>
#include <openrts/simulation/car_data.hpp>

namespace openrts::simulation {
class Train;
}

namespace openrts::viewer {

// The pneumatics inspector (docs/pneumatics.md, "The inspector"): a car's
// physical air as it runs, opened from F5's right click on a car. A schema
// of the car's chambers (filled by their pressure) and the holes, valves
// and hoses between them (lit by the air flowing, an arrow its way); the
// chambers', pistons' and links' tables (pressures, volumes, travels and
// forces, openings, flows, drops); graphs of the last two minutes of what
// is ticked. A tool for the brakes' work and a lesson in how a brake works.
class AirInspector {
public:
    // Follows the car with this key (TrainView::Car::key) wherever it goes.
    void open(std::uint32_t car_key);
    void close() noexcept { open_ = false; }
    [[nodiscard]] bool is_open() const noexcept { return open_; }
    [[nodiscard]] std::uint32_t car_key() const noexcept { return key_; }
    // Draws the window (ImGui builds): `train` the car's train (null: the car
    // is gone), `car` its place in it, `label` its label, `remote` a train
    // another computer runs. `overrides`: what the mods (or a saved
    // placement) set for this car over its file's values: shown first, each
    // field's value in the file, the one in force and who set it.
    void draw(const simulation::Train* train, std::size_t car, const std::string& label, bool remote,
              const std::vector<simulation::CarDataStore::Row>& overrides = {});
    // What the window shows, as text (--capture-air-inspector).
    [[nodiscard]] std::string report() const;

private:
    struct Track {
        std::vector<float> values; // a ring as times_
        int slot = -1;             // its colour on the graph; -1: not drawn
    };
    void take(const simulation::AirInspection& now);
    void reset_tracks(const simulation::AirInspection& now);
    void draw_schema(const simulation::AirInspection& now);
    void draw_chambers(const simulation::AirInspection& now);
    void draw_pistons(const simulation::AirInspection& now);
    void draw_links(const simulation::AirInspection& now);
    void draw_graphs(const simulation::AirInspection& now);
    void toggle(std::vector<Track>& tracks, std::size_t i);

    bool open_ = false;
    std::uint32_t key_ = 0;
    std::string label_;
    std::optional<simulation::AirInspection> last_;
    std::string why_; // no inspection: why
    std::vector<simulation::CarDataStore::Row> overrides_; // the car's data set over its file's
    void draw_overrides();
    // The history: air time of each sample and each part's values in a ring.
    std::vector<double> times_;
    std::size_t head_ = 0, count_ = 0;
    std::vector<Track> chambers_, pistons_, links_;
    std::vector<std::string> shape_; // the parts' names the tracks are of
    double sampled_at_ = -1.0;
    bool frozen_ = false;
    int span_ = 2; // the graphs' window: 30, 60, 120 s
    std::string hovered_; // the schema's part under the mouse, its details
    std::string refused_; // a line more than a graph takes: why not
    double hover_ago_ = -1.0; // s before the newest sample under the mouse on a graph (the last frame's); < 0: none
};

} // namespace openrts::viewer
