// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The cab for the player's other programs (docs/controls-api.md): a gauge of
// real needles, a panel of lamps, a board that has no HID. What they are
// told: the cab's controls, instruments and lamps, and what changed since.
// What they may ask: a control put in a position, a button pressed and let
// go, by the same calls and with the same refusals as the mouse
// (cab_hands.hpp); and where a real handle stands, for the cab's to be drawn
// there, between two positions too ("draw": the picture only, the cab is
// told nothing). Nothing else: no files, no chat, no server.
//
// Here is the protocol, one JSON object a line; the port is line_port.hpp's
// (127.0.0.1 only, off till it is switched on). No sockets here
// (tests/cab_api_test.cpp).

#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openrts/core/json5.hpp>

#include "cab_hands.hpp"

namespace openrts::viewer {

inline constexpr std::uint16_t cab_api_port = 47616; // the map editor's MCP server has 47615
inline constexpr int cab_api_version = 1;

// A cab's instruments: its needles and its lamps, as its file names them.
struct CabInstruments {
    struct One {
        std::uint32_t id = 0; // CabDisplay::id
        std::string name;     // one of its kind in the cab
        std::string label;
        float low = 0.0f, high = 0.0f; // the scale's ends
    };
    std::string locomotive;
    std::vector<One> gauges, lamps;
};
// `cab` null: a locomotive without one.
[[nodiscard]] CabInstruments cab_instruments(const formats::CabDescription* cab, std::string locomotive);

// What they show now.
inline constexpr float not_known = std::numeric_limits<float>::quiet_NaN();
struct CabReadout {
    std::vector<float> gauges; // as CabInstruments::gauges
    std::vector<std::uint8_t> lamps;
    // The same in every locomotive: km/h, kgf/cm2 as the cabs have it, V, A.
    float speed = not_known, brake_pipe = not_known, equalising = not_known, main_reservoir = not_known, brake_cylinder = not_known,
          line_voltage = not_known, line_current = not_known;
    // The locomotive signal: "red", "red_yellow", "white", "yellow",
    // "green", "out"; "" none.
    std::string_view signal;
};

// The cab to read, asked for only while somebody listens.
struct CabPanel {
    std::function<CabInstruments()> list;
    std::function<void(CabReadout&)> read;
};

class CabApi {
public:
    using Client = std::uint32_t;
    void joined(Client client);
    void left(Client client, CabHands* hands);
    void left_all(CabHands* hands);
    void said(Client client, std::string_view line);
    [[nodiscard]] std::size_t clients() const noexcept { return clients_.size(); }

    // Each frame: what was asked is done, what changed is told. `hands` the
    // cab he is at (null: none).
    void update(CabHands* hands, const CabPanel& panel, double dt);
    // Before `hands` goes: what was pressed and held is let go.
    void leave(CabHands& hands);
    // Where a control of `hands` is drawn, in positions from 0, as of the
    // last update: a program's "draw" (goes_along). None: where the cab has it.
    [[nodiscard]] std::optional<float> drawn(const CabHands& hands, std::size_t control) const;
    // The lines to send since the last call.
    [[nodiscard]] std::vector<std::pair<Client, std::string>> take_lines() { return std::exchange(lines_, {}); }

private:
    struct Shown { // a control as last told
        int asked = -3;
        float exact = 0.0f;
        bool disabled = false;
        bool operator==(const Shown&) const = default;
    };
    struct Listener {
        Client client = 0;
        double period = 1.0 / 25.0;
        double next_at = 0.0;
        int frames = 0; // since it came: the cab's controls are made for it a frame or two later
        bool told_cab = false;
        bool everything = true; // the next state whole
        std::vector<Shown> controls;
        std::vector<float> gauges, train;
        std::vector<std::uint8_t> lamps;
        std::string signal;
    };
    struct Asked { // a line, till the frame's cab is there to answer it
        Client client = 0;
        std::string line;
    };
    struct Order { // a control on its way
        Client client = 0;
        std::string id; // the asker's own, as it wrote it ("" none)
        std::size_t control = 0;
        int position = 0;
        std::optional<float> exact;
        double since = 0.0, next_at = 0.0, refused_since = -1.0, sent_at = -1.0;
        int sent = -2, sent_from = -2, turned_away = 0;
    };
    struct Held { // pressed, or between two positions
        Client client = 0;
        std::size_t control = 0;
        bool button = false;
    };
    struct Picture { // a real handle, by what its program says of it
        Client client = 0;
        std::size_t control = 0;
        std::optional<float> at; // the last "draw"; none: not drawn by it
        int position = -2;       // the last "set" (-2: none yet)
        std::optional<float> exact;
        CabWay way;
        bool along = false; // goes_along, as of the last update
    };

    void answer(const Asked& asked, CabHands* hands);
    void set(Client client, const std::string& id, CabHands& hands, std::size_t control, const core::json5::Value& message);
    void press(Client client, const std::string& id, CabHands& hands, std::size_t control, const core::json5::Value& message);
    void draw(Client client, const std::string& id, const CabHands& hands, std::size_t control, const core::json5::Value& message);
    // The client's for this control, now the last in pictures_.
    [[nodiscard]] Picture& picture(Client client, std::size_t control);
    // The handle is drawn at `at`: within a position of where the program's
    // last "set" sent the control, and the control there or on its way; no
    // "set" of its own: within a position of where the control stands.
    [[nodiscard]] bool goes_along(Picture& picture, const CabHands& hands) const;
    void done(Client client, const std::string& id);
    void failed(Client client, const std::string& id, std::string_view error, const std::string& text);
    // True: it is over (done or not).
    [[nodiscard]] bool step(Order& order, CabHands& hands);
    void hold(Client client, std::size_t control, bool button, CabHands& hands);
    void let_go(const Held& held, CabHands& hands);
    void tell(Listener& to, const CabHands* hands);
    [[nodiscard]] std::string cab_line(const CabHands* hands) const;

    std::vector<Listener> clients_;
    std::vector<Asked> asked_;
    std::vector<Order> orders_;
    std::vector<Held> held_;
    std::vector<Picture> pictures_; // the one spoken of last at the end: it goes first
    std::vector<std::pair<Client, std::string>> lines_;
    static constexpr std::uint32_t cab_left = UINT32_MAX;
    std::uint32_t cab_ = 0; // CabHands::serial, 0 none, cab_left: told next time
    CabInstruments instruments_;
    CabReadout now_;
    std::vector<Shown> controls_;
    double clock_ = 0.0;
};

} // namespace openrts::viewer
