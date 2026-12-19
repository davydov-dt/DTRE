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

#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>

#include "hud_style.hpp"
#include "net_session.hpp"
#include "ui_text.hpp"
#include "viewer_state.hpp"

namespace openrts::viewer {

namespace {

// A talk waits for 60 ms of it before it plays (the network's unevenness),
// and keeps 60 ms from before the key was pressed.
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
    // The others' voices: 100 % twice the loudness the old 100 % had (testers
    // 2026-12-09: the dispatcher unheard in a loud cab), up to 200 % (4 x).
    // The old setting ("voice_volume", 1 x at 100 %) kept as it sounded.
    if (const auto set = remembered("radio_volume")) {
        voice_volume_ = number_or(set, 100, 0, 200);
    } else if (const auto old = remembered("voice_volume")) {
        voice_volume_ = number_or(old, 100, 0, 200) / 2;
    }
    talk_key_ = number_or(remembered("voice_talk_key"), 0, 0, 2);
    aloud_key_ = number_or(remembered("voice_aloud_key"), 0, 0, 2);
    radio_ = remembered("voice_radio").value_or("1") == "1";
    hidden_ = remembered("chat_hidden").value_or("0") == "1";
}

void ChatWindow::add_line(net::ChatMessage message, const double now) {
    if (message.kind == net::ChatKind::server && message.dispatcher) server_message_ = net::to_utf8(message.text);
    lines_.push_back({.message = std::move(message), .time = clock_now(), .at = now});
    while (lines_.size() > lines_kept) lines_.pop_front();
    ++lines_added_;
}

void ChatWindow::note(const std::string& text, const double now) {
    add_line({.kind = net::ChatKind::server, .text = net::from_utf8(text)}, now);
}

void ChatWindow::frame(NetSession& net, audio::AudioEngine* sound, const std::optional<formats::RoutePosition>& origin) {
    // Once a frame, however often the scene's overlay is drawn.
    if (ImGui::GetFrameCount() == last_frame_) return;
    last_frame_ = ImGui::GetFrameCount();
    origin_ = origin;
    load_settings();
    const double now = ImGui::GetTime();
    for (auto& message : net.take_chat()) add_line(std::move(message), now);
    hear(net, sound, now);
    talk(net, sound, now);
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
    }
    talks_.clear();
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

std::vector<std::string> ChatWindow::talkers(const double now) const {
    std::vector<std::string> out;
    for (const auto& [_, t] : talks_) {
        if (t.ended || now - t.heard > 0.4) continue;
        const int signal = static_cast<int>(std::lround(t.signal * 100.0f));
        if (t.dispatcher) {
            out.push_back(trf("Dispatcher \"%s\" is talking", t.nick.c_str()));
        } else if (t.place) {
            // Heard directly: aloud, or on the radio next to us.
            const auto away = trf("%u m", static_cast<unsigned>(t.distance == net::voice_no_distance ? 0u : t.distance));
            out.push_back(t.aloud ? trf("Player \"%s\" is talking aloud, %s away", t.nick.c_str(), away.c_str())
                                  : trf("Player \"%s\" is talking on the radio next to you, %s away", t.nick.c_str(), away.c_str()));
        } else if (t.distance == net::voice_no_distance) {
            out.push_back(trf("Player \"%s\" is talking, signal %d%%", t.nick.c_str(), signal));
        } else {
            const auto away = t.distance >= 1000 ? trf("%.2f km", t.distance / 1000.0) : trf("%u m", static_cast<unsigned>(t.distance));
            out.push_back(trf("Player \"%s\" is talking, %s away, signal %d%%", t.nick.c_str(), away.c_str(), signal));
        }
    }
    return out;
}

// --- Hearing.

void ChatWindow::hear(NetSession& net, audio::AudioEngine* sound, const double now) {
    auto frames = net.take_voice();
    if (!sound || !voice_on_) {
        close_talks(sound);
        return;
    }
    float samples[audio::voice_frame];
    // On the air ourselves (the radio's key; aloud the radio is not keyed):
    // the radio's talks go on in silence (decoded still, so their talk goes
    // on where it is when we let the key go). A voice heard directly is
    // heard on, as it is, without the radio.
    const bool deaf = talking_ && !talking_aloud_;
    const auto put = [&](Talk& t, const float signal) {
        if (t.place) {
            audio::plain_voice(samples, audio::voice_frame);
        } else if (deaf) {
            std::fill(std::begin(samples), std::end(samples), 0.0f);
        } else if (radio_) {
            t.radio->process(samples, audio::voice_frame, signal, true);
        } else {
            audio::plain_voice(samples, audio::voice_frame);
        }
        sound->push_stream(t.stream, samples, audio::voice_frame);
    };
    for (auto& f : frames) {
        auto it = talks_.find(f.speaker);
        if (it == talks_.end()) {
            if (f.last || f.opus.empty()) continue;
            // At most net::voice_channels talks: one that has played out
            // makes room, else the new one is not heard.
            if (talks_.size() >= net::voice_channels) {
                const auto idle = std::find_if(talks_.begin(), talks_.end(),
                                               [&](const auto& item) { return item.second.ended && sound->stream_queued(item.second.stream) == 0; });
                if (idle == talks_.end()) continue;
                sound->close_stream(idle->second.stream);
                talks_.erase(idle);
            }
            Talk t;
            t.stream = sound->open_stream(audio::voice_rate, talk_prime);
            if (t.stream == 0) continue;
            t.decoder = std::make_unique<audio::VoiceDecoder>();
            t.radio = std::make_unique<audio::RadioVoice>(f.speaker * 2654435761u + 1u);
            it = talks_.emplace(f.speaker, std::move(t)).first;
        }
        auto& t = it->second;
        t.nick = net::to_utf8(f.nick);
        t.dispatcher = f.dispatcher;
        t.gain = f.gain;
        t.signal = f.signal;
        t.distance = f.distance;
        t.aloud = f.aloud;
        if (!f.last || f.place) t.place = f.place; // the end frame alone carries none
        if (t.ended) {
            if (f.last) continue;
            // A new talk.
            t.ended = false;
            t.next = f.sequence;
            t.frames = t.lost = 0;
            sound->end_stream(t.stream, false);
        }
        t.heard = now;
        const auto gap = static_cast<std::uint16_t>(f.sequence - t.next);
        if (gap >= 0x8000) continue; // older than one played (UDP's order)
        // Frames lost (UDP): made up, the last from this one's correction.
        const int lost = (std::min)(static_cast<int>(gap), 3);
        t.lost += gap;
        for (int i = 0; i < lost; ++i) {
            t.decoder->conceal(i + 1 == lost && !f.opus.empty() ? &f.opus : nullptr, samples);
            put(t, f.signal);
        }
        if (!f.opus.empty() && t.decoder->decode(f.opus, samples)) {
            put(t, f.signal);
            ++t.frames;
        }
        t.next = static_cast<std::uint16_t>(f.sequence + 1);
        if (f.last) {
            if (radio_ && !deaf && !t.place) {
                const auto tail = t.radio->squelch_tail(f.signal);
                sound->push_stream(t.stream, tail.data(), tail.size());
            }
            sound->end_stream(t.stream, true);
            t.ended = true;
            if (t.place) {
                const auto lost = static_cast<unsigned>(t.lost);
                const auto away = static_cast<unsigned>(t.distance);
                std::cout << (t.aloud ? trf("voice: %s talked aloud %.1f s (%u frames lost), heard directly %u m away", t.nick.c_str(),
                                            t.frames * 0.02, lost, away)
                                      : trf("voice: %s talked on the radio %.1f s (%u frames lost), heard directly %u m away",
                                            t.nick.c_str(), t.frames * 0.02, lost, away))
                          << std::endl;
            } else {
                std::cout << trf("voice: %s talked %.1f s (%u frames lost), at %d%%, signal %d%%", t.nick.c_str(), t.frames * 0.02,
                                 static_cast<unsigned>(t.lost), static_cast<int>(std::lround(t.gain * 100.0f)),
                                 static_cast<int>(std::lround(t.signal * 100.0f)))
                          << std::endl;
            }
        }
    }
    // A talk whose frames stopped without its end (lost, gone): what came
    // plays out; one silent for a while gives its place up. Each frame: its
    // loudness (a voice heard directly by the server's distance,
    // net::direct_voice_gain), and its side from the speaker's place in the
    // scene (the listener turns).
    for (auto it = talks_.begin(); it != talks_.end();) {
        auto& t = it->second;
        const float direct = t.place ? net::direct_voice_gain(t.distance) : 1.0f;
        sound->set_stream_volume(t.stream, t.gain * direct * voice_gain());
        std::optional<glm::vec3> at;
        if (t.place && origin_) {
            constexpr double tile = 2048.0;
            at = glm::vec3{static_cast<float>((t.place->tile_x - origin_->tile_x) * tile + t.place->x - origin_->x),
                           static_cast<float>(t.place->y - origin_->y),
                           static_cast<float>((t.place->tile_z - origin_->tile_z) * tile + t.place->z - origin_->z)};
        }
        sound->set_stream_place(t.stream, at);
        if (!t.ended && now - t.heard > 0.5) {
            sound->end_stream(t.stream, true);
            t.ended = true;
        }
        if (t.ended && now - t.heard > 10.0 && sound->stream_queued(t.stream) == 0) {
            sound->close_stream(t.stream);
            it = talks_.erase(it);
        } else {
            ++it;
        }
    }
}

// --- Talking.

bool ChatWindow::key_held(const int key) {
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
        // From the radio to aloud or back: a talk of its own.
        if (talking_ && talking_aloud_ != aloud) {
            net.send_voice({.sequence = sequence_++, .last = true, .aloud = talking_aloud_});
            talking_ = false;
        }
        if (!talking_) {
            talking_ = true;
            talking_aloud_ = aloud;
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
        net.send_voice({.sequence = sequence_++, .aloud = talking_aloud_, .opus = std::move(opus)});
    }
    captured_.erase(captured_.begin(), captured_.begin() + static_cast<std::ptrdiff_t>(used));
    if (!want && now >= hold_until_) {
        net.send_voice({.sequence = sequence_++, .last = true, .aloud = talking_aloud_});
        talking_ = false;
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
    const auto speaking = talkers(now);
    bool open = false;
    ImVec2 window_pos = view.offset(12.0f, view.size.y - 12.0f);
    if (!hidden_) {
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
            ui::wrapped_text(tr("ON THE AIR"));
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
        ImGui::PushStyleColor(ImGuiCol_Text, hud_rgb(hud::text_colour));
        for (const auto& line : speaking) ui::wrapped_text(line.c_str());
        ImGui::PopStyleColor();

        // The lines.
        const float footer = ImGui::GetFrameHeightWithSpacing() * 2.0f + ImGui::GetTextLineHeightWithSpacing() * 2.0f;
        ImGui::BeginChild("##chat_lines", ImVec2(0.0f, -footer), ImGuiChildFlags_None);
        for (const auto& line : lines_) {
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
            ImGui::PushStyleColor(ImGuiCol_Text, colour);
            ui::wrapped_text(text.c_str());
            ImGui::PopStyleColor();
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
        if (!net.console()) {
            ui::same_line_for(tr("Aloud (hold)"));
            ImGui::Button(tr("Aloud (hold)"));
            aloud_button_held_ = can_talk && ImGui::IsItemActive();
        } else {
            aloud_button_held_ = false;
        }
        ImGui::EndDisabled();
        ui::same_line_for(tr("Voice settings"));
        if (ImGui::Button(tr("Voice settings"))) settings_open_ = !settings_open_;
        hud::pop_window_font();
    } else {
        button_held_ = false;
        aloud_button_held_ = false;
    }
    if (!hidden_) {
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
        if (!recent.empty() || !speaking.empty() || just_hidden) {
            ImGui::SetNextWindowPos(at, ImGuiCond_Always, ImVec2(0.0f, 1.0f));
            ImGui::SetNextWindowSizeConstraints(ImVec2(200.0f, 0.0f), ImVec2(view.size.x * 0.4f, view.size.y * 0.4f));
            hud::push_window_style(12.0f, 10.0f, true);
            if (ImGui::Begin("##chat_recent", nullptr,
                             ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                 ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs)) {
                hud::push_window_font();
                ImGui::PushTextWrapPos(view.size.x * 0.4f - 16.0f);
                for (const auto* line : recent) {
                    const auto from = line->message.kind == net::ChatKind::server ? std::string(tr("Server")) : net::to_utf8(line->message.from);
                    ImGui::TextWrapped("%s", trf("%s: %s", from.c_str(), net::to_utf8(line->message.text).c_str()).c_str());
                }
                ImGui::PushStyleColor(ImGuiCol_Text, hud_rgb(hud::text_colour));
                for (const auto& line : speaking) ImGui::TextWrapped("%s", line.c_str());
                ImGui::PopStyleColor();
                if (hidden_) ImGui::TextDisabled("%s", tr("Tab: the chat"));
                ImGui::PopTextWrapPos();
                hud::pop_window_font();
            }
            ImGui::End();
            hud::pop_window_style();
        }
    }
    if (settings_open_) draw_settings(now);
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

void ChatWindow::draw_settings(const double now) {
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

    ImGui::TextUnformatted(tr("The others' voices"));
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::SliderInt("##voice_volume", &voice_volume_, 0, 200, "%d%%")) remember("radio_volume", std::to_string(voice_volume_));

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
    ui::wrapped_hint(tr("Players hear each other within 10 km: full near, a fifth at 10 km, with more hiss farther off. The dispatcher is heard "
                        "everywhere at 70 percent and hears so. At most 5 talks at once. The microphone opens at the first talk; nothing is sent "
                        "but while a key is held."));
    hud::pop_window_font();
    ImGui::End();
    hud::pop_window_style();
}

} // namespace openrts::viewer
#endif
