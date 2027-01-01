// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A train display's Luau script (Display ( ... Script ( "file.luau" ) ),
// docs/train-displays.md, "The canvas"): its function Draw(display) is
// called at each drawing of the display and draws with the commands of
// Garry's Mod's surface library (surface.SetDrawColor, surface.DrawRect,
// surface.DrawText ...), which become the display's canvas
// (formats::CanvasCommand), drawn over its document. It runs on the game's
// side only, in a sandboxed state of its own (script::Vm) under the
// displays' budget of operations (script::Kind::display): it may read the
// display's variables and set its own, nothing more.

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "display_canvas.hpp"
#include <openrts/formats/display_canvas.hpp>

namespace openrts::viewer {

// A variable's value as a script sees it: a number, a text, a yes / no.
struct ScriptValue {
    enum class Kind { none, number, text, boolean } kind = Kind::none;
    double number = 0.0;
    std::string text;
    bool boolean = false;
};

// What a drawing gives the script.
struct DisplayScriptFrame {
    float width = 0.0f, height = 0.0f; // the display's pixels
    std::string name;                  // its name as declared
    std::uint32_t car = 0;             // its place in the train, 1 first
    double time = 0.0;                 // CurTime(): s since the game began
    // display:Get(name): its variable's value (built-in, its own, its DLL's).
    std::function<ScriptValue(const std::string&)> get;
    // display:Set(name, value): its own variable, which its document shows.
    std::function<void(const std::string&, const ScriptValue&)> set;
    // surface.GetTextSize: width and height of a line, px.
    std::function<std::pair<float, float>(const CanvasFont&, std::string_view)> measure;
};

class DisplayScript {
public:
    ~DisplayScript();
    DisplayScript(const DisplayScript&) = delete;
    DisplayScript& operator=(const DisplayScript&) = delete;

    // Compiles and runs `source` (named `name` in messages); nullptr and the
    // message when it fails or has no function Draw.
    static std::unique_ptr<DisplayScript> load(std::string_view source, std::string name, std::string& error);
    // Calls Draw(display); its commands go to `out` (cleared first). False
    // and the message on an error or a timeout (what was drawn kept).
    bool draw(const DisplayScriptFrame& frame, std::vector<formats::CanvasCommand>& out, std::string& error);
    // A click on a button of the display's document (data-event-click =
    // "name(value)"): its function Event(display, name, value), when it has
    // one (it draws nothing there). False and the message on an error.
    bool event(const DisplayScriptFrame& frame, const std::string& name, const std::string& value, std::string& error);
    // Commands past canvas_max_commands in the last drawing, left out.
    [[nodiscard]] std::size_t dropped() const noexcept;

private:
    DisplayScript();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace openrts::viewer
