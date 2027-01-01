// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "crossing_view.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <iostream>

#include <glm/geometric.hpp>

#include <openrts/core/load_budget.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/assets/model_loader.hpp>
#include <openrts/formats/sound.hpp>
#include <openrts/simulation/track_traveller.hpp>

#include "key_layout.hpp"

namespace openrts::viewer {
namespace {

[[nodiscard]] bool starts_with_ignoring_case(const std::string& name, const std::string_view prefix) {
    if (name.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(name[i])) != prefix[i]) return false;
    }
    return true;
}

// The last key frame of matrix `m`'s tracks in the shape's first animation.
[[nodiscard]] float last_frame(const assets::Model& rig, const std::int32_t m) {
    float last = 0.0f;
    if (rig.animations.empty()) return last;
    for (const auto& node : rig.animations.front().nodes) {
        if (node.matrix_index != m) continue;
        for (const auto& key : node.positions) last = (std::max)(last, static_cast<float>(key.frame));
        for (const auto& key : node.rotations) last = (std::max)(last, static_cast<float>(key.frame));
    }
    return last;
}

// RTS's world file name of a tile: w-004493+014580.w.
[[nodiscard]] std::string world_file_name(const std::int32_t tile_x, const std::int32_t tile_z) {
    char name[32];
    std::snprintf(name, sizeof name, "w%+07d%+07d.w", tile_x, tile_z);
    return name;
}

} // namespace

CrossingView::CrossingView(std::shared_ptr<const core::Vfs> vfs, core::VirtualPath route, const simulation::TrackNetwork* network)
    : vfs_(std::move(vfs)), route_(std::move(route)), network_(network), bank_(vfs_) {
    if (network_) crossings_sim_ = std::make_unique<simulation::CrossingSystem>(*network_);
}

CrossingView::~CrossingView() {
    for (auto& [_, job] : loading_) {
        if (job.valid()) job.wait();
    }
}

const formats::WorldObjectPlacement* CrossingView::world_object(const Key& key) {
    const TileKey tile{std::get<0>(key), std::get<1>(key)};
    auto found = tiles_.find(tile);
    if (found == tiles_.end()) {
        auto job = loading_.find(tile);
        if (job == loading_.end()) {
            const auto file = route_.resolve(std::string_view("WORLD")).value_or(route_).resolve(world_file_name(tile.first, tile.second));
            if (!file) return nullptr;
            loading_.emplace(tile, std::async(std::launch::async, [vfs = vfs_, path = *file] { const core::LoadSlot load_slot; return assets::RouteContent::world_tile_copy(*vfs, path); }));
            return nullptr;
        }
        if (job->second.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return nullptr;
        found = tiles_.emplace(tile, job->second.get()).first;
        loading_.erase(job);
    }
    for (const auto& object : found->second.objects) {
        if (object.kind == formats::WorldObjectKind::level_crossing && object.uid == std::get<2>(key)) return &object;
    }
    return nullptr;
}

void CrossingView::start_sound(Crossing& crossing) {
    if (!bell_looked_up_) {
        bell_looked_up_ = true;
        // crossing.sms in the route's SOUND, else the global one.
        std::vector<core::VirtualPath> candidates;
        if (const auto folder = route_.resolve(std::string_view("SOUND"))) {
            if (auto file = folder->resolve(std::string_view("crossing.sms"))) candidates.push_back(*file);
        }
        if (const auto global = core::VirtualPath::parse("SOUND/crossing.sms")) candidates.push_back(*global);
        for (const auto& candidate : candidates) {
            if (!assets::exists(*vfs_, candidate)) continue;
            auto script = std::make_shared<formats::SoundScript>(formats::load_sound_script(*vfs_, candidate));
            if (!script->ok()) continue;
            bell_ = std::move(script);
            bell_path_ = candidate;
            break;
        }
    }
    if (!bell_ || crossing.sound) return;
    const auto* group = bell_->select_group(formats::SoundOwner::world);
    if (!group) return;
    auto lookup = [this](const std::string& name) -> std::shared_ptr<const audio::AudioClip> {
        const auto file = audio::find_sound_file(*vfs_, bell_path_, name);
        return file ? bank_.get(*file) : nullptr;
    };
    crossing.sound = std::make_unique<audio::SoundInstance>(bell_, *group, formats::SoundOwner::world, std::move(lookup),
                                                            static_cast<std::uint32_t>(crossing.object.uid * 2654435761u));
}

void CrossingView::update(const float elapsed, const std::vector<renderer::StreamedInstance>& visible,
                          const std::span<const SceneLists::Entry> entries, const std::vector<const simulation::Train*>& trains, const glm::vec3& listener, audio::VoiceSink* sink,
                          const float gain, const simulation::SpeedLimits* limits) {
    for (auto& [_, crossing] : crossings_) crossing.seen = false;
    for (const auto& entry : entries) {
        if (entry.index >= visible.size()) break;
        const auto& instance = visible[entry.index];
        if (instance.kind != formats::WorldObjectKind::level_crossing) continue;
        const Key key{instance.world_tile_x, instance.world_tile_z, instance.uid};
        auto found = crossings_.find(key);
        if (found == crossings_.end()) {
            const auto* object = world_object(key);
            if (!object) continue;
            found = crossings_.emplace(key, Crossing{.object = *object}).first;
            found->second.object.uid = ++last_number_;
            if (crossings_sim_) crossings_sim_->add(found->second.object);
        }
        found->second.seen = true;
        found->second.position = glm::vec3{instance.transform[3]};
    }
    // A crossing out of view goes quiet, but its block section stays: the
    // camera looking away must not open a crossing under a train.
    for (auto& [_, crossing] : crossings_) {
        if (crossing.seen) continue;
        if (crossing.sound && sink) crossing.sound->stop(*sink);
        crossing.sound.reset();
        crossing.triggers.clear();
    }

    if (crossings_sim_) {
        crossings_sim_->set_mode(crossing_mode());
        crossings_sim_->set_speed_limits(limits);
        crossings_sim_->update(trains, elapsed);
    }
    for (auto& [_, crossing] : crossings_) {
        const auto& object = crossing.object;
        const auto* info = crossings_sim_ ? crossings_sim_->info(object.uid) : nullptr;
        const bool closed = info && info->closed;
        const bool warned = info && info->warned;
        const bool was = crossing.closed || crossing.warned;
        const bool now = closed || warned;
        if (now && !was) crossing.triggers.push_back(3);
        if (!now && was) crossing.triggers.push_back(4);
        crossing.closed = closed;
        crossing.warned = warned;

        // A real barrier takes 7..9 s; the lights swing to and fro in 2 s
        // while warned (0x420E7C, PROBABLE times). RTS mode takes the
        // route's own LevelCrTiming value instead.
        const float gate_time = info && info->barrier_time > 0.0 ? static_cast<float>(info->barrier_time) : 8.0f;
        const float target = closed ? 1.0f : 0.0f;
        const float step = elapsed / gate_time;
        crossing.gates = crossing.gates < target ? (std::min)(target, crossing.gates + step) : (std::max)(target, crossing.gates - step);
        const float light_step = elapsed / 2.0f;
        if (warned) {
            if (crossing.lights_rising) {
                crossing.lights = (std::min)(1.0f, crossing.lights + light_step);
                if (crossing.lights >= 1.0f) crossing.lights_rising = false;
            } else {
                crossing.lights = (std::max)(0.0f, crossing.lights - light_step);
                if (crossing.lights <= 0.0f) crossing.lights_rising = true;
            }
        } else {
            crossing.lights = (std::max)(0.0f, crossing.lights - light_step);
            crossing.lights_rising = true;
        }

        // The bell: crossing.sms at the crossing, trigger 3 closing, 4 opening.
        if (!sink) continue;
        const float hearing = glm::distance(listener, crossing.position);
        if (hearing > 1500.0f) {
            if (crossing.sound) {
                crossing.sound->stop(*sink);
                crossing.sound.reset();
            }
            crossing.triggers.clear();
            continue;
        }
        start_sound(crossing);
        if (!crossing.sound) continue;
        audio::SoundInputs inputs{.camera = audio::SoundCamera::external, .position = crossing.position};
        inputs.gain = gain;
        inputs[formats::SoundVariable::distance] = hearing;
        // RTS gives the crossing's sound object flags 0x22 (0x4210D9): it
        // fades with distance by the Attenuation rule.
        inputs.fades_with_distance = true;
        inputs.discrete = crossing.triggers;
        crossing.sound->update(elapsed, inputs, *sink);
        crossing.triggers.clear();
    }
}

void CrossingView::stop_sound(audio::VoiceSink& sink) {
    for (auto& [_, crossing] : crossings_) {
        if (crossing.sound) crossing.sound->stop(sink);
        crossing.sound.reset();
    }
}

std::optional<std::vector<renderer::NodeAdjustment>> CrossingView::adjustments(const renderer::StreamedInstance& instance,
                                                                                renderer::ModelLibrary& library) {
    if (instance.kind != formats::WorldObjectKind::level_crossing) return std::nullopt;
    const auto found = crossings_.find(Key{instance.world_tile_x, instance.world_tile_z, instance.uid});
    if (found == crossings_.end()) return std::nullopt;
    const auto* model = library.find(instance.source_path);
    const auto* rig = model ? model->rig() : nullptr;
    if (!rig) return std::nullopt;
    std::vector<renderer::NodeAdjustment> nodes;
    for (std::size_t m = 0; m < rig->nodes.size(); ++m) {
        const auto& name = rig->nodes[m].name;
        // 0x420E7C: nodes named gate* are the gates, signal* the lights.
        const bool gate = starts_with_ignoring_case(name, "gate");
        const bool light = !gate && starts_with_ignoring_case(name, "signal");
        if (!gate && !light) continue;
        const float last = last_frame(*rig, static_cast<std::int32_t>(m));
        nodes.push_back({.matrix = static_cast<std::int32_t>(m), .frame = (gate ? found->second.gates : found->second.lights) * last});
    }
    // openRTS, as MSTS and Open Rails: a crossing's shape with neither gate*
    // nor signal* nodes swings every animated node as its gates. Pavlovsk's
    // depot gates rm_vorota2.s (nodes Box, Box.1; frame 0 across the track,
    // frame 1 open) stood shut while trains went through them. UNKNOWN
    // whether RTS does: the "gate" it compares with is in rts1.exe
    // (0x1E13FE, UTF-16), a fallback not seen.
    if (nodes.empty() && !rig->animations.empty()) {
        for (const auto& node : rig->animations.front().nodes) {
            if (node.matrix_index < 0 || (node.positions.empty() && node.rotations.empty())) continue;
            const float last = last_frame(*rig, node.matrix_index);
            nodes.push_back({.matrix = node.matrix_index, .frame = found->second.gates * last});
        }
    }
    return nodes;
}

std::uint8_t CrossingView::road_state(const std::uint32_t road_item) const {
    return crossings_sim_ ? static_cast<std::uint8_t>(crossings_sim_->state(road_item)) : 0;
}

float CrossingView::crossing_half_width(const std::uint32_t road_item) const {
    return crossings_sim_ ? static_cast<float>(crossings_sim_->half_width(road_item)) : 7.5f;
}

std::size_t CrossingView::closed() const noexcept {
    return crossings_sim_ ? crossings_sim_->closed_count() : 0;
}

} // namespace openrts::viewer
