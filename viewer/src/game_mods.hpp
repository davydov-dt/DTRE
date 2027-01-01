// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The player's script mods in the game (docs/mods-api.md §1.3, §1.4, §2.7):
// openrts.ini's [Mods] with a mod.json5 and the packs with one. In single
// player the game is its own server: both sides run, the server's commands
// on the game's clock and pause; in a network game the players' side alone
// (the server runs its own list, --mod). The "Scripts" window shows them.
// Stage 3: their documents, sounds and keys (mod_ui.hpp); in a network
// game the server's mods' client parts, downloaded (protocol v2 revision
// 3, docs/mods-api.md §1.4) and run beside the player's own, and the
// server's forms.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openrts/mods/objects.hpp>
#include <openrts/mods/shaders.hpp>

namespace openrts::viewer {

class GameModWorld; // game_mods_world.hpp
class ModUi;        // mod_ui.hpp

class GameMods {
public:
    GameMods();
    ~GameMods();
    GameMods(const GameMods&) = delete;
    GameMods& operator=(const GameMods&) = delete;

    // Once the scene has loaded (the mods read what it is: single player or a network game).
    void start(const std::filesystem::path& root, bool networked);
    [[nodiscard]] bool started() const noexcept { return started_; }
    // The mods loaded (each counted once, both sides or one).
    [[nodiscard]] std::size_t count() const noexcept;

    // What the server side's commands change in single player.
    struct World {
        double& time_of_day; // s since midnight
        float& speed;        // the clock's pace
        bool& paused;        // the game's pause (Pause, F1)
        bool standing;       // the world stands for another reason (the menu, the loading)
        // Stage 2: the scene's world (trains, track, ground; nullptr none)
        // and the window clock's season and weather (ClockControls).
        GameModWorld* data = nullptr;
        int* season = nullptr;
        int* weather = nullptr;
        // A network game (stage 3): the mods' and forms' messages the
        // server sent since the last frame (type, body), and the way back.
        std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>> from_server;
        std::function<bool(std::uint32_t type, const std::vector<std::uint8_t>& body)> to_server;
    };
    // A frame, before the clock moves on by `elapsed` (real seconds): in
    // single player the server side's tick (the player's changes since the
    // last frame told first, the slot, the commands of phases 1, 3 and 4,
    // net's outputs), then the players' side's frame.
    void frame(World world, double elapsed);
    // Single player: the mods' say on a train about to be made
    // (trains.Spawning; mods/train_spawn.hpp). The first train is made while
    // the scene loads, before the first frame: the mods are started here if
    // they were not and the game's server side is loaded (the players' side
    // at the first frame, as before). `data`: the scene's world;
    // `time_of_day`: the clock as the game starts.
    void train_spawning(const std::filesystem::path& root, GameModWorld* data, bool networked, double time_of_day, mods::TrainDraft& draft);

    // The "Scripts" window (ImGui): the mods of each side, their state,
    // time, memory, errors and util.Debug's values; a paused one resumed.
    void draw(bool& open);
    // Each mod's settings' window opened at the next draw (--capture-scripts).
    void open_settings_windows();
    // Their documents, sounds, keys and debug drawing (stage 3): the frame's
    // inputs before frame(), the windows with the game's panels.
    [[nodiscard]] ModUi& ui();
    void draw_ui();
    // The world's objects with a model (stage 4): the player's own mods'
    // and the server's (single player: the game's own server side's).
    [[nodiscard]] std::vector<mods::DrawnObject> drawn_objects() const;
    // How those with bones are, after a frame drew them (ModHost::animations_said).
    void animations_said(std::vector<mods::AnimationNews> news);
    // Their lights (render.Light, stage 6), added to the scene's this frame.
    [[nodiscard]] std::vector<mods::DrawnLight> drawn_lights() const;
    [[nodiscard]] std::vector<mods::DrawnCar> drawn_cars() const;
    // The player's own mods' post effects in one (render.PostEffect; a
    // server's mods have none); as none while the player's setting
    // «Постэффекты модов» is off (on by default: no pass of their own).
    [[nodiscard]] mods::DrawnPost drawn_post() const;
    [[nodiscard]] static bool post_effects_allowed();
    static void allow_post_effects(bool on);
    // The mods' shader passes this frame (render.PostEffect "Shader",
    // docs/mods-api.md §1.17), in order: the player's own mods' while
    // «Шейдеры модов» is on, a server's mods' while «Шейдеры из модов
    // сервера» is on (both off by default; off, they are not loaded). A
    // blocked one (the game crashed or lost the GPU while it was new), or a
    // server's whose text changed in the session, is told to its mod.
    struct ShaderPass {
        mods::DrawnPostShader shader;
        bool servers = false;
    };
    [[nodiscard]] std::vector<ShaderPass> shader_passes();
    // The game could not draw one: its Error, its mod's journal.
    void shader_failed(std::uint64_t id, bool servers, const std::string& why);
    // Made at start(): none before.
    [[nodiscard]] mods::ShaderGuard* shader_guard() noexcept;
    [[nodiscard]] static bool shaders_allowed();
    static void allow_shaders(bool on);
    [[nodiscard]] static bool server_shaders_allowed();
    static void allow_server_shaders(bool on);
    // The mods' status and debugger as one JSON5 request and answer (stage
    // 6, ModHost::command): the MCP tool "mods". side: "server" asks single
    // player's server side, or the server's mods at this player; else his own.
    [[nodiscard]] std::string command(std::string_view request, bool may_change);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    bool started_ = false;
};

} // namespace openrts::viewer
