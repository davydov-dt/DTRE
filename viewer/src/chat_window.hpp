// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#ifdef OPENRTS_HAS_IMGUI
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <openrts/audio/audio_engine.hpp>
#include <openrts/audio/sound_bank.hpp>
#include <openrts/audio/voice.hpp>
#include <openrts/audio/voice_playout.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/net/v2/messages.hpp>
#include <openrts/net/voice.hpp>

namespace openrts::viewer {

class NetSession;

// The chat and the radio of a network game (openRTS's own, 2026-12-06;
// docs/net.md, "Chat and voice"), the players' and the dispatcher's alike:
// a window with the chat's lines and a line to write (Tab), who is on the
// air, "Talk" held or the talk key held (the mouse's forward side button
// by default); the voice's settings in a window of their own. A talk goes
// out as 20 ms Opus frames; the talks heard are mixed here, at most
// net::voice_channels at once, each as the train radio gives it
// (audio::RadioVoice) at the loudness the server gives for the distance.
class ChatWindow {
public:
    ChatWindow();
    ~ChatWindow();
    ChatWindow(const ChatWindow&) = delete;
    ChatWindow& operator=(const ChatWindow&) = delete;

    // Each frame of a network game (with ImGui's frame): what came, the
    // talk, the window. `sound` none: the voice is not heard nor sent.
    // `origin`: the scene's (a voice heard directly is placed in it).
    void frame(NetSession& net, audio::AudioEngine* sound, const std::optional<formats::RoutePosition>& origin);
    // The game ends (or its sound goes): the talks' streams closed, the
    // microphone too.
    void stop(audio::AudioEngine* sound);
    // A line of the game's own (the server's word) in the chat.
    void note(const std::string& text, double now);
    // The radio call's sound (radio_call.hpp: the content's, else made),
    // set by the scene once it has the installation.
    void set_call_sound(std::shared_ptr<const audio::AudioClip> clip) { call_sound_ = std::move(clip); }
    [[nodiscard]] bool has_call_sound() const noexcept { return call_sound_ != nullptr; }
    // The others' calls heard this frame (a console's notices take them).
    [[nodiscard]] std::vector<net::v2::RadioCall> take_calls() { return std::exchange(calls_seen_, {}); }

private:
    struct Line {
        net::ChatMessage message;
        std::string time; // hh:mm, this computer's clock
        double at{};      // ImGui's time
        // A console's: its writer was in this dispatcher's radio zone (one
        // with circles) when it came, by his last place (2026-12-12, the
        // organiser): the line highlighted, "in your radio zone".
        bool in_zone = false;
        // A radio call's line ("Calling: …", our own call's answer) in place
        // of a message, when not empty.
        std::string call;
    };
    // A speaker heard: his frames put together and evened out, their stream
    // in the mix, the radio's sound of him.
    struct Talk {
        std::string nick;
        bool dispatcher = false;
        bool aloud = false;                   // he talks aloud, not on the radio
        net::RadioChannel channel = net::RadioChannel::train;
        std::optional<net::VoicePlace> place; // heard directly, from there
        audio::AudioEngine::StreamId stream = 0;
        net::VoiceCollector in;
        std::unique_ptr<audio::VoicePlayout> playout;
        std::unique_ptr<audio::RadioVoice> radio;
        audio::VoiceLeveler leveler; // its loudness evened (voice.hpp)
        double heard = 0.0;
        float gain = 1.0f, signal = 1.0f;
        std::uint32_t distance = net::voice_no_distance; // m, the server's
    };

    void load_settings();
    void add_line(net::ChatMessage message, double now, bool in_zone = false);
    void send(NetSession& net, double now);
    void hear(NetSession& net, audio::AudioEngine* sound, double now);
    void talk(NetSession& net, audio::AudioEngine* sound, double now);
    void close_talks(audio::AudioEngine* sound);
    // The other sounds lowered while a voice is heard (the mixer's "while
    // someone talks"), smoothed: down in 0.1 s, back in 0.6 s.
    void duck(audio::AudioEngine* sound, bool voiced, double now);
    float ducked_ = 1.0f;
    double ducked_at_ = 0.0;
    // "Hear myself through the radio": the microphone's new samples, through
    // Opus and the radio at the signal chosen, to a stream of its own.
    void hear_myself(audio::AudioEngine* sound, const float* fresh, std::size_t count);
    void close_myself(audio::AudioEngine* sound);
    // Who is talking now, a line each ("Player "A" is talking, 5.68 km
    // away"), the station radio's channel named, the train radio's too when
    // both are heard.
    struct Talker {
        std::string text;
        bool station = false;
    };
    [[nodiscard]] std::vector<Talker> talkers(const NetSession& net, double now) const;
    // The keys: 0 the mouse's forward side button, 1 Backspace, 2 Right Ctrl.
    [[nodiscard]] bool key_held(int key) const;
    [[nodiscard]] static const char* key_name(int key);
    [[nodiscard]] int aloud_key() const; // talk_key_'s numbering
    void draw(NetSession& net, audio::AudioEngine* sound, double now);
    void draw_settings(const NetSession& net, double now, audio::AudioEngine* sound);
    // The radio's channel (net/voice.hpp, RadioChannel; 2026-12-31): the one
    // chosen, by its button beside the radio's or Shift+Delete, for our
    // talks and calls; on a server without the station radio's (an older
    // openRTS, protocol 1) the train radio's whatever is chosen, and the
    // choice is kept. Heard: a player's own one, or both when so set; a
    // console's those switched on, each at its volume.
    [[nodiscard]] net::RadioChannel channel(const NetSession& net) const;
    [[nodiscard]] std::uint32_t channels_heard(const NetSession& net) const;
    void switch_channel(const NetSession& net, double now);
    // Its button's label: the channel, or why there is none to choose.
    [[nodiscard]] static const char* channel_label(const NetSession& net, net::RadioChannel channel);
    void open_microphone();

    int last_frame_ = -1;
    std::deque<Line> lines_;
    std::size_t lines_added_ = 0, lines_shown_ = 0;
    // The server's message to the player (its window's "To the player" /
    // "To everyone"), shown in a window of its own as RTS does.
    std::string server_message_;
    char input_[512]{};
    bool focus_input_ = false;
    // Hidden by its window's cross (remembered, "chat_hidden"): only the
    // last 15 s of lines and who talks show; Tab shows it again.
    bool hidden_ = false;
    // When it was hidden (or the game began with it hidden; < 0 not yet):
    // "Tab: the chat" stays 10 s after it even with no lines.
    double hidden_since_ = -1.0;
    bool settings_open_ = false;
    bool button_held_ = false;       // "Talk on the radio" held (last frame)
    bool aloud_button_held_ = false; // "Talk aloud" held
    // The settings (viewer_state.ini, voice_*).
    bool loaded_ = false;
    bool voice_on_ = true;
    std::string mic_name_;
    int mic_gain_ = 100;     // %
    // The others' voices at twice their own loudness (testers 2026-12-09:
    // the dispatcher unheard in a loud cab); the mixer's voice categories
    // (sound_mixer.hpp) over it, up to 200 %.
    [[nodiscard]] static float voice_gain() { return 2.0f; }
    int talk_key_ = 0;       // the radio's: 0 the mouse's forward side button, 1 Backspace, 2 Right Ctrl
    int aloud_key_ = 0;      // aloud: 0 Right Ctrl, 1 Backspace, 2 the mouse's forward side button
    bool keys_background_ = true; // both keys work with another window in front (platform::held_anywhere)
    bool radio_ = true;
    // A dispatcher's console (2026-12-12, the organiser): the other
    // dispatchers' talks heard or not ("Hear the other dispatchers", off at
    // first; their frames say a dispatcher speaks). `console_`: this game is
    // a console's (the setting shown then alone).
    bool hear_dispatchers_ = false;
    bool console_ = false;
    net::RadioChannel channel_ = net::RadioChannel::train; // chosen ("voice_channel")
    bool hear_both_ = false;                               // a player's: both channels ("voice_hear_both")
    bool hear_train_ = true, hear_station_ = true;         // a console's ("voice_hear_train", "voice_hear_station")
    int train_volume_ = 100, station_volume_ = 100;        // a console's, % ("voice_train_volume", "voice_station_volume")
    double channel_shown_until_ = -1.0; // named over the folded or hidden chat till then
    bool channel_said_ = false;         // a server's first frame: its lack of the channel chosen said, or the channel shown
    std::vector<std::string> mic_names_;
    bool mics_listed_ = false;
    // The talk.
    audio::Microphone mic_;
    bool mic_tried_ = false;
    std::string mic_error_;
    audio::VoiceEncoder encoder_;
    std::vector<float> captured_; // taken from the microphone, not sent yet
    bool talking_ = false;
    bool talking_aloud_ = false; // this talk aloud, not on the radio
    net::RadioChannel talking_channel_ = net::RadioChannel::train; // this talk's
    std::optional<formats::RoutePosition> origin_;
    double hold_until_ = 0.0; // the key let go: the talk goes on 0.2 s (its last syllable)
    std::uint16_t sequence_ = 0;
    float meter_ = 0.0f;
    // A test (OPENRTS_VOICE_TONE): a 440 Hz tone talks 2 s in every 6
    // instead of the microphone and the key.
    bool tone_ = false;
    bool tone_aloud_ = false; // OPENRTS_VOICE_TONE=aloud: the tone talks aloud
    double tone_at_ = -1.0;
    std::uint64_t tone_phase_ = 0;
    // The talks heard, by speaker (the server's user id). While we talk
    // they are not heard (a simplex radio: its receiver off while its key
    // is held); their frames are decoded on.
    std::map<std::uint32_t, Talk> talks_;
    // Hearing oneself (the voice settings' check, not kept between games).
    bool self_listen_ = false;
    int self_signal_ = 100; // %
    audio::AudioEngine::StreamId self_stream_ = 0;
    audio::VoiceEncoder self_encoder_;
    std::unique_ptr<audio::VoiceDecoder> self_decoder_;
    std::unique_ptr<audio::RadioVoice> self_radio_;
    std::vector<float> self_samples_;

    // The radio call (net/v2/messages.hpp, RadioCall; 2026-12-13): an action
    // of its own, its own key (call_key_: 0 Delete, 1 Insert, 2 none, the
    // button alone; pressed, not held, and only with the game in front) and
    // "Radio call" button, not a tone at every talk (testers: the air would
    // be all beeps). Ours rings here at once and goes to the server, the
    // next one not before call_ready_at_ (the server takes one in
    // net::v2::radio_call_interval s); the others' ring (the call's sound,
    // as loud as the server says they hear the caller) and show "Calling:
    // …" in the talkers' row for call_shown s and as a line of the chat.
    void place_call(NetSession& net, audio::AudioEngine* sound, double now);
    void heard_calls(NetSession& net, audio::AudioEngine* sound, double now);
    void ring(audio::AudioEngine* sound, float volume, bool dispatcher);
    void add_call_line(std::string text, double now);
    [[nodiscard]] bool call_key_pressed() const;
    [[nodiscard]] static const char* call_key_name(int key);
    // The "Radio call" button's label: what it does, or why it cannot.
    [[nodiscard]] std::string call_label(const NetSession& net, double now) const;
    static constexpr double call_shown = 12.0;
    int call_key_ = 0;
    double call_ready_at_ = 0.0;
    double call_answer_due_ = -1.0; // ours sent, the server's echo awaited till then (an older server sends none)
    bool call_late_ = false;        // the echo awaited past that: said to have come late when it comes
    bool calls_answered_ = false;   // an echo of ours came: the server takes calls
    std::shared_ptr<const audio::AudioClip> call_sound_;
    audio::VoiceId call_voice_ = 0;
    struct Caller {
        std::string text;
        double until{};
    };
    std::vector<Caller> callers_;
    std::vector<net::v2::RadioCall> calls_seen_;
};

} // namespace openrts::viewer
#endif
