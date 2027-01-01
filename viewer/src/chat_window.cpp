// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "chat_window.hpp"

#ifdef OPENRTS_HAS_IMGUI
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <iostream>
#include <numbers>
#include <string_view>

#include <imgui.h>

#include <openrts/platform/platform.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>

#include "hud_style.hpp"
#include "net_session.hpp"
#include "radio_call.hpp"
#include "sound_mixer.hpp"
#include "ui_text.hpp"
#include "viewer_state.hpp"

namespace openrts::viewer {

namespace {

// Hearing oneself, 60 ms wait before they play; a talk keeps 60 ms from
// before the key was pressed.
constexpr std::size_t talk_prime = audio::voice_frame * 3;
constexpr std::size_t talk_preroll = audio::voice_frame * 3;
constexpr std::size_t lines_kept = 200;

std::string clock_now() {
    const std::time_t t = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &t);
#else
    localtime_r(&t, &local);
#endif
    char text[8];
    std::snprintf(text, sizeof text, "%02d:%02d", local.tm_hour, local.tm_min);
    return text;
}

int number_or(const std::optional<std::string>& text, const int fallback, const int lo, const int hi) {
    if (!text) return fallback;
    try {
        return std::clamp(std::stoi(*text), lo, hi);
    } catch (const std::exception&) {
        return fallback;
    }
}

std::u16string trimmed(std::u16string text) {
    const auto first = text.find_first_not_of(u' ');
    if (first == std::u16string::npos) return {};
    return text.substr(first, text.find_last_not_of(u' ') - first + 1);
}

[[nodiscard]] ImVec4 hud_rgb(const ImU32 colour) { return ImGui::ColorConvertU32ToFloat4(colour); }

// The radio call's loudness (the content's tone is a sine near full scale):
// ours as the radio's own; another's from half of it far off to all of it
// near, by the server's gain for the caller.
constexpr float call_volume = 0.45f;

} // namespace

ChatWindow::ChatWindow() {
    // NOLINTNEXTLINE(concurrency-mt-unsafe): read once, at the start
    if (const char* tone = std::getenv("OPENRTS_VOICE_TONE")) {
        tone_ = true;
        tone_aloud_ = std::string_view(tone) == "aloud";
    }
}

ChatWindow::~ChatWindow() = default;

void ChatWindow::load_settings() {
    if (loaded_) return;
    loaded_ = true;
    voice_on_ = remembered("voice_on").value_or("1") == "1";
    mic_name_ = remembered("voice_microphone").value_or("");
    mic_gain_ = number_or(remembered("voice_microphone_gain"), 100, 0, 300);
    // The others' voices' volume: the mixer's (sound_mixer.cpp, which takes
    // the old "radio_volume" over).
    talk_key_ = number_or(remembered("voice_talk_key"), 0, 0, 2);
    aloud_key_ = number_or(remembered("voice_aloud_key"), 0, 0, 2);
    call_key_ = number_or(remembered("voice_call_key"), 0, 0, 2);
    keys_background_ = remembered("voice_keys_background").value_or("1") == "1";
    radio_ = remembered("voice_radio").value_or("1") == "1";
    hear_dispatchers_ = remembered("voice_hear_dispatchers").value_or("0") == "1";
    channel_ = remembered("voice_channel").value_or("") == "station" ? net::RadioChannel::station : net::RadioChannel::train;
    hear_both_ = remembered("voice_hear_both").value_or("0") == "1";
    hear_train_ = remembered("voice_hear_train").value_or("1") == "1";
    hear_station_ = remembered("voice_hear_station").value_or("1") == "1";
    train_volume_ = number_or(remembered("voice_train_volume"), 100, 0, 200);
    station_volume_ = number_or(remembered("voice_station_volume"), 100, 0, 200);
    hidden_ = remembered("chat_hidden").value_or("0") == "1";
}

void ChatWindow::add_line(net::ChatMessage message, const double now, const bool in_zone) {
    if (message.kind == net::ChatKind::server && message.dispatcher) server_message_ = net::to_utf8(message.text);
    lines_.push_back({.message = std::move(message), .time = clock_now(), .at = now, .in_zone = in_zone});
    while (lines_.size() > lines_kept) lines_.pop_front();
    ++lines_added_;
}

void ChatWindow::note(const std::string& text, const double now) {
    add_line({.kind = net::ChatKind::server, .text = net::from_utf8(text)}, now);
}

void ChatWindow::add_call_line(std::string text, const double now) {
    lines_.push_back({.time = clock_now(), .at = now, .call = std::move(text)});
    while (lines_.size() > lines_kept) lines_.pop_front();
    ++lines_added_;
}

void ChatWindow::frame(NetSession& net, audio::AudioEngine* sound, const std::optional<formats::RoutePosition>& origin) {
    // Once a frame, however often the scene's overlay is drawn.
    if (ImGui::GetFrameCount() == last_frame_) return;
    last_frame_ = ImGui::GetFrameCount();
    origin_ = origin;
    console_ = net.console();
    load_settings();
    calls_seen_.clear();
    const double now = ImGui::GetTime();
    for (auto& message : net.take_chat()) {
        // A console with a zone (circles, rectangles): a player's line from
        // inside it marked (his place as his player_pos last had it, as the
        // server's zone has it for the voice).
        bool in_zone = false;
        if (console_ && !message.dispatcher && message.kind != net::ChatKind::server && !net.radio_zone().empty()) {
            const auto from = net::to_utf8(message.from);
            for (const auto& p : net.players()) {
                if (p.nick != from) continue;
                in_zone = net::in_radio_zone(net.radio_zone(), p.at.tile_x, p.at.tile_z, p.at.x, p.at.z);
                break;
            }
        }
        add_line(std::move(message), now, in_zone);
    }
    if (!channel_said_ && channel_ == net::RadioChannel::station) {
        // Kept from another game: said, not found out by nobody answering.
        if (net.station_channel()) channel_shown_until_ = now + 10.0;
        else note(tr("This server has no station channel: you are on the train channel."), now);
    }
    channel_said_ = true;
    if (net.station_channel() && platform::app_in_front() && !ImGui::GetIO().WantTextInput && ImGui::GetIO().KeyShift &&
        ImGui::IsKeyPressed(ImGuiKey_Delete, false))
        switch_channel(net, now);
    net.hear_radio(channels_heard(net));
    hear(net, sound, now);
    talk(net, sound, now);
    heard_calls(net, sound, now);
    if (call_key_pressed()) place_call(net, sound, now);
    draw(net, sound, now);
}

void ChatWindow::stop(audio::AudioEngine* sound) {
    close_talks(sound);
    close_myself(sound);
    mic_.close();
    mic_tried_ = false;
    talking_ = false;
    captured_.clear();
}

void ChatWindow::close_talks(audio::AudioEngine* sound) {
    if (sound) {
        for (auto& [_, t] : talks_) sound->close_stream(t.stream);
        ducked_ = 1.0f;
        sound->set_ducking(1.0f);
    }
    talks_.clear();
}

void ChatWindow::duck(audio::AudioEngine* sound, const bool voiced, const double now) {
    const float target = voiced ? voice_ducking() : 1.0f;
    const double dt = std::clamp(now - ducked_at_, 0.0, 0.25);
    ducked_at_ = now;
    const double tau = target < ducked_ ? 0.1 : 0.6;
    ducked_ += (target - ducked_) * static_cast<float>(1.0 - std::exp(-dt / tau));
    if (std::abs(ducked_ - target) < 0.002f) ducked_ = target;
    sound->set_ducking(ducked_);
}

void ChatWindow::close_myself(audio::AudioEngine* sound) {
    if (self_stream_ != 0 && sound) sound->close_stream(self_stream_);
    self_stream_ = 0;
    self_decoder_.reset();
    self_radio_.reset();
    self_samples_.clear();
}

void ChatWindow::hear_myself(audio::AudioEngine* sound, const float* fresh, const std::size_t count) {
    if (!sound || !self_listen_ || !settings_open_ || !voice_on_ || tone_) {
        close_myself(sound);
        return;
    }
    if (self_stream_ == 0) {
        self_stream_ = sound->open_stream(audio::voice_rate, talk_prime);
        if (self_stream_ == 0) return;
        sound->set_stream_category(self_stream_, audio::SoundCategory::voice_general);
        self_encoder_.reset();
        self_decoder_ = std::make_unique<audio::VoiceDecoder>();
        self_radio_ = std::make_unique<audio::RadioVoice>(12345u);
        self_samples_.clear();
    }
    const float gain = static_cast<float>(mic_gain_) / 100.0f;
    for (std::size_t i = 0; i < count; ++i) self_samples_.push_back(std::clamp(fresh[i] * gain, -1.0f, 1.0f));
    // As the others get it: Opus there and back, the radio at the signal
    // chosen, as loud as at that distance (net::voice_level).
    const float signal = static_cast<float>(self_signal_) / 100.0f;
    const auto level = net::voice_level((1.0 - signal) * net::voice_reach);
    float samples[audio::voice_frame];
    std::size_t used = 0;
    while (self_samples_.size() - used >= audio::voice_frame) {
        auto opus = self_encoder_.encode(self_samples_.data() + used);
        used += audio::voice_frame;
        // The microphone's clock a little ahead of the sound card's: no
        // more than a quarter second waits.
        if (sound->stream_queued(self_stream_) > audio::voice_rate / 4) continue;
        if (opus.empty() || !self_decoder_->decode(opus, samples)) continue;
        self_radio_->process(samples, audio::voice_frame, signal, radio_);
        sound->push_stream(self_stream_, samples, audio::voice_frame);
    }
    self_samples_.erase(self_samples_.begin(), self_samples_.begin() + static_cast<std::ptrdiff_t>(used));
    sound->set_stream_volume(self_stream_, (level ? level->gain : 1.0f) * voice_gain());
}

// --- The radio's channel.

net::RadioChannel ChatWindow::channel(const NetSession& net) const {
    return net.station_channel() ? channel_ : net::RadioChannel::train;
}

std::uint32_t ChatWindow::channels_heard(const NetSession& net) const {
    constexpr auto train = net::radio_channel_bit(net::RadioChannel::train), station = net::radio_channel_bit(net::RadioChannel::station);
    if (!net.station_channel()) return train;
    if (net.console()) return (hear_train_ ? train : 0u) | (hear_station_ ? station : 0u);
    return hear_both_ ? net::radio_channel_all : net::radio_channel_bit(channel_);
}

void ChatWindow::switch_channel(const NetSession& net, const double now) {
    if (!net.station_channel()) return;
    channel_ = channel_ == net::RadioChannel::station ? net::RadioChannel::train : net::RadioChannel::station;
    const bool station = channel_ == net::RadioChannel::station;
    remember("voice_channel", station ? "station" : "train");
    channel_shown_until_ = now + 5.0;
    // A console on a channel it had switched off would talk and hear no answer.
    if (net.console() && !(station ? hear_station_ : hear_train_)) {
        (station ? hear_station_ : hear_train_) = true;
        remember(station ? "voice_hear_station" : "voice_hear_train", "1");
    }
}

const char* ChatWindow::channel_label(const NetSession& net, const net::RadioChannel channel) {
    // Short: beside "On the radio" in the window's first size.
    if (!net.radio_calls()) return tr("Channel: train (protocol 1)");
    if (!net.station_channel()) return tr("Channel: train (old server)");
    return channel == net::RadioChannel::station ? tr("Channel: STATION (Shift+Del)") : tr("Channel: train (Shift+Del)");
}

std::vector<ChatWindow::Talker> ChatWindow::talkers(const NetSession& net, const double now) const {
    std::vector<Talker> out;
    const bool both = channels_heard(net) == net::radio_channel_all;
    for (const auto& [_, t] : talks_) {
        if (!t.playout->going() || now - t.heard > 0.4) continue;
        const bool station = t.channel == net::RadioChannel::station;
        const auto say = [&](const std::string& text) {
            const char* const on = t.aloud ? "" : station ? tr("[station] ") : both ? tr("[train] ") : "";
            out.push_back({.text = on + text, .station = station});
        };
        const int signal = static_cast<int>(std::lround(t.signal * 100.0f));
        if (t.dispatcher) {
            say(trf("Dispatcher \"%s\" is talking", t.nick.c_str()));
        } else if (t.place) {
            // Heard directly: aloud, or on the radio next to us.
            const auto away = trf("%u m", static_cast<unsigned>(t.distance == net::voice_no_distance ? 0u : t.distance));
            say(t.aloud ? trf("Player \"%s\" is talking aloud, %s away", t.nick.c_str(), away.c_str())
                        : trf("Player \"%s\" is talking on the radio next to you, %s away", t.nick.c_str(), away.c_str()));
        } else if (t.distance == net::voice_no_distance) {
            say(trf("Player \"%s\" is talking, signal %d%%", t.nick.c_str(), signal));
        } else {
            const auto away = t.distance >= 1000 ? trf("%.2f km", t.distance / 1000.0) : trf("%u m", static_cast<unsigned>(t.distance));
            say(trf("Player \"%s\" is talking, %s away, signal %d%%", t.nick.c_str(), away.c_str(), signal));
        }
    }
    return out;
}

// --- Hearing.

void ChatWindow::hear(NetSession& net, audio::AudioEngine* sound, const double now) {
    auto frames = net.take_voice();
    // The dispatchers' selector (a console's talk in openrts-arm) is not the radio: not played here.
    std::erase_if(frames, [](const net::VoiceFrame& f) { return f.selector; });
    // A console: the other dispatchers not heard unless asked for (a talk
    // going on when it is switched off plays out what came).
    if (console_ && !hear_dispatchers_) std::erase_if(frames, [](const net::VoiceFrame& f) { return f.dispatcher; });
    // A channel just left: what of it was on the way (one heard directly is
    // heard whatever its channel; a talk's end ends it).
    std::erase_if(frames, [heard = channels_heard(net)](const net::VoiceFrame& f) {
        return !f.place && !f.last && !f.aloud && (heard & net::radio_channel_bit(f.channel)) == 0;
    });
    if (!sound || !voice_on_) {
        close_talks(sound);
        return;
    }
    // On the air ourselves (the radio's key; aloud the radio is not keyed):
    // the radio's talks go on in silence (decoded still, so their talk goes
    // on where it is when we let the key go). A voice heard directly is
    // heard on, as it is, without the radio.
    const bool deaf = talking_ && !talking_aloud_;
    // What came of a talk into its stream; when it is over, the squelch and
    // its line in the log.
    const auto play = [&](Talk& t) {
        const bool over = t.playout->feed(*sound, t.stream, now, [&](float* samples) {
            if (!deaf) t.leveler.process(samples, audio::voice_frame);
            if (t.place) {
                audio::plain_voice(samples, audio::voice_frame);
            } else if (deaf) {
                std::fill(samples, samples + audio::voice_frame, 0.0f);
            } else if (radio_) {
                t.radio->process(samples, audio::voice_frame, t.signal, true);
            } else {
                audio::plain_voice(samples, audio::voice_frame);
            }
        });
        if (!over) return;
        if (radio_ && !deaf && !t.place) {
            const auto tail = t.radio->squelch_tail(t.signal);
            sound->push_stream(t.stream, tail.data(), tail.size());
        }
        const auto& count = t.playout->count();
        const double seconds = count.frames * 0.02;
        std::string line;
        if (t.place) {
            const auto away = static_cast<unsigned>(t.distance);
            line = t.aloud ? trf("voice: %s talked aloud %.1f s (%u frames lost), heard directly %u m away", t.nick.c_str(), seconds,
                                 static_cast<unsigned>(count.lost), away)
                           : trf("voice: %s talked on the radio %.1f s (%u frames lost), heard directly %u m away", t.nick.c_str(), seconds,
                                 static_cast<unsigned>(count.lost), away);
        } else {
            line = trf("voice: %s talked %.1f s (%u frames lost), at %d%%, signal %d%%", t.nick.c_str(), seconds, static_cast<unsigned>(count.lost),
                       static_cast<int>(std::lround(t.gain * 100.0f)), static_cast<int>(std::lround(t.signal * 100.0f)));
        }
        if (t.channel == net::RadioChannel::station) line += tr(", the station channel");
        std::cout << line << trf("; %u frames restored, reserve %d ms", static_cast<unsigned>(count.restored), t.playout->reserve_ms()) << std::endl;
    };
    for (auto& f : frames) {
        auto it = talks_.find(f.speaker);
        if (it == talks_.end()) {
            if (f.last || f.opus.empty()) continue;
            // At most net::voice_channels talks: the one that has played out
            // longest ago makes room, else the new one is not heard.
            if (talks_.size() >= net::voice_channels) {
                auto idle = talks_.end();
                for (auto other = talks_.begin(); other != talks_.end(); ++other) {
                    if (other->second.playout->going() || sound->stream_queued(other->second.stream) != 0) continue;
                    if (idle == talks_.end() || other->second.heard < idle->second.heard) idle = other;
                }
                if (idle == talks_.end()) continue;
                sound->close_stream(idle->second.stream);
                talks_.erase(idle);
            }
            Talk t;
            t.stream = sound->open_stream(audio::voice_rate, audio::VoicePlayout::stream_prime);
            if (t.stream == 0) continue;
            t.playout = std::make_unique<audio::VoicePlayout>();
            t.radio = std::make_unique<audio::RadioVoice>(f.speaker * 2654435761u + 1u);
            it = talks_.emplace(f.speaker, std::move(t)).first;
        }
        auto& t = it->second;
        auto came = t.in.take(std::move(f), now);
        if (came.empty()) continue; // all of it came before
        // Another talk, the end of the one before it lost: that one plays out.
        if (came.front().begins && t.playout->going()) {
            t.playout->cut();
            play(t);
        }
        const auto& h = came.back(); // how he is heard, the same for all of them
        t.nick = net::to_utf8(h.nick);
        t.dispatcher = h.dispatcher;
        t.gain = h.gain;
        t.signal = h.signal;
        t.distance = h.distance;
        t.aloud = h.aloud;
        t.channel = h.channel;
        if (!h.last || h.place) t.place = h.place; // the end frame alone carries none
        t.heard = now;
        if (came.front().begins) t.playout->begin(now);
        for (auto& one : came) {
            const bool restored = one.restored;
            t.playout->put(one.sequence, std::move(one.opus), restored, now);
            if (one.last) {
                t.playout->end(one.sequence);
                play(t);
            }
        }
    }
    // A talk whose frames stopped without its end (lost, gone): what came
    // plays out; one silent for a while (his link's reserve is kept till
    // then) gives its place up. Each frame: its loudness (a voice heard directly by the server's distance,
    // net::direct_voice_gain), and its side from the speaker's place in the
    // scene (the listener turns).
    for (auto it = talks_.begin(); it != talks_.end();) {
        auto& t = it->second;
        const float direct = t.place ? net::direct_voice_gain(t.distance) : 1.0f;
        // The mixer's: the dispatcher's, one heard directly (the server's:
        // aloud within its reach, on the radio within 15 m, the same cab),
        // the radio's.
        sound->set_stream_category(t.stream, t.dispatcher ? audio::SoundCategory::voice_dispatcher
                                             : t.place    ? audio::SoundCategory::voice_nearby
                                                          : audio::SoundCategory::voice_general);
        // A console's own volume of the channel.
        const float of_channel =
            !console_ || t.place ? 1.0f : static_cast<float>(t.channel == net::RadioChannel::station ? station_volume_ : train_volume_) / 100.0f;
        sound->set_stream_volume(t.stream, t.gain * direct * voice_gain() * of_channel);
        std::optional<glm::vec3> at;
        if (t.place && origin_) {
            constexpr double tile = 2048.0;
            at = glm::vec3{static_cast<float>((t.place->tile_x - origin_->tile_x) * tile + t.place->x - origin_->x),
                           static_cast<float>(t.place->y - origin_->y),
                           static_cast<float>((t.place->tile_z - origin_->tile_z) * tile + t.place->z - origin_->z)};
        }
        sound->set_stream_place(t.stream, at);
        play(t);
        if (!t.playout->going() && now - t.heard > audio::VoicePlayout::remembered && sound->stream_queued(t.stream) == 0) {
            sound->close_stream(t.stream);
            it = talks_.erase(it);
        } else {
            ++it;
        }
    }
    // Someone heard now (a talk going on or what came of it still playing),
    // but not while we are on the air ourselves.
    const bool voiced = !deaf && std::any_of(talks_.begin(), talks_.end(), [&](const auto& item) {
        return (item.second.playout->going() && now - item.second.heard < 0.3) || sound->stream_queued(item.second.stream) > audio::voice_frame;
    });
    duck(sound, voiced, now);
}

// --- Talking.

bool ChatWindow::key_held(const int key) const {
    // Another window in front (or the game minimised): ImGui gets no keys
    // then; the key as Windows has it, if so set (testers 2026-12-12: with
    // the window minimised the radio heard but sent nothing).
    if (!platform::app_in_front()) {
        if (!keys_background_) return false;
        switch (key) {
        case 1: return platform::held_anywhere(platform::HeldKey::backspace);
        case 2: return platform::held_anywhere(platform::HeldKey::right_ctrl);
        default: return platform::held_anywhere(platform::HeldKey::mouse_forward);
        }
    }
    const auto& io = ImGui::GetIO();
    switch (key) {
    case 1: return !io.WantTextInput && ImGui::IsKeyDown(ImGuiKey_Backspace);
    case 2: return !io.WantTextInput && ImGui::IsKeyDown(ImGuiKey_RightCtrl);
    default: return ImGui::IsMouseDown(4); // GLFW's button 5: the forward side button
    }
}

const char* ChatWindow::key_name(const int key) {
    switch (key) {
    case 1: return "Backspace";
    case 2: return tr("the right Ctrl");
    default: return tr("the mouse's forward side button");
    }
}

// Aloud's list starts with the right Ctrl (the side button is the radio's).
int ChatWindow::aloud_key() const {
    static constexpr int keys[] = {2, 1, 0};
    return keys[std::clamp(aloud_key_, 0, 2)];
}

void ChatWindow::open_microphone() {
    if (mic_.opened() || mic_tried_) return;
    mic_tried_ = true;
    if (mic_.open(mic_name_)) {
        mic_error_.clear();
    } else {
        mic_error_ = mic_.error();
    }
}

void ChatWindow::talk(NetSession& net, audio::AudioEngine* sound, const double now) {
    const bool can = voice_on_ && sound && net.voice_server();
    if (tone_ && can) {
        // The test's tone in place of the microphone: its samples since the
        // last frame, talking 2 s in every 6.
        if (tone_at_ < 0.0) tone_at_ = now;
        const auto count = static_cast<std::size_t>((now - tone_at_) * audio::voice_rate);
        tone_at_ += static_cast<double>(count) / audio::voice_rate;
        for (std::size_t i = 0; i < count; ++i, ++tone_phase_)
            captured_.push_back(0.3f * static_cast<float>(std::sin(2.0 * std::numbers::pi * 440.0 * static_cast<double>(tone_phase_) / audio::voice_rate)));
    }
    // The radio's key, or aloud (the voice heard directly around, not on
    // the radio; a dispatcher has none). Both held: the radio.
    const bool tone_on = tone_ && std::fmod(now, 6.0) < 2.0;
    const bool radio_held = tone_ ? tone_on && !tone_aloud_ : key_held(talk_key_) || button_held_;
    const bool aloud_held = !net.console() && (tone_ ? tone_on && tone_aloud_ : key_held(aloud_key()) || aloud_button_held_);
    const bool want = can && (radio_held || aloud_held);
    const bool aloud = !radio_held;
    const auto on = channel(net);
    // The microphone opens at the first talk (or for the settings' meter)
    // and stays open for the game: nothing is sent but while talking.
    if (!tone_ && (want || (settings_open_ && voice_on_))) open_microphone();
    if (!voice_on_ && mic_.opened()) stop(sound);
    std::size_t fresh = captured_.size();
    if (mic_.opened()) {
        const auto at = captured_.size();
        captured_.resize(at + mic_.available());
        captured_.resize(at + mic_.read(captured_.data() + at, captured_.size() - at));
        const float gain = static_cast<float>(mic_gain_) / 100.0f;
        const float peak = captured_.size() > at ? audio::voice_peak(captured_.data() + at, captured_.size() - at) * gain : 0.0f;
        meter_ = (std::max)(meter_ * 0.9f, (std::min)(peak, 1.0f));
        fresh = at;
    } else {
        meter_ = 0.0f;
    }
    hear_myself(sound, captured_.data() + fresh, captured_.size() - fresh);
    if (want && (mic_.opened() || tone_)) {
        // From the radio to aloud or back, or to the other channel: a talk
        // of its own.
        if (talking_ && (talking_aloud_ != aloud || (!aloud && talking_channel_ != on))) {
            net.send_voice({.sequence = sequence_++, .last = true, .aloud = talking_aloud_, .channel = talking_channel_});
            talking_ = false;
        }
        if (!talking_) {
            talking_ = true;
            talking_aloud_ = aloud;
            talking_channel_ = aloud ? net::RadioChannel::train : on;
            sequence_ = 0;
            encoder_.reset();
        }
        hold_until_ = now + 0.2;
    }
    if (!talking_) {
        // The last 60 ms kept: a talk starts with them.
        if (captured_.size() > talk_preroll) captured_.erase(captured_.begin(), captured_.end() - static_cast<std::ptrdiff_t>(talk_preroll));
        return;
    }
    const float gain = static_cast<float>(mic_gain_) / 100.0f;
    std::size_t used = 0;
    float samples[audio::voice_frame];
    while (captured_.size() - used >= audio::voice_frame) {
        for (std::size_t i = 0; i < audio::voice_frame; ++i) samples[i] = std::clamp(captured_[used + i] * gain, -1.0f, 1.0f);
        used += audio::voice_frame;
        auto opus = encoder_.encode(samples);
        if (opus.empty()) continue;
        net.send_voice({.sequence = sequence_++, .aloud = talking_aloud_, .channel = talking_channel_, .opus = std::move(opus)});
    }
    captured_.erase(captured_.begin(), captured_.begin() + static_cast<std::ptrdiff_t>(used));
    if (!want && now >= hold_until_) {
        net.send_voice({.sequence = sequence_++, .last = true, .aloud = talking_aloud_, .channel = talking_channel_});
        talking_ = false;
    }
}

// --- The radio call.

bool ChatWindow::call_key_pressed() const {
    // Pressed, not held, and only with the game in front: Delete and Insert
    // are every program's keys (unlike the talk's, not read in the
    // background), nor while a line is written here.
    if (call_key_ == 2 || !platform::app_in_front()) return false;
    if (ImGui::GetIO().WantTextInput) return false;
    // Delete with Shift is the channel's key.
    if (call_key_ == 0 && ImGui::GetIO().KeyShift) return false;
    return ImGui::IsKeyPressed(call_key_ == 1 ? ImGuiKey_Insert : ImGuiKey_Delete, false);
}

const char* ChatWindow::call_key_name(const int key) {
    switch (key) {
    case 1: return "Insert";
    case 2: return tr("none (the button alone)");
    default: return "Delete";
    }
}

std::string ChatWindow::call_label(const NetSession& net, const double now) const {
    // What it does, or why it cannot: in the label (no tooltip).
    if (!net.radio_calls()) return tr("Radio call: this server has none (protocol 1)");
    if (now < call_ready_at_) return trf("Radio call: again in %d s", static_cast<int>(std::ceil(call_ready_at_ - now)));
    if (call_key_ == 2) return tr("Radio call");
    return trf("Radio call (%s)", call_key_name(call_key_));
}

void ChatWindow::place_call(NetSession& net, audio::AudioEngine* sound, const double now) {
    if (!net.radio_calls() || now < call_ready_at_) return;
    // The server takes one in radio_call_interval s; a second more here.
    call_ready_at_ = now + net::v2::radio_call_interval + 1.0;
    call_answer_due_ = now + 3.0;
    call_late_ = false;
    net.send_radio_call(channel(net));
    // Ours at once, as the radio's own sound.
    if (voice_on_) ring(sound, call_volume, net.console());
}

void ChatWindow::ring(audio::AudioEngine* sound, const float volume, const bool dispatcher) {
    if (!sound || !call_sound_) return;
    // One at a time: a new call cuts the one still sounding (as the cabs'
    // radio stream does).
    if (call_voice_ != 0 && sound->playing(call_voice_)) sound->stop(call_voice_);
    call_voice_ = sound->play(call_sound_, audio::VoicePlayback::once, audio::VoiceSpace::flat);
    if (call_voice_ == 0) return;
    // In the voice chat's category (the mixer's; not lowered while someone
    // talks), at its volume (a voice starts silent till set).
    sound->set_category(call_voice_, dispatcher ? audio::SoundCategory::voice_dispatcher : audio::SoundCategory::voice_general);
    sound->set(call_voice_, volume, 1.0f, glm::vec3(0.0f));
}

void ChatWindow::heard_calls(NetSession& net, audio::AudioEngine* sound, const double now) {
    bool rang = false;
    for (auto& c : net.take_radio_calls()) {
        if (c.echo) {
            // Ours back: how many it reached.
            call_answer_due_ = -1.0;
            calls_answered_ = true;
            auto line = c.heard == 0 ? std::string(tr("Your radio call: nobody heard it (nobody within reach).")) :
                                       trf("Your radio call was heard by %u.", static_cast<unsigned>(c.heard));
            if (net.station_channel()) line += std::string(" ") + (c.channel == net::RadioChannel::station ? tr("(station channel)") : tr("(train channel)"));
            if (std::exchange(call_late_, false)) line += std::string(" ") + tr("(the answer came late)");
            add_call_line(std::move(line), now);
            continue;
        }
        // A console: the other dispatchers' calls as their talks ("Hear the
        // other dispatchers").
        if (console_ && c.dispatcher && !hear_dispatchers_) continue;
        auto text = radio_caller_text(c, net.station_channel());
        callers_.push_back({.text = text, .until = now + call_shown});
        if (callers_.size() > 4) callers_.erase(callers_.begin());
        add_call_line(std::move(text), now);
        // One ring a frame however many came.
        if (!rang && voice_on_) {
            ring(sound, call_volume * (0.5f + 0.5f * std::clamp(c.gain, 0.0f, 1.0f)), c.dispatcher);
            rang = true;
        }
        calls_seen_.push_back(std::move(c));
    }
    std::erase_if(callers_, [&](const Caller& c) { return now >= c.until; });
    if (call_answer_due_ >= 0.0 && now > call_answer_due_) {
        call_answer_due_ = -1.0;
        add_call_line(tr("The server did not answer the radio call (an older openRTS server takes none)."), now);
    }
}

// --- The window.

void ChatWindow::send(NetSession& net, const double now) {
    auto text = trimmed(net::from_utf8(input_));
    input_[0] = '\0';
    if (text.empty()) return;
    net::ChatMessage message{.kind = net::ChatKind::all};
    // "/л nick text" or "/w nick text": to that player alone.
    for (const std::u16string_view command : {std::u16string_view(u"/л "), std::u16string_view(u"/w "), std::u16string_view(u"/лс ")}) {
        if (text.size() <= command.size() || text.compare(0, command.size(), command) != 0) continue;
        const auto rest = trimmed(text.substr(command.size()));
        const auto space = rest.find(u' ');
        if (space == std::u16string::npos) {
            note(tr("Write: /л <nick> <text>"), now);
            return;
        }
        message.kind = net::ChatKind::personal;
        message.to = rest.substr(0, space);
        text = trimmed(rest.substr(space + 1));
        break;
    }
    if (text.empty()) return;
    message.text = text.substr(0, net::chat_longest);
    net.send_chat(message);
}

void ChatWindow::draw(NetSession& net, audio::AudioEngine* sound, const double now) {
    const auto& io = ImGui::GetIO();
    // Tab: to the chat's line (not while writing elsewhere); a hidden chat
    // shown again.
    if (!io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Tab, false)) {
        focus_input_ = true;
        if (hidden_) {
            hidden_ = false;
            remember("chat_hidden", "0");
        }
    }
    if (hidden_ && hidden_since_ < 0.0) hidden_since_ = now;

    const auto view = ui::game_view();
    const auto speaking = talkers(net, now);
    // A talker's line in its channel's shade of the HUD palette.
    const auto say_talker = [](const Talker& t, const auto& write) {
        ImGui::PushStyleColor(ImGuiCol_Text, hud_rgb(t.station ? hud::label_colour : hud::text_colour));
        write(t.text.c_str());
        ImGui::PopStyleColor();
    };
    const auto on_the_air = [&] {
        return !net.station_channel() ? tr("ON THE AIR")
             : talking_channel_ == net::RadioChannel::station ? tr("ON THE AIR: the station channel") : tr("ON THE AIR: the train channel");
    };
    bool open = false;
    ImVec2 window_pos = view.offset(12.0f, view.size.y - 12.0f);
    // Its cross hides it while it is drawn: ended by whether it was begun, never by hidden_.
    const bool begun = !hidden_;
    if (begun) {
        ImGui::SetNextWindowPos(view.offset(12.0f, view.size.y - 12.0f), ImGuiCond_FirstUseEver, ImVec2(0.0f, 1.0f));
        ImGui::SetNextWindowSize(ImVec2(460.0f, 260.0f), ImGuiCond_FirstUseEver);
        if (focus_input_) ImGui::SetNextWindowCollapsed(false);
        hud::push_window_style(14.0f, 12.0f, true);
        const std::string title = std::string(tr("Chat and radio (the cross hides it, Tab shows it)")) + "###chat_radio";
        bool shown = true;
        open = ImGui::Begin(title.c_str(), &shown, ImGuiWindowFlags_NoFocusOnAppearing);
        window_pos = ImGui::GetWindowPos();
        if (!shown) {
            hidden_ = true;
            hidden_since_ = now;
            remember("chat_hidden", "1");
            open = false;
        }
    }
    if (open) {
        hud::push_window_font();
        // The radio's state, in words.
        const bool can_talk = voice_on_ && sound && net.voice_server();
        if (!net.chat_server()) {
            ui::wrapped_hint(tr("The server has no chat (an older openRTS)."));
        } else if (!sound) {
            ui::wrapped_hint(tr("Voice: the game runs without sound."));
        } else if (!net.voice_server()) {
            ui::wrapped_hint(tr("Voice: off on the server."));
        } else if (!voice_on_) {
            ui::wrapped_hint(tr("Voice: off here (\"Voice settings\")."));
        } else if (!mic_error_.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, hud_rgb(hud::red_colour));
            ui::wrapped_text(trf("Microphone: %s", tr(mic_error_.c_str())).c_str());
            ImGui::PopStyleColor();
        } else if (talking_ && talking_aloud_) {
            ImGui::PushStyleColor(ImGuiCol_Text, hud_rgb(hud::label_colour));
            ui::wrapped_text(tr("TALKING ALOUD: heard within 50 m, not on the radio"));
            ImGui::PopStyleColor();
        } else if (talking_) {
            ImGui::PushStyleColor(ImGuiCol_Text, hud_rgb(hud::red_colour));
            ui::wrapped_text(on_the_air());
            ImGui::PopStyleColor();
            if (!speaking.empty()) ui::wrapped_hint(tr("While you talk on the radio, the radio is not heard (as on a train radio); those next to you are."));
        } else if (net.console()) {
            ui::wrapped_hint(trf("On the radio: hold %s or \"On the radio\".", key_name(talk_key_)).c_str());
        } else {
            ui::wrapped_hint(trf("On the radio: hold %s or \"On the radio\". Aloud (heard within 50 m): %s or \"Aloud\".",
                                 key_name(talk_key_), key_name(aloud_key()))
                                 .c_str());
        }
        if (net.voice_server() && net.voice_recorded()) {
            ImGui::PushStyleColor(ImGuiCol_Text, hud_rgb(hud::red_colour));
            ui::wrapped_text(tr("The server records the voice."));
            ImGui::PopStyleColor();
        }
        // Who is talking, in a row of its own two lines high whoever talks
        // (testers 2026-12-12: "X is talking" came and went over the lines
        // and moved them); more talkers scroll in it. Who calls on the radio
        // stands first in it for call_shown s.
        if (can_talk || !callers_.empty()) {
            ImGui::BeginChild("##chat_talkers", ImVec2(0.0f, ImGui::GetTextLineHeightWithSpacing() * 2.0f), ImGuiChildFlags_None);
            if (!callers_.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, hud_rgb(hud::label_colour));
                for (auto it = callers_.rbegin(); it != callers_.rend(); ++it) ui::wrapped_text(it->text.c_str());
                ImGui::PopStyleColor();
            }
            if (speaking.empty()) {
                if (callers_.empty()) ImGui::TextDisabled("%s", tr("Nobody is talking."));
            } else {
                for (const auto& t : speaking) say_talker(t, [](const char* text) { ui::wrapped_text(text); });
            }
            ImGui::EndChild();
        }
        // A console with circles: the players in the game now inside them
        // (connected, not a console, their last place in a circle;
        // 2026-12-12, the organiser); and those in the station radio's, when
        // it has shapes of its own.
        const auto say_inside = [&](const net::RadioZone& zone, const bool station) {
            std::vector<std::string> inside;
            if (const auto& state = net.console_state()) {
                const auto places = net.players();
                for (const auto& u : state->users) {
                    if (!u.connected || u.console) continue;
                    const auto nick = net::to_utf8(u.nick);
                    for (const auto& p : places) {
                        if (p.nick != nick) continue;
                        if (net::in_radio_zone(zone, p.at.tile_x, p.at.tile_z, p.at.x, p.at.z)) inside.push_back(nick);
                        break;
                    }
                }
            }
            std::sort(inside.begin(), inside.end());
            std::string names;
            for (const auto& n : inside) names += (names.empty() ? "" : ", ") + n;
            ImGui::PushStyleColor(ImGuiCol_Text, hud_rgb(station ? hud::label_colour : hud::text_colour));
            if (station)
                ui::wrapped_text(inside.empty() ? tr("Nobody in your station radio zone now.")
                                                : trf("In your station radio zone (%zu): %s", inside.size(), names.c_str()).c_str());
            else
                ui::wrapped_text(inside.empty() ? tr("Nobody in your radio zone now.")
                                                : trf("In your radio zone (%zu): %s", inside.size(), names.c_str()).c_str());
            ImGui::PopStyleColor();
        };
        if (net.console() && !net.radio_zone().empty()) say_inside(net.radio_zone(), false);
        if (net.console() && net.station_channel() && !net.station_zone().empty()) say_inside(net.station_zone(), true);

        // The lines, over the footer: the line to write, its hint, the
        // buttons in as many rows as they take (same_line_for's).
        const auto call_text = call_label(net, now) + "###radio_call";
        const auto channel_text = std::string(channel_label(net, channel_)) + "###radio_channel";
        const auto& style = ImGui::GetStyle();
        const auto button_width = [&](const char* label) { return ImGui::CalcTextSize(label, nullptr, true).x + style.FramePadding.x * 2.0f; };
        std::vector<float> buttons{button_width(tr("On the radio (hold)"))};
        buttons.push_back(button_width(channel_text.c_str()));
        if (!net.console()) buttons.push_back(button_width(tr("Aloud (hold)")));
        buttons.push_back(button_width(call_text.c_str()));
        buttons.push_back(button_width(tr("Voice settings")));
        int button_rows = 1;
        float row_width = 0.0f;
        for (const float w : buttons) {
            if (row_width > 0.0f && row_width + style.ItemSpacing.x + w > ImGui::GetContentRegionAvail().x) {
                ++button_rows;
                row_width = w;
            } else {
                row_width += (row_width > 0.0f ? style.ItemSpacing.x : 0.0f) + w;
            }
        }
        const float footer = ImGui::GetFrameHeightWithSpacing() * static_cast<float>(1 + button_rows) + ImGui::GetTextLineHeightWithSpacing() * 2.0f;
        ImGui::BeginChild("##chat_lines", ImVec2(0.0f, -footer), ImGuiChildFlags_None);
        for (const auto& line : lines_) {
            if (!line.call.empty()) {
                // A radio call's line.
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.72f, 0.3f, 1.0f));
                ui::wrapped_text((line.time + " " + line.call).c_str());
                ImGui::PopStyleColor();
                continue;
            }
            const auto& m = line.message;
            std::string text;
            ImVec4 colour = hud_rgb(hud::text_colour);
            const auto from = net::to_utf8(m.from);
            const auto who = m.dispatcher ? trf("%s (dispatcher)", from.c_str()) : from;
            switch (m.kind) {
            case net::ChatKind::server:
                colour = hud_rgb(hud::dim_colour);
                text = trf("%s %s: %s", line.time.c_str(), tr("Server"), net::to_utf8(m.text).c_str());
                break;
            case net::ChatKind::personal:
                colour = hud_rgb(hud::label_colour);
                text = trf("%s %s to %s: %s", line.time.c_str(), who.c_str(), net::to_utf8(m.to).c_str(), net::to_utf8(m.text).c_str());
                break;
            default:
                if (m.dispatcher) colour = hud_rgb(hud::text_colour);
                text = trf("%s %s: %s", line.time.c_str(), who.c_str(), net::to_utf8(m.text).c_str());
                break;
            }
            // From inside this dispatcher's circles: said and shown on a
            // green ground behind the text (its own draw channel).
            auto* draw = ImGui::GetWindowDrawList();
            if (line.in_zone) {
                text = std::string(tr("[in your circle] ")) + text;
                colour = ImVec4(0.7f, 1.0f, 0.7f, 1.0f);
                draw->ChannelsSplit(2);
                draw->ChannelsSetCurrent(1);
            }
            ImGui::PushStyleColor(ImGuiCol_Text, colour);
            ui::wrapped_text(text.c_str());
            ImGui::PopStyleColor();
            if (line.in_zone) {
                draw->ChannelsSetCurrent(0);
                const ImVec2 lo = ImGui::GetItemRectMin();
                const ImVec2 hi = ImGui::GetItemRectMax();
                const float right = (std::max)(hi.x, lo.x + ImGui::GetContentRegionAvail().x);
                draw->AddRectFilled(ImVec2(lo.x - 3.0f, lo.y - 1.0f), ImVec2(right + 2.0f, hi.y + 1.0f), IM_COL32(40, 120, 55, 140), 3.0f);
                draw->ChannelsMerge();
            }
        }
        if (lines_shown_ != lines_added_) {
            lines_shown_ = lines_added_;
            ImGui::SetScrollHereY(1.0f);
        }
        ImGui::EndChild();

        // The line to write.
        if (focus_input_) {
            ImGui::SetKeyboardFocusHere();
            focus_input_ = false;
        }
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::InputText("##chat_say", input_, sizeof input_, ImGuiInputTextFlags_EnterReturnsTrue)) send(net, now);
        if (ImGui::IsItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            input_[0] = '\0';
            ImGui::SetWindowFocus(nullptr);
        }
        ui::wrapped_hint(tr("Tab: write; Enter: to everyone; /л <nick> <text>: to one player."));
        // "On the radio" and "Aloud" held as the keys.
        ImGui::BeginDisabled(!can_talk);
        ImGui::Button(tr("On the radio (hold)"));
        button_held_ = can_talk && ImGui::IsItemActive();
        ImGui::EndDisabled();
        // The channel it goes on, and the radio call too.
        ui::same_line_for(channel_text.c_str());
        ImGui::BeginDisabled(!net.station_channel());
        const bool on_station = channel(net) == net::RadioChannel::station;
        if (on_station) ImGui::PushStyleColor(ImGuiCol_Text, hud_rgb(hud::label_colour));
        if (ImGui::Button(channel_text.c_str())) switch_channel(net, now);
        if (on_station) ImGui::PopStyleColor();
        ImGui::EndDisabled();
        ImGui::BeginDisabled(!can_talk);
        if (!net.console()) {
            ui::same_line_for(tr("Aloud (hold)"));
            ImGui::Button(tr("Aloud (hold)"));
            aloud_button_held_ = can_talk && ImGui::IsItemActive();
        } else {
            aloud_button_held_ = false;
        }
        ImGui::EndDisabled();
        // The radio call: a press of its own, not a talk's.
        ui::same_line_for(call_text.c_str());
        ImGui::BeginDisabled(!net.radio_calls() || now < call_ready_at_);
        if (ImGui::Button(call_text.c_str())) place_call(net, sound, now);
        ImGui::EndDisabled();
        ui::same_line_for(tr("Voice settings"));
        if (ImGui::Button(tr("Voice settings"))) settings_open_ = !settings_open_;
        hud::pop_window_font();
    } else {
        button_held_ = false;
        aloud_button_held_ = false;
    }
    if (begun) {
        ImGui::End();
        hud::pop_window_style();
    }

    // Folded: the lines of the last 15 s over it, and who is talking; hidden:
    // the same where it was, with how to show it (that alone for 10 s after
    // it was hidden: testers could not tell how to get it back).
    if (!open) {
        // Hidden, they stand where the window's corner was.
        const ImVec2 at = hidden_ ? window_pos : ImVec2(window_pos.x, window_pos.y - 4.0f);
        std::vector<const Line*> recent;
        for (const auto& line : lines_)
            if (now - line.at < 15.0) recent.push_back(&line);
        const bool just_hidden = hidden_ && now - hidden_since_ < 10.0;
        // The channel: on the air, and a while after a switch.
        const bool on_air = talking_ && !talking_aloud_ && net.station_channel();
        const bool named = net.station_channel() && now < channel_shown_until_;
        if (!recent.empty() || !speaking.empty() || just_hidden || on_air || named) {
            ImGui::SetNextWindowPos(at, ImGuiCond_Always, ImVec2(0.0f, 1.0f));
            ImGui::SetNextWindowSizeConstraints(ImVec2(200.0f, 0.0f), ImVec2(view.size.x * 0.4f, view.size.y * 0.4f));
            hud::push_window_style(12.0f, 10.0f, true);
            if (ImGui::Begin("##chat_recent", nullptr,
                             ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                 ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs)) {
                hud::push_window_font();
                ImGui::PushTextWrapPos(view.size.x * 0.4f - 16.0f);
                for (const auto* line : recent) {
                    if (!line->call.empty()) {
                        // A radio call's line ("Calling: …"), as in the window.
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.72f, 0.3f, 1.0f));
                        ImGui::TextWrapped("%s", line->call.c_str());
                        ImGui::PopStyleColor();
                        continue;
                    }
                    const auto from = line->message.kind == net::ChatKind::server ? std::string(tr("Server")) : net::to_utf8(line->message.from);
                    ImGui::TextWrapped("%s", trf("%s: %s", from.c_str(), net::to_utf8(line->message.text).c_str()).c_str());
                }
                for (const auto& t : speaking) say_talker(t, [](const char* text) { ImGui::TextWrapped("%s", text); });
                if (on_air) {
                    ImGui::PushStyleColor(ImGuiCol_Text, hud_rgb(hud::red_colour));
                    ImGui::TextWrapped("%s", on_the_air());
                    ImGui::PopStyleColor();
                } else if (named) {
                    ImGui::TextWrapped("%s", channel_label(net, channel_));
                }
                if (hidden_) ImGui::TextDisabled("%s", tr("Tab: the chat"));
                ImGui::PopTextWrapPos();
                hud::pop_window_font();
            }
            ImGui::End();
            hud::pop_window_style();
        }
    }
    if (settings_open_) draw_settings(net, now, sound);
    if (!server_message_.empty()) {
        const auto view = ui::game_view();
        ImGui::SetNextWindowPos(view.offset(view.size.x * 0.5f, view.size.y * 0.3f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(420.0f, 0.0f), ImGuiCond_Appearing);
        const std::string title = std::string(tr("Message from the server")) + "###server_message";
        bool shown = true;
        hud::push_window_style(16.0f, 14.0f, true);
        if (ImGui::Begin(title.c_str(), &shown, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoFocusOnAppearing)) {
            hud::push_window_font();
            ui::wrapped_text(server_message_.c_str());
            if (ImGui::Button((std::string(tr("OK")) + "##server_message").c_str())) shown = false;
            hud::pop_window_font();
        }
        ImGui::End();
        hud::pop_window_style();
        if (!shown) server_message_.clear();
    }
}

void ChatWindow::draw_settings(const NetSession& net, const double now, audio::AudioEngine* sound) {
    (void)now;
    ImGui::SetNextWindowSize(ImVec2(420.0f, 0.0f), ImGuiCond_FirstUseEver);
    const std::string title = std::string(tr("Voice settings")) + "###voice_settings";
    hud::push_window_style(16.0f, 14.0f, true);
    if (!ImGui::Begin(title.c_str(), &settings_open_, ImGuiWindowFlags_NoFocusOnAppearing)) {
        ImGui::End();
        hud::pop_window_style();
        return;
    }
    hud::push_window_font();
    if (ui::wrapped_checkbox(tr("Voice: hear and talk"), &voice_on_)) remember("voice_on", voice_on_ ? "1" : "0");
    if (console_) {
        if (ui::wrapped_checkbox(tr("Hear the other dispatchers"), &hear_dispatchers_))
            remember("voice_hear_dispatchers", hear_dispatchers_ ? "1" : "0");
        ui::wrapped_hint(hear_dispatchers_ ? tr("The other dispatchers' talks are heard, as the players'.")
                                           : tr("Only the players are heard; the other dispatchers' talks are not (they hear you as they choose)."));
    }
    // The radio's channels: a console's each on its own, a player's the one
    // chosen or both.
    if (!net.station_channel()) {
        ui::wrapped_hint(tr("This server has no station channel: the train channel alone."));
    } else if (console_) {
        const auto one = [](const char* label, const char* id, bool& on, const char* key, int& volume, const char* volume_key) {
            if (ui::wrapped_checkbox(label, &on)) remember(key, on ? "1" : "0");
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::BeginDisabled(!on);
            if (ImGui::SliderInt(id, &volume, 0, 200, tr("volume %d%%"))) remember(volume_key, std::to_string(volume));
            ImGui::EndDisabled();
        };
        one(tr("Hear the train channel"), "##voice_train_volume", hear_train_, "voice_hear_train", train_volume_, "voice_train_volume");
        one(tr("Hear the station channel"), "##voice_station_volume", hear_station_, "voice_hear_station", station_volume_, "voice_station_volume");
    } else if (ui::wrapped_checkbox(tr("Hear both radio channels, the train and the station one"), &hear_both_)) {
        remember("voice_hear_both", hear_both_ ? "1" : "0");
    }

    if (!mics_listed_) {
        mic_names_ = audio::Microphone::devices();
        mics_listed_ = true;
    }
    ImGui::TextUnformatted(tr("Microphone"));
    ImGui::SetNextItemWidth(-1.0f);
    const std::string shown = mic_name_.empty() ? std::string(tr("The system's default")) : mic_name_;
    if (ImGui::BeginCombo("##voice_mic", shown.c_str())) {
        const auto pick = [&](const std::string& name, const char* label) {
            if (ImGui::Selectable(label, name == mic_name_) && name != mic_name_) {
                mic_name_ = name;
                remember("voice_microphone", mic_name_);
                mic_.close();
                mic_tried_ = false;
                captured_.clear();
            }
        };
        pick({}, tr("The system's default"));
        for (const auto& name : mic_names_) pick(name, name.c_str());
        ImGui::EndCombo();
    }
    if (ImGui::Button(tr("Look for microphones again"))) {
        mics_listed_ = false;
        mic_.close();
        mic_tried_ = false;
    }

    ImGui::TextUnformatted(tr("Microphone gain"));
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::SliderInt("##voice_gain", &mic_gain_, 0, 300, "%d%%")) remember("voice_microphone_gain", std::to_string(mic_gain_));
    ImGui::TextUnformatted(tr("Microphone level"));
    ImGui::ProgressBar(meter_, ImVec2(-1.0f, 0.0f), mic_.opened() ? "" : tr("not open"));

    // The others' voices: the mixer's three (the settings' "Sound" too).
    draw_sound_mixer(sound, true, -1.0f);

    ui::wrapped_text(tr("The radio's key (held)"));
    ImGui::SetNextItemWidth(-1.0f);
    const char* keys[] = {tr("The mouse's forward side button"), "Backspace", tr("Right Ctrl")};
    if (ImGui::Combo("##voice_key", &talk_key_, keys, 3)) remember("voice_talk_key", std::to_string(talk_key_));
    ui::wrapped_text(tr("Aloud, not on the radio (held; heard within 50 m)"));
    ImGui::SetNextItemWidth(-1.0f);
    const char* aloud_keys[] = {tr("Right Ctrl"), "Backspace", tr("The mouse's forward side button")};
    if (ImGui::Combo("##voice_aloud_key", &aloud_key_, aloud_keys, 3)) remember("voice_aloud_key", std::to_string(aloud_key_));
    if (aloud_key() == talk_key_) {
        ImGui::PushStyleColor(ImGuiCol_Text, hud_rgb(hud::red_colour));
        ui::wrapped_text(tr("Both on one key: it talks on the radio, aloud is not used."));
        ImGui::PopStyleColor();
    }
    ui::wrapped_hint(tr("Next to a player (within 15 m, the same cab) his voice is heard directly, in the world, not through the radio."));
    ui::wrapped_text(tr("The radio call's key (pressed; with the game in front only)"));
    ImGui::SetNextItemWidth(-1.0f);
    const char* call_keys[] = {call_key_name(0), call_key_name(1), call_key_name(2)};
    if (ImGui::Combo("##voice_call_key", &call_key_, call_keys, 3)) remember("voice_call_key", std::to_string(call_key_));
    ui::wrapped_hint(tr("The call: its tone at all who would hear you on the radio now, \"Calling: …\" on their screens; one in 5 s."));
    if (ui::wrapped_checkbox(tr("The keys work with another window in front"), &keys_background_))
        remember("voice_keys_background", keys_background_ ? "1" : "0");
    ui::wrapped_hint(keys_background_ ? tr("The radio's and aloud's keys talk with the game in the background or minimised too: in another program they talk as well.")
                                      : tr("With another window in front the radio's and aloud's keys do nothing."));

    if (ui::wrapped_checkbox(tr("As the train radio: its band, hiss and squelch"), &radio_)) remember("voice_radio", radio_ ? "1" : "0");

    ImGui::Separator();
    ui::wrapped_checkbox(tr("Hear myself through the radio (a check)"), &self_listen_);
    ImGui::BeginDisabled(!self_listen_);
    ui::wrapped_text(trf("Signal %d%%: as from %.1f km", self_signal_, (100 - self_signal_) / 10.0).c_str());
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::SliderInt("##voice_self_signal", &self_signal_, 0, 100, "%d%%");
    ImGui::EndDisabled();
    ui::wrapped_hint(tr("Your microphone as the others hear it, at once and without the server, while this window is open. In headphones: "
                        "through the speakers the microphone hears itself and howls."));
    ImGui::Separator();
    ui::wrapped_hint(tr("Players hear each other within 10 km, on the station channel within 4 km: full near, a fifth at the edge, with more hiss farther off. The dispatcher is heard "
                        "everywhere at 70 percent and hears so. At most 5 talks at once. The microphone opens at the first talk; nothing is sent "
                        "but while a key is held."));
    hud::pop_window_font();
    ImGui::End();
    hud::pop_window_style();
}

} // namespace openrts::viewer
#endif
