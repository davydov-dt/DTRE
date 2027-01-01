// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Level crossings (world LevelCr objects): the simulation's CrossingSystem
// holds a crossing closed while a train is in its approach section or on the
// crossing, as the real approach and removal sections do; the view animates
// its gates and lights from that state, rings crossing.sms, and tells the
// road its state. See docs/world-objects.md.

#include "scene_lists.hpp"
#include <span>
#include <cstdint>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/audio/sound_bank.hpp>
#include <openrts/audio/sound_instance.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/renderer/model_library.hpp>
#include <openrts/renderer/model_renderer.hpp>
#include <openrts/renderer/route_streamer.hpp>
#include <openrts/simulation/crossings.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train.hpp>

namespace openrts::viewer {

class CrossingView {
public:
    CrossingView(std::shared_ptr<const core::Vfs> vfs, core::VirtualPath route, const simulation::TrackNetwork* network);
    ~CrossingView();
    CrossingView(const CrossingView&) = delete;
    CrossingView& operator=(const CrossingView&) = delete;

    // Each frame: the crossings among the streamed objects, the trains'
    // approach sections and the gates, lights and bells.
    // `gain`: the share of outside sound that reaches the listener (his room's doors and windows).
    // `entries`: the visible crossings (SceneLists).
    void update(float elapsed, const std::vector<renderer::StreamedInstance>& visible, std::span<const SceneLists::Entry> entries,
                const std::vector<const simulation::Train*>& trains, const glm::vec3& listener, audio::VoiceSink* sink,
                float gain = 1.0f, const simulation::SpeedLimits* limits = nullptr);
    // The states the server's interlocking gives (simulation::CrossingSystem::set_commands); null: none.
    void set_commands(const simulation::CrossingSystem::Commands* commands) {
        if (crossings_sim_) crossings_sim_->set_commands(commands);
    }
    void stop_sound(audio::VoiceSink& sink);
    // The gates' and lights' frames of a crossing's shape (nullopt: not a crossing).
    [[nodiscard]] std::optional<std::vector<renderer::NodeAdjustment>> adjustments(const renderer::StreamedInstance& instance,
                                                                                    renderer::ModelLibrary& library);
    // A road database item's state for the cars: 0 open, 1 warned, 2 closed.
    [[nodiscard]] std::uint8_t road_state(std::uint32_t road_item) const;
    // The crossing's half width over the road (m), for the cars' stop line.
    [[nodiscard]] float crossing_half_width(std::uint32_t road_item) const;
    [[nodiscard]] std::size_t crossings() const noexcept { return crossings_.size(); }
    [[nodiscard]] std::size_t closed() const noexcept;

private:
    using Key = std::tuple<std::int32_t, std::int32_t, std::uint32_t>; // world tile, UiD
    using TileKey = std::pair<std::int32_t, std::int32_t>;
    struct Crossing {
        formats::WorldObjectPlacement object; // its uid is this view's number: two tiles may have the same one
        glm::vec3 position{};
        bool closed = false;
        bool warned = false;
        float gates = 0.0f;  // 0 open .. 1 closed
        float lights = 0.0f; // 0 .. 1, swinging while warned
        bool lights_rising = true;
        std::unique_ptr<audio::SoundInstance> sound;
        std::vector<std::uint32_t> triggers; // for the next sound update
        bool seen = false;
    };

    void start_sound(Crossing& crossing);
    [[nodiscard]] const formats::WorldObjectPlacement* world_object(const Key& key);

    std::shared_ptr<const core::Vfs> vfs_;
    core::VirtualPath route_;
    const simulation::TrackNetwork* network_;
    std::unique_ptr<simulation::CrossingSystem> crossings_sim_;
    std::map<Key, Crossing> crossings_;
    std::uint32_t last_number_ = 0;
    std::map<TileKey, std::future<formats::WorldTile>> loading_;
    std::map<TileKey, formats::WorldTile> tiles_;
    audio::SoundBank bank_;
    std::shared_ptr<const formats::SoundScript> bell_;
    core::VirtualPath bell_path_;
    bool bell_looked_up_ = false;
};

} // namespace openrts::viewer
