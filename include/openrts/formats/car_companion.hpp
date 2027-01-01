// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// openRTS's companion of a car's file (<car>.wag.openrts / .eng.openrts,
// wagon_override_path), edited one value at a time by the consist editor
// (docs/consist-editor.md, stage 3). The companion's text is kept whole, as
// a consist's is (consist_document.hpp): a value set changes only its own
// block, a value taken back leaves the text as it was before; comments and
// blocks the editor does not know stay to the letter.
//
// A value is named by its path in the car's description
// (simulation/car_data.hpp: "mass", "couplings.2.break_tension",
// "engine.max_power"). Where each of them stands in RTS's files, and how the
// game reads it there (tonnes, psi, kN), is said once, in car_companion.cpp.
// A block that holds several values (Size, Coupling) is written as the car's
// own file has it, only the changed ones changed: what is not changed goes
// on following the file's words.

#include <openrts/formats/rolling_stock.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace openrts::formats {

// A value as the description gives it: none (an optional left empty), a
// choice by its name ("cast_iron"), a file by its path.
using CarValue = std::variant<std::monostate, bool, std::int64_t, double, std::string>;

// The files a car's values come from, the later ones over the earlier.
enum class CarLayer : std::uint8_t {
    file,      // its .wag / .eng
    rts,       // its .rtswag / .rtseng
    companion, // the .openrts one of the content (a mod's, a pack's)
};
inline constexpr std::size_t car_layers = 3;

// A text as it is written, and as the game searches it (lower case, its
// comments blanked), letter against letter.
struct CarText {
    std::string written, searched;
};

// A car's files as they are written, without the companion being edited.
class CarSource {
public:
    // Not read(): no such car, or its file is no text (error()).
    [[nodiscard]] static CarSource load(const core::Vfs& vfs, std::string_view folder, std::string_view name, bool engine);
    // The same from texts.
    [[nodiscard]] static CarSource of(std::string_view file, std::string_view rts = {}, std::string_view companion = {});

    [[nodiscard]] bool read() const noexcept { return read_; }
    [[nodiscard]] const std::string& error() const noexcept { return error_; }
    // The content's companion, its bytes ("" none): a new one of a project
    // starts from it, being read in its place.
    [[nodiscard]] const std::string& companion() const noexcept { return companion_; }
    // Which file says the value (the last of the layers that does); none:
    // the game's own default.
    [[nodiscard]] std::optional<CarLayer> says(std::string_view path) const;
    // The files merged as load_wagon merges them, the content's companion
    // among them.
    [[nodiscard]] const CarText& all() const noexcept { return all_; }
    // The same without the content's companion: what the edited one, read in
    // its place, is laid over.
    [[nodiscard]] const CarText& under() const noexcept { return content_.written.empty() ? all_ : under_; }
    // The content's companion itself.
    [[nodiscard]] const CarText& content() const noexcept { return content_; }

private:
    bool read_ = false;
    std::string error_;
    std::string companion_; // its bytes
    std::array<std::string, car_layers> layers_; // as the game searches them
    CarText all_, under_, content_;
};

class CarCompanion {
public:
    // An empty one.
    CarCompanion() = default;
    // A file's bytes (8-bit text, or UTF-16LE with a byte order mark);
    // nullopt with `error` when they are no text.
    [[nodiscard]] static std::optional<CarCompanion> parse(std::string_view bytes, std::string& error);

    // The file: the text in the encoding it was read in.
    [[nodiscard]] std::string bytes() const;
    [[nodiscard]] const std::string& text() const noexcept { return text_; }
    // It says nothing, not a comment: no file is needed.
    [[nodiscard]] bool empty() const;

    // A companion can keep this value (Name, the lamps, which put_light
    // keeps, the named points, put_attach, and the engine's own files are
    // not among those).
    [[nodiscard]] static bool keeps(std::string_view path);
    // The two are said together: in one block (the sides of Size, all of
    // both couplers), or the governor's two pressures, which the stock rules
    // leave to the companion once it says one of them. One set, the other is
    // to be looked after.
    [[nodiscard]] static bool together(std::string_view one, std::string_view other);
    // It says the value itself.
    [[nodiscard]] bool says(std::string_view path) const;
    // With it in the content's companion's place the game reads other words
    // for the value than the car's files have: it says them, or it does not
    // say what the content's companion did.
    [[nodiscard]] bool changes(const CarSource& source, std::string_view path) const;
    // The same of several at once, one by one.
    [[nodiscard]] std::vector<bool> changes(const CarSource& source, std::span<const std::string_view> paths) const;

    // The value put over the car's files; false: it has no words in the
    // file (a value `keeps` does not know, a choice with no name there).
    // Whether the game then reads it as it was meant is the caller's to
    // check (load_wagon with bytes()): a file has values it reads as "none".
    bool set(const CarSource& source, std::string_view path, const CarValue& value);
    // The files' own value back.
    void reset(const CarSource& source, std::string_view path);

    // The lamps (Lights, RTSLights) stand here all together, as the game's
    // inspector keeps them (write_lights). `lights`: every one the car has;
    // the one of `index` is where its states now say. Lamps there already
    // stay to the letter but for that one's Position, Azimuth and Elevation.
    void put_light(const CarSource& source, const std::vector<LightDefinition>& lights, std::size_t index);
    // The files' own lamps back.
    void reset_lights(const CarSource& source);

    // A point of the car with a name (CarAttach): this one's words in place
    // of what the companion has of the name; `was`: of the one it was called
    // before (one the files under have is still to be taken away).
    void put_attach(const CarAttach& attach, std::string_view was = {});
    // The car then has none of the name, its files' own neither.
    void take_attach(const CarSource& source, std::string_view name);
    // The files' own of the name back; all of them.
    void reset_attach(const CarSource& source, std::string_view name);
    void reset_attached(const CarSource& source);

    // What the companion says of a mirror (CarMirror): this one's words in
    // place of those about the same node and point; nothing about it here.
    void put_mirror(const CarMirror& mirror);
    void drop_mirror(const CarMirror& mirror);

    // The same words, whatever blank text parts them, an empty Wagon ( ) and
    // the like left out: nothing differs for the game. A comment, or a note
    // between two blocks, may stand elsewhere among them.
    [[nodiscard]] bool same_words(const CarCompanion& other) const;
    bool operator==(const CarCompanion&) const = default;

private:
    std::string text_;
    bool utf16_ = false;
};

} // namespace openrts::formats
