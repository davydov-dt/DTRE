// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "savpe_voice.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>

#include <openrts/assets/model_loader.hpp>
#include <openrts/formats/sound.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train.hpp>
#include <openrts/simulation/train_route.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::viewer {

std::shared_ptr<const audio::AudioClip> make_savpe_beep() {
    // 2 kHz for 70 ms, 5 ms in and out (no click).
    constexpr std::uint32_t rate = 44100;
    constexpr double hz = 2000.0, seconds = 0.07, pi = 3.14159265358979323846;
    const auto n = static_cast<std::size_t>(seconds * rate);
    const auto ramp = static_cast<std::size_t>(0.005 * rate);
    std::vector<float> out(n);
    for (std::size_t i = 0; i < n; ++i) {
        float envelope = 1.0f;
        if (i < ramp) envelope = static_cast<float>(i) / static_cast<float>(ramp);
        if (n - i <= ramp) envelope = static_cast<float>(n - i) / static_cast<float>(ramp);
        out[i] = 0.5f * envelope * static_cast<float>(std::sin(2.0 * pi * hz * static_cast<double>(i) / rate));
    }
    auto clip = std::make_shared<audio::AudioClip>();
    clip->channels = 1;
    clip->sample_rate = rate;
    clip->frames = out.size();
    clip->samples = std::move(out);
    return clip;
}

void SavpeVoice::make(const Setup& setup, const simulation::TrackNetwork& network, const core::Vfs& vfs, std::string& log) {
    made_ = true;
    train_ = setup.train;
    route_ = setup.route;
    route_made_ = setup.route ? setup.route->made : 0;
    script_path_ = setup.script;
    folder_ = setup.script.parent();
    route_folder_ = setup.route_folder;
    announcer_.clear();
    said_.clear();
    const bool powered = device_.powered();
    device_ = {};
    device_.set_power(powered);
    timetable_version_ = setup.timetable_version;
    number_ = setup.number;
    recorded_ = 0;
    train_voices_.clear();
    all_stops_.clear();
    all_along_.clear();
    arrival_.clear();
    passes_.clear();
    departure_.clear();
    line_ = -1;
    odd_direction_ = 0;
    place_.reset();
    leg_ = span_hint_ = 0;
    voices_text_.clear();
    welcome_missing_.clear();
    voiced_ = 0;
    announcement_codes_.clear();
    device_.set_keyed(keyed_);
    if (!route_ || !route_->ok()) return;
    const auto script = !silent() && assets::exists(vfs, setup.script) ? formats::load_sound_script(vfs, setup.script) : formats::SoundScript{};
    const auto lines = simulation::savpe_voice_lines(script);
    announcement_codes_ = simulation::savpe_announcement_codes(script);
    auto stops = simulation::savpe_stops(network, *route_);
    // The installed САВПЭ's voices, the route's own over them, the one the
    // timetable chose over these (testers 2026-12-27); the files become the
    // VFS's paths.
    const std::string voice = setup.timetable ? setup.timetable->voice : std::string();
    const auto voicing = silent() ? simulation::SavpeVoicing{} : simulation::savpe_voice_stops(stops, lines, folder_, vfs, setup.route_folder, voice);
    const int line = voicing.line;
    auto phrases = voicing.phrases;
    // Each stop's far end in metres along the whole route.
    leg_start_.clear();
    double start = 0.0;
    for (const auto& leg : route_->legs) {
        leg_start_.push_back(start);
        start += leg.length();
    }
    std::vector<double> along;
    for (const auto& s : stops) along.push_back(this->along(s.leg, s.far));
    // A timetable made in the game: the path's stops it has, ticked or not.
    const auto* timetable = setup.timetable;
    std::vector<std::string> missing;
    std::vector<int> matched;
    if (timetable) matched = simulation::savpe_match_stops(*timetable, stops, &missing);
    // The train's own recordings in the installed САВПЭ (testers 2026-12-21:
    // most lines have whole recordings by train number alone, played by its
    // timetable): where they fit the timetable (the path's stops without
    // one) they voice it, each played as it is; else the route's voices, and
    // why told. A voice chosen for the train is said instead of them.
    const std::uint32_t train_number = timetable ? timetable->number : setup.number;
    const auto names_of = [](const std::vector<std::string>& names) {
        std::string out;
        for (const auto& name : names) out += (out.empty() ? "" : ", ") + name;
        return out;
    };
    std::string why_not;       // the first recordings of the number not used: why
    std::string recording_log; // the recordings taken
    bool of_parts = false;     // the number's announcements made of parts (the Moscow line's)
    if (train_number != 0 && voicing.voice_stops == 0) {
        std::vector<std::uint8_t> stopping(stops.size(), 1);
        if (timetable)
            for (std::size_t i = 0; i < stops.size(); ++i)
                stopping[i] = matched[i] >= 0 && timetable->stops[static_cast<std::size_t>(matched[i])].stops ? 1 : 0;
        for (auto recording : simulation::savpe_train_recordings(script)) {
            if (recording.number != train_number) continue;
            if (!recording.whole) {
                of_parts = true;
                continue;
            }
            const auto folder = recording.folder();
            // Their files where they are (the VFS's paths), every one there.
            std::size_t lacking = 0;
            std::string lacking_example;
            const auto full = [&](std::vector<std::string>& files) {
                for (auto& f : files) {
                    if (const auto path = folder_.resolve(f); path && assets::exists(vfs, *path)) f = path->str();
                    else if (lacking++ == 0) lacking_example = f;
                }
            };
            full(recording.welcome);
            for (auto& s : recording.stops) {
                full(s.approach);
                full(s.arrival);
            }
            if (lacking > 0) {
                if (why_not.empty())
                    why_not = ui::trf("The installed САВПЭ's recordings of train %u (%s) lack %zu files (for example %s).", train_number, folder.c_str(),
                                      lacking, lacking_example.c_str());
                continue;
            }
            const auto fit = simulation::savpe_fit_recording(recording, stops, along, stopping);
            if (!fit.fits()) {
                if (!why_not.empty()) continue;
                if (!fit.way) {
                    why_not = ui::trf("The installed САВПЭ's recordings of train %u (%s) go another way: they do not start at the "
                                      "timetable's first stop and end at its last.",
                                      train_number, folder.c_str());
                    continue;
                }
                if (!fit.unrecorded.empty())
                    why_not = ui::trf("The installed САВПЭ's recordings of train %u (%s) do not stop at %s; the timetable does.", train_number,
                                      folder.c_str(), names_of(fit.unrecorded).c_str());
                if (!fit.passed.empty())
                    why_not += (why_not.empty() ? "" : " ") + ui::trf("The installed САВПЭ's recordings of train %u (%s) stop at %s; the "
                                                                      "timetable passes it.",
                                                                      train_number, folder.c_str(), names_of(fit.passed).c_str());
                continue;
            }
            simulation::savpe_apply_recording(stops, recording, fit);
            phrases.welcome_whole = recording.welcome;
            recorded_ = train_number;
            train_voices_ = ui::trf("Voices of train %u: the installed САВПЭ's own recordings of it (%s), each announcement whole, as recorded.",
                                    train_number, folder.c_str());
            if (fit.no_platform > 0)
                train_voices_ += " " + ui::trf("%zu of their stops have no platform on this path: nothing is said there.", fit.no_platform);
            recording_log = ui::trf("САВПЭ: train %u by the installed САВПЭ's own recordings of it (%s), %zu stops", train_number, folder.c_str(),
                                    recording.stops.size());
            break;
        }
    }
    std::size_t voiced = 0;
    std::string no_voice;        // the stops without a voice, by name
    std::string silent_example;  // the file one of them would need
    for (const auto& s : stops) {
        if (s.voiced()) {
            ++voiced;
            continue;
        }
        if (no_voice.find(s.name) == std::string::npos) no_voice += (no_voice.empty() ? "" : ", ") + s.name;
        if (silent_example.empty()) silent_example = simulation::savpe_voice_file_name(s.name);
    }
    const auto count = stops.size();
    const int number = line >= 0 ? static_cast<int>(lines[static_cast<std::size_t>(line)].route) : -1;
    all_stops_ = stops;
    all_along_ = along;
    line_ = number;
    odd_direction_ = line >= 0 ? lines[static_cast<std::size_t>(line)].odd_direction : 0;
    voiced_ = voiced;
    const std::string own_folder = "SOUND/OPENRTS/SAVPE/" + setup.route_folder;
    if (silent()) log = ui::trf("The passenger train's timetable: %zu stops on its path", count);
    else log = ui::trf("openRTS's САВПЭ: %zu stops on the route, %zu with a voice (line %d)", count, voiced, number);
    if (voicing.own_files > 0)
        log += "\n" + ui::trf("САВПЭ: own voices: %zu files for the route, %zu stops voiced by them", voicing.own_files, voicing.own);
    // What the Train window and the timetable maker tell.
    if (!silent())
        voices_text_ = number >= 0 ? ui::trf("Voices: %zu stops of %zu (the installed САВПЭ's line %d: %zu, own: %zu).", voiced, count, number,
                                             voicing.installed, voicing.own)
                                   : ui::trf("Voices: %zu stops of %zu (own: %zu).", voiced, count, voicing.own);
    if (voiced < count && !silent()) {
        std::string why;
        if (number < 0 && voicing.own_files == 0) why = ui::tr("The installed САВПЭ's sounds have no line for this route, and it has no own voices.");
        const auto told = ui::trf("No voice for: %s.", no_voice.c_str());
        const auto how = ui::trf("Own voices: sound files named by the stops (for example %s) in %s (docs/savpe.md).", silent_example.c_str(),
                                 own_folder.c_str());
        voices_text_ += "\n" + (why.empty() ? std::string() : why + "\n") + told + "\n" + how;
        log += "\n" + ui::trf("САВПЭ: %zu stops are not announced, no voice: %s", count - voiced, no_voice.c_str());
        const std::string prefix = ui::tr("САВПЭ: ");
        if (!why.empty()) log += "\n" + prefix + why;
        log += "\n" + prefix + how;
    }
    // A timetable made in the game: its ticked stops, its times; a stop it
    // has and the path no longer has, or the other way, told.
    std::vector<simulation::SavpeStop> left_out;
    bool express = false;
    if (!recording_log.empty()) log += "\n" + recording_log;
    if (timetable) {
        express = timetable->express;
        left_out = simulation::savpe_left_out(*timetable, stops, matched);
        std::vector<simulation::SavpeStop> kept;
        std::vector<double> kept_along;
        std::size_t unknown = 0; // the path's stops it has not: passed (one line, not one each)
        for (std::size_t i = 0; i < stops.size(); ++i) {
            if (matched[i] < 0) {
                ++unknown;
                continue;
            }
            const auto& t = timetable->stops[static_cast<std::size_t>(matched[i])];
            if (!t.stops) {
                if (t.passing >= 0.0) passes_.push_back({.before = kept.size(), .stop = i, .passing = t.passing});
                continue;
            }
            kept.push_back(stops[i]);
            kept_along.push_back(along[i]);
            arrival_.push_back(t.arrival);
            departure_.push_back(t.departure);
        }
        for (const auto& name : missing)
            log += "\n" + ui::trf("САВПЭ: the timetable of train %u has the stop %s, the path has not", timetable->number, name.c_str());
        if (unknown > 0)
            log += "\n" + ui::trf("САВПЭ: the path's stops not in the timetable of train %u: %zu (it passes them)", timetable->number, unknown);
        log += "\n" + ui::trf("САВПЭ: train %u by its timetable, %zu stops of %zu", timetable->number, kept.size(), count);
        stops = std::move(kept);
        along = std::move(kept_along);
        // The stops it passes: "со всеми остановками, кроме" them; more
        // passed than made, "без остановок, кроме" those made (an express
        // "с остановками" and them); or what is missing for it (the train's
        // own welcome says what it says).
        if (recorded_ || silent()) left_out.clear();
        if (!left_out.empty()) {
            std::string names;
            for (const auto& s : left_out) names += (names.empty() ? "" : ", ") + s.name;
            std::vector<simulation::SavpeStop> made;
            if (stops.size() > 2) made.assign(stops.begin() + 1, stops.end() - 1);
            const auto said = simulation::savpe_stops_files(voicing.phrases, left_out, made, express);
            if (said.form == simulation::SavpeStopsForm::with_stops) {
                log += "\n" + ui::trf("САВПЭ: train %u, an express, passes stops (%zu): %s; the welcome says «с остановками» and names the stops it makes",
                                      timetable->number, left_out.size(), names.c_str());
            } else if (said.form == simulation::SavpeStopsForm::no_stops) {
                log += "\n" + (made.empty() ? ui::trf("САВПЭ: train %u passes stops (%zu): %s; the welcome says «без остановок»", timetable->number,
                                                      left_out.size(), names.c_str())
                                            : ui::trf("САВПЭ: train %u passes stops (%zu): %s; the welcome says «без остановок, кроме» and names the stops it makes",
                                                      timetable->number, left_out.size(), names.c_str()));
            } else if (said.files.empty()) {
                log += "\n" + ui::trf("САВПЭ: train %u passes stops (%zu): %s; no «со всеми остановками» file, nothing said of them",
                                      timetable->number, left_out.size(), names.c_str());
            } else if (!said.said_alone()) {
                log += "\n" + ui::trf("САВПЭ: train %u passes stops (%zu): %s; the welcome says «со всеми остановками, кроме» them",
                                      timetable->number, left_out.size(), names.c_str());
            } else {
                std::string what;
                if (said.except_missing)
                    what = ui::trf("the file кроме.wav (or except.wav, крім.wav) in %s", own_folder.c_str());
                if (!said.silent.empty()) {
                    std::string silent_names;
                    for (const auto& name : said.silent) silent_names += (silent_names.empty() ? "" : ", ") + name;
                    what += (what.empty() ? "" : "; ") + ui::trf("the voices of %s", silent_names.c_str());
                }
                log += "\n" + ui::trf("САВПЭ: train %u passes stops (%zu): %s; the welcome says «со всеми остановками» alone, missing: %s",
                                      timetable->number, left_out.size(), names.c_str(), what.c_str());
            }
            // What kept it from «без остановок» or «с остановками».
            if (said.with_stops_missing && said.form != simulation::SavpeStopsForm::with_stops)
                log += "\n" + ui::trf("САВПЭ: train %u is an express, but there is no file с остановками.wav (or with_stops.wav, із зупинками.wav) in %s",
                                      timetable->number, own_folder.c_str());
            if (said.form == simulation::SavpeStopsForm::all_stops && left_out.size() > made.size()) {
                std::string what;
                if (said.no_stops_missing)
                    what = ui::trf("the file без остановок.wav (or no_stops.wav, без зупинок.wav) in %s", own_folder.c_str());
                if (!made.empty() && voicing.phrases.except.empty())
                    what += (what.empty() ? "" : "; ") + ui::trf("the file кроме.wav (or except.wav, крім.wav) in %s", own_folder.c_str());
                if (!said.silent_made.empty()) {
                    std::string silent_names;
                    for (const auto& name : said.silent_made) silent_names += (silent_names.empty() ? "" : ", ") + name;
                    what += (what.empty() ? "" : "; ") + ui::trf("the voices of %s", silent_names.c_str());
                }
                if (!what.empty())
                    log += "\n" + ui::trf("САВПЭ: train %u passes more stops than it makes; «без остановок» needs: %s", timetable->number,
                                          what.c_str());
            }
        }
    }
    // The train's voices told, nothing to voice it with too (testers
    // 2026-12-21: "if nothing can voice it, say so clearly").
    if (train_number != 0 && !recorded_ && !silent()) {
        bool any = false;
        for (std::size_t i = 1; i < stops.size(); ++i) any = any || stops[i].voiced();
        if (!any)
            train_voices_ = (why_not.empty() ? std::string() : why_not + " ") +
                            ui::trf("Nothing can voice train %u: the installed САВПЭ has no recordings of it for this way, and its stops "
                                    "have no voices (neither the installed line's nor own ones). It says nothing.",
                                    train_number);
        else if (voicing.voice_found)
            train_voices_ = ui::trf("Voice of train %u: «%s», %zu stops of %zu; what it lacks is said by the main one.", train_number, voice.c_str(),
                                    static_cast<std::size_t>(std::count_if(stops.begin(), stops.end(), [](const auto& s) { return s.chosen; })),
                                    stops.size());
        else if (!why_not.empty())
            train_voices_ = why_not + " " + ui::tr("The route's voices are used instead.");
        else if (of_parts)
            train_voices_ = ui::trf("Voices of train %u: the route's (the installed САВПЭ makes this train's announcements of parts, as any "
                                    "train's).",
                                    train_number);
        else
            train_voices_ = ui::trf("Voices of train %u: the route's (the installed САВПЭ has no recordings of this train).", train_number);
    }
    // The timetable's voice is not here (another computer's folder, one
    // renamed): the main one says it all.
    if (!voice.empty() && !voicing.voice_found && !silent())
        train_voices_ = ui::trf("There is no voice «%s» for this route here: the main one is used.", voice.c_str()) +
                        (train_voices_.empty() ? "" : " " + train_voices_);
    if (!train_voices_.empty()) {
        voices_text_ += "\n" + train_voices_;
        log += "\n" + std::string(ui::tr("САВПЭ: ")) + train_voices_;
    }
    // The welcome, if it cannot be said: why (testers 2026-12-21: no
    // welcome and nothing told; Kuban's line has no stops' names alone).
    welcome_missing_.clear();
    if (phrases.welcome_whole.empty() && !stops.empty() && !silent()) {
        if (phrases.welcome.empty())
            welcome_missing_ = ui::trf("САВПЭ: no welcome: no file добро пожаловать.wav (or welcome.wav, ласкаво просимо.wav) in %s",
                                       own_folder.c_str());
        else if (stops.back().voice.empty())
            welcome_missing_ = ui::trf("САВПЭ: no welcome: the last stop %s has no voice of its name alone; the file %s in %s gives it",
                                       stops.back().name.c_str(), simulation::savpe_voice_file_name(stops.back().name).c_str(),
                                       own_folder.c_str());
        if (!welcome_missing_.empty()) log += "\n" + welcome_missing_;
    }
    device_ = simulation::SavpeDevice(std::move(stops), std::move(along), phrases);
    device_.set_left_out(std::move(left_out));
    device_.set_express(express);
    // "Двери закрываются" before the next stop: how many of the leavings
    // can (a whole recording is as it is).
    if (timetable && timetable->doors_first && !silent()) {
        device_.set_doors_first(true);
        std::size_t turned = 0, said = 0;
        for (std::size_t i = 1; i < device_.stops().size(); ++i) {
            turned += device_.doors_can_lead(i) ? 1 : 0;
            said += device_.departure_files(i).empty() ? 0 : 1;
        }
        log += "\n" + ui::trf("САВПЭ: train %u: «двери закрываются» before the next stop: %zu of %zu leavings", timetable->number, turned, said);
    }
    // Arriving, the stop's name alone (the last stop's are its own; a whole
    // recording is as it is).
    if (timetable && timetable->arrival_alone && !silent()) {
        device_.set_arrival_alone(true);
        std::size_t alone = 0, said = 0;
        for (std::size_t i = 1; i + 1 < device_.stops().size(); ++i) {
            alone += device_.arrival_of_parts(i) ? 1 : 0;
            said += device_.arrival_files(i).empty() ? 0 : 1;
        }
        log += "\n" + ui::trf("САВПЭ: train %u: arriving, the next stop is not announced: %zu of %zu arrivals", timetable->number, alone, said);
    }
    if (timetable && !timetable->terminus_ahead && !silent()) {
        device_.set_terminus_ahead(false);
        log += "\n" + ui::trf("САВПЭ: train %u: the last stop is announced at its platform and after the stop, not ahead", timetable->number);
    }
    // The last stop's phrases that are not there: it is announced without them.
    if (!silent() && !device_.stops().empty() && !device_.stops().back().voice.empty()) {
        std::string what;
        if (phrases.before_terminus.empty() && (!timetable || timetable->terminus_ahead))
            what = ui::trf("the file перед конечной.wav (or before_terminus.wav, перед кінцевою.wav) in %s", own_folder.c_str());
        if (phrases.terminus.empty())
            what += (what.empty() ? "" : "; ") + ui::trf("the file конечная.wav (or terminus.wav, кінцева.wav) in %s", own_folder.c_str());
        if (phrases.belongings.empty())
            what += (what.empty() ? "" : "; ") + ui::trf("the file вещи.wav (or belongings.wav, речі.wav) in %s", own_folder.c_str());
        if (!what.empty()) log += "\n" + ui::trf("САВПЭ: the last stop is announced without what is missing: %s", what.c_str());
    }
    device_.set_keyed(keyed_);
    device_.set_power(powered);
    // The timetable's departures: "следующая" 15 s before each (none: 15 s
    // after the stop).
    device_.set_departures(departure_);
}

std::vector<simulation::SavpeVoiceChoice> SavpeVoice::voice_choices(const core::Vfs& vfs) const {
    const auto script = !silent() && assets::exists(vfs, script_path_) ? formats::load_sound_script(vfs, script_path_) : formats::SoundScript{};
    auto out = simulation::savpe_voice_choices(all_stops_, simulation::savpe_voice_lines(script), folder_, vfs, route_folder_);
    // An informer's script is known with its timetable only: nothing told of its phrases.
    if (silent())
        for (auto& choice : out) {
            std::fill(choice.fixed.begin(), choice.fixed.end(), std::uint8_t{0});
            std::fill(choice.joined.begin(), choice.joined.end(), std::uint8_t{0});
            choice.foretells = true;
        }
    return out;
}

std::vector<int> SavpeVoice::carry_on(SavpeVoice&& before) {
    announcer_ = std::move(before.announcer_);
    said_ = std::move(before.said_);
    return device_.carry_on(before.device_);
}

std::optional<double> SavpeVoice::locate(const simulation::Train& train) {
    if (!route_ || !train.placed()) return std::nullopt;
    // Its leg, else a later one (after a reverse point).
    for (auto leg = leg_; leg < route_->legs.size(); ++leg) {
        std::size_t span = 0;
        const auto at = leading_end(leg, train, leg == leg_ ? span_hint_ : 0, &span);
        if (!at) continue;
        leg_ = leg;
        span_hint_ = span;
        return along(leg, *at);
    }
    return std::nullopt;
}

std::optional<double> SavpeVoice::locate_on(const std::size_t leg, const double head, const simulation::Train& train) {
    if (!route_ || !train.placed() || leg >= route_->legs.size()) return std::nullopt;
    const auto& spans = route_->legs[leg].spans;
    std::size_t hint = 0;
    while (hint + 1 < spans.size() && spans[hint + 1].start <= head) ++hint;
    const auto at = leading_end(leg, train, hint, nullptr);
    if (!at) return std::nullopt;
    leg_ = leg;
    span_hint_ = hint;
    return along(leg, *at);
}

void SavpeVoice::find_platforms(const simulation::TrackNetwork& network, const simulation::Train& train, const double place, const bool front_leads,
                                std::string& log) {
    const auto end = front_leads ? train.front_end() : train.rear_end();
    if (!end || !train.placed()) return;
    const auto ahead = simulation::savpe_platforms_ahead(network, {end->node(), end->offset(), front_leads ? end->forward() : !end->forward()},
                                                         simulation::SavpeDevice::platform_reach);
    for (const auto i : device_.set_platforms(ahead, place, leg_)) {
        const auto& stop = device_.stops()[i];
        if (!log.empty()) log += '\n';
        if (device_.other_platform(i))
            log += ui::trf("САВПЭ: %s: the switches lead to another track's platform, its far end %.0f m on, %.0f m long", stop.name.c_str(),
                       device_.along()[i] - place, stop.length);
        else
            log += ui::trf("САВПЭ: %s: the path's own platform again, its far end %.0f m on", stop.name.c_str(), device_.along()[i] - place);
    }
}

std::optional<double> SavpeVoice::leading_end(const std::size_t leg, const simulation::Train& train, const std::size_t hint, std::size_t* const span) {
    const auto place = [](const std::optional<simulation::TrackTraveller>& end) {
        return end ? std::optional(simulation::TrackLocation{end->node(), end->offset(), end->forward()}) : std::nullopt;
    };
    const auto& l = route_->legs[leg];
    const auto at = simulation::savpe_leading_end(l, place(train.front_end()), place(train.rear_end()), train.length(), hint, span, &front_leads_);
    // Past a reverse point: at it till the train goes back (the next leg's
    // metres are on from there).
    return at && leg + 1 < route_->legs.size() ? std::optional((std::min)(*at, l.length())) : at;
}

namespace {

// OPENRTS_SOUND_TRACE set (automated runs): each announcement's file as the
// mixer takes it, and the output's level while it plays (with
// --sound-offline the engine is mixed without a device, nothing heard).
bool savpe_sound_trace() {
    static const bool on = [] {
#ifdef _WIN32
        char* value = nullptr;
        std::size_t size = 0;
        const bool set = _dupenv_s(&value, &size, "OPENRTS_SOUND_TRACE") == 0 && value != nullptr;
        std::free(value);
        return set;
#else
        return std::getenv("OPENRTS_SOUND_TRACE") != nullptr;
#endif
    }();
    return on;
}

} // namespace

void SavpeVoice::set_power(const bool on) {
    if (on == device_.powered()) return;
    device_.set_power(on);
    if (!made_) return;
    if (!on) {
        // Off: what waits is not said (the file heard plays out).
        announcer_.clear();
        std::cout << ui::tr("САВПЭ: switched off (its «Сеть» in the cab): it says nothing") << '\n';
    } else if (keyed_) {
        std::cout << ui::tr("САВПЭ: switched on: the train entered at a stop gives the welcome and the time to its departure (none entered: the first "
                            "ПУСК the welcome), ПУСК the way to the next stop, ТЕСТ the pause off, the next stop 15 s before the departure")
                  << '\n';
    } else {
        std::cout << ui::tr("САВПЭ: switched on") << '\n';
    }
}

void SavpeVoice::set_keyed(const bool keyed) {
    keyed_ = keyed;
    device_.set_keyed(keyed);
}

void SavpeVoice::go(const core::Vfs& vfs) {
    if (!made_) return;
    const bool first = !device_.started();
    const bool welcomed = device_.welcomed(); // said when the train was chosen: this ПУСК is as any
    const auto said = device_.go();
    if (first && device_.started() && !welcomed) {
        const auto& stops = device_.stops();
        if (said.empty()) std::cout << ui::tr("САВПЭ: the first ПУСК: no welcome (the train is at its last stop)") << '\n';
        else if (!said.front().files.empty())
            std::cout << ui::trf("САВПЭ: the first ПУСК: the welcome (the train goes to %s)", stops.empty() ? "" : stops.back().name.c_str())
                      << '\n';
    }
    announce(said, vfs);
}

void SavpeVoice::announce(const std::vector<simulation::SavpeAnnouncement>& said, const core::Vfs& vfs) {
    for (const auto& a : said) {
        const auto& stop = a.stop < device_.stops().size() ? device_.stops()[a.stop].name : std::string();
        if (a.files.empty()) {
            // A name without a voice: nothing said (make told which); a welcome: why again.
            if (a.kind == simulation::SavpeAnnouncement::Kind::welcome && !welcome_missing_.empty()) std::cout << welcome_missing_ << '\n';
            continue;
        }
        said_ = a.files;
        std::vector<core::VirtualPath> files;
        std::string words;
        for (const auto& f : a.files) {
            // The VFS's paths (simulation::savpe_voice_stops).
            const auto path = core::VirtualPath::parse(f);
            if (path && assets::exists(vfs, *path)) files.push_back(*path);
            else std::cout << ui::trf("САВПЭ: no sound file %s", f.c_str()) << '\n';
            words += (words.empty() ? "" : " + ") + f.substr(f.find_last_of('/') + 1);
        }
        std::cout << ui::trf("САВПЭ (%s): %s", stop.c_str(), words.c_str()) << '\n';
        announcer_.say(files);
    }
}

void SavpeVoice::update(const std::optional<double> at, const float km, const float speed, const float dt, audio::AudioEngine* sound,
                        audio::SoundBank* bank, const core::Vfs& vfs) {
    if (!made_) return;
    // Off the route: on by the coordinate, as the old САВПЭ by its picket.
    auto place = at;
    if (!place && km >= 0.0f) place = device_.along_by_km(km);
    place_ = place;
    announce(device_.update(place, speed, dt), vfs);
    // One file after another (silent, --no-sound: told only).
    if (!sound || !bank) {
        announcer_.clear();
        return;
    }
    const auto before = announcer_.started();
    announcer_.update(*sound, *bank);
    for (const auto& problem : announcer_.take_problems()) std::cout << ui::trf("САВПЭ: %s", problem.c_str()) << '\n';
    if (!savpe_sound_trace()) return;
    // The trace: each file as the mixer took it; the output's level while
    // it played against the level before (an offline engine's, advance).
    const auto level = sound->output_level();
    const auto ended = [&] {
        std::fprintf(stderr, "[savpe-sound] %s: played to its end (%llu frames of the output), output while it played: rms %.4f, peak %.3f\n",
                     trace_file_.c_str(), static_cast<unsigned long long>(level.frames - trace_from_),
                     trace_frames_ > 0 ? trace_sum_ / static_cast<double>(trace_frames_) : 0.0, trace_peak_);
        trace_voice_ = 0;
    };
    if (announcer_.started() != before) {
        // The one before ended this frame (the next follows at once).
        if (trace_voice_ && !sound->playing(trace_voice_)) ended();
        const auto& s = announcer_.last_started();
        std::fprintf(stderr,
                     "[savpe-sound] %s: %llu frames, %u Hz, %u ch, file peak %.3f rms %.4f; voice %llu, its volume in the mixer %.3f "
                     "(own train %.2f), master %.2f; output before: rms %.4f\n",
                     s.file.str().c_str(), static_cast<unsigned long long>(s.frames), s.rate, s.channels, s.peak, s.rms,
                     static_cast<unsigned long long>(s.voice), s.mixed, sound->category_volume(audio::SoundCategory::own_train), s.master,
                     trace_quiet_frames_ > 0 ? trace_quiet_sum_ / static_cast<double>(trace_quiet_frames_) : 0.0);
        trace_sum_ = trace_peak_ = 0.0;
        trace_frames_ = 0;
        trace_voice_ = s.voice;
        trace_file_ = s.file.str();
        trace_from_ = level.frames;
    } else if (trace_voice_ && level.frames != trace_last_frames_) {
        if (sound->playing(trace_voice_)) {
            trace_sum_ += level.rms;
            trace_peak_ = (std::max)(trace_peak_, static_cast<double>(level.peak));
            ++trace_frames_;
        } else {
            ended();
        }
    }
    if (!trace_voice_ && level.frames != trace_last_frames_) {
        // The level with no announcement, the last second or so.
        trace_quiet_sum_ = trace_quiet_frames_ >= 30 ? trace_quiet_sum_ * 29.0 / 30.0 + level.rms : trace_quiet_sum_ + level.rms;
        trace_quiet_frames_ = (std::min)(trace_quiet_frames_ + 1, std::size_t{30});
    }
    trace_last_frames_ = level.frames;
}

void SavpeVoice::stop(audio::AudioEngine& sound) {
    announcer_.stop(sound);
}

} // namespace openrts::viewer
