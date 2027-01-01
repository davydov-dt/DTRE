// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Stage 3 (docs/mods-api.md §6.10 - §6.13): what a player's mods show, play
// and listen to (View: the game draws it, viewer/src/mod_ui.cpp), and the
// forms a server's mods open at players (Forms: the server's,
// server/src/forms.cpp). The modules ui, sound, input and render talk to
// these; the tests give fakes.

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/display_canvas.hpp>
#include <openrts/mods/world_data.hpp>

namespace openrts::mods {

// A document a mod opens (ui.Open, ui.Screen): its text as the host read it
// from the mod, where its links are read from, its data model.
struct DocumentSpec {
    std::string mod;                         // the mod's id
    std::string path;                        // the document's path in the mod ("client/ui/stats.rml")
    std::string text;                        // its RML
    std::shared_ptr<const core::Vfs> files;  // the mod's own files: its links (style sheets, pictures)
    std::string title;                       // the window's; empty: the document's <title>
    std::string kind = "window";             // "window", "panel" (no title bar), "hud" (no input)
    bool visible = true;
    std::uint32_t width{}, height{};         // px; 0: the game's default
    core::json5::Value model;                // an object: its members by name
    bool servers = false;                    // a server's mod's (downloaded)
    // The mod's texts for {{'key' | tr}}: the player's language over Russian.
    std::vector<std::pair<std::string, std::string>> texts;
};

// A document on a car's surface (ui.Screen): drawn over the image `surface`
// of the car's shape or its cab's, `width` x `height` pixels, redrawn at
// most `rate` times a second (0: every frame).
struct ScreenSpec {
    DocumentSpec document;
    std::uint64_t car{};   // its WagonId
    std::string name;
    std::string surface;   // the shape's image's file name ("screen.ace")
    double rate = 0.0;
    bool target = false;   // render.Target's: on no car, shown where it is placed (View::place)
};

// A player's click in a document (data-event-click="name(value)").
struct UiEvent {
    std::uint64_t document{};
    std::string name;
    std::string value;                                       // its first argument as text ("" none)
    std::optional<double> number;                            // and as a number
    std::vector<std::pair<std::string, std::string>> values; // the document's fields by name
};

struct SoundSpec {
    std::shared_ptr<const core::Vfs> files; // the mod's: the sound's file
    std::string path;                       // in the mod ("client/sounds/bell.wav")
    double volume = 1.0;
    bool loop = false;
    double range = 0.0;                     // m it is heard to (0: the game's)
    std::optional<Point> at;                // placed (sound.AtPoint); none: flat (sound.Play)
    std::uint64_t car{};                    // on a car (sound.At): it follows the car
};

struct CameraData {
    Point position;
    Point forward, up; // unit
    double fov = 60.0; // degrees, vertical
};

class View {
public:
    virtual ~View() = default;
    // ui: a document opened, its id; 0 and `error` when it is not.
    virtual std::uint64_t open(const DocumentSpec& spec, std::string& error) = 0;
    virtual std::uint64_t open_screen(const ScreenSpec& spec, std::string& error) = 0;
    // A member of its model set (the views redraw what shows it).
    virtual void set_model(std::uint64_t document, const std::string& member, const core::json5::Value& value) = 0;
    virtual void set_visible(std::uint64_t document, bool visible) = 0;
    virtual void close(std::uint64_t document) = 0;
    // A document's, a screen's or a target's drawing by code (Draw, the
    // canvas of docs/train-displays.md): drawn over its document until
    // drawn anew (empty: none). Its images are the mod's files.
    virtual void set_canvas(std::uint64_t document, std::vector<formats::CanvasCommand> commands) {
        (void)document;
        (void)commands;
    }
    // A target (render.Target: a screen on no car) shown over the image
    // `surface` of a car's model (`car`) or a world object's (`object`), or
    // taken off it (`on` false; `surface` "": off every image of it).
    virtual void place(std::uint64_t document, std::uint64_t car, std::uint64_t object, const std::string& surface, bool on) {
        (void)document;
        (void)car;
        (void)object;
        (void)surface;
        (void)on;
    }
    // An element by its id: its inner RML (what = "InnerRml"); none when
    // there is no such element.
    [[nodiscard]] virtual std::optional<std::string> element(std::uint64_t document, const std::string& id) = 0;
    // An element changed: what = "InnerRml" (value), "Class" (name, value
    // "1" on / "" off), "Attribute" (name, value), "Focus". False: none.
    virtual bool set_element(std::uint64_t document, const std::string& id, const std::string& what, const std::string& name,
                             const std::string& value) = 0;
    // The players' clicks since the last call; the documents the player
    // closed himself (they are hidden, not gone).
    [[nodiscard]] virtual std::vector<UiEvent> take_events() = 0;
    [[nodiscard]] virtual std::vector<std::uint64_t> take_closed() = 0;
    // A line for the player: "box", "hint" or "line".
    virtual void message(const std::string& text, const std::string& kind) = 0;

    // sound: a voice, its id; 0 and `error` when it does not play.
    virtual std::uint64_t play(const SoundSpec& spec, std::string& error) = 0;
    [[nodiscard]] virtual bool playing(std::uint64_t sound) const = 0;
    virtual void set_volume(std::uint64_t sound, double volume) = 0;
    virtual void stop(std::uint64_t sound) = 0;

    // input: a key of a mod's ("<mod>/<id>"), as the mod names it
    // ("Ctrl+Shift+I"), with its label; the player may give it another
    // (the view keeps his). The keys pressed since the last call, by id.
    virtual void bind(const std::string& id, const std::string& key, const std::string& label) = 0;
    virtual void unbind(const std::string& id) = 0;
    [[nodiscard]] virtual std::string key_of(const std::string& id) const = 0;
    [[nodiscard]] virtual std::vector<std::string> take_pressed() = 0;
    // The car under the mouse (its WagonId), none.
    [[nodiscard]] virtual std::optional<std::uint64_t> car_under_cursor() const = 0;
    // The mouse's ray into the world (stage 6, input.ObjectUnderCursor):
    // from the camera, route metres, and its way (unit); none when the
    // mouse is off the game's picture.
    [[nodiscard]] virtual std::optional<std::pair<Point, Point>> cursor_ray() const { return std::nullopt; }

    // The debug render: drawn for `seconds` of real time (0: this frame).
    virtual void line(const Point& from, const Point& to, std::uint32_t rgba, double seconds) = 0;
    virtual void text(const Point& at, const std::string& text, std::uint32_t rgba, double seconds) = 0;
    [[nodiscard]] virtual std::optional<CameraData> camera() const = 0;
};

// A form (ui.ShowTo, docs/mods-api.md §6.10): a document and its data
// model the server opens at a player, the player's clicks coming back.
struct FormSpec {
    std::uint64_t player{};
    std::string mod;      // the server mod's id ("" the server's own)
    std::string source;   // the document's path in the mod
    std::string title;
    std::string document; // RML
    core::json5::Value model;
    bool closable = true;
    std::uint32_t width{}, height{};
};

// What came back from a player: a click (name, value, the fields) or his
// closing it (`closed`).
struct FormReply {
    std::uint64_t form{};
    std::uint64_t player{};
    std::string name;
    std::string value;
    std::vector<std::pair<std::string, std::string>> values;
    bool closed = false;
};

class Forms {
public:
    virtual ~Forms() = default;
    // Opened at the player, its number; 0 and `error` when it is not (he is gone, he cannot take forms).
    virtual std::uint64_t open(const FormSpec& spec, std::string& error) = 0;
    // Its model's members changed: an object of them.
    virtual void set_model(std::uint64_t form, const core::json5::Value& members) = 0;
    virtual void close(std::uint64_t form) = 0;
    [[nodiscard]] virtual std::vector<FormReply> take() = 0;
};

} // namespace openrts::mods
