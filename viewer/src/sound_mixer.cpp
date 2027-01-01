// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "sound_mixer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#include <imgui.h>

#include <openrts/ui/layout.hpp>

#include "ui_text.hpp"
#include "viewer_state.hpp"

namespace openrts::viewer {
namespace {

using audio::SoundCategory;

constexpr std::array<MixerChannel, audio::sound_category_count> channels{{
    {SoundCategory::own_train, "own_train", "Own train: the engine, the cars, the cab", 100, false},
    {SoundCategory::other_trains, "other_trains", "Other trains", 100, false},
    {SoundCategory::weather, "weather", "Weather: rain, snow, thunder", 100, false},
    {SoundCategory::surroundings, "surroundings", "Surroundings: the world's sounds, crossings, loading", 100, false},
    {SoundCategory::voice_general, "voice_general", "Voice chat: on the radio", 400, true},
    {SoundCategory::voice_dispatcher, "voice_dispatcher", "Voice chat: the dispatcher", 400, true},
    {SoundCategory::voice_nearby, "voice_nearby", "Voice chat: nearby (aloud, and in the same cab)", 400, true},
}};

struct Volumes {
    bool loaded = false;
    std::array<float, audio::sound_category_count> value{};
};

Volumes& volumes() {
    static Volumes v;
    if (!v.loaded) {
        v.loaded = true;
        // The voices' were the voice chat's one "others' voices" volume
        // before the mixer: "radio_volume" (100 % as 1 here), before it
        // "voice_volume" (half as loud at the same percent).
        float voices = 1.0f;
        if (const auto old = remembered("radio_volume"))
            voices = std::clamp(static_cast<float>(std::atof(old->c_str())) / 100.0f, 0.0f, 2.0f);
        else if (const auto older = remembered("voice_volume"))
            voices = std::clamp(static_cast<float>(std::atof(older->c_str())) / 200.0f, 0.0f, 2.0f);
        for (const auto& c : channels) {
            float value = c.voice ? voices : 1.0f;
            if (const auto set = remembered(std::string("mixer_") + c.key)) value = static_cast<float>(std::atof(set->c_str()));
            v.value[static_cast<std::size_t>(c.category)] = std::clamp(value, 0.0f, static_cast<float>(c.max_percent) / 100.0f);
        }
    }
    return v;
}

const MixerChannel* channel_of(const SoundCategory category) {
    for (const auto& c : channels)
        if (c.category == category) return &c;
    return nullptr;
}

} // namespace

std::span<const MixerChannel> mixer_channels() { return channels; }

float mixer_volume(const SoundCategory category) {
    const auto index = static_cast<std::size_t>(category);
    return index < audio::sound_category_count ? volumes().value[index] : 1.0f;
}

void set_mixer_volume(const SoundCategory category, const float volume, audio::AudioEngine* sound) {
    const auto* c = channel_of(category);
    if (!c) return;
    const float value = std::clamp(volume, 0.0f, static_cast<float>(c->max_percent) / 100.0f);
    volumes().value[static_cast<std::size_t>(category)] = value;
    char text[32];
    std::snprintf(text, sizeof text, "%.2f", value);
    remember(std::string("mixer_") + c->key, text);
    if (sound) sound->set_category_volume(category, value);
}

void apply_sound_mixer(audio::AudioEngine& sound) {
    for (const auto& c : channels) sound.set_category_volume(c.category, mixer_volume(c.category));
}

bool mixer_slider(const MixerChannel& channel, audio::AudioEngine* sound, const float width) {
    int percent = static_cast<int>(std::lround(mixer_volume(channel.category) * 100.0f));
    if (width != 0.0f) ImGui::SetNextItemWidth(width);
    const std::string id = std::string("##mixer_") + channel.key;
    if (!ImGui::SliderInt(id.c_str(), &percent, 0, channel.max_percent, "%d%%", ImGuiSliderFlags_AlwaysClamp)) return false;
    set_mixer_volume(channel.category, static_cast<float>(percent) / 100.0f, sound);
    return true;
}

namespace {

// The remembered value read once, then as set.
float& ducking_value() {
    static float value = [] {
        const auto set = remembered("mixer_voice_ducking");
        return std::clamp(set ? static_cast<float>(std::atof(set->c_str())) : 0.4f, 0.05f, 1.0f);
    }();
    return value;
}

} // namespace

float voice_ducking() { return ducking_value(); }

void set_voice_ducking(const float factor) {
    ducking_value() = std::clamp(factor, 0.05f, 1.0f);
    remember("mixer_voice_ducking", std::to_string(ducking_value()));
}

void draw_sound_mixer(audio::AudioEngine* sound, const bool voice_only, const float width) {
    for (const auto& c : channels) {
        if (voice_only && !c.voice) continue;
        ui::wrapped_text(tr(c.label));
        mixer_slider(c, sound, width);
    }
    // The other sounds while someone talks: 100 % leaves them as they are.
    ui::wrapped_text(tr("While someone talks (on the radio, the dispatcher, nearby): the train, the weather and the world at"));
    int percent = static_cast<int>(std::lround(voice_ducking() * 100.0f));
    if (width > 0.0f) ImGui::SetNextItemWidth(width);
    if (ImGui::SliderInt("##mixer_voice_ducking", &percent, 5, 100, percent >= 100 ? tr("100%% (not lowered)") : "%d%%"))
        set_voice_ducking(static_cast<float>(percent) / 100.0f);
}

} // namespace openrts::viewer
