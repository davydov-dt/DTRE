// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A console's sound: its bells (which of them ring now, what each sounds
// like), the selector's voice as the console sees it, and the user's
// setting. No device here: the АРМ plays and records through openrts_audio
// (arm/src/sound.cpp); a workplace in the game's window and the tests have
// no player and stay silent.
//
// The bells:
//   approach   a train of the signal's direction has come onto the approach
//              to an entry signal of the ДСП's own station: one burst for
//              each train, at the moment it comes (testers, 2026-12-18: not
//              all the time it is there). The «Звонок приближения» of the
//              console is lit as long as the train is on the approach.
//   home       ... and that train has passed the signal in front of the entry
//              signal (it is on the section right before the entry signal):
//              another burst, of another sound (testers, 2026-12-09). An
//              approach of one section has this one alone.
//   neighbour  a neighbouring station's call rings on the selector and is
//              not answered yet.
//   dnc        the ДНЦ's call of this one station rings here.
//   circular   the ДНЦ's «Циркуляр» rings here: his call of every ДСП at once.
//
// The sounds are synthesized (no recordings): an electric bell with a hammer
// (one burst) for the approach, a telephone's two gongs for a neighbour, the
// selector's tone calls for the ДНЦ (two tones for one station, three
// rising tones, each longer, for the circular).
//
// The voice (signalling/session.hpp, the selector): a console's microphone
// is on only while a talk button is held; its 20 ms Opus frames go to the
// server, which relays them to the people in the same talk (the ДНЦ's
// channel: everybody in it; a line of two neighbours: the other one).

#include <openrts/signalling/session.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::dispatch {

// The approach bell of a station: the entry signal and the train coming to
// it (the first such signal in the station's order); none: nothing comes.
struct ApproachBell {
    signalling::SignalId signal = signalling::SignalId::none;
    const signalling::TrainMark* train = nullptr;
};
[[nodiscard]] std::optional<ApproachBell> approach_bell(const signalling::Infrastructure& infra, const signalling::State& state, signalling::StationId station);

struct Bells {
    bool approach = false; // a train has just come onto the approach: one burst begins, and plays to its end
    // The selector's calls: each rings while it is true.
    bool neighbour = false;
    bool dnc = false;
    bool circular = false;
    bool home = false; // a train has just taken the section right before the entry signal: one burst, of its own sound
    [[nodiscard]] bool any() const noexcept { return approach || neighbour || dnc || circular || home; }
    friend bool operator==(const Bells&, const Bells&) = default;
};
// The selector's calls that ring at a console now.
[[nodiscard]] Bells calls_now(const signalling::VoiceState& voice);

// The approach bell's moment: once for each train, when it comes onto the
// approach to an entry signal of the console's station (a train of the
// signal's direction; two trains on one section are two bells). What is
// already there when the console sits does not ring. The section right
// before the entry signal (its approach's first) has a bell of its own.
class ApproachWatch {
public:
    struct Rings {
        bool approach = false; // a train came onto the approach, farther than its last section
        bool home = false;     // a train took the last section, right before the entry signal
        [[nodiscard]] bool any() const noexcept { return approach || home; }
    };
    // Once a frame. `seat`: the station whose ДСП this console is; none (a
    // ДНЦ, a looker-on): no bell. `state`: null while the console has none
    // yet. `now`: seconds. What has come since the last call.
    Rings step(const signalling::Infrastructure& infra, const signalling::State* state, signalling::StationId seat, double now);

private:
    struct Coming {
        signalling::SignalId signal = signalling::SignalId::none;
        signalling::TrainId train = signalling::TrainId::none;
        double seen = 0.0;
        bool home = false; // it has been on the section right before the signal
    };
    signalling::StationId seat_ = signalling::StationId::none;
    bool primed_ = false;         // the first look is done: what it found has had its bell
    std::vector<Coming> coming_; // the trains on the approach (kept a few seconds after: a train lost for a moment is the same train)
};

enum class Bell : std::uint8_t { approach, neighbour, dnc, circular, home };
inline constexpr std::size_t bell_count = 5;
// One period of a bell, to be looped: mono samples at `rate`, within ±1;
// it begins and ends in silence.
[[nodiscard]] std::vector<float> bell_samples(Bell bell, std::uint32_t rate);

struct SoundSettings {
    bool on = true;
    float volume = 0.7f; // the bells', 0..1
    // The selector's voice.
    float voice_volume = 1.0f;    // the others' voices, 0..2
    std::string microphone;       // its device's name; empty: the system's own
    float microphone_gain = 1.0f; // 0..3
    friend bool operator==(const SoundSettings&, const SoundSettings&) = default;
};
[[nodiscard]] std::string sound_settings_text(const SoundSettings& settings);
[[nodiscard]] SoundSettings sound_settings_from(std::string_view text);

// One 20 ms Opus frame of a selector's talk, as a console sends and gets it
// (net::VoiceFrame without the radio's fields).
struct VoicePacket {
    std::uint32_t speaker = 0; // the server's user; 0 on the way out
    std::uint16_t sequence = 0; // by talk, from 0
    bool last = false;          // the talk ends with it (no Opus then)
    std::vector<std::uint8_t> opus;
    // As it came (net::VoiceCollector: each frame once): the first of a
    // talk; brought back by a datagram after it.
    bool begins = false;
    bool restored = false;
};

// What the console's sound can do on the selector, for the menu and the selector's window.
struct VoiceSound {
    bool hears = false;                   // a sound device plays the others' voices
    bool speaks = false;                  // a microphone is there (and opened, once tried)
    std::string note;                     // why it cannot speak, as a line for the user; empty: it can
    std::vector<std::string> microphones; // the microphones' names
    float level = 0.0f;                   // the microphone's level while the button is held, 0..1
};

// What plays the bells and carries the selector's voice.
class ConsoleSound {
public:
    virtual ~ConsoleSound() = default;
    // Once a frame: the bells that ring now, at the user's setting.
    virtual void play(const Bells& bells, const SoundSettings& settings) = 0;
    // False: no sound device (or the sound is off by the command line): the console works silently.
    [[nodiscard]] virtual bool device() const = 0;
    // Why there is no sound, for the menu; empty with a device.
    [[nodiscard]] virtual std::string note() const = 0;
    // The selector's voice, once a frame. `talking`: the user holds a talk
    // button and the server carries the voice: the microphone's frames are
    // returned, to be sent. `in`: the frames that came, played. `now`: s.
    virtual std::vector<VoicePacket> voice(bool talking, const std::vector<VoicePacket>& in, const SoundSettings& settings, double now) = 0;
    [[nodiscard]] virtual VoiceSound voice_sound() const = 0;
    // The microphones looked for again (one was plugged in).
    virtual void find_microphones() = 0;
    // An automatic run's script: a steady tone in place of the microphone
    // (no device is opened for it), to see a talk go through the server.
    virtual void test_tone(bool on) = 0;
};

} // namespace openrts::dispatch
