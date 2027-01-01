// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A consist (.con) kept whole for the consist editor (docs/consist-editor.md):
// the file's text as it was read, its cars found in it as RTS finds them
// (parse_consist: the words `engine` and `wagon` before a bracket inside
// TrainCfg, comments left out). An edit changes only the text of the car it
// is about: a car added, removed, moved or turned leaves every other
// character where it was, so blocks the editor does not understand
// (Serial, comments, another tool's blocks, anything inside a car's block)
// are written back as they were read. A car's setting (stage 2: Cold,
// HandbrakePercent, PlaceDrag, ORTSBrakeShoes, FreightAnim) changes only its
// own block inside the car's, found as the game finds it. Unchanged, bytes()
// is the file byte for byte.

#include <openrts/formats/rolling_stock.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::formats {

// One car as the editor shows it (the rest of its block stays text).
struct ConsistCar {
    bool engine = false;
    std::string name;   // file stem; empty: the block names no file
    std::string folder; // TRAINSET subfolder
    bool flipped = false;
    std::uint32_t uid{};
    bool operator==(const ConsistCar&) const = default;
};

class ConsistDocument {
public:
    // An empty document: not ok() until parsed or made.
    ConsistDocument() = default;
    // A file's bytes (UTF-16LE with a byte order mark, or 8-bit text). Not
    // ok(): why (error()); such a document refuses every edit.
    [[nodiscard]] static ConsistDocument parse(std::string_view bytes);
    // A new consist with no cars, as RTS's tools write one (UTF-16LE).
    [[nodiscard]] static ConsistDocument make(std::string_view name);

    [[nodiscard]] bool ok() const noexcept { return error_.empty(); }
    [[nodiscard]] const std::string& error() const noexcept { return error_; }

    // The file: the text in the encoding it was read in.
    [[nodiscard]] std::string bytes() const;
    // The text as UTF-8 (an 8-bit file's bytes as they are).
    [[nodiscard]] const std::string& text() const noexcept { return text_; }

    // TrainCfg's first word.
    [[nodiscard]] std::string name() const;
    void set_name(std::string_view name);
    // Name ( "..." ) beside it, as written ("" none): the name other tools
    // show; an empty one takes the block out.
    [[nodiscard]] std::string title() const;
    void set_title(std::string_view title);
    // MaxVelocity's first value, m/s (its second stays), and Durability, as
    // the game reads them; nullopt: no such block (set: taken out).
    [[nodiscard]] std::optional<float> max_velocity() const;
    void set_max_velocity(std::optional<float> value);
    [[nodiscard]] std::optional<float> durability() const;
    void set_durability(std::optional<float> value);

    // Front to back.
    [[nodiscard]] const std::vector<ConsistCar>& cars() const noexcept { return cars_; }
    // A car's block as it is written (its keyword to its closing bracket).
    [[nodiscard]] std::string_view car_text(std::size_t index) const;
    // What the game reads from the car's block (parse_consist: names in
    // lower case); a car whose block names no file: nothing set.
    [[nodiscard]] const ConsistEntry& settings(std::size_t index) const;

    // A new car before car `at` (at the end when `at` is past the last);
    // its UiD the largest there plus one, NextWagonUID raised over it when
    // the file has one. Returns its index.
    std::size_t insert(std::size_t at, bool engine, std::string_view name, std::string_view folder, bool flipped = false);
    // Car `index` once more right behind it, everything in its block kept,
    // with a UiD of its own. Returns the copy's index.
    std::size_t duplicate(std::size_t index);
    void remove(std::size_t index);
    void remove(std::span<const std::size_t> indices); // each once, in order
    // Car `from` taken out and put so that it is car `to`.
    void move(std::size_t from, std::size_t to);
    // The cars in another order: order[i], the car now at that index, goes
    // to place i (every car once).
    void reorder(std::span<const std::size_t> order);
    void set_flipped(std::size_t index, bool flipped);

    // Cars' blocks to put into this consist or another one (copy and paste):
    // UTF-8 whatever the file's encoding.
    [[nodiscard]] std::vector<std::string> blocks(std::span<const std::size_t> indices) const;
    // Such blocks as cars before car `at`, in their order, each with a UiD
    // of its own. Returns the first one's index.
    std::size_t insert_blocks(std::size_t at, std::span<const std::string> blocks);

    // A car's settings, each a block of the car's: written in place where the
    // block is, added after what the car's block has where it is not, taken
    // out with the value that says nothing (false, nullopt, 0, unknown).
    void set_cold(std::size_t index, bool cold); // the game reads it of an Engine only
    void set_handbrake(std::size_t index, std::optional<float> percent);
    void set_place_drag(std::size_t index, std::uint8_t chocks); // 1 at its end towards the head, 2 the tail, 3 both
    // By the car's front and rear bogie. A rear one unknown beside a front
    // one is as the front one (the file cannot say otherwise).
    void set_shoes(std::size_t index, std::array<BrakeShoe, 2> shoes);
    // Its FreightAnim blocks (settings().freight, by their order). A change
    // writes only the values that differ from what is read there.
    std::size_t add_freight(std::size_t index, const ConsistFreight& freight);
    void set_freight(std::size_t index, std::size_t freight, const ConsistFreight& value);
    void remove_freight(std::size_t index, std::size_t freight);

    // The same text in the same encoding.
    bool operator==(const ConsistDocument& other) const noexcept {
        return text_ == other.text_ && utf16_ == other.utf16_ && error_ == other.error_;
    }

private:
    struct Span {
        std::size_t begin{}, end{}; // the car's block in text_
    };
    void scan();
    void raise_next_uid(std::uint32_t uid);
    void need_unicode(std::string_view added);
    [[nodiscard]] std::uint32_t free_uid() const;
    void put_car_text(std::size_t index, const std::string& block);
    // A block of the consist's own (none of a car's): its content.
    struct Own {
        std::size_t begin{}, end{};
        bool found = false;
    };
    [[nodiscard]] Own own_block(std::string_view keyword, bool anywhere) const;
    void set_number(std::string_view name, std::optional<float> value);
    void add_own_block(const std::string& block);

    std::string text_;
    bool utf16_ = true;
    std::string error_ = "no consist";
    std::vector<Span> spans_;
    std::vector<ConsistCar> cars_;
    std::vector<ConsistEntry> entries_; // by cars_
    // TrainCfg's content in text_.
    std::size_t config_begin_{}, config_end_{};
};

} // namespace openrts::formats
