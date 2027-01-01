// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The player's control desks in the game: the devices read
// (desk_devices.hpp), what they work (desk_controls.hpp), the file it is
// kept in (control_desks.json5 in user_data_directory()) and the window it
// is assigned in (Esc, "Controls", "Desks and joysticks"; desk_window.cpp).
// Nothing is read and no thread runs without assignments or the window open.
//
// The cab for other programs (cab_api.hpp) is switched on in the same window
// and works beside: its port on 127.0.0.1 is open only while it is on.

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "cab_api.hpp"
#include "desk_controls.hpp"
#include "desk_devices.hpp"
#include "line_port.hpp"

namespace openrts::viewer {

class Desks {
public:
    Desks();
    ~Desks();
    Desks(const Desks&) = delete;
    Desks& operator=(const Desks&) = delete;

    [[nodiscard]] DeskControls& controls() noexcept { return controls_; }
    // The cab's controls are wanted: assignments at work, the window open,
    // another program listening.
    [[nodiscard]] bool active() const noexcept { return reading() || api_.clients() != 0; }
    // Each frame: the devices' states taken, what the programs said.
    // `in_cab`: the player has a cab to work (a test desk's script goes on
    // only then).
    void read(double dt, bool in_cab);
    // Each frame, once the cab is worked: the programs' commands and what
    // they are told. `hands` the cab he is at (null: none).
    void answer(CabHands* hands, const CabPanel& panel, double dt);
    // Before `hands` goes: everything held there let go.
    void leave(CabHands& hands);
    // Where a control of `hands` is drawn, in positions from 0, when that is
    // not where the cab has it: by the axis that works it, else by a
    // program's "draw". The picture only: whatever is not it asks `hands`.
    [[nodiscard]] std::optional<float> drawn(const CabHands& hands, std::size_t control) const;

    void open() noexcept { open_ = true; }
    [[nodiscard]] bool is_open() const noexcept { return open_; }
    // The window; `hands` the cab he is at (null: none).
    void draw(const CabHands* hands);

private:
    [[nodiscard]] bool reading() const noexcept { return open_ || controls_.wanted(); }
    void read_devices(double dt, bool in_cab);
    void set_api(bool on); // and remembered
    void open_port();
    void draw_api();
    void save();
    void changed(); // an assignment: at work at once, and kept
    // The window's parts.
    void draw_devices();
    void draw_list(const CabHands& hands);
    void draw_control(const CabHands& hands, std::size_t control);
    void draw_learning(const CabHands& hands, std::size_t control);
    // False: it was removed.
    bool draw_binding(const CabHands& hands, std::size_t control, std::size_t binding);
    bool draw_axis(DeskBinding& binding, const CabControl& control, bool& edited);
    void learn(const CabHands& hands, std::size_t control);
    [[nodiscard]] DeskBinding new_binding(const CabHands& hands, std::size_t control) const;
    [[nodiscard]] std::string source_text(const DeskBinding& binding) const;

    DeskControls controls_;
    std::unique_ptr<DeskSource> source_;
    ScriptedDesks* script_ = nullptr; // source_, a test's
    double script_time_ = 0.0;
    std::vector<DeskDevice> devices_; // the last read
    std::vector<DeskRegistry::Known> known_;
    std::filesystem::path file_;
    std::string problem_; // the file not read or not written

    LinePort port_;
    CabApi api_;
    int api_port_ = cab_api_port;
    std::string api_problem_;
    std::vector<LinePort::Event> said_;

    bool open_ = false;
    std::uint32_t cab_ = 0; // the cab the choice below is of (CabHands::serial)
    std::string selected_;  // CabControl::name
    std::array<char, 64> find_{};
    std::optional<std::size_t> dragged_border_;

    // The player shows what works a control.
    struct Learning {
        enum class Kind : std::uint8_t {
            any,    // the first thing moved
            travel, // an axis: from stop to stop
            each,   // a button for each position, one after another
        } kind = Kind::any;
        std::string control;
        std::vector<DeskDevice> before; // as they stood
        std::string device, axis, button;
        float low = 1.0f, high = 0.0f;
        double pressed_at = 0.0;
        std::size_t position = 0;
        std::optional<std::size_t> again; // the assignment whose travel it is
    };
    std::optional<Learning> learning_;
};

} // namespace openrts::viewer
