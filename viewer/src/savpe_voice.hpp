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

namespace openrts::core {
class Vfs;
}
namespace openrts::simulation {
class Train;
class TrackNetwork;
}

namespace openrts::viewer {

// openRTS's САВПЭ in the game (docs/savpe.md, stage 2): the device
// (simulation::SavpeDevice) on the driven train's route, its voice from the
// installed САВПЭ's script (Usavp.sms: the files of the stops' names and the
// common phrases), each announcement's files played one after another in
// the cab, as the salon's speaker heard there.
class SavpeVoice {
public:
    // The train and its route: made anew when either changes.
    struct Setup {
        std::uint64_t train{};
        const simulation::TrainRoute* route = nullptr;
        core::VirtualPath script; // the САВПЭ's AuxLibrarySound
    };
    [[nodiscard]] bool fits(const Setup& setup) const noexcept {
        return made_ && setup.train == train_ && setup.route == route_ && setup.script == script_path_;
    }
    // The stops on the route and their voices; `log` gets a line of it.
    void make(const Setup& setup, const simulation::TrackNetwork& network, const core::Vfs& vfs, std::string& log);

    // One frame: the leading end along the route (none: off it), the
    // train's coordinate (km, -1 unknown: the way off the route), its speed.
    void update(std::optional<double> at, float km, float speed, float dt, audio::AudioEngine* sound, audio::SoundBank* bank,
                const core::Vfs& vfs);
    void stop(audio::AudioEngine& sound);

    [[nodiscard]] const simulation::SavpeDevice& device() const noexcept { return device_; }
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
    std::vector<double> leg_start_;
    std::size_t leg_ = 0, span_hint_ = 0; // locate's
    std::deque<core::VirtualPath> queue_; // files still to play, in order
    audio::VoiceId playing_{};
    std::vector<std::string> said_;
};

} // namespace openrts::viewer
