// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// «Check» (docs/editor.md, "Signalling"): a station's signal clicked, then the track its train goes to: the route stands,
// the lamps burn on the masts of the map as they will in the game, and «free ahead 0..3» changes them. The interlocking is
// the game's own (signalling/signal_trial.hpp), its aspects go onto the masts' lamps the way the server lights a zone
// (server/src/signalling_lights.hpp), the station's diagram is the dispatcher's (diagram/draw.hpp).

#include "signalling_build.hpp"
#include "signalling_layers.hpp"

#include <openrts/diagram/draw.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/signalling/lights.hpp>
#include <openrts/signalling/signal_trial.hpp>

#include <imgui.h>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace openrts::server {
class SignallingLights;
}

namespace openrts::editor {

struct TrackFrame;

class SignallingCheck {
public:
    SignallingCheck();
    ~SignallingCheck();
    SignallingCheck(const SignallingCheck&) = delete;
    SignallingCheck& operator=(const SignallingCheck&) = delete;

    // Each frame. A new result: its line and its stage are gone over to, the signal and the route kept where they still are.
    void update(const TrackFrame& frame, const std::shared_ptr<const SignallingResult>& result);
    // The station tried out (its key, "" none); its stage comes with the next result.
    void choose(const std::string& station);
    void stop() { choose({}); }
    // The layers drawn over the map and the diagram too; null: none (the plain check).
    void set_layers(const SignallingLayers* layers) { layers_ = layers; }
    [[nodiscard]] const std::string& station() const noexcept { return station_; }
    [[nodiscard]] bool on() const noexcept { return !station_.empty(); }
    // The line of this station is there: it can be clicked.
    [[nodiscard]] bool ready() const noexcept { return trial_ != nullptr; }

    // A signal picked, its way set to an end of ends() or to a place on the track, the blocks laid free: "" or why not.
    void look(signalling::SignalId signal);
    std::string set(signalling::RouteId route);
    std::string set_to(std::uint32_t edge);
    void set_ahead(int blocks);
    [[nodiscard]] const signalling::SignalTrial* trial() const noexcept { return trial_.get(); }
    [[nodiscard]] int ahead() const noexcept { return ahead_; }
    // A signal of the station by its letter.
    [[nodiscard]] signalling::SignalId signal(const std::string& letter) const;
    // What burns on its mast on the map ("" it has none, or its lamps are not known).
    [[nodiscard]] std::string lamps(signalling::SignalId signal) const;
    // Those lamps, where they are not what the signal is to show: the mast has no such ones ("" as it should be).
    [[nodiscard]] std::string lamps_instead(signalling::SignalId signal) const;
    [[nodiscard]] const std::string& note() const; // why there are no lamps on the map

    // In the Edit panel after the picture; has_mouse(): a click here is its.
    void draw_in_picture(ImVec2 pos, ImVec2 size, bool hovered);
    [[nodiscard]] bool has_mouse() const noexcept { return has_mouse_; }
    // The window's content after its first line: the blocks (on that line where they fit), what the signal shows and why,
    // the diagram.
    void draw();

private:
    [[nodiscard]] std::optional<signalling::MastLights> picture(signalling::SignalId signal) const;
    // The lenses of its mast, the top one first: the map's names of them, else its lamps by their colours.
    [[nodiscard]] std::string lenses(signalling::SignalId signal) const;
    void find_lenses();
    std::map<signalling::SignalId, std::string> lenses_; // the ones by their lamps
    void light();
    void refresh();
    [[nodiscard]] std::optional<glm::dvec3> place_of(std::uint32_t node, double offset) const;

    std::string station_;
    std::shared_ptr<const SignallingResult> result_;
    signalling::StationId id_ = signalling::StationId::none;
    const Bridge* bridge_ = nullptr;
    const FrameState* state_ = nullptr;
    World* world_ = nullptr;
    // (In this order: the lights hold to the trial's world and to the stage's signals.)
    SignallingStage stage_;
    std::unique_ptr<signalling::SignalTrial> trial_;
    std::unique_ptr<server::SignallingLights> lights_;
    bool shown_ = false;    // the viewer has our lamps
    int ahead_ = 1;
    std::string message_;   // why the last click did nothing
    bool has_mouse_ = false;
    // The diagram.
    diagram::Layout layout_;
    diagram::LiveState live_;
    std::map<std::uint32_t, std::vector<diagram::Point>> shapes_; // by the graph's edge
    const SignallingLayers* layers_ = nullptr;
    SignallingGround ground_;
    std::set<signalling::SectionId> occupied_;
    // The set route on the ground, the station's signals' places.
    std::vector<std::vector<glm::dvec3>> way_;
    struct Mast {
        signalling::SignalId id;
        glm::dvec3 at;
    };
    std::vector<Mast> masts_;
};

} // namespace openrts::editor
