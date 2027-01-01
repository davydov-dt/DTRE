// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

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
    std::string name;  // the platform's station name (TDB); its platform's own name when the path stops twice at one station
    std::string station_name; // the station's name (TDB) whatever name says
    bool station = false; // a station (else a halt, о.п.: a name with "пл." / "о.п." / "км")
    std::size_t leg{};
    double far{};         // leg distance of the far end
    double length{};      // the platform's length, m
    std::uint32_t item = 0xFFFFFFFFu; // that end's TDB item
    float km = -1.0f;     // its milepost by the posts on the route (none there: simulation/milepost.hpp), -1 none
    float km_from = -1.0f; // that of the platform's near end, -1 none
    // Its voices (SavpeVoicePoint, or own voices: savpe_apply_own_voices),
    // empty: none. The script's files are relative to its folder.
    std::string voice;                 // its name alone (lines made of parts, own voices)
    std::vector<std::string> approach; // whole: "the next stop is ... (doors closing)", leaving the stop before
    std::vector<std::string> arrival;  // whole: at it (lines of whole phrases)
    std::string next;                  // "следующая" in the voice that says its name (empty: the device's)
    std::string doors;                 // "двери закрываются" in that voice (empty: the device's)
    bool own = false;                  // its voice is a player's own file
    bool chosen = false;               // of the voice chosen for the train (savpe_apply_voice)
    [[nodiscard]] bool voiced() const noexcept { return !voice.empty() || !approach.empty() || !arrival.empty(); }
};

// The platforms on the route, in order, each once (both ends' passes merged:
// a station's several platforms the route passes count once each).
[[nodiscard]] std::vector<SavpeStop> savpe_stops(const TrackNetwork& network, const TrainRoute& route);

// Stations and halts by the route's station base (2026-12-20, testers: the
// maker took every platform for a station): a stop whose name is not one
// of the base's stations (`stations`: the .rtsdb's StationName of its
// route points, formats::RouteDatabase) is a halt (о.п.); a mark in its
// name ("о.п.", "пл.", "км") makes a halt all the same. With no base
// (`stations` empty) the names alone, as before. Names compared as
// savpe_name_key does ("Крёкшино" and "Крекшино" one).
void savpe_mark_halts(std::vector<SavpeStop>& stops, const std::vector<std::string>& stations);
// The stop's name marks it a halt ("пл.", "о.п.", "платформа", "... км").
[[nodiscard]] bool savpe_halt_name(std::string_view name);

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
    // "Со всеми остановками, кроме" in one recording (2026-12-22, testers:
    // Pavlovsk's welcomeExcept.wav): a welcome naming, after it, stops its
    // train does not stop at.
    std::string all_stops_except;
    std::vector<SavpeVoicePoint> points; // by km
    // Its odd trains' way by its own timetables (2026-12-21: Pavlovsk's
    // line runs them with the kilometres falling, MDD's own наряды as the
    // testers showed): 1 the km rising, -1 falling, 0 its trains do not tell.
    int odd_direction = 0;
    [[nodiscard]] bool made_of_parts() const noexcept { return !next.empty() && !doors.empty(); }
};
[[nodiscard]] std::vector<SavpeVoiceLine> savpe_voice_lines(const formats::SoundScript& script);
// The script's discrete codes of the stops' announcements (its timetables'
// _SOUND and _WEL_SOUND), sorted.
[[nodiscard]] std::vector<std::uint32_t> savpe_announcement_codes(const formats::SoundScript& script);
// The script's discrete codes of the САВПЭ's key beep (its triggers that
// play SAVPE_PICK.wav; the installed one's 3499), sorted: openRTS's САВПЭ
// beeps on every key itself, and a Usavp.dll kept for an ИТП beeps on five
// of them (ПУСК, F1, F2, ДОП, ТЕСТ; digits on its entry pages): not heard
// twice.
[[nodiscard]] std::vector<std::uint32_t> savpe_key_beep_codes(const formats::SoundScript& script);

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
// km of its platform, else those within `tolerance` km of the platform's far
// end, of the platform, or (`name_tolerance`) the next stop of a train that
// calls at the route's stop before; none of them named as another stop of the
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
    std::string except;    // "кроме" (own voices only: the installed lines have none)
    std::string all_stops_except; // "со всеми остановками, кроме" in one recording (SavpeVoiceLine)
    // A train passing more stops than it makes (own voices only; testers
    // 2026-12-22): "без остановок" ("кроме" and the stops it makes), an
    // express's "с остановками" (and them).
    std::string no_stops;
    std::string with_stops;
    // At the last stop (own voices only; testers 2026-12-21): before its
    // name ("уважаемые пассажиры, наш поезд прибывает на конечную
    // станцию") and after everything ("не забывайте свои вещи").
    std::string before_terminus;
    std::string belongings;
    // A train's own welcome, one recording or more (SavpeTrainRecording):
    // said alone, nothing added (empty: made of the phrases above).
    std::vector<std::string> welcome_whole;
};
[[nodiscard]] SavpePhrases savpe_line_phrases(const SavpeVoiceLine& line);

// "Со всеми остановками" as the welcome says it (testers 2026-12-20): a
// timetable leaving stops out (savpe_left_out), "кроме" and their names
// after it ("со всеми остановками, кроме" in one recording, if there is no
// "кроме" of its own). A stop left out without a voice, or no "кроме"
// file: said alone, what is missing told.
enum class SavpeStopsForm : std::uint8_t { all_stops, no_stops, with_stops };
struct SavpeAllStops {
    std::vector<std::string> files;  // empty: no "со всеми остановками" file
    bool except_missing = false;     // stops left out and no "кроме" file
    std::vector<std::string> silent; // the stops left out without a voice (names)
    // savpe_stops_files: the form said, and what kept it from the one
    // wanted ("с остановками" falls back to "без остановок", that to "со
    // всеми остановками, кроме").
    SavpeStopsForm form = SavpeStopsForm::all_stops;
    bool no_stops_missing = false;        // more passed than made, no "без остановок" file
    bool with_stops_missing = false;      // an express, no "с остановками" file
    std::vector<std::string> silent_made; // the stops made without a voice (names)
    [[nodiscard]] bool said_alone() const noexcept { return except_missing || !silent.empty(); }
};
[[nodiscard]] SavpeAllStops savpe_all_stops_files(const SavpePhrases& phrases, const std::vector<SavpeStop>& left_out);
// The welcome's stops (testers 2026-12-22), `made` the stops the train
// makes between its first and its last: no more passed than made, as
// savpe_all_stops_files; more, "без остановок", "кроме" and the stops made
// (none made: "без остановок" alone); an express (SavpeTimetable::express)
// "с остановками" and the stops made. A file or a stop's voice missing:
// the form before it.
[[nodiscard]] SavpeAllStops savpe_stops_files(const SavpePhrases& phrases, const std::vector<SavpeStop>& left_out,
                                              const std::vector<SavpeStop>& made, bool express);

// Own voices (docs/savpe.md, "Own voices"): sound files named by the stops
// in a folder of a route's (the route's ROUTES/<route>/SOUND/SAVPE, the
// players' SOUND/OPENRTS/SAVPE/<route folder>, a mod's too; the files right
// in SOUND/OPENRTS/SAVPE for every route): "<stop>.wav" its name,
// "сл<stop>.wav" a whole "следующая <stop>, двери закрываются" said
// leaving the stop before, and the common phrases by their names
// ("следующая", "двери закрываются", "конечная", "добро пожаловать", "со
// всеми остановками", "кроме", "без остановок", "с остановками", "перед
// конечной", "вещи"; or next, doors, terminus, welcome, all_stops, except,
// no_stops, with_stops, before_terminus, belongings; Ukrainian too).
// .wav, .ogg, .mp3 or .flac.
struct SavpeOwnVoices {
    SavpePhrases phrases;
    std::vector<std::pair<std::string, std::string>> files; // the rest: the file's name without its extension, its path
    [[nodiscard]] bool empty() const noexcept {
        return files.empty() && phrases.next.empty() && phrases.doors.empty() && phrases.welcome.empty() &&
               phrases.all_stops.empty() && phrases.terminus.empty() && phrases.except.empty() && phrases.before_terminus.empty() &&
               phrases.belongings.empty() && phrases.no_stops.empty() && phrases.with_stops.empty();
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

// The route's other voices (testers 2026-12-27, chosen for a train in the
// timetable maker): the folders right inside its own voices' ones
// (ROUTES/<route>/SOUND/SAVPE, SOUND/OPENRTS/SAVPE/<route>; not inside the
// folder for every route: those are the routes'), by whatever name their
// author gave them. A folder is a voice when a sound file right in it is
// named by a word: one of numbers alone ("1.wav") is a train's recordings,
// one without sounds something of the author's. The same name in several
// places (a mod's too) is one voice. By name.
[[nodiscard]] std::vector<std::string> savpe_other_voices(const core::Vfs& vfs, std::string_view route_folder);
// The files of the route's own voices: its main ones (`voice` empty), or
// those of another voice alone (empty when there is no such folder; its
// name in any case).
[[nodiscard]] SavpeOwnVoices savpe_read_own_voices(const core::Vfs& vfs, std::string_view route_folder, std::string_view voice = {});
// Another voice over the ones the stops have, `own` the main ones': a file
// it has is said, what it lacks stays the main's (a name's file, a whole
// "сл" one, "следующая" and "двери закрываются"). Not over a stop's file
// that names it more fully. A stop named by it is announced of parts when
// there are the phrases for it, not by the main voice's whole recording.
// `phrases`: the common ones, the voice's over the main's. The number of
// stops it says.
std::size_t savpe_apply_voice(std::vector<SavpeStop>& stops, const SavpeOwnVoices& voice, const SavpeOwnVoices& own, const SavpePhrases& phrases);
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
    bool voice_found = false;     // the voice asked for is there (savpe_other_voices)
    std::size_t voice_stops = 0;  // stops said by it (of `own`)
};
// `voice`: another voice of the route over the main one (empty: none; not
// there: the main one alone).
SavpeVoicing savpe_voice_stops(std::vector<SavpeStop>& stops, const std::vector<SavpeVoiceLine>& lines,
                               const std::optional<core::VirtualPath>& script_folder, const core::Vfs& vfs, std::string_view route_folder,
                               std::string_view voice = {});

// The route's voices as they say a path's stops, for the timetable maker:
// the main one first (its name empty), then the others by name.
struct SavpeVoiceChoice {
    std::string name;
    std::vector<std::uint8_t> says;  // per stop: said by this voice (the main one: said at all)
    std::vector<std::uint8_t> fixed; // per stop: leaving for it is told with no separate phrases to turn (SavpeDevice::doors_can_lead)
    std::vector<std::uint8_t> joined; // per stop: arriving at it is told by one recording, whole (SavpeDevice::arrival_of_parts)
    bool foretells = true;           // it has a "перед конечной" to tell of the last stop ahead with
};
[[nodiscard]] std::vector<SavpeVoiceChoice> savpe_voice_choices(std::vector<SavpeStop> stops, const std::vector<SavpeVoiceLine>& lines,
                                                                const std::optional<core::VirtualPath>& script_folder, const core::Vfs& vfs,
                                                                std::string_view route_folder);

// A train's own announcements in the installed САВПЭ's script (testers
// 2026-12-21: most lines have whole recordings alone, a folder a train,
// "6452_Nara_Aprelevka\1.wav … 17.wav", played by its timetable there,
// MDD_INFO_R<route>_<train>_S<n> in order). Its welcome (_WEL_SOUND, and
// what it says leaving before the one that names its second stop: 6452's
// 1.wav), then each stop: what is said leaving the stop before (POS 0) and
// arriving (POS: the km × 10 where it is said, some 0.2-0.5 km before the
// platform's far end). Arrivals in a row without a leaving between end at
// the stop: the ones before it are said on the way there (the terminus's
// "конец…" of line 33, 6753's at 1475.5 km), here with it, first.
struct SavpeRecordedStop {
    float km{};                        // its last arrival's
    std::vector<std::string> approach; // said leaving the stop before (empty: none)
    std::vector<std::string> arrival;  // the arrivals of the row, in order
};
struct SavpeTrainRecording {
    std::uint32_t route{};  // MDD_INFO_R<route>
    std::uint32_t number{};
    std::vector<std::string> welcome;
    std::vector<SavpeRecordedStop> stops; // in order; the stop it starts from is not one
    // Each announcement one file (recordings), not made of parts (the
    // Moscow line's "следующая" + a name + "двери закрываются").
    bool whole = false;
    // The folder of its first file ("savpe_tch20_msk/6452_nara_aprelevka"), for the log.
    [[nodiscard]] std::string folder() const;
};
// Every train of the script with a stop at least, in the script's order of names.
[[nodiscard]] std::vector<SavpeTrainRecording> savpe_train_recordings(const formats::SoundScript& script);

// A train's recordings on the path's stops (`along`: their far ends, m;
// `stopping`: the timetable stops there, as ticked; all of them without
// one): each recorded stop the nearest platform within `tolerance` km,
// after the one before (a stop without a km has it from its neighbours').
// They fit when the timetable's way is theirs (the km going the same way,
// they start at its first stop and end at its last) and it stops where they
// stop, no more and no less. A recorded stop where the path has no platform
// is let be (nothing is said there).
struct SavpeRecordingFit {
    std::vector<int> at;                 // per path stop: its recorded stop, -1 none
    std::vector<std::string> passed;     // they stop there, the timetable passes it
    std::vector<std::string> unrecorded; // the timetable stops there, they do not
    std::size_t no_platform = 0;         // their stops without a platform on the path
    bool way = false;                    // their way is the timetable's
    [[nodiscard]] bool fits() const noexcept { return way && passed.empty() && unrecorded.empty(); }
};
[[nodiscard]] SavpeRecordingFit savpe_fit_recording(const SavpeTrainRecording& recording, const std::vector<SavpeStop>& stops,
                                                    const std::vector<double>& along, const std::vector<std::uint8_t>& stopping,
                                                    float tolerance = 1.0f);
// The path's stops placed by `fit` their voices from the recordings, whole
// (leaving: the stop's approach; arriving: its arrival), the others they had dropped.
void savpe_apply_recording(std::vector<SavpeStop>& stops, const SavpeTrainRecording& recording, const SavpeRecordingFit& fit);

// A platform ahead of the train as it goes, whatever its path says.
struct SavpePlatform {
    std::string station; // SavpeStop::station_name
    double far{};        // m ahead of the leading end to its far end
    double length{};     // m, from the beginning of the first in its row; < 0: only one end of it is ahead (the train is at it, or it lies past the reach)
    std::uint32_t item = 0xFFFFFFFFu; // that end's TDB item
};
// The platforms within `reach` m of `from` (the leading end, its direction
// the train's way), through the switches as they lie (node_ahead), in order.
// Of a station's platforms in a row (savpe_stops has them as one) each is
// given: the stop is the one whose far end is nearest the path's.
[[nodiscard]] std::vector<SavpePlatform> savpe_platforms_ahead(const TrackNetwork& network, const TrackLocation& from, double reach);

// Stage 2: the device (docs/savpe.md). It goes by the train's place on its
// route all along (the testers' choice for a simulator: no path sensor, no
// "Пуск" clearing it): the stops are the route's, the place is the train's
// leading end in metres along the route; off the route, by its coordinate
// (the old САВПЭ's way: it runs on by the picket).
struct SavpeAnnouncement {
    enum class Kind : std::uint8_t {
        welcome,   // at the first stop: "добро пожаловать, поезд следует до" the last, "со всеми остановками"
        departure, // standing ~15 s at a stop (or past it): "следующая" B, "двери закрываются"
        arrival,   // at the platform's beginning (SavpeDevice::arrival_at): its name, "следующая" B, or "конечная"
        terminus,  // 200 m before the last one's platform: "перед конечной", its name, "вещи"
        terminus_stop, // stopped at the last one: its name, "конечная" (and "вещи" if it was not told of ahead)
    };
    Kind kind = Kind::arrival;
    std::size_t stop{};             // the stop named: the next one leaving, the one reached arriving, the last welcoming
    std::vector<std::string> files; // in order; empty: a name has no voice (nothing said)
};

class SavpeDevice {
public:
    // When it speaks (docs/savpe.md, stage 2).
    // The arrival (arrival_at): as the leading end comes to the platform,
    // and arrival_before before its far end at the latest. A short train
    // stops at a long platform's beginning (testers 2026-12-26:
    // Тимашевская-1's are 310-550 m, Прокопьевск's 584; it never came within
    // 200 m of the end, nothing was said). Not sooner: a slow train is long
    // in coming (testers 2026-12-26, of 100 m before it). By the place
    // alone: no signal has a part in it.
    static constexpr double arrival_before = 200.0;  // m before the platform's far end
    // The last stop (a tester, 2026-12-28), by one place, its platform's
    // beginning (platform_begin). Told of ahead: so far before it, or once
    // the stop before is behind; nothing at it. Not ahead: at it. Both: once
    // more when the train has stopped, that is past it and slower than
    // terminus_stopped (1 km/h). From 2026-12-25 till then 1000 m before, and
    // at the platform; nothing after the stop.
    static constexpr double terminus_before = 200.0;
    static constexpr float terminus_stopped = 1.0f / 3.6f; // m/s
    static constexpr float departure_after = 15.0f;  // s standing at a stop
    static constexpr double departure_lead = 15.0;   // s before the timetable's departure
    static constexpr float welcome_after = 3.0f;     // s standing at the first stop
    static constexpr float standing_speed = 0.3f;    // m/s
    // m past the far end: still at the stop, then gone by without stopping
    // (2026-12-22, testers: another track's platform ends elsewhere, up to
    // 200 m on); never into the next stop's own reach, at least 50 m (beyond).
    static constexpr double passed_beyond = 200.0;
    static constexpr double passed_least = 50.0;
    // m before the first stop's platform still at it: the starting station
    // (testers 2026-12-21, Kuban's Краснодар-1: a train standing at its
    // platform, its head short of the stop's mark, was taken as not there
    // yet; ПУСК counted the way to Краснодар-1 itself and said nothing). A
    // train from a depot further off is not there yet.
    static constexpr double start_reach = 1000.0;

    SavpeDevice() = default;
    // The route's stops (savpe_stops, voiced by match_savpe_voices and
    // savpe_apply_own_voices), each at its far end's metres along the route
    // (`along`, as the stops); the common phrases (a line's, or none).
    SavpeDevice(std::vector<SavpeStop> stops, std::vector<double> along, SavpePhrases phrases);
    SavpeDevice(std::vector<SavpeStop> stops, std::vector<double> along, const SavpeVoiceLine* line);

    // One step: the leading end's metres along the route (none: off it, see
    // along_by_km), its speed. What it says now, in order.
    std::vector<SavpeAnnouncement> update(std::optional<double> along, float speed, float dt);

    // Its power (the cab's «Сеть», 2026-12-20, testers: "it does not see
    // when it is switched on"): off, it says nothing and goes on by the
    // train's place only (what it passes is passed); a device driven by
    // ПУСК is back to before its first ПУСК, the timers of one without
    // start over. Before, it went on all the same and threw away what it
    // would have said: the welcome was gone while the «Сеть» was off.
    void set_power(bool on) noexcept;
    [[nodiscard]] bool powered() const noexcept { return powered_; }
    // Driven by its ПУСК key (a cab with USAVP_STB or USAVP_START; the button
    // of an informer without a screen: savpe_keyed), as the installed one and
    // the real one: nothing said nor counted before the first ПУСК; the first
    // ПУСК: the welcome, and as any other it starts the screen's count of the
    // time and the way to the next stop (SavpePanel; testers 2026-12-21: the
    // old one's logic; till then ПУСК said the next stop). Without the key
    // (false): the welcome after 3 s standing at the first stop. Both:
    // "следующая Б, двери закрываются" by the timer (set_departures),
    // arriving by the distance.
    void set_keyed(bool keyed) noexcept { keyed_ = keyed; }
    // The timer of "следующая" (testers 2026-12-21, the old САВПЭ's): said
    // standing at a stop once all three hold: 15 s since it stopped, under
    // 15 s to the stop's departure by the timetable (or past it; no time:
    // at once), no pause (ТЕСТ: the screen's star). `times`: each stop's
    // departure in the clock's seconds of the day (below 0: none); the
    // clock: the game's.
    void set_departures(std::vector<double> times) { departures_ = std::move(times); }
    void set_clock(double seconds) noexcept { clock_ = seconds; }
    void set_paused(bool paused) noexcept { paused_ = paused; }
    [[nodiscard]] bool paused() const noexcept { return paused_; }
    [[nodiscard]] bool keyed() const noexcept { return keyed_; }
    // ПУСК pressed (the screen took it: power on, its run page): what it
    // says; the screen's count is SavpePanel::press's.
    std::vector<SavpeAnnouncement> go();
    // The train chosen on its keys (its number entered, or a timetable made
    // for it). Driven by ПУСК: the welcome then, powered and standing at a
    // stop before its last, said by the next update that knows the place
    // (testers 2026-12-21: the old one says it right after the train is
    // chosen; its timer runs from then as after the first ПУСК, which then
    // is as any). Not standing at such a stop then: none (the first ПУСК still
    // gives it if it was never said).
    void chosen() noexcept { choice_ = keyed_; }
    [[nodiscard]] bool welcomed() const noexcept { return welcomed_; }
    // ПУСК pressed since the power came (a device without the key: always).
    [[nodiscard]] bool started() const noexcept { return !keyed_ || started_; }
    // Its train's path changed (edited on the way): it goes on where
    // `before` was, its ПУСК pressed, its welcome said, ТЕСТ's pause, the
    // time stood; a stop both have (one platform, in the same order) keeps
    // what was said of it. Given for each stop here: which of `before`'s it
    // is (-1: a new one).
    std::vector<int> carry_on(const SavpeDevice& before);
    // The path's stops its timetable leaves out (savpe_left_out): the
    // welcome's "со всеми остановками, кроме" them.
    void set_left_out(std::vector<SavpeStop> stops) { left_out_ = std::move(stops); }
    // An express (SavpeTimetable::express): its welcome "с остановками".
    void set_express(bool express) noexcept { express_ = express; }
    // "Двери закрываются" before the next stop (SavpeTimetable::doors_first).
    void set_doors_first(bool doors_first) noexcept { doors_first_ = doors_first; }
    // Arriving, the stop's name alone (SavpeTimetable::arrival_alone).
    void set_arrival_alone(bool alone) noexcept { arrival_alone_ = alone; }
    // Arriving at stop `i` is told of parts (its name has a voice), so
    // "следующая" can be left out of it.
    [[nodiscard]] bool arrival_of_parts(std::size_t i) const noexcept { return i < stops_.size() && !stops_[i].voice.empty(); }
    // The last stop told of ahead (SavpeTimetable::terminus_ahead); not: at
    // its platform, without "перед конечной".
    void set_terminus_ahead(bool ahead) noexcept { terminus_ahead_ = ahead; }
    // Leaving for stop `next` can have the doors first: it is made of
    // parts (the last stop's whole recording gives way to a "конечная" too).
    [[nodiscard]] bool doors_can_lead(std::size_t next) const noexcept;
    [[nodiscard]] const std::vector<SavpeStop>& left_out() const noexcept { return left_out_; }

    // The platforms where the train is really going (testers 2026-12-26: a
    // train taken on another track of the station had the way to the path's
    // platform, ending 200 m on): the stops of leg `leg` ahead of `place`
    // (the leading end, where `ahead` was looked from) and within
    // platform_near of it take their station's platform there: its far end
    // and its length. The path's again when the train's way has none. The
    // stops whose platform is another one than before.
    static constexpr double platform_near = 2000.0;  // m to the path's platform
    static constexpr double platform_aside = 800.0;  // m between its far end and the other's: not farther
    static constexpr double platform_reach = platform_near + platform_aside; // savpe_platforms_ahead's
    std::vector<std::size_t> set_platforms(const std::vector<SavpePlatform>& ahead, double place, std::size_t leg);
    // Stop i's platform (its far end's TDB item) is not its path's.
    [[nodiscard]] bool other_platform(std::size_t i) const noexcept { return i < platform_.size() && platform_[i] != stops_[i].item; }

    // Off the route: metres along from the train's coordinate (km) by the
    // stops' own (between the two around it, or on from the nearest pair).
    [[nodiscard]] std::optional<double> along_by_km(float km) const;
    // How far past stop i's far end it is still at it (passed_beyond).
    [[nodiscard]] double beyond(std::size_t i) const noexcept;
    // Where stop i's arrival is said, metres along the route: at its
    // platform's beginning, arrival_before before its far end at the latest
    // (the last stop's at its beginning, however short), not while still at
    // the stop before.
    [[nodiscard]] double arrival_at(std::size_t i) const noexcept;
    // Where stop i's platform begins, the edge the train comes to first (its
    // length not known: arrival_before before its far end).
    [[nodiscard]] double platform_begin(std::size_t i) const noexcept;

    [[nodiscard]] const std::vector<SavpeStop>& stops() const noexcept { return stops_; }
    [[nodiscard]] const std::vector<double>& along() const noexcept { return along_; }
    // The stop it announces next (the one ahead not yet reached); none past the last.
    [[nodiscard]] std::optional<std::size_t> next_stop() const noexcept;
    // The files of each announcement, for a stop (empty when a name has no
    // voice). Leaving: the stop's whole phrase, else "следующая" + its name
    // + "двери закрываются"; arriving: its name + "следующая" + the next
    // one's (or "конечная"), else its whole phrase. "Следующая" and "двери
    // закрываются" in the voice that says the name where it has them.
    // The doors first (set_doors_first): "двери закрываются" + "следующая" +
    // its name, of parts wherever there are the parts, and "конечная" after
    // the last stop's (testers 2026-12-29); a recording whole stays as it
    // is, and so do the welcome and the arrivals (testers 2026-12-27).
    // Arriving with the stop's name alone (set_arrival_alone, testers
    // 2026-12-28): without "следующая" and the next one's; a recording whole
    // as it is, leaving and the last stop's as ever.
    // Leaving for the last stop: "конечная" before the doors. The last stop
    // (a tester, 2026-12-28): ahead (terminus_files) "перед конечной", its
    // name, "вещи"; nothing on arriving; after the stop
    // (terminus_stop_files) its name and "конечная". Not ahead
    // (set_terminus_ahead): on arriving its name and "конечная", after the
    // stop these and "вещи". A phrase not there is left out. Its recording
    // whole (no voice of its name): on arriving alone, once.
    [[nodiscard]] std::vector<std::string> welcome_files() const;
    [[nodiscard]] std::vector<std::string> departure_files(std::size_t next) const;
    [[nodiscard]] std::vector<std::string> arrival_files(std::size_t stop) const;
    [[nodiscard]] std::vector<std::string> terminus_files() const;
    [[nodiscard]] std::vector<std::string> terminus_stop_files() const;

private:
    std::vector<SavpeStop> stops_;
    std::vector<double> along_;
    std::vector<double> path_along_, path_length_; // by the path's own platforms (set_platforms)
    std::vector<std::uint32_t> platform_;          // the platform each stop has now, SavpeStop::item its path's
    SavpePhrases phrases_;
    std::vector<SavpeStop> left_out_;    // the timetable's stops passed: "кроме" them
    bool express_ = false;
    bool doors_first_ = false;
    bool arrival_alone_ = false;
    bool terminus_ahead_ = true;
    std::vector<std::uint8_t> arrived_;  // arrival said
    std::vector<std::uint8_t> departed_; // the departure towards it said
    std::vector<std::uint8_t> stood_;    // the train stood at it
    std::vector<std::uint8_t> told_;     // the departure towards it said (not only passed silently)
    std::optional<double> place_;        // the last place known
    std::optional<std::size_t> standing_at_;
    float standing_ = 0.0f;
    bool welcomed_ = false;
    bool moved_ = false; // gone on from a stop: no more welcome
    bool foretold_ = false;         // the last stop told of ahead
    bool terminus_stopped_ = false; // the train has stopped at it: told of, or it began there
    bool powered_ = true;
    bool keyed_ = false;
    bool started_ = false; // keyed: the first ПУСК since the power came
    bool choice_ = false;  // keyed: the train just chosen, its welcome due (chosen)
    std::vector<double> departures_; // the timetable's, each stop's (below 0: none)
    std::optional<double> clock_;
    bool paused_ = false; // ТЕСТ
    // Under departure_lead s to stop i's departure, or past it, or no time.
    [[nodiscard]] bool departure_due(std::size_t i) const noexcept;
    // Stops reached and passed by the place alone, nothing said (no power,
    // or before the first ПУСК).
    void follow_silently(double at, float speed);
    // Stopped at the last stop: past its platform's beginning, terminus_stopped.
    [[nodiscard]] bool stopped_at_last(double at, float speed) const noexcept;
    // At stop `i` (from its platform's near end, less 20 m, to 50 m past its
    // far end; the first one from start_reach more before it).
    [[nodiscard]] bool at_stop(std::size_t i, double at) const noexcept;
};

// The train's leading end in metres along a leg of its route, by its two
// ends (each its place and the way the train's front points there; none: not
// placed). One end alone on the leg: the other has left it (the train taken
// on another track of a station) or has not come to it yet. It leads when it
// lies farther along: then the train's length past the end that is there.
// It was the rear's place (testers 2026-12-26, Тимашевская-1: the train went
// back by its length on the screen, and the last stop was never announced).
// None: neither end on the leg. `hint`, `span`: RouteLeg::locate's;
// `front_leads` receives which end it is.
[[nodiscard]] std::optional<double> savpe_leading_end(const RouteLeg& leg, const std::optional<TrackLocation>& front,
                                                      const std::optional<TrackLocation>& rear, double length, std::size_t hint = 0,
                                                      std::size_t* span = nullptr, bool* front_leads = nullptr);

// A place of its route found beside the train (route_crossings): its
// metres along, how far from the end it was looked for at, which end.
struct SavpeBeside {
    double along{};
    double off{};
    bool front = true;
};

// The train's place off its path's own track (2026-12-22, testers: a train
// taken on a track 100–150 m from the timetable's, its platform not heard
// of): counted on from its last place on the path by the way it goes, as
// the real device counts by its wheel; a place of the route beside its
// leading end (up to beside_reach) taken only when it agrees with that
// count (another line near has other metres). Not on its path yet: a place
// right beside it (near), as before.
class SavpeReckoning {
public:
    static constexpr double near = 20.0;           // m: beside it, without a count
    static constexpr double beside_reach = 200.0;  // m: beside it, agreeing with the count
    static constexpr double agrees_within = 200.0; // m between the count and that place
    static constexpr double lost_after = 5000.0;   // m off its path, nothing beside agreeing: not counted on

    void reset() noexcept { *this = {}; }
    // On its path: its place there (its leading end); moved, the way since
    // the last step (the train's speed by the step, signed as its speed).
    void on_path(double along, double moved) noexcept;
    // Off it: the count, or a place beside agreeing with it (none looked
    // for this step: empty).
    std::optional<double> off_path(double moved, const std::vector<SavpeBeside>& beside);
    // Its front leads along the route (going forward the metres grow).
    [[nodiscard]] bool front_leads() const noexcept { return sign_ > 0; }
    [[nodiscard]] std::optional<double> place() const noexcept { return at_; }

private:
    std::optional<double> at_;
    double off_ = 0.0; // m gone since its last sure place
    int sign_ = 1;
};


} // namespace openrts::simulation
