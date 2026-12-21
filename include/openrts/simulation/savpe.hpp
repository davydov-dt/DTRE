#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/sound.hpp>
#include <openrts/simulation/train_route.hpp>

// openRTS's own САВПЭ (docs/savpe.md), stage 1: what it knows of the way.
// The real one keeps a base of stops and the distances between them, counts
// the way by its path sensor and announces the next stop; it does not know
// the train's coordinate. Here its stops come from the train's route (the
// platforms it passes, in order), its voices from the installed САВПЭ's
// sound script (MaDaDev's Usavp.sms: its announcements are made of a
// station's name file and common phrases, so any timetable can be voiced).
namespace openrts::core {
class Vfs;
}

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
    // Its voices (SavpeVoicePoint, or own voices: savpe_apply_own_voices),
    // empty: none. The script's files are relative to its folder.
    std::string voice;                 // its name alone (lines made of parts, own voices)
    std::vector<std::string> approach; // whole: "the next stop is ... (doors closing)", leaving the stop before
    std::vector<std::string> arrival;  // whole: at it (lines of whole phrases)
    std::string next;                  // "следующая" in the voice that says its name (empty: the device's)
    std::string doors;                 // "двери закрываются" in that voice (empty: the device's)
    bool own = false;                  // its voice is a player's own file
    [[nodiscard]] bool voiced() const noexcept { return !voice.empty() || !approach.empty() || !arrival.empty(); }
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
    std::size_t weight = 1; // the trains that have it (the same km, phrase, way and next stop)
    int direction = 0;      // its trains' way: 1 the km rising, -1 falling, 0 not known
    float then_km = -1.0f;  // its train's next stop's km (its arrival phrase names it), -1: the train's last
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
// The script's discrete codes of the stops' announcements (its timetables'
// _SOUND and _WEL_SOUND), sorted.
[[nodiscard]] std::vector<std::uint32_t> savpe_announcement_codes(const formats::SoundScript& script);

// A stop's or a voice file's name (without its extension) as they are
// compared: lower case, ё as е, Russian and Ukrainian letters in Latin ones,
// without a halt's or station's mark in front ("о.п.", "пл.", "платформа",
// "ст.", "станция", "рзд."), letters and digits only: "о.п. Калачёво" and
// "Калачево" are both "kalachevo", "о.п. 343 км" and "343км" "343km",
// "Пл.140км." and "pl_140_km" "140km".
[[nodiscard]] std::string savpe_name_key(std::string_view name);
// Two keys name the same stop: equal, or sharing their first 4 letters (or
// all of a shorter one's, 3 at least: the script's short names, "matveev"
// for Матвеевская), their digits the same.
[[nodiscard]] bool savpe_names_agree(std::string_view a, std::string_view b);

// Each stop its voice from the line that fits the stops best. A stop takes
// the line's points whose name agrees with its own within `name_tolerance`
// km, else those within `tolerance` km not named as another stop of the
// route (in a line made of parts, the named ones first); of them the trains
// going the route's way, the phrase most trains have, the nearest of
// equals: one train's timetable a stop out (the Moscow line's 6102) or
// another train's numbered phrases do not outvote the rest. An arrival
// phrase saying more than the stop's name (of parts, numbered) names its
// train's next stop (or says "конечная"): a stop takes it only from a train
// whose next stop is the route's next (the route's last: a train ending
// there), else none; one file named by the stop is taken as it is. A line whose
// points have names fits when two stops at least agree by name; a line of
// numbered phrases alone when three stops lie near its points (two when the
// route has no more with a milepost). The line's index, or -1 when none
// fits.
int match_savpe_voices(std::vector<SavpeStop>& stops, const std::vector<SavpeVoiceLine>& lines, float tolerance = 0.3f,
                       float name_tolerance = 1.0f);

// The lines' files that are there alone (`exists`: a file is; an
// installation may lack some, as the Moscow line's names): a phrase with a
// file missing dropped (a point's name, its leaving or arriving phrase, a
// common phrase), a point left with nothing dropped.
void savpe_keep_existing(std::vector<SavpeVoiceLine>& lines, const std::function<bool(const std::string&)>& exists);

// The common phrases of an announcement (files; empty: none).
struct SavpePhrases {
    std::string next;      // "следующая остановка"
    std::string doors;     // "осторожно, двери закрываются"
    std::string welcome;   // "добро пожаловать, поезд следует до"
    std::string all_stops; // "со всеми остановками"
    std::string terminus;  // "конечная"
};
[[nodiscard]] SavpePhrases savpe_line_phrases(const SavpeVoiceLine& line);

// Own voices (docs/savpe.md, "Own voices"): sound files named by the stops
// in a folder of a route's (the route's ROUTES/<route>/SOUND/SAVPE, the
// players' SOUND/OPENRTS/SAVPE/<route folder>, a mod's too; the files right
// in SOUND/OPENRTS/SAVPE for every route): "<stop>.wav" its name,
// "сл<stop>.wav" a whole "следующая <stop>, двери закрываются" said
// leaving the stop before, and the common phrases by their names
// ("следующая", "двери закрываются", "конечная", "добро пожаловать", "со
// всеми остановками"; or next, doors, terminus, welcome, all_stops).
// .wav, .ogg, .mp3 or .flac.
struct SavpeOwnVoices {
    SavpePhrases phrases;
    std::vector<std::pair<std::string, std::string>> files; // the rest: the file's name without its extension, its path
    [[nodiscard]] bool empty() const noexcept {
        return files.empty() && phrases.next.empty() && phrases.doors.empty() && phrases.welcome.empty() &&
               phrases.all_stops.empty() && phrases.terminus.empty();
    }
};
// The folders of a route's own voices, in order (a later one's file of the
// same name wins): every route's, the route's own, the players'.
[[nodiscard]] std::vector<std::string> savpe_own_voice_folders(std::string_view route_folder);
// A folder's sound files (paths) added; a phrase or a name already there replaced.
void savpe_add_own_voices(SavpeOwnVoices& own, const std::vector<std::string>& files);
// Each stop its own voice where a file is named by it (the whole name, else
// its beginning up to a dash or a space: "Москва-Сорт" for
// "Москва-Сорт-Киевская"): its name, its "сл" phrase, the folder's
// "следующая" and "двери закрываются"; the installed voices it had are
// dropped. The number of stops given one.
std::size_t savpe_apply_own_voices(std::vector<SavpeStop>& stops, const SavpeOwnVoices& own);
// The file a stop's own voice is looked for under: its name without a
// halt's mark in front and what a file's name cannot have, ".wav" ("о.п.
// Новая" "Новая.wav").
[[nodiscard]] std::string savpe_voice_file_name(std::string_view stop_name);

// The stops voiced from every source: the installed САВПЭ's lines (their
// files relative to `script_folder`, the script's; those in the VFS alone,
// savpe_keep_existing), then the own voices of the route (its folder's name
// `route_folder`) over them. The stops' files become paths in the VFS.
struct SavpeVoicing {
    int line = -1;              // the installed САВПЭ's line used (an index in `lines`), -1 none
    std::size_t installed = 0;  // stops voiced from it
    std::size_t own = 0;        // stops voiced by own files
    std::size_t own_files = 0;  // own voice files found for the route
    SavpePhrases phrases;       // the common phrases: own over the line's
};
SavpeVoicing savpe_voice_stops(std::vector<SavpeStop>& stops, const std::vector<SavpeVoiceLine>& lines,
                               const std::optional<core::VirtualPath>& script_folder, const core::Vfs& vfs, std::string_view route_folder);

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
    // The route's stops (savpe_stops, voiced by match_savpe_voices and
    // savpe_apply_own_voices), each at its far end's metres along the route
    // (`along`, as the stops); the common phrases (a line's, or none).
    SavpeDevice(std::vector<SavpeStop> stops, std::vector<double> along, SavpePhrases phrases);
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
    // The files of each announcement, for a stop (empty when a name has no
    // voice). Leaving: the stop's whole phrase, else "следующая" + its name
    // + "двери закрываются"; arriving: its name + "следующая" + the next
    // one's (or "конечная"), else its whole phrase. "Следующая" and "двери
    // закрываются" in the voice that says the name where it has them.
    [[nodiscard]] std::vector<std::string> welcome_files() const;
    [[nodiscard]] std::vector<std::string> departure_files(std::size_t next) const;
    [[nodiscard]] std::vector<std::string> arrival_files(std::size_t stop) const;

private:
    std::vector<SavpeStop> stops_;
    std::vector<double> along_;
    SavpePhrases phrases_;
    std::vector<std::uint8_t> arrived_;  // arrival said
    std::vector<std::uint8_t> departed_; // the departure towards it said
    std::optional<double> place_;        // the last place known
    std::optional<std::size_t> standing_at_;
    float standing_ = 0.0f;
    bool welcomed_ = false;
    bool moved_ = false; // gone on from a stop: no more welcome
};

} // namespace openrts::simulation
