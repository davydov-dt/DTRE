// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "retarder_sounds.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>

#include <glm/geometric.hpp>

#include <openrts/assets/model_loader.hpp>
#include <openrts/formats/sound.hpp>
#include <openrts/simulation/track_traveller.hpp>

#include "ui_text.hpp"
#include "viewer_state.hpp"

namespace openrts::viewer {
namespace {

// Heard within this (m); farther its sound stops.
constexpr float hearing_range = 800.0f;
// The setting unchanged this long (s): it stopped changing (trigger 4).
constexpr float still_after = 0.25f;

// The scene's place of a route position.
glm::vec3 local(const formats::RoutePosition& origin, const formats::RoutePosition& at) {
    constexpr double tile = 2048.0;
    return {static_cast<float>((at.tile_x - origin.tile_x) * tile + at.x - origin.x), static_cast<float>(at.y - origin.y),
            static_cast<float>((at.tile_z - origin.tile_z) * tile + at.z - origin.z)};
}

} // namespace

const char* default_retarder_script() noexcept {
    // The squeal while a car rolls through it braked, louder the faster
    // (none standing); the release once it is let go to 0.
    return R"(SIMISA@@@@@@@@@@JINX0x1t______
Tr_SMS (
    ScalabiltyGroup ( 0
        Activation ( ExternalCam ( ) CabCam ( ) PassengerCam ( ) Distance ( 800 ) )
        Deactivation ( Distance ( 820 ) )
        Volume ( 1.0 )
        Streams ( 2
            Stream (
                Priority ( 5 )
                Triggers ( 2
                    Discrete_Trigger ( 5 StartLoopRelease ( 1 File ( "retarder_brake.wav" -1 ) SelectionMethod ( SequentialSelection ) ) )
                    Discrete_Trigger ( 6 ReleaseLoopRelease ( ) )
                )
                VolumeCurve ( SpeedControlled CurvePoints ( 4 0 0 0.3 0.35 1.5 0.85 4 1.0 ) Granularity ( 0.01 ) )
            )
            Stream (
                Priority ( 5 )
                Volume ( 0.7 )
                Triggers ( 1
                    Discrete_Trigger ( 7 PlayOneShot ( 1 File ( "retarder_release.wav" -1 ) SelectionMethod ( SequentialSelection ) ) )
                )
            )
        )
    )
)
)";
}

std::vector<RetarderCar> retarder_cars(const std::vector<const simulation::Train*>& trains) {
    std::vector<RetarderCar> cars;
    for (const auto* train : trains) {
        if (!train) continue;
        const auto& states = train->cars();
        const auto centres = train->car_centres();
        for (std::size_t i = 0; i < centres.size() && i < states.size(); ++i)
            cars.push_back({.node = centres[i].node(), .offset = centres[i].offset(), .speed = std::abs(states[i].velocity)});
    }
    return cars;
}

RetarderHearing hear_retarder(const simulation::Retarders& retarders, const simulation::Retarders::Retarder& retarder,
                              const std::span<const RetarderCar> cars, const float share) {
    RetarderHearing out;
    const auto& points = retarders.points();
    bool any = false;
    for (std::size_t p = retarder.first; p < retarder.first + retarder.count && p < points.size(); ++p) {
        out.setting = (std::max)(out.setting, points[p].setting);
        out.set_force = (std::max)(out.set_force, points[p].force);
        any = any || (points[p].placed && points[p].force > 0.0f);
    }
    if (!any) return out;
    for (const auto& car : cars) {
        float force = 0.0f;
        for (std::size_t p = retarder.first; p < retarder.first + retarder.count && p < points.size(); ++p) {
            if (!points[p].placed || points[p].force <= 0.0f) continue;
            if (const auto d = retarders.distance(p, car.node, car.offset))
                force += simulation::Retarders::force_at_distance(points[p], *d);
        }
        if (force <= 0.0f || force < share * out.set_force) continue;
        ++out.braked;
        if (out.braked == 1 || car.speed > out.speed) {
            out.speed = car.speed;
            out.car_force = force;
        }
    }
    return out;
}

void retarder_triggers(RetarderTriggerState& state, const RetarderHearing& now, const float elapsed, std::vector<std::uint32_t>& out) {
    constexpr float step = 1e-3f;
    const bool rose = now.setting > state.setting + step;
    const bool fell = now.setting < state.setting - step;
    if (rose || fell) {
        out.push_back(rose ? 1u : 2u);
        if (!state.changing) out.push_back(3u);
        state.changing = true;
        state.still = 0.0f;
        if (fell && now.setting <= 0.0f) out.push_back(retarder_released_trigger);
        state.setting = now.setting;
    } else if (state.changing) {
        state.still += elapsed;
        if (state.still >= still_after) {
            out.push_back(4u);
            state.changing = false;
        }
    }
    if (now.braked > 0 && state.braked == 0) out.push_back(5u);
    if (now.braked == 0 && state.braked > 0) out.push_back(6u);
    state.braked = now.braked;
}

RetarderSounds::RetarderSounds(std::shared_ptr<const core::Vfs> vfs, core::VirtualPath route)
    : vfs_(std::move(vfs)), route_(std::move(route)), bank_(vfs_) {}

RetarderSounds::~RetarderSounds() = default;

const RetarderSounds::Script* RetarderSounds::script_for(const simulation::Retarders::Retarder& retarder) {
    const std::string key = retarder.sound;
    if (const auto it = scripts_.find(key); it != scripts_.end()) return it->second.get();
    auto made = std::make_unique<Script>();
    if (!retarder.sound.empty()) {
        // Its Sound: the route's SOUND, else the global one (as crossing.sms).
        std::vector<core::VirtualPath> candidates;
        if (const auto folder = route_.resolve(std::string_view("SOUND"))) {
            if (auto file = folder->resolve(retarder.sound)) candidates.push_back(*file);
        }
        if (const auto global = core::VirtualPath::parse("SOUND")) {
            if (auto file = global->resolve(retarder.sound)) candidates.push_back(*file);
        }
        for (const auto& candidate : candidates) {
            if (!assets::exists(*vfs_, candidate)) continue;
            auto script = std::make_shared<formats::SoundScript>(formats::load_sound_script(*vfs_, candidate));
            if (!script->ok()) {
                std::cout << trf("track retarder sound %s: %s", candidate.str().c_str(), script->error.c_str()) << std::endl;
                break;
            }
            made->script = std::move(script);
            made->path = candidate;
            break;
        }
        if (!made->script) std::cout << trf("track retarder sound %s: not found", retarder.sound.c_str()) << std::endl;
    } else {
        made->own = true;
        made->path = *core::VirtualPath::parse("SOUND/OPENRTS/RETARDER/retarder.sms");
        if (assets::exists(*vfs_, made->path)) {
            auto script = std::make_shared<formats::SoundScript>(formats::load_sound_script(*vfs_, made->path));
            if (script->ok()) made->script = std::move(script);
            else std::cout << trf("track retarder sound %s: %s", made->path.str().c_str(), script->error.c_str()) << std::endl;
        }
        if (!made->script) made->script = std::make_shared<formats::SoundScript>(formats::parse_sound_script(default_retarder_script()));
        const bool clips = audio::find_sound_file(*vfs_, made->path, "retarder_brake.wav").has_value();
        std::cout << (clips ? tr("track retarders: openRTS's sound (SOUND/OPENRTS/RETARDER)")
                            : tr("track retarders: no SOUND/OPENRTS/RETARDER/retarder_brake.wav in the content (a mod's), silent"))
                  << std::endl;
    }
    return scripts_.emplace(key, std::move(made)).first->second.get();
}

void RetarderSounds::update(const float elapsed, const simulation::Retarders& retarders, const std::vector<const simulation::Train*>& trains,
                            const formats::RoutePosition& origin, const glm::vec3& listener, audio::VoiceSink* sink, const float gain) {
    // The cars only while some retarder brakes and only those near one heard.
    std::vector<RetarderCar> cars;
    bool cars_taken = false;
    for (const auto& retarder : retarders.retarders()) {
        auto& state = states_[retarder.id];
        const auto position = local(origin, retarder.position);
        const float distance = glm::distance(listener, position);
        const bool near = sink && distance <= hearing_range;
        const auto* script = near ? script_for(retarder) : nullptr;
        RetarderHearing now;
        if (near && retarders.active()) {
            if (!cars_taken) {
                cars = retarder_cars(trains);
                cars_taken = true;
            }
            now = hear_retarder(retarders, retarder, cars, script && script->own ? own_script_braked_share : 0.0f);
        } else {
            now = hear_retarder(retarders, retarder, {});
        }
        if (!state.seen) {
            // As it stands when first seen: no triggers for it.
            state.seen = true;
            state.triggers.setting = now.setting;
        }
        retarder_triggers(state.triggers, now, elapsed, state.pending);
        // OPENRTS_RETARDER_TRACE (automated runs): each one's triggers.
        // NOLINTNEXTLINE(concurrency-mt-unsafe): read once
        static const bool trace = std::getenv("OPENRTS_RETARDER_TRACE") != nullptr;
        if (trace && !state.pending.empty()) {
            std::cout << "retarder " << retarder.id << ": triggers";
            for (const auto code : state.pending) std::cout << ' ' << code;
            std::cout << ", " << now.braked << " cars braked, " << now.speed << " m/s, " << now.car_force << " N, " << distance << " m away"
                      << std::endl;
        }
        const bool allowed = script && script->script && (!script->own || sound_extras().track_retarders);
        if (!allowed) {
            if (state.sound && sink) state.sound->stop(*sink);
            state.sound.reset();
            state.pending.clear();
            // Back in earshot: the cars braked then start its loop again.
            state.triggers.braked = 0;
            continue;
        }
        if (!state.sound) {
            const auto* group = script->script->select_group(formats::SoundOwner::world);
            if (!group) {
                state.pending.clear();
                continue;
            }
            auto lookup = [this, path = script->path](const std::string& name) -> std::shared_ptr<const audio::AudioClip> {
                const auto file = audio::find_sound_file(*vfs_, path, name);
                return file ? bank_.get(*file) : nullptr;
            };
            state.sound = std::make_unique<audio::SoundInstance>(script->script, *group, formats::SoundOwner::world, std::move(lookup),
                                                                 retarder.id * 2654435761u + 7u);
        }
        audio::SoundInputs inputs{.camera = audio::SoundCamera::external, .position = position};
        inputs.gain = gain;
        inputs[formats::SoundVariable::distance] = distance;
        inputs[formats::SoundVariable::speed] = now.speed;
        inputs[formats::SoundVariable::variable1] = now.setting;
        inputs[formats::SoundVariable::variable2] = now.car_force;
        inputs[formats::SoundVariable::variable3] = now.set_force;
        // As a world object's sound (level crossings, .ws): it fades with
        // the distance by its Attenuation (PROBABLE for RTS's retarders).
        inputs.fades_with_distance = true;
        inputs.discrete = state.pending;
        state.sound->update(elapsed, inputs, *sink);
        state.pending.clear();
    }
}

void RetarderSounds::stop(audio::VoiceSink& sink) {
    for (auto& [_, state] : states_) {
        if (state.sound) state.sound->stop(sink);
        state.sound.reset();
        state.pending.clear();
        state.triggers.braked = 0;
    }
}

std::size_t RetarderSounds::heard() const noexcept {
    return static_cast<std::size_t>(std::count_if(states_.begin(), states_.end(), [](const auto& item) { return item.second.sound != nullptr; }));
}

} // namespace openrts::viewer
