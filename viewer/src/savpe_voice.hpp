// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <openrts/audio/announcer.hpp>
#include <openrts/audio/audio_engine.hpp>
#include <openrts/audio/sound_bank.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/simulation/savpe.hpp>
#include <openrts/simulation/savpe_timetable.hpp>

namespace openrts::core {
class Vfs;
}
namespace openrts::simulation {
class Train;
class TrackNetwork;
}

namespace openrts::viewer {

// The САВПЭ's key beep when its library has no SAVPE_PICK.wav (the file its
// script plays on a key, trigger 3499): a short pip, made here.
[[nodiscard]] std::shared_ptr<const audio::AudioClip> make_savpe_beep();

// openRTS's САВПЭ in the game (docs/savpe.md, stage 2): the device
// (simulation::SavpeDevice) on the driven train's route, its voice from the
// installed САВПЭ's script (Usavp.sms: the files of the stops' names and the
// common phrases) and the route's own voices over it (sound files named by
// the stops, simulation::savpe_voice_stops), each announcement's files
// played one after another in the cab, as the salon's speaker heard there.
class SavpeVoice {
public:
    // The train and its route: made anew when either changes.
    struct Setup {
        std::uint64_t train{};
        const simulation::TrainRoute* route = nullptr;
        // The САВПЭ's AuxLibrarySound; none: a passenger train without a
        // САВПЭ in its cab, its timetable alone, nothing said.
        core::VirtualPath script;
        std::string route_folder; // the route's folder's name: its own voices (simulation::savpe_own_voice_folders)
        // A timetable made in the game (stage 4): its ticked stops only, its
        // times; `timetable_version` tells a new one.
        const simulation::SavpeTimetable* timetable = nullptr;
        std::uint64_t timetable_version = 0;
        // The train's number entered on its keys (a timetable's own wins):
        // the installed САВПЭ's recordings of that train voice it where they
        // fit (simulation::savpe_fit_recording, testers 2026-12-21).
        std::uint32_t number = 0;
    };
    [[nodiscard]] bool fits(const Setup& setup) const noexcept {
        return other_route(setup) && setup.route == route_ && (!setup.route || setup.route->made == route_made_);
    }
    // All as it was made for but, may be, the route.
    [[nodiscard]] bool other_route(const Setup& setup) const noexcept {
        return made_ && setup.train == train_ && setup.script == script_path_ && setup.timetable_version == timetable_version_ &&
               setup.number == number_;
    }
    // Made for the same train on another route (its path edited on the way):
    // it goes on where `before` was, what is being said said to its end
    // (SavpeDevice::carry_on, whose stops it gives).
    std::vector<int> carry_on(SavpeVoice&& before);
    // The stops on the route and their voices; `log` gets a line of it.
    void make(const Setup& setup, const simulation::TrackNetwork& network, const core::Vfs& vfs, std::string& log);

    // One frame: the leading end along the route (none: off it), the
    // train's coordinate (km, -1 unknown: the way off the route), its speed.
    // The announcements' files are played one after another in the cab at
    // full volume in the own train's category (audio::Announcer).
    void update(std::optional<double> at, float km, float speed, float dt, audio::AudioEngine* sound, audio::SoundBank* bank,
                const core::Vfs& vfs);
    void stop(audio::AudioEngine& sound);
    // Its power (the cab's «Сеть», each frame; told in the log when it
    // changes): off, nothing is said (SavpeDevice::set_power).
    void set_power(bool on);
    // Driven by the cab's ПУСК or its informer's button (SavpeDevice::set_keyed), kept when made anew.
    void set_keyed(bool keyed);
    // ПУСК taken by the screen (SavpePanel::press, which counts from it), or
    // the informer's button: the first one the welcome; the next stop comes
    // by its timer (SavpeDevice::go).
    void go(const core::Vfs& vfs);
    // The game's clock and ТЕСТ's pause, each frame: the next stop's timer
    // (SavpeDevice::set_departures).
    void set_clock(double seconds) noexcept { device_.set_clock(seconds); }
    void set_paused(bool paused) noexcept { device_.set_paused(paused); }
    // The train chosen on the keys (SavpeDevice::chosen): its welcome comes with the next update.
    void chosen() noexcept { device_.chosen(); }
    [[nodiscard]] const audio::Announcer& announcer() const noexcept { return announcer_; }
    // The loudspeaker its announcements are heard through.
    void set_speaker(audio::SpeakerWear wear) noexcept { announcer_.set_speaker(wear); }

    [[nodiscard]] const simulation::SavpeDevice& device() const noexcept { return device_; }
    // No САВПЭ in the cab: the stops and the timetable alone (Setup::script).
    [[nodiscard]] bool silent() const noexcept { return script_path_.empty(); }
    // Every stop of the route (a timetable's ticks aside), each one's far
    // end along the route, the voices' line (-1 none): the timetable maker's.
    [[nodiscard]] const std::vector<simulation::SavpeStop>& all_stops() const noexcept { return all_stops_; }
    [[nodiscard]] const std::vector<double>& all_along() const noexcept { return all_along_; }
    [[nodiscard]] int line() const noexcept { return line_; }
    // Its line's odd trains' way (SavpeVoiceLine::odd_direction), 0 not known.
    [[nodiscard]] int odd_direction() const noexcept { return odd_direction_; }
    // Where the stops' voices come from and which have none, for the Train
    // window and the timetable maker (translated, a line or a few).
    [[nodiscard]] const std::string& voices_text() const noexcept { return voices_text_; }
    // The route's voices for the timetable maker, the main one first
    // (simulation::savpe_voice_choices; the script read again: on a click).
    [[nodiscard]] std::vector<simulation::SavpeVoiceChoice> voice_choices(const core::Vfs& vfs) const;
    // The train's voices in a line (translated; empty without a number):
    // its own recordings, why they are not used, or that nothing voices it.
    // The САВПЭ timetable window's.
    [[nodiscard]] const std::string& train_voices() const noexcept { return train_voices_; }
    // The train whose own recordings it says (0: none).
    [[nodiscard]] std::uint32_t recorded() const noexcept { return recorded_; }
    [[nodiscard]] std::size_t voiced() const noexcept { return voiced_; }
    // The installed САВПЭ's codes of its stops' announcements (its
    // script's timetables): a Usavp.dll kept for an ИТП is not heard saying
    // them over openRTS's.
    [[nodiscard]] const std::vector<std::uint32_t>& announcement_codes() const noexcept { return announcement_codes_; }
    // The timetable's times at the device's stops (s of the day, -1 none;
    // empty: no timetable).
    [[nodiscard]] const std::vector<double>& arrival() const noexcept { return arrival_; }
    [[nodiscard]] const std::vector<double>& departure() const noexcept { return departure_; }
    // The path's stops the timetable goes through without standing, with a
    // time for each (SavpeTimetableStop::passing), in the path's order: the
    // timetable window's alone, nothing is said there.
    struct Pass {
        std::size_t before{}; // the device's stop it lies before
        std::size_t stop{};   // of all_stops
        double passing{};     // s of the day
    };
    [[nodiscard]] const std::vector<Pass>& passes() const noexcept { return passes_; }
    // The device's stops' platform lengths, m.
    [[nodiscard]] std::vector<double> lengths() const {
        std::vector<double> out;
        for (const auto& s : device_.stops()) out.push_back(s.length);
        return out;
    }
    // The place it went by last (the leading end along the route, or by the coordinate).
    [[nodiscard]] std::optional<double> place() const noexcept { return place_; }
    // The train's leading end in metres along the whole route (none: off
    // it), from its leg on: the route of a path the player was put on,
    // which the dispatcher does not follow.
    [[nodiscard]] std::optional<double> locate(const simulation::Train& train);
    // The same on one leg, near `head` along it (the dispatcher's place on
    // the route it follows; a leg may pass a track twice).
    [[nodiscard]] std::optional<double> locate_on(std::size_t leg, double head, const simulation::Train& train);
    // The train's front leads along the route, as locate or locate_on found last.
    [[nodiscard]] bool front_leads() const noexcept { return front_leads_; }
    // The platforms ahead of the train, its leading end at `place` metres
    // along the route, through the switches as they lie: the stops near
    // take theirs there (simulation::SavpeDevice::set_platforms; twice a
    // second). `log` gets a line for each stop whose platform changed.
    void find_platforms(const simulation::TrackNetwork& network, const simulation::Train& train, double place, bool front_leads, std::string& log);
    // Metres along the whole route of a place on one of its legs.
    [[nodiscard]] double along(std::size_t leg, double distance) const noexcept {
        return (leg < leg_start_.size() ? leg_start_[leg] : 0.0) + distance;
    }
    // The last announcement's words as the files say them (the log, tests).
    [[nodiscard]] const std::vector<std::string>& said() const noexcept { return said_; }

private:
    bool made_ = false;
    std::uint64_t train_{};
    const simulation::TrainRoute* route_ = nullptr;
    std::uint64_t route_made_ = 0; // its number (TrainRoute::made): an edited path's route may lie at the same address
    core::VirtualPath script_path_;
    core::VirtualPath folder_; // the script's folder: its files' paths start there
    std::string route_folder_;
    simulation::SavpeDevice device_;
    std::uint64_t timetable_version_ = 0;
    std::uint32_t number_ = 0, recorded_ = 0;
    std::string train_voices_;
    std::vector<simulation::SavpeStop> all_stops_;
    std::vector<double> all_along_, arrival_, departure_;
    std::vector<Pass> passes_;
    int line_ = -1;
    int odd_direction_ = 0;
    std::optional<double> place_;
    std::vector<double> leg_start_;
    std::size_t leg_ = 0, span_hint_ = 0; // locate's
    bool front_leads_ = true;
    [[nodiscard]] std::optional<double> leading_end(std::size_t leg, const simulation::Train& train, std::size_t hint, std::size_t* span);
    void announce(const std::vector<simulation::SavpeAnnouncement>& said, const core::Vfs& vfs);
    audio::Announcer announcer_; // the files still to say, the one heard
    bool keyed_ = false;
    std::vector<std::string> said_;
    std::string voices_text_;
    std::string welcome_missing_; // why the welcome cannot be said (empty: it can)
    std::size_t voiced_ = 0;
    std::vector<std::uint32_t> announcement_codes_;
    // OPENRTS_SOUND_TRACE: the voice traced, the output's level while it
    // plays and before it.
    audio::VoiceId trace_voice_{};
    std::string trace_file_;
    double trace_sum_ = 0.0, trace_peak_ = 0.0, trace_quiet_sum_ = 0.0;
    std::size_t trace_frames_ = 0, trace_quiet_frames_ = 0;
    std::uint64_t trace_from_ = 0, trace_last_frames_ = 0;
};

} // namespace openrts::viewer
