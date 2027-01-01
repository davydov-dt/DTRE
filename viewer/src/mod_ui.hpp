// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What the script mods show, play and listen to in the game (docs/mods-api.md
// §6.10 - §6.13, stage 3): their documents (ui.Open: RmlUi documents in
// windows of the game, a "panel" without a title bar, a "hud" that takes no
// input), their screens on cars' images (ui.Screen), the forms a server
// opens (form_open: the same windows, the player's clicks back to it), their
// sounds (sound.Play, At, AtPoint), their keys (input.Bind: listed in the
// Scripts window, the player may give another) and the debug drawing
// (render.Line, render.Text). RmlUi is the trains' displays' (TrainDisplays):
// the documents are made in it, drawn into images of its renderer and shown
// with ImGui; when it starts anew (another route, the graphics device
// lost) they are made again from what is kept here.

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <glm/mat4x4.hpp>
#include <openrts/mods/view.hpp>
#include <openrts/net/v2/messages.hpp>

namespace openrts::audio {
class AudioEngine;
}

namespace openrts::viewer {

class TrainDisplays;

class ModUi final : public mods::View {
public:
    ModUi();
    ~ModUi() override;
    ModUi(const ModUi&) = delete;
    ModUi& operator=(const ModUi&) = delete;

    // What the frame gives (before the mods' frame): RmlUi (null: the
    // documents wait), the sound (null: none), the cars' centres in the
    // world when asked (the sounds on cars, CarUnderCursor).
    struct Frame {
        TrainDisplays* rml = nullptr;
        audio::AudioEngine* sound = nullptr;
        std::function<std::vector<std::pair<std::uint64_t, mods::Point>>()> cars;
        // The player's cab's keys (AssignKey) and what each works: with the
        // game's own (game_keys.hpp) a mod's key gives way to them.
        std::function<std::vector<std::pair<std::string, std::string>>()> cab_keys;
    };
    void begin_frame(Frame frame);
    // The frame's camera once the scene has placed it (before draw()): in
    // the world, the scene's coordinates to the clip's, the scene's
    // (0, 0, 0) in the world (the debug drawing, the sounds' places).
    void set_camera(const std::optional<mods::CameraData>& camera, const glm::mat4& view_projection, const mods::Point& origin);
    // A form's links (style sheets, pictures) read from the server mod of
    // that id the player downloaded (null: none, only /openrts/...).
    void set_form_files(std::function<std::shared_ptr<const core::Vfs>(const std::string& mod)> files);
    // ImGui, with the panels: the documents' windows (their input to them,
    // drawn into their images for this frame), the debug lines and labels,
    // the mods' keys pressed.
    void draw();

    // A server's forms (protocol v2 revision 3): opened, changed, closed by
    // it; what the player did, to send (form_event, form_closed).
    void form_open(const net::v2::FormOpen& form);
    void form_model(const net::v2::FormModel& model);
    void form_close(std::uint64_t form);
    [[nodiscard]] std::vector<std::pair<net::v2::MessageType, net::Bytes>> take_form_messages();
    // The server gone: its forms closed.
    void forms_gone();

    // The mods' keys for the Scripts window: their id, label, key; the
    // player's own key for one (kept in viewer_state.ini, "" back to the mod's).
    struct KeyInfo {
        std::string id, label, key;
        bool own = false; // the player's, not the mod's
    };
    [[nodiscard]] std::vector<KeyInfo> keys() const;
    void set_own_key(const std::string& id, const std::string& key);
    // The Scripts window's part: the keys, a key changed by the next press.
    void draw_keys();

    // Open documents, screens and sounds, for the Scripts window.
    [[nodiscard]] std::size_t documents() const noexcept;

    // mods::View
    std::uint64_t open(const mods::DocumentSpec& spec, std::string& error) override;
    std::uint64_t open_screen(const mods::ScreenSpec& spec, std::string& error) override;
    void set_model(std::uint64_t document, const std::string& member, const core::json5::Value& value) override;
    void set_visible(std::uint64_t document, bool visible) override;
    void close(std::uint64_t document) override;
    void set_canvas(std::uint64_t document, std::vector<formats::CanvasCommand> commands) override;
    void place(std::uint64_t document, std::uint64_t car, std::uint64_t object, const std::string& surface, bool on) override;
    [[nodiscard]] std::optional<std::string> element(std::uint64_t document, const std::string& id) override;
    bool set_element(std::uint64_t document, const std::string& id, const std::string& what, const std::string& name,
                     const std::string& value) override;
    [[nodiscard]] std::vector<mods::UiEvent> take_events() override;
    [[nodiscard]] std::vector<std::uint64_t> take_closed() override;
    void message(const std::string& text, const std::string& kind) override;
    std::uint64_t play(const mods::SoundSpec& spec, std::string& error) override;
    [[nodiscard]] bool playing(std::uint64_t sound) const override;
    void set_volume(std::uint64_t sound, double volume) override;
    void stop(std::uint64_t sound) override;
    void bind(const std::string& id, const std::string& key, const std::string& label) override;
    void unbind(const std::string& id) override;
    [[nodiscard]] std::string key_of(const std::string& id) const override;
    [[nodiscard]] std::vector<std::string> take_pressed() override;
    [[nodiscard]] std::optional<std::uint64_t> car_under_cursor() const override;
    [[nodiscard]] std::optional<std::pair<mods::Point, mods::Point>> cursor_ray() const override;
    void line(const mods::Point& from, const mods::Point& to, std::uint32_t rgba, double seconds) override;
    void text(const mods::Point& at, const std::string& text, std::uint32_t rgba, double seconds) override;
    [[nodiscard]] std::optional<mods::CameraData> camera() const override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// The built-in style sheet of the mods' documents (/openrts/theme.rcss):
// the game's dark look; every mod document gets it first.
[[nodiscard]] const std::string& mods_theme_rcss();

} // namespace openrts::viewer
