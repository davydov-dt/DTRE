#pragma once

#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <vector>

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
        core::VirtualPath script; // the САВПЭ's AuxLibrarySound
        std::string route_folder; // the route's folder's name: its own voices (simulation::savpe_own_voice_folders)
        // A timetable made in the game (stage 4): its ticked stops only, its
        // times; `timetable_version` tells a new one.
        const simulation::SavpeTimetable* timetable = nullptr;
        std::uint64_t timetable_version = 0;
    };
    [[nodiscard]] bool fits(const Setup& setup) const noexcept {
        return made_ && setup.train == train_ && setup.route == route_ && setup.script == script_path_ &&
               setup.timetable_version == timetable_version_;
    }
    // The stops on the route and their voices; `log` gets a line of it.
    void make(const Setup& setup, const simulation::TrackNetwork& network, const core::Vfs& vfs, std::string& log);

    // One frame: the leading end along the route (none: off it), the
    // train's coordinate (km, -1 unknown: the way off the route), its speed.
    // `speaking`: the device has power (its «Сеть»); without it nothing is said.
    void update(std::optional<double> at, float km, float speed, float dt, audio::AudioEngine* sound, audio::SoundBank* bank,
                const core::Vfs& vfs, bool speaking = true);
    void stop(audio::AudioEngine& sound);

    [[nodiscard]] const simulation::SavpeDevice& device() const noexcept { return device_; }
    // Every stop of the route (a timetable's ticks aside), each one's far
    // end along the route, the voices' line (-1 none): the timetable maker's.
    [[nodiscard]] const std::vector<simulation::SavpeStop>& all_stops() const noexcept { return all_stops_; }
    [[nodiscard]] const std::vector<double>& all_along() const noexcept { return all_along_; }
    [[nodiscard]] int line() const noexcept { return line_; }
    // Where the stops' voices come from and which have none, for the Train
    // window and the timetable maker (translated, a line or a few).
    [[nodiscard]] const std::string& voices_text() const noexcept { return voices_text_; }
    [[nodiscard]] std::size_t voiced() const noexcept { return voiced_; }
    // The installed САВПЭ's codes of its stops' announcements (its
    // script's timetables): a Usavp.dll kept for an ИТП is not heard saying
    // them over openRTS's.
    [[nodiscard]] const std::vector<std::uint32_t>& announcement_codes() const noexcept { return announcement_codes_; }
    // The timetable's times at the device's stops (s of the day, -1 none;
    // empty: no timetable).
    [[nodiscard]] const std::vector<double>& arrival() const noexcept { return arrival_; }
    [[nodiscard]] const std::vector<double>& departure() const noexcept { return departure_; }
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
    core::VirtualPath script_path_;
    core::VirtualPath folder_; // the script's folder: its files' paths start there
    simulation::SavpeDevice device_;
    std::uint64_t timetable_version_ = 0;
    std::vector<simulation::SavpeStop> all_stops_;
    std::vector<double> all_along_, arrival_, departure_;
    int line_ = -1;
    std::optional<double> place_;
    std::vector<double> leg_start_;
    std::size_t leg_ = 0, span_hint_ = 0; // locate's
    std::deque<core::VirtualPath> queue_; // files still to play, in order
    audio::VoiceId playing_{};
    std::vector<std::string> said_;
    std::string voices_text_;
    std::size_t voiced_ = 0;
    std::vector<std::uint32_t> announcement_codes_;
    bool told_off_ = false; // "switched off, not announced" told (till the power comes)
};

} // namespace openrts::viewer
