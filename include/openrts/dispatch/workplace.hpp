// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A dispatcher's workplace: the consoles' windows (desk.hpp, line_desk.hpp)
// with what stands behind their signalling::Session
// (docs/native-signalling-implementation.md, "A program of its own").
//
// In openrts-arm it is the whole program. Behind the session there is the
// interlocking library with the simulator's trains in the same process
// (signalling/sim); «Файл» › «Подключиться к серверу…» (or --connect) puts a
// server's line in the simulator's place: the same windows on a seat's
// session over the network (signalling/sim/remote.hpp), with the seats'
// window to choose a station's ДСП or the ДНЦ of some sections.
//
// In the game's console mode (viewer/src/arm_console.cpp) it is `embedded`:
// one window of the game with the same windows docked inside, on the line of
// the server the game is connected to. No simulator of its own there.
//
// The workplace's own windows: the time (pause, ×1 ×2 ×5 ×10, a step of one
// tick or one second), and «Тренажёр»: whose seat this is, who holds each
// station, the rules, the faults, the trains, recordings and snapshots
// (docs/signalling-recordings.md).

#include <openrts/dispatch/console.hpp>
#include <openrts/dispatch/sounds.hpp>
#include <openrts/signalling/sim/line.hpp>
#include <openrts/signalling/sim/remote.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace openrts::dispatch {

struct ServerAsk {
    std::string address;  // "host" or "host:port" (800 when none)
    std::string nick;
    std::string password; // the dispatcher's password; none is needed on the server's own computer
};

// A console's connection to an openRTS server, as the program makes it: its
// own login (openrts-arm), or the game's connection (the console mode).
class ServerConnection {
public:
    virtual ~ServerConnection() = default;
    enum class State { connecting, up, failed, lost };
    [[nodiscard]] virtual State state() const = 0;
    // failed: why the server did not take the console; lost: how the connection ended.
    [[nodiscard]] virtual std::string error() const = 0;
    // The server, as the windows name it.
    [[nodiscard]] virtual std::string address() const = 0;
    // Once up: the wire for a sim::RemoteLink (the connection stays this object's).
    [[nodiscard]] virtual std::unique_ptr<signalling::sim::Wire> wire() = 0;
    // The server's answer time, ms (below zero: not measured).
    [[nodiscard]] virtual double round_trip_ms() const = 0;
    // The selector's voice (dispatch/sounds.hpp): a frame of this console's
    // talk to the server, and the frames of the others' talks it relayed
    // here. A connection that carries none sends nothing and has nothing.
    virtual void send_voice(const VoicePacket&) {}
    [[nodiscard]] virtual std::vector<VoicePacket> take_voice() { return {}; }
};

struct WorkplaceOptions {
    std::filesystem::path line;    // the simulator's line: its file (not asked of an embedded workplace)
    // The line is the program's usual one, not one asked for: the line chosen last in «Файл» →
    // «Учебная линия» is opened in its place (its name is kept in the layouts' folder).
    bool line_default = false;
    std::filesystem::path records; // where recordings and snapshots go
    std::string play;              // a recording or a snapshot to start from
    std::uint64_t until = 0;       // with a recording: played at once to this tick (0: to its end)
    std::string seat;              // "dnc", "hump:<station>" (its hump yard's ДСПГ, on a server's line), or a station's name (its ДСП); empty: the first station a ДСП holds
    std::string show;              // for a capture: windows shown in front, by their ids, with commas ("graph,selector")
    std::string select;            // for a capture: the object chosen on the diagram ("signal:Н", "switch:5", "section:9СП")
    std::string open;              // for a capture: «Тренажёр»'s parts opened ("faults,trains,files"); empty: the usual ones
    // For a capture, what the mouse would do, one step a frame, with ";":
    // "desk.click:signal:Н;desk.click:section:IП;desk.confirm;step:40"
    // (Desk::perform, LineDesk::perform; "step:N" runs N ticks, "speed:N" and
    // "pause:0|1" set the time's run for --live).
    std::string script;
    // Where the windows' layout is kept between runs, a file for the ДСП's
    // seat and one for the ДНЦ's; empty: not kept (a capture; the game, whose
    // windows' places are the game's own file).
    std::filesystem::path layouts;
    // A server's line in place of the simulator of this process: the server's
    // address ("host" or "host:port"), the name there, the dispatcher's
    // password. The seat is `seat`, asked of the server; none: its window of seats.
    std::string connect;
    std::string nick;
    std::string password;
    // A build of the simulator alone (a testers' archive made before a server with a line of
    // consoles exists): «Файл» has no «Подключиться к серверу…». --connect connects all the same.
    bool trainer_only = false;
    // A real route of the game as the trainer's line: built by the program (this library links
    // nothing of a route's files). `list`: the routes of a game's folder; `open`: one of them as a
    // line, `note` saying what was built (called off the window's thread). None: no «Маршрут RTS…»
    // in «Файл».
    struct RouteSource {
        std::function<std::vector<std::string>(const std::filesystem::path& root)> list;
        std::function<signalling::sim::LineResult(const std::filesystem::path& root, const std::string& route, std::string& note)> open;
    };
    RouteSource routes;
    // The trainer starts on that route («--root», «--route») in place of its own line.
    std::filesystem::path route_root;
    std::string route;
    // How the program connects to a server; none: no server's line here.
    std::function<std::unique_ptr<ServerConnection>(const ServerAsk&)> connector;
    // One window of a bigger program (the game's console mode): no simulator
    // and no line of its own, the server's line through `connector` from the
    // start; the menu, the time and the status line stand inside that window.
    bool embedded = false;
    // What plays the console's bells (sounds.hpp); null: a silent workplace,
    // with no sound lines in «Вид». Outlives the workplace.
    ConsoleSound* sound = nullptr;
};

class Workplace {
public:
    // Null and `error` when the line or the recording cannot be read.
    [[nodiscard]] static std::unique_ptr<Workplace> open(const WorkplaceOptions& options, const Fonts& fonts, std::string& error);
    ~Workplace();
    Workplace(const Workplace&) = delete;
    Workplace& operator=(const Workplace&) = delete;

    // One frame; dt: seconds of real time since the last one (0 for a still
    // capture: the simulator's time does not run). False: the program closes
    // (embedded: the window is closed, the seat stays).
    // shown: false for an embedded workplace whose window is hidden: the
    // server's messages are still taken, nothing is drawn.
    bool frame(double time, double dt, bool still, bool shown = true);
    [[nodiscard]] std::string title() const;
    // Frames a still capture needs before the picture is the settled one.
    [[nodiscard]] int settle_frames() const;
    // Between two frames (never inside one): the seat's saved layout read when
    // the seat's role is new, the changed layout written.
    void between_frames();
    // The layout written now: before the program closes.
    void save_layout();
    // Embedded: one of the workplace's windows has the keyboard (its keys are
    // the workplace's this frame, not the game's).
    [[nodiscard]] bool has_keyboard() const;
    // ... and Esc has something to drop there (a route being picked, a
    // responsible command's window): not the game's key now.
    [[nodiscard]] bool takes_escape() const;
    // Embedded: a capture's script is done (a test's run may take its picture).
    [[nodiscard]] bool script_done() const;

    struct Impl;

private:
    explicit Workplace(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::dispatch
