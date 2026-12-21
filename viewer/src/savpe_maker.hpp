#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <openrts/simulation/savpe_timetable.hpp>

namespace openrts::viewer {

// The route's САВПЭ timetables (docs/savpe.md, stage 4): openRTS's own file
// in the player's data, one a route (the route's files untouched).
[[nodiscard]] std::vector<simulation::SavpeTimetable> load_savpe_timetables(const std::filesystem::path& file);
[[nodiscard]] bool save_savpe_timetables(const std::filesystem::path& file, const std::vector<simulation::SavpeTimetable>& timetables);

// The timetable maker's window: the train's number, its start, strict or
// easy driving, the path's stops with ticks and their standing; the times
// follow at once. «Составить» saves it in the route's file and gives it to
// the game, which takes it at once (no restart).
class SavpeMaker {
public:
    struct Source {
        std::string path;                         // the path's .pat file
        std::vector<simulation::SavpeStop> stops; // every stop of the path
        std::vector<double> along;                // each one's far end, metres along the route
        simulation::SavpeLimits limits;
        double train_length{};
        float max_speed{};                        // m/s, 0: none of its own
        double clock{};                           // the game's time of day, s
        int line = -1;                            // the voices' line, -1 none
        std::string voices;                       // where the voices come from, the stops without one (SavpeVoice::voices_text)
        std::filesystem::path file;               // the route's timetables
    };
    // Opened on the path's stops: the timetable the train goes by, if it
    // is for this path, else a new one.
    void open(Source source, const simulation::SavpeTimetable* current);
    [[nodiscard]] bool is_open() const noexcept { return open_; }
    void close() noexcept { open_ = false; }
    // Draws the window; a timetable made and saved: given back, to be taken at once.
    std::optional<simulation::SavpeTimetable> draw();

private:
    void recompute();
    std::optional<simulation::SavpeTimetable> save(bool replace);

    bool open_ = false;
    Source source_;
    simulation::SavpeTimetable draft_;
    std::array<char, 8> number_{};
    std::array<char, 12> start_{};
    bool dirty_ = true;
    bool asking_replace_ = false;
    std::string message_;
};

} // namespace openrts::viewer
