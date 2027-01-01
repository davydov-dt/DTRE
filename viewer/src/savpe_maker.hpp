// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <openrts/simulation/savpe_timetable.hpp>

namespace openrts::viewer {

// The route's САВПЭ timetables (docs/savpe.md, stage 4): openRTS's own file
// in the player's data, one a route (the route's files untouched).
[[nodiscard]] std::vector<simulation::SavpeTimetable> load_savpe_timetables(const std::filesystem::path& file);
[[nodiscard]] bool save_savpe_timetables(const std::filesystem::path& file, const std::vector<simulation::SavpeTimetable>& timetables);

// The timetable maker's window, the САВПЭ's or a passenger train's (its
// title says which): the train's number, its start, a passenger train's
// locomotive's traction force typed over, strict or easy driving, the path's
// stops with ticks and their standing; the times follow at once. «Составить»
// saves it in the route's file and gives it to the game, which takes it at
// once (no restart).
class SavpeMaker {
public:
    struct Source {
        std::string path;                         // the path's .pat file
        std::vector<simulation::SavpeStop> stops; // every stop of the path
        std::vector<double> along;                // each one's far end, metres along the route
        simulation::SavpeLimits limits;
        double train_length{};
        float max_speed{};                        // m/s, 0: none of its own
        // The driven train when loco-hauled (not a multiple unit): its
        // traction for a passenger train's times (2026-12-23); none else.
        std::optional<simulation::SavpeHauled> hauled;
        // Coaches behind a locomotive (tape::hauled_passenger): the window is
        // a passenger train's, no multiple unit to choose (testers 2026-12-25).
        bool passenger = false;
        double clock{};                           // the game's time of day, s
        int line = -1;                            // the voices' line, -1 none
        int odd_direction = 0;                    // that line's odd trains' way (1 the km rising, -1 falling), 0 not known
        std::string voices;                       // where the voices come from, the stops without one (SavpeVoice::voices_text)
        // The route's voices on these stops, the main one first (SavpeVoice::voice_choices); empty: not told.
        std::vector<simulation::SavpeVoiceChoice> voice_choices;
        std::filesystem::path file;               // the route's timetables
        bool stations_by_base = false;            // stations and halts told by the route's station base (savpe_mark_halts)
    };
    // What the player chose last in this window, for the next timetables:
    // kept in the viewer's state (testers 2026-12-28); empty: not chosen yet.
    struct Settings {
        std::optional<std::string> voice;
        std::optional<bool> doors_first, arrival_alone, terminus_ahead, strict, express;
    };
    void set_settings(Settings settings) { settings_ = std::move(settings); }
    [[nodiscard]] const Settings& settings() const noexcept { return settings_; }
    // Changed since asked last.
    [[nodiscard]] bool settings_changed() noexcept { return std::exchange(settings_changed_, false); }
    // Opened on the path's stops: the timetable the train goes by, if it
    // is for this path, else a new one. How it is announced (the voice, the
    // doors' order, arriving, the last stop ahead): as the player chose it last
    // (`settings`), not chosen yet, that timetable's, else the usual ones.
    // The driving and the express: that timetable's, else as chosen last.
    void open(Source source, const simulation::SavpeTimetable* current);
    [[nodiscard]] bool is_open() const noexcept { return open_; }
    void close() noexcept { open_ = false; }
    // Draws the window; a timetable made and saved: given back, to be taken at once.
    std::optional<simulation::SavpeTimetable> draw();

    // The timetable as it is in the window.
    [[nodiscard]] const simulation::SavpeTimetable& draft() const noexcept { return draft_; }

private:
    void recompute();
    std::optional<simulation::SavpeTimetable> save(bool replace);
    void draw_voice();
    // Announced at all: a passenger train without a САВПЭ is not.
    [[nodiscard]] bool announced() const noexcept { return !source_.passenger || !source_.voices.empty(); }

    bool open_ = false;
    Settings settings_;
    bool settings_changed_ = false;
    template <typename T> void choose(std::optional<T>& setting, const T& value) {
        setting = value;
        settings_changed_ = true;
    }
    Source source_;
    simulation::SavpeTimetable draft_;
    std::array<char, 8> number_{};
    std::array<char, 12> start_{};
    // Each stop's arrival as typed (hh:mm or hh:mm:ss), the one being typed.
    std::vector<std::array<char, 12>> arrivals_;
    int editing_arrival_ = -1;
    bool arrival_wrong_ = false;
    bool dirty_ = true;
    bool asking_replace_ = false;
    std::string message_;
};

// The САВПЭ's timetable while driving (Ctrl+F11, the Train window's
// button; 2026-12-20, testers): the stops the train makes with their
// arrival and departure, the next one and the way to it, the times it
// really came and left, late or early; between them the platforms it goes
// through with their time (testers 2026-12-28). Without a timetable: the
// path's stops and how to get one.
class SavpeTimetableWindow {
public:
    struct Stop {
        std::string name;
        bool station = false;
        double along{};  // its far end, metres along the route
        double length{}; // its platform's
        double arrival = -1.0, departure = -1.0; // the timetable's, s of the day (-1: none)
        // Gone through without standing: its time as `departure`, for the
        // player alone (not the next stop, the train's lateness not by it).
        bool through = false;
    };
    struct Now {
        std::uint32_t number{};     // the timetable's train, 0: none
        std::string path;
        std::vector<Stop> stops;    // the stops it goes by (SavpeVoice's)
        std::uint64_t version{};    // a new list: what was seen starts over
        std::optional<double> place; // the leading end along the route, none: not known
        float speed{};              // m/s
        double clock{};             // the game's time of day, s
        bool keyed = false;         // driven by ПУСК, an informer by its button
        bool started = false;       // ПУСК pressed since the power came
        bool powered = true;        // its «Сеть»
        bool has_device = true;     // openRTS's САВПЭ runs on the train
        std::string voices;         // the train's voices (SavpeVoice::train_voices), empty: not told
        bool passenger = false;     // coaches behind a locomotive: its timetable, whatever its cab has
        bool informer = false;      // an informer without a screen: its number is the КЛУБ's
    };
    void toggle() noexcept { open_ = !open_; }
    void set_open(bool open) noexcept { open_ = open; }
    [[nodiscard]] bool is_open() const noexcept { return open_; }
    // Follows the train each frame (open or not): when it came to a stop and left it.
    void follow(const Now& now, float dt);
    // Draws it when open; true: closed by its cross or button.
    bool draw(const Now& now);
    // When the train went through stop `i` without standing (s of the day), and how late it is, when known.
    [[nodiscard]] std::optional<double> passed(std::size_t i) const {
        return i < passed_.size() && passed_[i] >= 0.0 ? std::optional(passed_[i]) : std::nullopt;
    }
    [[nodiscard]] std::optional<double> delay() const { return delay_known_ ? std::optional(delay_) : std::nullopt; }

private:
    bool open_ = false;
    std::uint64_t version_ = ~std::uint64_t{0};
    std::vector<double> came_, left_, passed_; // s of the day, -1: not yet (passed_ -2: behind it when first seen)
    std::optional<double> last_place_;
    std::optional<std::size_t> standing_at_;
    float standing_ = 0.0f;
    double delay_ = 0.0;   // s late (+) or early (-) at the last stop left or gone through
    bool delay_known_ = false;
    std::optional<std::size_t> missed_; // the last stop of the timetable gone through without standing, till the next is reached
};

} // namespace openrts::viewer
