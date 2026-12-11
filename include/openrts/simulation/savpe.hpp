#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <openrts/formats/sound.hpp>
#include <openrts/simulation/train_route.hpp>

// openRTS's own САВПЭ (docs/savpe.md), stage 1: what it knows of the way.
// The real one keeps a base of stops and the distances between them, counts
// the way by its path sensor and announces the next stop; it does not know
// the train's coordinate. Here its stops come from the train's route (the
// platforms it passes, in order), its voices from the installed САВПЭ's
// sound script (MaDaDev's Usavp.sms: its announcements are made of a
// station's name file and common phrases, so any timetable can be voiced).
namespace openrts::simulation {

class TrackNetwork;

// A stop the route passes: a platform's far end (where the head stops).
struct SavpeStop {
    std::string name;  // the platform's station name (TDB)
    bool station = false; // a station (else a halt, о.п.: a name with "пл." / "о.п." / "км")
    std::size_t leg{};
    double far{};         // leg distance of the far end
    double length{};      // the platform's length, m
    std::uint32_t item = 0xFFFFFFFFu; // that end's TDB item
    float km = -1.0f;     // its milepost (simulation/milepost.hpp), -1 none
    // Its voices (SavpeVoicePoint), empty: none.
    std::string voice;                 // its name alone (lines made of parts)
    std::vector<std::string> approach; // "the next stop is ..." (leaving the stop before)
    std::vector<std::string> arrival;  // at it
};

// The platforms on the route, in order, each once (both ends' passes merged:
// a station's several platforms the route passes count once each).
[[nodiscard]] std::vector<SavpeStop> savpe_stops(const TrackNetwork& network, const TrainRoute& route);

// A line's voices in the САВПЭ's script (from the timetables of its trains:
// MDD_INFO_R<route>_<train>_S<n>_SOUND / _POS): each stop at its milepost,
// with what is said leaving the stop before (S odd, POS 0) and arriving
// (S even, its POS). Lines are made two ways: of parts (the Moscow line 20:
// "следующая" + the name + "двери закрываются"; then `name` is the name's
// file alone), or of whole phrases a stop (line 33: "слЗеньково.wav",
// "Зеньково.wav"; line 37 numbered).
struct SavpeVoicePoint {
    float km{};
    std::string name;
    std::vector<std::string> approach;
    std::vector<std::string> arrival;
};
struct SavpeVoiceLine {
    std::uint32_t route{}; // the script's route number (MDD_INFO_R<route>_...)
    std::vector<std::uint32_t> trains;
    std::string next;      // "следующая остановка"
    std::string doors;     // "осторожно, двери закрываются"
    std::string welcome;   // "добро пожаловать, поезд следует до"
    std::string all_stops; // "со всеми остановками"
    std::string terminus;  // "конечная"
    std::vector<SavpeVoicePoint> points; // by km
    [[nodiscard]] bool made_of_parts() const noexcept { return !next.empty() && !doors.empty(); }
};
[[nodiscard]] std::vector<SavpeVoiceLine> savpe_voice_lines(const formats::SoundScript& script);

// Each stop its name's file from the line that fits the stops best (most
// stops within `tolerance` km of one of its points); the line's index, or
// -1 when none fits at least two stops.
int match_savpe_voices(std::vector<SavpeStop>& stops, const std::vector<SavpeVoiceLine>& lines, float tolerance = 0.3f);

// Stage 2: the device (docs/savpe.md). It goes by the train's place on its
// route all along (the testers' choice for a simulator: no path sensor, no
// "Пуск" clearing it): the stops are the route's, the place is the train's
// leading end in metres along the route; off the route, by its coordinate
// (the old САВПЭ's way: it runs on by the picket).
struct SavpeAnnouncement {
    enum class Kind : std::uint8_t {
        welcome,   // at the first stop: "добро пожаловать, поезд следует до" the last, "со всеми остановками"
        departure, // standing ~15 s at a stop (or past it): "следующая" B, "двери закрываются"
        arrival,   // ~200 m before a platform's far end: its name, "следующая" B, or "конечная"
    };
    Kind kind = Kind::arrival;
    std::size_t stop{};             // the stop named: the next one leaving, the one reached arriving, the last welcoming
    std::vector<std::string> files; // in order; empty: a name has no voice (nothing said)
};

class SavpeDevice {
public:
    // When it speaks (docs/savpe.md, stage 2).
    static constexpr double arrival_before = 200.0;  // m before the platform's far end
    static constexpr float departure_after = 15.0f;  // s standing at a stop
    static constexpr float welcome_after = 3.0f;     // s standing at the first stop
    static constexpr float standing_speed = 0.3f;    // m/s
    static constexpr double passed_beyond = 50.0;    // m past the far end: gone by without stopping

    SavpeDevice() = default;
    // The route's stops (savpe_stops, voiced by match_savpe_voices), each at
    // its far end's metres along the route (`along`, as the stops); the
    // line whose common phrases it takes (its made-of-parts ones), or none.
    SavpeDevice(std::vector<SavpeStop> stops, std::vector<double> along, const SavpeVoiceLine* line);

    // One step: the leading end's metres along the route (none: off it, see
    // along_by_km), its speed. What it says now, in order.
    std::vector<SavpeAnnouncement> update(std::optional<double> along, float speed, float dt);

    // Off the route: metres along from the train's coordinate (km) by the
    // stops' own (between the two around it, or on from the nearest pair).
    [[nodiscard]] std::optional<double> along_by_km(float km) const;

    [[nodiscard]] const std::vector<SavpeStop>& stops() const noexcept { return stops_; }
    [[nodiscard]] const std::vector<double>& along() const noexcept { return along_; }
    // The stop it announces next (the one ahead not yet reached); none past the last.
    [[nodiscard]] std::optional<std::size_t> next_stop() const noexcept;
    // The files of each announcement, for a stop (empty when a name has no voice).
    [[nodiscard]] std::vector<std::string> welcome_files() const;
    [[nodiscard]] std::vector<std::string> departure_files(std::size_t next) const;
    [[nodiscard]] std::vector<std::string> arrival_files(std::size_t stop) const;

private:
    std::vector<SavpeStop> stops_;
    std::vector<double> along_;
    std::string next_, doors_, welcome_, all_stops_, terminus_; // the line's common phrases
    bool parts_ = false;
    std::vector<std::uint8_t> arrived_;  // arrival said
    std::vector<std::uint8_t> departed_; // the departure towards it said
    std::optional<double> place_;        // the last place known
    std::optional<std::size_t> standing_at_;
    float standing_ = 0.0f;
    bool welcomed_ = false;
    bool moved_ = false; // gone on from a stop: no more welcome
};

} // namespace openrts::simulation
