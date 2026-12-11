#pragma once

#ifdef OPENRTS_HAS_IMGUI
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <openrts/audio/audio_engine.hpp>
#include <openrts/audio/voice.hpp>
#include <openrts/formats/route_world.hpp>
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

private:
    struct Line {
        net::ChatMessage message;
        std::string time; // hh:mm, this computer's clock
        double at{};      // ImGui's time
    };
    // A talk heard: its stream in the mix, its decoder and radio.
    struct Talk {
        std::string nick;
        bool dispatcher = false;
        bool aloud = false;                   // he talks aloud, not on the radio
        std::optional<net::VoicePlace> place; // heard directly, from there
        audio::AudioEngine::StreamId stream = 0;
        std::unique_ptr<audio::VoiceDecoder> decoder;
        std::unique_ptr<audio::RadioVoice> radio;
        std::uint16_t next = 0; // the frame expected
        bool ended = true;
        double heard = 0.0;
        float gain = 1.0f, signal = 1.0f;
        std::uint32_t distance = net::voice_no_distance; // m, the server's
        std::uint32_t frames = 0, lost = 0; // this talk's (the log)
    };

    void load_settings();
    void add_line(net::ChatMessage message, double now);
    void send(NetSession& net, double now);
    void hear(NetSession& net, audio::AudioEngine* sound, double now);
    void talk(NetSession& net, audio::AudioEngine* sound, double now);
    void close_talks(audio::AudioEngine* sound);
    // "Hear myself through the radio": the microphone's new samples, through
    // Opus and the radio at the signal chosen, to a stream of its own.
    void hear_myself(audio::AudioEngine* sound, const float* fresh, std::size_t count);
    void close_myself(audio::AudioEngine* sound);
    // Who is talking now, a line each ("Player "A" is talking, 5.68 km away").
    [[nodiscard]] std::vector<std::string> talkers(double now) const;
    // The keys: 0 the mouse's forward side button, 1 Backspace, 2 Right Ctrl.
    [[nodiscard]] static bool key_held(int key);
    [[nodiscard]] static const char* key_name(int key);
    [[nodiscard]] int aloud_key() const; // talk_key_'s numbering
    void draw(NetSession& net, audio::AudioEngine* sound, double now);
    void draw_settings(double now);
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
    int voice_volume_ = 100; // % (100: twice a voice's own loudness)
    [[nodiscard]] float voice_gain() const { return static_cast<float>(voice_volume_) / 50.0f; }
    int talk_key_ = 0;       // the radio's: 0 the mouse's forward side button, 1 Backspace, 2 Right Ctrl
    int aloud_key_ = 0;      // aloud: 0 Right Ctrl, 1 Backspace, 2 the mouse's forward side button
    bool radio_ = true;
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
};

} // namespace openrts::viewer
#endif
