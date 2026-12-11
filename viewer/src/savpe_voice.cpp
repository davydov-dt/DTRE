#include "savpe_voice.hpp"

#include <algorithm>
#include <iostream>

#include <openrts/assets/model_loader.hpp>
#include <openrts/formats/sound.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train.hpp>
#include <openrts/simulation/train_route.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::viewer {

void SavpeVoice::make(const Setup& setup, const simulation::TrackNetwork& network, const core::Vfs& vfs, std::string& log) {
    made_ = true;
    train_ = setup.train;
    route_ = setup.route;
    script_path_ = setup.script;
    folder_ = setup.script.parent();
    queue_.clear();
    said_.clear();
    device_ = {};
    leg_ = span_hint_ = 0;
    if (!route_ || !route_->ok()) return;
    const auto script = assets::exists(vfs, setup.script) ? formats::load_sound_script(vfs, setup.script) : formats::SoundScript{};
    const auto lines = simulation::savpe_voice_lines(script);
    auto stops = simulation::savpe_stops(network, *route_);
    const int line = simulation::match_savpe_voices(stops, lines);
    // Each stop's far end in metres along the whole route.
    leg_start_.clear();
    double start = 0.0;
    for (const auto& leg : route_->legs) {
        leg_start_.push_back(start);
        start += leg.length();
    }
    std::vector<double> along;
    std::size_t voiced = 0;
    for (const auto& s : stops) {
        along.push_back(this->along(s.leg, s.far));
        voiced += s.arrival.empty() && s.voice.empty() ? 0 : 1;
    }
    const auto count = stops.size();
    const int number = line >= 0 ? static_cast<int>(lines[static_cast<std::size_t>(line)].route) : -1;
    device_ = simulation::SavpeDevice(std::move(stops), std::move(along), line >= 0 ? &lines[static_cast<std::size_t>(line)] : nullptr);
    log = ui::trf("openRTS's САВПЭ: %zu stops on the route, %zu with a voice (line %d)", count, voiced, number);
}

std::optional<double> SavpeVoice::locate(const simulation::Train& train) {
    if (!route_ || !train.placed()) return std::nullopt;
    const auto front = train.front_end();
    const auto rear = train.rear_end();
    // Its leg, else a later one (after a reverse point).
    for (auto leg = leg_; leg < route_->legs.size(); ++leg) {
        const auto& l = route_->legs[leg];
        std::size_t hint = leg == leg_ ? span_hint_ : 0;
        std::optional<double> at_front, at_rear;
        if (front) at_front = l.locate(front->node(), front->offset(), hint, &hint);
        if (rear) at_rear = l.locate(rear->node(), rear->offset(), hint);
        if (!at_front && !at_rear) continue;
        leg_ = leg;
        span_hint_ = hint;
        const double head = at_front && at_rear ? (std::max)(*at_front, *at_rear) : at_front ? *at_front : *at_rear;
        return along(leg, head);
    }
    return std::nullopt;
}

void SavpeVoice::update(const std::optional<double> at, const float km, const float speed, const float dt, audio::AudioEngine* sound,
                        audio::SoundBank* bank, const core::Vfs& vfs) {
    if (!made_) return;
    // Off the route: on by the coordinate, as the old САВПЭ by its picket.
    auto place = at;
    if (!place && km >= 0.0f) place = device_.along_by_km(km);
    for (const auto& a : device_.update(place, speed, dt)) {
        if (a.files.empty()) continue; // a name without a voice: nothing said
        said_ = a.files;
        std::string words;
        for (const auto& f : a.files) {
            if (const auto path = folder_.resolve(f)) queue_.push_back(*path);
            words += (words.empty() ? "" : " + ") + f;
        }
        const auto& stop = a.stop < device_.stops().size() ? device_.stops()[a.stop].name : std::string();
        std::cout << ui::trf("САВПЭ (%s): %s", stop.c_str(), words.c_str()) << '\n';
    }
    // One file after another (silent, --no-sound: told only).
    if (!sound || !bank) {
        queue_.clear();
        return;
    }
    if (playing_ && sound->playing(playing_)) return;
    if (playing_) {
        sound->release(playing_);
        playing_ = 0;
    }
    while (!queue_.empty()) {
        const auto path = queue_.front();
        queue_.pop_front();
        if (!assets::exists(vfs, path)) continue;
        if (auto clip = bank->get(path)) {
            playing_ = sound->play(std::move(clip), audio::VoicePlayback::once, audio::VoiceSpace::flat);
            if (playing_) break;
        }
    }
}

void SavpeVoice::stop(audio::AudioEngine& sound) {
    if (playing_) sound.stop(playing_);
    playing_ = 0;
    queue_.clear();
}

} // namespace openrts::viewer
