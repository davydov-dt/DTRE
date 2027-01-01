// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/tape/analysis.hpp>

#include <openrts/core/json5.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>
#include <optional>
#include <sstream>
#include <system_error>

namespace openrts::tape {
namespace {

using simulation::TapeRecord;
using ui::tr;
using ui::trf;

[[nodiscard]] double kmh(const float metres_per_second) { return std::abs(static_cast<double>(metres_per_second)) * 3.6; }

// The path from `line` until the train stands (m), negative when it does not
// within the tape.
// The path to the train's stop, when it stops without speeding up again
// (by more than 1 km/h above the least speed yet: released and driven on,
// that path is no braking's); -1 when it does not.
[[nodiscard]] double path_to_stop(const TapeData& data, const std::size_t line) {
    const auto& r = data.records;
    float least = line < r.size() ? std::abs(r[line].velocity) : 0.0f;
    for (std::size_t j = line; j < r.size(); ++j) {
        const float speed = std::abs(r[j].velocity);
        if (speed > least + 1.0f / 3.6f) return -1.0;
        least = (std::min)(least, speed);
        if (speed < simulation::tape_standing_speed) {
            const double from = line < data.distances.size() ? data.distances[line] : 0.0;
            const double to = j < data.distances.size() ? data.distances[j] : from;
            return to - from;
        }
    }
    return -1.0;
}

// The journal's row in force at a tape line (nullptr: no journal, or before
// its first row).
[[nodiscard]] const JournalRow* row_at(const TapeData& data, const std::size_t line) {
    if (!data.journal || !data.rows_by_line || line >= data.rows_by_line->size()) return nullptr;
    const auto row = (*data.rows_by_line)[line];
    return row < data.journal->size() ? &(*data.journal)[row] : nullptr;
}

// The runs of lines where `holds` is true, `least` lines at least: each to
// `found(first, last)`.
template <typename Holds, typename Found>
void runs(const std::size_t lines, const std::size_t least, Holds holds, Found found) {
    for (std::size_t i = 0; i < lines;) {
        if (!holds(i)) {
            ++i;
            continue;
        }
        std::size_t j = i;
        while (j + 1 < lines && holds(j + 1)) ++j;
        if (j - i + 1 >= least) found(i, j);
        i = j + 1;
    }
}

[[nodiscard]] std::size_t seconds_of(const Rule& rule, const std::string_view name) {
    return static_cast<std::size_t>((std::max)(1.0, std::round(rule.param(name))));
}

[[nodiscard]] double path_between(const TapeData& data, const std::size_t first, const std::size_t last) {
    if (last >= data.distances.size() || first >= data.distances.size()) return 0.0;
    return std::abs(data.distances[last] - data.distances[first]);
}

[[nodiscard]] double top_speed(const TapeData& data, const std::size_t first, const std::size_t last) {
    double top = 0.0;
    for (std::size_t i = first; i <= last && i < data.records.size(); ++i) top = (std::max)(top, kmh(data.records[i].velocity));
    return top;
}

// --- The checks ------------------------------------------------------------
// Each: a function and a line in checks() below. A finding's text is in the
// interface's language; its value in the unit its Check::value says.

// The margin above a limit by the line's speed measure (the testers,
// 2026-12-19): the КЛУБ's, САУТ's or КПД's (openRTS's КЛУБ or БЛОК on the
// car: the brake journal's КЛУБ, the tape's field 47) device_margin_kmh,
// else the speedometer's margin_kmh. A DLL's own КЛУБ or САУТ is not known
// to the tape: the speedometer's then.
[[nodiscard]] bool device_at(const TapeData& data, const std::size_t i) {
    const auto* row = row_at(data, i);
    return (row && !row->klub.empty()) || data.records[i].klub_permitted >= 0.0f;
}
[[nodiscard]] double margin_at(const TapeData& data, const Rule& rule, const std::size_t i) {
    return device_at(data, i) ? rule.param("device_margin_kmh") : rule.param("margin_kmh");
}
[[nodiscard]] std::string margin_text(const TapeData& data, const Rule& rule, const std::size_t i) {
    return device_at(data, i) ? trf(" (margin %g km/h: the KLUB, САУТ, КПД)", rule.param("device_margin_kmh"))
                              : trf(" (margin %g km/h: the speedometer)", rule.param("margin_kmh"));
}

// Above the limit in force by more than the margin, for so many lines.
void find_overspeed(const TapeData& data, const Rule& rule, std::vector<Finding>& out) {
    const auto least = static_cast<std::size_t>((std::max)(1.0, rule.param("min_seconds")));
    const auto& r = data.records;
    // In m/s as the summary counts (simulation::summarize_tape: its 0.5 km/h
    // is 0.5f / 3.6f), so the rule with that margin finds what it counts.
    const auto margin = [&](const std::size_t k) { return static_cast<float>(margin_at(data, rule, k)) / 3.6f; };
    // 100 m/s (360 km/h) is RTS's "no limit": never above it.
    const auto above_limit = [&](const std::size_t k) { return std::abs(r[k].velocity) - r[k].speed_limit; };
    // Above the track's set speed too (the journal's): set_overspeed's, the
    // graver; this rule takes the limit in force under it (a scenario's).
    const auto over_set = [&](const std::size_t k) {
        const auto* row = row_at(data, k);
        return row && row->track_limit >= 0.0f && kmh(r[k].velocity) - static_cast<double>(row->track_limit) > margin_at(data, rule, k);
    };
    const auto above = [&](const std::size_t k) { return over_set(k) ? 0.0f : above_limit(k); };
    const auto holds = [&](const std::size_t k) { return above(k) > margin(k); };
    for (std::size_t i = 0; i < r.size();) {
        if (!holds(i)) {
            ++i;
            continue;
        }
        std::size_t j = i;
        std::size_t worst = i;
        while (j + 1 < r.size() && holds(j + 1)) {
            ++j;
            if (above(j) > above(worst)) worst = j;
        }
        if (j - i + 1 >= least) {
            Finding f;
            f.line = i;
            f.last = j;
            f.value = static_cast<double>(above(worst)) * 3.6;
            // With the journal's set speed for the track: which limit it was.
            const auto* row = row_at(data, worst);
            const double limit = kmh(r[worst].speed_limit);
            if (row && row->track_limit >= 0.0f && limit < row->track_limit - 1.0)
                f.text = trf("%.1f km/h above the limit in force of %.0f km/h, under the track's set %.0f km/h (speed %.0f km/h), for %s",
                             f.value, limit, static_cast<double>(row->track_limit), kmh(r[worst].velocity), duration_text(j - i + 1).c_str());
            else
                f.text = trf("%.1f km/h above the limit of %.0f km/h (speed %.0f km/h), for %s", f.value, limit, kmh(r[worst].velocity),
                             duration_text(j - i + 1).c_str());
            f.text += margin_text(data, rule, worst);
            out.push_back(std::move(f));
        }
        i = j + 1;
    }
}

// Above the track's set speed (the brake journal's установленная_кмч: the
// posts' for the train's category, else the route's) by more than the
// margin: the gravest of the three overspeeds.
void find_set_overspeed(const TapeData& data, const Rule& rule, std::vector<Finding>& out) {
    const auto& r = data.records;
    const auto above = [&](const std::size_t i) {
        const auto* row = row_at(data, i);
        return row && row->track_limit >= 0.0f ? kmh(r[i].velocity) - static_cast<double>(row->track_limit) : -1.0;
    };
    runs(r.size(), seconds_of(rule, "min_seconds"), [&](const std::size_t i) { return above(i) > margin_at(data, rule, i); },
         [&](const std::size_t first, const std::size_t last) {
             std::size_t worst = first;
             for (std::size_t i = first; i <= last; ++i)
                 if (above(i) > above(worst)) worst = i;
             const auto* row = row_at(data, worst);
             Finding f;
             f.line = first;
             f.last = last;
             f.value = above(worst);
             f.text = trf("%.1f km/h above the track's set speed of %.0f km/h (speed %.0f km/h), for %s", f.value,
                          static_cast<double>(row->track_limit), kmh(r[worst].velocity), duration_text(last - first + 1).c_str());
             f.text += margin_text(data, rule, worst);
             out.push_back(std::move(f));
         });
}

// A signal at stop passed on the move: the line's aspect 0 (STOP: the
// distance to it falls as the train comes; with no signal it is kept, as
// RTS keeps it) or 8 (lenta.xls's К), the signal reached within the reach,
// then gone (the distance jumps to the next one, or stays while the train
// moves on: none ahead). With the journal, its row tells STOP from none.
// STOP_AND_PROCEED (1, КЖ: an automatic block's red, passed after a stop
// at 20 km/h at most by the rules) only when the rule asks: RTS's routes
// show it on signals passed at full speed (a tester's ЭП2Д tape, 2026-11-28).
void find_stop_signal(const TapeData& data, const Rule& rule, std::vector<Finding>& out) {
    const double reach = rule.param("reach_m");
    const double least = rule.param("min_speed_kmh");
    const bool proceed = rule.param("stop_and_proceed") >= 0.5;
    const auto& r = data.records;
    for (std::size_t i = 2; i < r.size(); ++i) {
        const auto& before = r[i - 2];
        const auto& at = r[i - 1];
        const auto& now = r[i];
        if (at.signal != 0 && at.signal != 8 && !(proceed && at.signal == 1)) continue;
        if (before.signal != at.signal) continue;
        if (at.signal_distance > reach) continue;
        if (before.signal_distance - at.signal_distance < 0.05f) continue; // not coming to a signal
        const double speed = (std::max)(kmh(at.velocity), kmh(now.velocity));
        if (speed < least || std::abs(now.velocity) < simulation::tape_standing_speed) continue;
        const bool next_one = now.signal_distance > at.signal_distance + std::abs(now.velocity) + 5.0f;
        const bool none_ahead = now.signal == at.signal && std::abs(now.signal_distance - at.signal_distance) < 0.01f;
        if (!next_one && !none_ahead) continue;
        if (const auto* row = row_at(data, i - 1)) {
            const auto& aspect = row->signal;
            if (at.signal == 0 && aspect != "STOP") continue; // the journal: no signal there, or another aspect
            if (at.signal == 1 && aspect != "STOP_AND_PROCEED") continue;
        }
        Finding f;
        f.line = i - 1;
        f.last = i;
        f.value = speed;
        f.text = at.signal == 1 ? trf("a signal at stop and proceed (RY) passed at %.0f km/h", speed)
                                : trf("a signal at stop (R) passed at %.0f km/h", speed);
        out.push_back(std::move(f));
    }
}

// The cab's locomotive signal at a line: the brake journal's огонь_АЛСН
// (Cabin::Signal.Aspect[0]: 0 К, 1 КЖ, 2 Б, 3 .. 5 Ж, 6 .. 7 З), lit with
// the ЭПК key on (АЛСН_вкл); -1 out or not known (no journal, an older one,
// a train without a DLL's cab).
[[nodiscard]] int cab_aspect_at(const TapeData& data, const std::size_t i) {
    const auto* row = row_at(data, i);
    if (!row || row->epk_key <= 0 || row->cab_signal < 0 || row->cab_signal >= 8) return -1;
    return row->cab_signal;
}

// Under a signal at stop (под красный, the testers 2026-12-19): within so
// many metres of a signal at stop the train comes to, above so much. The
// line's aspect 0 (STOP; with the journal, its row's STOP: else no signal)
// or 8 (lenta.xls's К), and STOP_AND_PROCEED (1, an automatic block's red;
// the cab's КЖ or К when its signal is known) when the rule asks (by
// default: every signal); the distance to it falling (with no signal ahead
// RTS keeps it).
void find_red_approach(const TapeData& data, const Rule& rule, std::vector<Finding>& out) {
    const double reach = rule.param("reach_m"), most = rule.param("max_kmh");
    const bool proceed = rule.param("stop_and_proceed") >= 0.5;
    const auto& r = data.records;
    const auto holds = [&](const std::size_t i) {
        if (i == 0) return false;
        const auto& at = r[i];
        const auto& before = r[i - 1];
        if (at.signal != 0 && at.signal != 8 && !(proceed && at.signal == 1)) return false;
        if (at.signal_distance < 0.0f || at.signal_distance > reach || kmh(at.velocity) <= most) return false;
        if (before.signal != at.signal || before.signal_distance - at.signal_distance < 0.05f) return false; // not coming to it
        if (const auto* row = row_at(data, i)) {
            if (at.signal == 0 && row->signal != "STOP") return false;
            if (at.signal == 1 && row->signal != "STOP_AND_PROCEED") return false;
        }
        // An automatic block's red comes to the cab as КЖ: with the cab's
        // signal known and Б, Ж or З on it, the route's signal is not one
        // (RTS's routes show STOP_AND_PROCEED on signals run past at full
        // speed, a train running reversed among them).
        if (at.signal == 1 && cab_aspect_at(data, i) > 1) return false;
        return true;
    };
    runs(r.size(), seconds_of(rule, "min_seconds"), holds, [&](const std::size_t first, const std::size_t last) {
        Finding f;
        f.line = first;
        f.last = last;
        f.value = top_speed(data, first, last);
        f.text = trf("up to %.0f km/h within %.0f m of a signal at stop (%s; the norm at most %.0f km/h within %.0f m)", f.value,
                     static_cast<double>(r[first].signal_distance), aspect_name(r[first].signal), most, reach);
        out.push_back(std::move(f));
    });
}

// Emergency braking: by the brake journal's events (the valve's VI, the
// ЭПК, a DLL's vent; a front of emergency started by a car), episodes a
// few seconds apart taken as one; without a journal by the brake pipe: a
// fall of so much within so many seconds to below so much.
// Started standing (a train often starts so, its brakes vented until the
// cab is set up) it is left out unless min_speed_kmh is 0.
void find_emergency(const TapeData& data, const Rule& rule, std::vector<Finding>& out) {
    const auto& r = data.records;
    if (r.empty()) return;
    const double least = rule.param("min_speed_kmh");
    const bool valve_fact = rule.param("valve_fact") >= 0.5;
    const auto counted = [&](const std::size_t line) { return least <= 0.0 || kmh(r[line].velocity) >= least; };
    const auto by_valve_only = [](const std::string& cause) {
        bool valve = false;
        for (std::size_t from = 0; from < cause.size();) {
            auto at = cause.find(", ", from);
            if (at == std::string::npos) at = cause.size();
            const auto part = cause.substr(from, at - from);
            if (part == journal_cause_valve) valve = true;
            else if (part != journal_cause_fast_fall) return false;
            from = at + 2;
        }
        return valve;
    };
    const auto finish = [&](Finding& f, const std::size_t line, const std::string& why, const std::string& cause = {}) {
        f.line = line;
        f.value = kmh(r[line].velocity);
        const double stop = f.value > 0.5 ? path_to_stop(data, line) : -1.0;
        f.text = f.value > 0.5 ? trf("emergency braking at %.0f km/h", f.value) : std::string(tr("emergency braking while standing"));
        // What asked it, as the journal's причина_экстренного says (the
        // engine's: the driver's valve, the ЭПК, the КОН; a car's front).
        if (!cause.empty()) f.text += trf(", cause: %s", cause.c_str());
        // The testers (2026-12-19): by the ЭПК or the КОН a violation; by the
        // driver's valve alone (the cars' accelerators going after it) not
        // one: a fact. The cause not known (no journal's column): a violation.
        f.fact = valve_fact && by_valve_only(cause);
        if (!why.empty()) f.text += ": " + why;
        if (stop >= 0.0) f.text += trf(", stopped in %.0f m", stop);
        f.last = line;
        if (stop >= 0.0) {
            for (std::size_t j = line; j < r.size(); ++j) {
                f.last = j;
                if (std::abs(r[j].velocity) < simulation::tape_standing_speed) break;
            }
        }
    };
    if (data.events && data.journal && !data.journal->empty()) {
        const auto apart = static_cast<std::size_t>((std::max)(1.0, rule.param("episode_s")));
        std::vector<const JournalEvent*> list;
        for (const auto& e : *data.events)
            if (is_emergency(e.kind)) list.push_back(&e);
        // One braking: its events within episode_s of each other (begun
        // standing, still left out); its causes all its rows give.
        for (std::size_t k = 0; k < list.size();) {
            std::size_t m = k;
            while (m + 1 < list.size() && list[m + 1]->line <= list[m]->line + apart) ++m;
            if (counted(list[k]->line)) {
                std::string cause;
                for (std::size_t n = k; n <= m; ++n) {
                    const auto& all = list[n]->cause;
                    for (std::size_t from = 0; from < all.size();) {
                        auto at = all.find(", ", from);
                        if (at == std::string::npos) at = all.size();
                        const auto part = all.substr(from, at - from);
                        if (!part.empty() && (", " + cause + ", ").find(", " + part + ", ") == std::string::npos)
                            cause += (cause.empty() ? "" : ", ") + part;
                        from = at + 2;
                    }
                }
                Finding f;
                finish(f, list[k]->line, list[k]->text, cause);
                out.push_back(std::move(f));
            }
            k = m + 1;
        }
        return;
    }
    const double drop = rule.param("drop_atm");
    const auto window = static_cast<std::size_t>((std::max)(1.0, rule.param("window_s")));
    const double below = rule.param("below_atm");
    bool in_emergency = false;
    for (std::size_t i = 1; i < r.size(); ++i) {
        if (in_emergency) {
            if (r[i].train_pipe > below + 0.5) in_emergency = false;
            continue;
        }
        if (r[i].train_pipe > below) continue;
        const std::size_t from = i > window ? i - window : 0;
        std::size_t top = from;
        for (std::size_t k = from; k < i; ++k)
            if (r[k].train_pipe > r[top].train_pipe) top = k;
        if (r[top].train_pipe - r[i].train_pipe < drop) continue;
        in_emergency = true;
        // From where the pipe began to fall.
        std::size_t start = top;
        while (start + 1 < i && r[start + 1].train_pipe >= r[start].train_pipe - 0.02f) ++start;
        if (!counted(start)) continue;
        Finding f;
        finish(f, start, trf("the brake pipe fell from %.1f to %.1f kgf/cm2 in %zu s", static_cast<double>(r[top].train_pipe),
                             static_cast<double>(r[i].train_pipe), i - top));
        out.push_back(std::move(f));
    }
}

// Standings of so many seconds and more after the train moved.
void find_stop(const TapeData& data, const Rule& rule, std::vector<Finding>& out) {
    const auto least = static_cast<std::size_t>((std::max)(1.0, rule.param("min_seconds")));
    const auto& r = data.records;
    bool moved = false;
    std::size_t standing = 0;
    for (std::size_t i = 0; i <= r.size(); ++i) {
        const bool stands = i < r.size() && std::abs(r[i].velocity) < simulation::tape_standing_speed;
        if (stands) {
            ++standing;
            continue;
        }
        if (moved && standing >= least) {
            Finding f;
            f.line = i - standing;
            f.last = i - 1;
            f.value = static_cast<double>(standing);
            f.text = trf("standing %s", duration_text(standing).c_str());
            if (i == r.size()) f.text += tr(" (to the tape's end)");
            out.push_back(std::move(f));
        }
        standing = 0;
        if (i < r.size()) moved = true;
    }
}

// Moving with the ЭПК key off (the journal's АЛСН_вкл 0: Engine::ALSNOn,
// the key of the ЭПК) for so many seconds and more.
void find_epk_off(const TapeData& data, const Rule& rule, std::vector<Finding>& out) {
    const double least = rule.param("min_speed_kmh");
    const auto& r = data.records;
    runs(r.size(), seconds_of(rule, "min_seconds"),
         [&](const std::size_t i) {
             const auto* row = row_at(data, i);
             return row && row->epk_key == 0 && kmh(r[i].velocity) >= least;
         },
         [&](const std::size_t first, const std::size_t last) {
             Finding f;
             f.line = first;
             f.last = last;
             f.value = static_cast<double>(last - first + 1);
             f.text = trf("moving with the ЭПК key off for %s, %.0f m, up to %.0f km/h", duration_text(last - first + 1).c_str(),
                          path_between(data, first, last), top_speed(data, first, last));
             out.push_back(std::move(f));
         });
}

// Above the КЛУБ's permitted speed (the tape's field 47, its curve to a
// signal or a limit, САУТ's) by more than the margin, where the speed is not
// above the limit in force nor the set speed (the overspeed rules'): a
// lighter one (the testers: the curve can be wrong with a track entered
// wrong). Without the electronic map (the journal's ЭК 0) none.
void find_klub_curve(const TapeData& data, const Rule& rule, std::vector<Finding>& out) {
    const double margin = rule.param("margin_kmh");
    const auto& r = data.records;
    const auto above = [&](const std::size_t i) { return kmh(r[i].velocity) - static_cast<double>(r[i].klub_permitted); };
    runs(r.size(), seconds_of(rule, "min_seconds"),
         [&](const std::size_t i) {
             const auto* row = row_at(data, i);
             if (row && row->map == 0) return false;
             // Above them by more than the overspeed rules' margin with the КЛУБ
             // (1 km/h): theirs.
             if (row && row->track_limit >= 0.0f && kmh(r[i].velocity) > static_cast<double>(row->track_limit) + 1.0) return false;
             return r[i].klub_permitted >= 0.0f && above(i) > margin && !(std::abs(r[i].velocity) - r[i].speed_limit > 1.0f / 3.6f);
         },
         [&](const std::size_t first, const std::size_t last) {
             std::size_t worst = first;
             for (std::size_t i = first; i <= last; ++i)
                 if (above(i) > above(worst)) worst = i;
             Finding f;
             f.line = first;
             f.last = last;
             f.value = above(worst);
             f.text = trf("%.1f km/h above the KLUB's permitted %.0f km/h (speed %.0f km/h), for %s", f.value,
                          static_cast<double>(r[worst].klub_permitted), kmh(r[worst].velocity), duration_text(last - first + 1).c_str());
             if (!r[worst].klub_why.empty()) f.text += ": " + r[worst].klub_why;
             out.push_back(std::move(f));
         });
}

// Moving in the train mode with the КЛУБ (or the БЛОК) without its
// electronic map (no track entered, or one the map does not know).
void find_no_map(const TapeData& data, const Rule& rule, std::vector<Finding>& out) {
    const double least = rule.param("min_speed_kmh");
    const auto& r = data.records;
    runs(r.size(), seconds_of(rule, "min_seconds"),
         [&](const std::size_t i) {
             const auto* row = row_at(data, i);
             return row && !row->klub.empty() && row->map == 0 && row->klub_mode != "маневровый" && kmh(r[i].velocity) >= least;
         },
         [&](const std::size_t first, const std::size_t last) {
             const auto* row = row_at(data, first);
             Finding f;
             f.line = first;
             f.last = last;
             f.value = static_cast<double>(last - first + 1);
             f.text = trf("moving without the electronic map (%s) for %s, %.0f m", row ? row->klub.c_str() : "",
                          duration_text(last - first + 1).c_str(), path_between(data, first, last));
             out.push_back(std::move(f));
         });
}

// The КЛУБ's command К799 entered (the brake journal's К799), standing or
// moving: forbidden in RTS (the testers, 2026-12-19: only for an automatic
// block out of order, which RTS has not; not to get Б either). Each time it
// is in force: how long, the way gone, the speed.
void find_k799(const TapeData& data, const Rule&, std::vector<Finding>& out) {
    runs(data.records.size(), 1,
         [&](const std::size_t i) {
             const auto* row = row_at(data, i);
             return row && row->k799 == 1;
         },
         [&](const std::size_t first, const std::size_t last) {
             Finding f;
             f.line = first;
             f.last = last;
             f.value = top_speed(data, first, last);
             f.text = trf("command К799 entered (forbidden in RTS): in force for %s, %.0f m, up to %.0f km/h", duration_text(last - first + 1).c_str(),
                          path_between(data, first, last), f.value);
             out.push_back(std::move(f));
         });
}

// Above so much under КЖ on the cab's signal (the testers, 2026-12-19: a
// signal at stop ahead shows on it as КЖ).
void find_cab_kzh(const TapeData& data, const Rule& rule, std::vector<Finding>& out) {
    const double most = rule.param("max_kmh");
    const auto& r = data.records;
    runs(r.size(), seconds_of(rule, "min_seconds"),
         [&](const std::size_t i) { return cab_aspect_at(data, i) == 1 && kmh(r[i].velocity) > most; },
         [&](const std::size_t first, const std::size_t last) {
             Finding f;
             f.line = first;
             f.last = last;
             f.value = top_speed(data, first, last);
             f.text = trf("up to %.0f km/h under КЖ on the cab signal (the norm at most %.0f km/h), for %s, %.0f m", f.value, most,
                          duration_text(last - first + 1).c_str(), path_between(data, first, last));
             out.push_back(std::move(f));
         });
}

// К on the cab's signal while moving: a signal at stop passed (the testers,
// 2026-12-19). By the rules (a fact): the train stopped before it (since the
// cab last showed a code, Б .. З), with the КЛУБ the ВК pressed (the brake
// journal's ВК, openRTS's КЛУБ), and at most so much under К until the codes
// come; else the gravest violation. К lit on a standing (the frequency
// changed, the ЭК off) is no passing; the ВК with the РБ (the journal's ВК
// 2: Б, shunting) is Б, not К. Without the ВК known (an older journal, a
// DLL's own КЛУБ) the stop and the speed only, the finding says so.
void find_cab_red(const TapeData& data, const Rule& rule, std::vector<Finding>& out) {
    const double least = rule.param("min_speed_kmh"), most = rule.param("max_kmh");
    const auto moving_least = seconds_of(rule, "min_seconds");
    const auto& r = data.records;
    const auto aspect = [&](const std::size_t i) {
        const int a = cab_aspect_at(data, i);
        const auto* row = row_at(data, i);
        return a == 0 && row && row->vk == 2 ? 2 : a;
    };
    std::size_t coded = SIZE_MAX; // the last line with a code on the cab
    for (std::size_t i = 0; i < r.size();) {
        const int a = aspect(i);
        if (a != 0) {
            if (a >= 2) coded = i;
            ++i;
            continue;
        }
        std::size_t j = i;
        while (j + 1 < r.size() && aspect(j + 1) == 0) ++j;
        std::size_t first = SIZE_MAX, last = 0, moving = 0;
        for (std::size_t k = i; k <= j; ++k) {
            if (kmh(r[k].velocity) < least) continue;
            if (first == SIZE_MAX) first = k;
            last = k;
            ++moving;
        }
        if (first != SIZE_MAX && moving >= moving_least) {
            const std::size_t from = coded == SIZE_MAX ? 0 : coded + 1;
            std::size_t stop = SIZE_MAX;
            for (std::size_t k = first; k-- > from;)
                if (std::abs(r[k].velocity) < simulation::tape_standing_speed) {
                    stop = k;
                    break;
                }
            // The ВК: with openRTS's КЛУБ and the journal's column.
            bool known = false, pressed = false;
            for (std::size_t k = stop == SIZE_MAX ? from : stop; k <= last; ++k) {
                const auto* row = row_at(data, k);
                if (!row || row->vk < 0 || row->klub.empty()) continue;
                known = true;
                pressed = pressed || row->vk >= 1;
            }
            double top = 0.0;
            for (std::size_t k = first; k <= last; ++k)
                if (kmh(r[k].velocity) >= least) top = (std::max)(top, kmh(r[k].velocity));
            std::string wrong;
            const auto add = [&](const std::string& what) { wrong += (wrong.empty() ? "" : ", ") + what; };
            if (stop == SIZE_MAX) add(tr("without a stop before it"));
            if (known && !pressed) add(tr("without the KLUB's ВК"));
            if (top > most + 1e-6) add(trf("up to %.0f km/h under К (the norm at most %.0f)", top, most));
            Finding f;
            f.line = first;
            f.last = last;
            f.value = top;
            f.fact = wrong.empty();
            f.text = wrong.empty() ? trf("a signal at stop passed by the rules: after a stop%s, at most %.0f km/h under К, %.0f m", known ? tr(", with the ВК") : "",
                                         top, path_between(data, first, last))
                                   : trf("К on the cab signal while moving: a signal at stop passed against the rules (%s); %.0f m, for %s", wrong.c_str(),
                                         path_between(data, first, last), duration_text(last - first + 1).c_str());
            if (!known) f.text += tr(" (the ВК not in the journal: the stop and the speed only)");
            out.push_back(std::move(f));
        }
        i = j + 1;
    }
}

// Wheel slip under traction (боксование: the journal's axles slipping) or a
// slide under the brakes (юз: its bogies sliding), so many seconds and more.
void find_wheels(const TapeData& data, const Rule& rule, std::vector<Finding>& out, const bool slide) {
    const double least = (std::max)(1.0, rule.param(slide ? "min_bogies" : "min_axles"));
    const auto& r = data.records;
    const auto count = [&](const std::size_t i) {
        const auto* row = row_at(data, i);
        return row ? (slide ? row->sliding : row->slipping) : -1;
    };
    runs(r.size(), seconds_of(rule, "min_seconds"), [&](const std::size_t i) { return count(i) >= least; },
         [&](const std::size_t first, const std::size_t last) {
             int most = 0;
             for (std::size_t i = first; i <= last; ++i) most = (std::max)(most, count(i));
             Finding f;
             f.line = first;
             f.last = last;
             f.value = static_cast<double>(last - first + 1);
             f.text = slide ? trf("wheel slide (юз) for %s, up to %d bogies, at %.0f km/h", duration_text(last - first + 1).c_str(), most,
                                  kmh(r[first].velocity))
                            : trf("wheel slip (боксование) for %s, up to %d axles, at %.0f km/h", duration_text(last - first + 1).c_str(), most,
                                  kmh(r[first].velocity));
             out.push_back(std::move(f));
         });
}
void find_wheel_slip(const TapeData& data, const Rule& rule, std::vector<Finding>& out) { find_wheels(data, rule, out, false); }
void find_wheel_slide(const TapeData& data, const Rule& rule, std::vector<Finding>& out) { find_wheels(data, rule, out, true); }

// --- By the kind of train ---------------------------------------------------
// The norms differ for freight, passenger and suburban trains (the testers,
// 2026-12-18): those they gave built in per kind (default_rules), the rest
// given per kind by the rules file (freight: { ... }). A threshold with no
// number for the tape's kind keeps its check silent.

constexpr double none = std::numeric_limits<double>::quiet_NaN();

[[nodiscard]] bool standing_at(const TapeRecord& r) { return std::abs(r.velocity) < simulation::tape_standing_speed; }

// The brake pipe's charged level before line `i`: its most over the last
// `back` lines.
[[nodiscard]] float charged_before(const std::vector<TapeRecord>& r, const std::size_t i, const std::size_t back = 20) {
    float most = 0.0f;
    for (std::size_t k = i > back ? i - back : 0; k < i && k < r.size(); ++k) most = (std::max)(most, r[k].train_pipe);
    return most;
}

// "0.50–0.70", "0.50" (both the same), "≥ 0.50", "≤ 0.70" ("" neither).
[[nodiscard]] std::string range_text(const double least, const double most, const int digits = 2) {
    char text[48] = {};
    if (!std::isnan(least) && !std::isnan(most) && least == most) std::snprintf(text, sizeof text, "%.*f", digits, least);
    else if (!std::isnan(least) && !std::isnan(most)) std::snprintf(text, sizeof text, "%.*f\xE2\x80\x93%.*f", digits, least, digits, most);
    else if (!std::isnan(least)) std::snprintf(text, sizeof text, "\xE2\x89\xA5 %.*f", digits, least);
    else if (!std::isnan(most)) std::snprintf(text, sizeof text, "\xE2\x89\xA4 %.*f", digits, most);
    return text;
}

[[nodiscard]] bool outside(const double value, const double least, const double most) {
    return (!std::isnan(least) && value < least - 1e-6) || (!std::isnan(most) && value > most + 1e-6);
}

// --- Brakings -----------------------------------------------------------------
// A braking by the driver's valve and its release, as the lines and the
// journal's valve tell: what the brake release, the standing's brake test
// and the checks of the brakes in the way read. Only read: the valves'
// logic is the model's.
struct Braking {
    std::size_t start{};            // the pipe began to fall (electro-pneumatic: the valve to VЭ)
    std::size_t release = SIZE_MAX; // the valve to I or II (none known: the pipe, or the cylinders, going back); SIZE_MAX none
    std::size_t end = SIZE_MAX;     // the cylinders down; SIZE_MAX not
    std::size_t last{};             // its last line measured (the cylinders down, braked again, the tape's end)
    std::size_t next{};             // where to look for the next one
    bool braked_again = false;      // braked again before the cylinders were down
    bool ep = false;                // electro-pneumatic: the pipe not let down
    bool emergency = false;         // the pipe under 1.0 before the release
    bool stood = false;             // the train stood before the release
    // The journal's valve in V or VI on it (from the row in force at its
    // start to the release), or no valve known: by the pipe. False: the pipe
    // crept down under VЭ, III, IV (an electro-pneumatic braking's).
    bool valve_v = true;
    std::string by;                 // the release's position, "I" or "II"; "" not known
    double in_first = 0.0;          // s in I
    float charged_er{}, charged_pipe{}; // just before it (the ER 0: not on the tape)
    float least_er{}, least_pipe{};     // their least until the release
    float cylinder_most{};              // the cylinders' most until the release
    double overcharge = -1.0;           // the ER's most after the release above charged_er; -1 not known
    double speed{}, least_speed{};      // km/h at its start; the least to its last line
};

constexpr float released_default = 0.1f; // the cylinders down under, atm (openRTS's measure: brake_release's default)

[[nodiscard]] bool valve_known(const std::string& valve) { return !valve.empty() && valve != "-"; }
[[nodiscard]] bool valve_releasing(const std::string& valve) { return valve == "I" || valve == "II"; }
[[nodiscard]] bool valve_braking(const std::string& valve) { return valve == "V" || valve == "VЭ" || valve == "VI"; }

// The release of braking `b`, looked for from line `from`: the valve to I
// or II (the journal); without its valve, the pipe rising by 0.1 above its
// least (electro-pneumatic: the cylinders falling by 0.1 below their most).
// Then its end: the cylinders down; first the valve to V, VЭ or VI (or, no
// valve known, the pipe let down again; the pipe at the engine falls back by
// itself after the charging rush), braked again. The ER's most: in I and
// just after the move to II (10 s), and while the cylinders come down.
void measure_release(const TapeData& data, Braking& b, const std::size_t from, const float released) {
    const auto& r = data.records;
    const auto* rows = data.journal;
    bool valves = false;
    if (rows)
        for (std::size_t j = 0; j < rows->size(); ++j) {
            const auto& row = (*rows)[j];
            const auto at = journal_line(row.since_start, r.size());
            if (at < from) continue;
            valves = valves || valve_known(row.valve);
            if (!valve_releasing(row.valve)) continue;
            // The handle passing II on its way to I (under a second): by I.
            for (std::size_t k = j + 1; row.valve == "II" && k < rows->size() && (*rows)[k].since_start - row.since_start <= 1.0; ++k) {
                if ((*rows)[k].valve == "II") continue;
                if ((*rows)[k].valve == "I") j = k;
                break;
            }
            const auto& by = (*rows)[j];
            b.release = journal_line(by.since_start, r.size());
            b.by = by.valve;
            if (b.by == "I") {
                std::size_t next = j + 1;
                while (next < rows->size() && (*rows)[next].valve == "I") ++next;
                const double until = next < rows->size() ? (*rows)[next].since_start : rows->back().since_start;
                b.in_first = (std::max)(0.0, until - by.since_start);
            }
            break;
        }
    if (b.release == SIZE_MAX && !valves && from < r.size()) {
        float low = r[from].train_pipe, most = r[from].cylinder;
        for (std::size_t k = from; k < r.size(); ++k) {
            low = (std::min)(low, r[k].train_pipe);
            most = (std::max)(most, r[k].cylinder);
            if (b.ep ? r[k].cylinder <= most - 0.1f : r[k].train_pipe >= low + 0.1f) {
                b.release = k;
                break;
            }
        }
    }
    const std::size_t until = b.release == SIZE_MAX ? r.size() - 1 : b.release;
    b.least_er = b.charged_er;
    b.least_pipe = b.charged_pipe;
    for (std::size_t k = b.start; k <= until && k < r.size(); ++k) {
        b.least_er = (std::min)(b.least_er, r[k].equalising);
        b.least_pipe = (std::min)(b.least_pipe, r[k].train_pipe);
        b.cylinder_most = (std::max)(b.cylinder_most, r[k].cylinder);
        b.stood = b.stood || standing_at(r[k]);
        b.emergency = b.emergency || r[k].train_pipe < 1.0f;
    }
    b.speed = kmh(r[b.start].velocity);
    const auto speeds = [&] {
        b.least_speed = b.speed;
        for (std::size_t k = b.start; k <= b.last && k < r.size(); ++k) b.least_speed = (std::min)(b.least_speed, kmh(r[k].velocity));
    };
    if (b.release == SIZE_MAX) {
        b.last = b.next = r.size() - 1;
        speeds();
        return;
    }
    std::size_t k = b.release;
    float top = r[b.release].train_pipe;
    for (; k < r.size(); ++k) {
        top = (std::max)(top, r[k].train_pipe);
        if (r[k].cylinder <= released) {
            b.end = k;
            break;
        }
        const auto* now = row_at(data, k);
        if (now && valve_known(now->valve) ? (k > b.release && valve_braking(now->valve)) : (k > b.release + 1 && r[k].train_pipe < top - 0.15f)) {
            b.braked_again = true;
            break;
        }
    }
    const std::size_t after = b.release + static_cast<std::size_t>(std::ceil(b.in_first)) + 10;
    const std::size_t to = (std::min)(r.size() - 1, (std::max)(b.end == SIZE_MAX ? k : b.end, after));
    float peak = 0.0f;
    for (std::size_t m = b.release; m <= to && !b.braked_again; ++m) peak = (std::max)(peak, r[m].equalising);
    if (b.braked_again)
        for (std::size_t m = b.release; m < k; ++m) peak = (std::max)(peak, r[m].equalising);
    b.overcharge = b.charged_er > 0.0f && peak > 0.0f ? (std::max)(0.0, static_cast<double>(peak - b.charged_er)) : -1.0;
    b.last = b.end != SIZE_MAX ? b.end : (k < r.size() ? k : r.size() - 1);
    b.next = b.braked_again ? k : (b.end != SIZE_MAX ? b.end : k) + 1;
    speeds();
}

// The brakings by the pipe: let down by 0.15 below its charged level (its
// most over 20 lines, 3.0 at least). Not one: the pipe let down with the
// valve in I or II (the train charged, an overcharge going away), or with
// no valve known and the cylinders empty. The last braked to the tape's end.
[[nodiscard]] std::vector<Braking> pipe_brakings(const TapeData& data, const float released) {
    std::vector<Braking> out;
    const auto& r = data.records;
    for (std::size_t i = 1; i < r.size();) {
        const float charged = charged_before(r, i);
        if (r[i].train_pipe > charged - 0.15f || charged < 3.0f) {
            ++i;
            continue;
        }
        const auto* in_force = row_at(data, i);
        if ((in_force && valve_releasing(in_force->valve)) || ((!in_force || !valve_known(in_force->valve)) && r[i].cylinder <= released)) {
            ++i;
            continue;
        }
        Braking b;
        b.start = i;
        while (b.start > 0 && r[b.start - 1].train_pipe < charged - 0.02f) --b.start;
        for (std::size_t k = b.start > 3 ? b.start - 3 : 0; k < b.start; ++k) b.charged_er = (std::max)(b.charged_er, r[k].equalising);
        b.charged_pipe = charged;
        measure_release(data, b, i, released);
        if (data.journal) {
            bool known = false, v = false;
            const auto check_row = [&](const JournalRow& row) {
                if (!valve_known(row.valve)) return;
                known = true;
                v = v || row.valve == "V" || row.valve == "VI";
            };
            if (const auto* first = row_at(data, b.start)) check_row(*first);
            const std::size_t until = b.release == SIZE_MAX ? r.size() - 1 : b.release;
            for (const auto& row : *data.journal) {
                const auto at = journal_line(row.since_start, r.size());
                if (at > b.start && at <= until) check_row(row);
            }
            b.valve_v = !known || v;
        }
        out.push_back(b);
        if (b.release == SIZE_MAX) break; // braked to the tape's end
        i = (std::max)(b.next, i + 1);
    }
    return out;
}

// The electro-pneumatic brakings: the valve to VЭ (the journal's) with the
// cylinders filling by 0.3 and the pipe not let down; no valve known in the
// journal, the ЭПТ engaged (the tape's field 41) and the cylinders filling
// by 0.3 with neither the pipe let down nor the independent brake on.
[[nodiscard]] std::vector<Braking> ep_brakings(const TapeData& data, const float released) {
    std::vector<Braking> out;
    const auto& r = data.records;
    if (r.size() < 2) return out;
    const auto* rows = data.journal;
    bool valves = false;
    if (rows)
        for (const auto& row : *rows) valves = valves || valve_known(row.valve);
    std::size_t past = 0;
    const auto take = [&](const std::size_t start, const std::size_t from) {
        Braking b;
        b.ep = true;
        b.start = start;
        b.charged_pipe = charged_before(r, (std::max)(start, std::size_t{1}));
        for (std::size_t k = start > 3 ? start - 3 : 0; k < start; ++k) b.charged_er = (std::max)(b.charged_er, r[k].equalising);
        measure_release(data, b, from, released);
        past = b.next;
        if (b.charged_pipe < 3.0f || b.least_pipe < b.charged_pipe - 0.15f || b.cylinder_most < 0.3f) return; // the pipe's, or none
        out.push_back(b);
    };
    if (valves) {
        for (std::size_t j = 0; j < rows->size(); ++j) {
            if ((*rows)[j].valve != "VЭ" || (j > 0 && (*rows)[j - 1].valve == "VЭ")) continue;
            const auto at = journal_line((*rows)[j].since_start, r.size());
            if (at < past) continue;
            take(at, at);
        }
        return out;
    }
    for (std::size_t i = 1; i < r.size(); ++i) {
        if (i < past || !r[i].ep || r[i].cylinder < 0.3f || r[i - 1].cylinder >= 0.3f || r[i].independent > 0.1f) continue;
        if (r[i].train_pipe < charged_before(r, i) - 0.15f) continue;
        std::size_t start = i;
        while (start > 0 && r[start - 1].cylinder > released && r[start - 1].cylinder < r[start].cylinder) --start;
        take(start, i);
    }
    return out;
}

// Standing without a brake test (the testers, 2026-12-19): from the last
// brake release begun on the standing (a braking and its release there is
// the test, опробование; none: from the stop, or the tape's start) to the
// departure, longer than so much (passenger 20 min, freight 30).
void find_standing_unbraked(const TapeData& data, const Rule& rule, std::vector<Finding>& out) {
    const double longest = rule.param("max_seconds");
    if (std::isnan(longest)) return;
    const auto& r = data.records;
    std::vector<std::size_t> releases;
    const auto by_pipe = pipe_brakings(data, released_default);
    const auto by_ep = ep_brakings(data, released_default);
    for (const auto* list : {&by_pipe, &by_ep})
        for (const auto& b : *list)
            if (b.release != SIZE_MAX) releases.push_back(b.release);
    std::sort(releases.begin(), releases.end());
    for (std::size_t i = 0; i < r.size();) {
        if (!standing_at(r[i])) {
            ++i;
            continue;
        }
        std::size_t j = i;
        while (j + 1 < r.size() && standing_at(r[j + 1])) ++j;
        if (j + 1 >= r.size()) break; // to the tape's end: no departure
        std::size_t from = i;
        bool released = false;
        for (const auto k : releases)
            if (k >= i && k <= j) from = k, released = true;
        const auto length = j + 1 - from;
        if (static_cast<double>(length) > longest) {
            Finding f;
            f.line = from;
            f.last = j + 1;
            f.value = static_cast<double>(length);
            const auto norm = duration_text(static_cast<std::size_t>(longest));
            f.text = released ? trf("departure %s after the last brake release on the standing, no brake test since (the norm at most %s)",
                                    duration_text(length).c_str(), norm.c_str())
                              : trf("departure after standing %s without a brake test (the norm at most %s)", duration_text(length).c_str(),
                                    norm.c_str());
            out.push_back(std::move(f));
        }
        i = j + 1;
    }
}

// Moving longer than so much without a brake application: the brake pipe
// let down by so much below its charged level (a standing ends the run too).
void find_moving_unbraked(const TapeData& data, const Rule& rule, std::vector<Finding>& out) {
    const double longest = rule.param("max_seconds"), drop = rule.param("drop_atm");
    if (std::isnan(longest) || std::isnan(drop)) return;
    const auto& r = data.records;
    std::size_t from = SIZE_MAX;
    const auto close = [&](const std::size_t last) {
        if (from == SIZE_MAX) return;
        const auto length = last - from + 1;
        if (static_cast<double>(length) > longest) {
            Finding f;
            f.line = from;
            f.last = last;
            f.value = static_cast<double>(length);
            f.text = trf("moving %s without a brake application (longer than %s)", duration_text(length).c_str(),
                         duration_text(static_cast<std::size_t>(longest)).c_str());
            out.push_back(std::move(f));
        }
        from = SIZE_MAX;
    };
    for (std::size_t i = 0; i < r.size(); ++i) {
        const bool applied = r[i].train_pipe <= charged_before(r, i, 30) - static_cast<float>(drop);
        if (standing_at(r[i]) || applied) {
            if (i > 0) close(i - 1);
            from = SIZE_MAX;
            continue;
        }
        if (from == SIZE_MAX) from = i;
    }
    if (!r.empty()) close(r.size() - 1);
}

// The first step of each service braking begun moving (one standing is the
// brake test's): how far the brake pipe was let down from its charged level
// until it held (by the pipe), and how far the cylinders filled after it (by
// the cylinders), each against its range.
void find_brake_steps(const TapeData& data, const Rule& rule, std::vector<Finding>& out) {
    const double tm_least = rule.param("first_min_atm"), tm_most = rule.param("first_max_atm");
    const double bc_least = rule.param("bc_min_atm"), bc_most = rule.param("bc_max_atm");
    const bool by_pipe = !std::isnan(tm_least) || !std::isnan(tm_most);
    const bool by_cylinders = !std::isnan(bc_least) || !std::isnan(bc_most);
    if (!by_pipe && !by_cylinders) return;
    const auto& r = data.records;
    for (std::size_t i = 1; i < r.size();) {
        const float charged = charged_before(r, i);
        if (r[i].train_pipe > charged - 0.15f || charged < 3.0f) {
            ++i;
            continue;
        }
        // From where it began to fall; the step ends where it holds for 2 s.
        std::size_t start = i;
        while (start > 0 && r[start - 1].train_pipe < charged - 0.02f) --start;
        std::size_t held = i;
        while (held + 2 < r.size() && !(r[held + 1].train_pipe >= r[held].train_pipe - 0.02f && r[held + 2].train_pipe >= r[held].train_pipe - 0.02f))
            ++held;
        bool emergency = false;
        for (std::size_t k = start; k <= held; ++k) emergency = emergency || r[k].train_pipe < 1.0f;
        // The cylinders after the step: their most until the pipe moves again.
        float cylinder = 0.0f;
        for (std::size_t k = held; k < r.size() && k <= held + 20; ++k) {
            if (k > held && std::abs(r[k].train_pipe - r[held].train_pipe) > 0.1f) break;
            cylinder = (std::max)(cylinder, r[k].cylinder);
        }
        const double discharge = static_cast<double>(charged - r[held].train_pipe);
        const bool wrong = !emergency && !standing_at(r[start]) && ((by_pipe && outside(discharge, tm_least, tm_most)) ||
                                          (by_cylinders && outside(static_cast<double>(cylinder), bc_least, bc_most)));
        if (wrong) {
            std::string norm;
            if (by_pipe) norm = trf("pipe let down %s", range_text(tm_least, tm_most).c_str());
            if (by_cylinders) norm += (norm.empty() ? "" : ", ") + trf("cylinders %s", range_text(bc_least, bc_most).c_str());
            Finding f;
            f.line = start;
            f.last = held;
            f.value = discharge;
            f.text = trf("the first brake step: the pipe let down by %.2f kgf/cm2, the cylinders to %.2f kgf/cm2 (the norm: %s)", discharge,
                         static_cast<double>(cylinder), norm.c_str());
            out.push_back(std::move(f));
        }
        // On past its release (the pipe back near its charged level).
        std::size_t k = held;
        while (k < r.size() && r[k].train_pipe < charged - 0.1f) ++k;
        i = k + 1;
    }
}

// Each brake release after a braking: the position it was released by (the
// journal's valve: I, and how long in I, or II), how far the ER went above
// the charged level (the ER before the braking; its most in I and just after
// II, the tape's field 45), how long the cylinders took to come down. A fact
// each; against the kind's norms when given, a violation out of them.
void find_brake_release(const TapeData& data, const Rule& rule, std::vector<Finding>& out) {
    const double released = rule.param("released_bc_atm");
    const double first_least = rule.param("first_min_s"), first_most = rule.param("first_max_s");
    const double over_least = rule.param("overcharge_min_atm"), over_most = rule.param("overcharge_max_atm");
    const double release_most = rule.param("release_max_s"), position = rule.param("position");
    for (const auto& b : pipe_brakings(data, static_cast<float>(released))) {
        if (b.release == SIZE_MAX) break; // braked to the tape's end
        const double seconds = b.end != SIZE_MAX ? static_cast<double>(b.end - b.release) : -1.0;
        // Against the kind's norms, those given.
        std::string wrong;
        const auto add = [&](const std::string& what) { wrong += (wrong.empty() ? "" : ", ") + what; };
        if (!std::isnan(position) && !b.by.empty()) {
            const char* asked = std::lround(position) == 1 ? "I" : "II";
            if (b.by != asked) add(trf("released by %s, the norm %s", b.by.c_str(), asked));
        }
        if (b.by == "I" && outside(b.in_first, first_least, first_most))
            add(trf("%.1f s in I (the norm %s s)", b.in_first, range_text(first_least, first_most, 0).c_str()));
        if (b.overcharge >= 0.0 && outside(b.overcharge, over_least, over_most))
            add(trf("the ER %.2f above (the norm %s)", b.overcharge, range_text(over_least, over_most).c_str()));
        if (seconds >= 0.0 && !std::isnan(release_most) && seconds > release_most + 1e-6)
            add(trf("released in %s (the norm at most %s)", duration_text(static_cast<std::size_t>(seconds)).c_str(),
                    duration_text(static_cast<std::size_t>(release_most)).c_str()));
        Finding f;
        f.line = b.release;
        f.last = b.last;
        f.value = b.overcharge;
        f.fact = wrong.empty();
        const std::string how = b.by.empty() ? std::string(tr("the position not known (no valve in the journal)"))
                                : b.by == "I" ? trf("by position I, %.1f s in I", b.in_first)
                                              : std::string(tr("by position II"));
        const std::string er = b.overcharge >= 0.0 ? trf("the ER %.2f above the charged %.2f kgf/cm2", b.overcharge, static_cast<double>(b.charged_er))
                                                   : std::string(tr("the ER not on the tape"));
        const std::string cylinders = seconds >= 0.0 ? trf("the cylinders down in %s", duration_text(static_cast<std::size_t>(seconds)).c_str())
                                      : b.braked_again ? std::string(tr("braked again before the cylinders were down"))
                                                       : std::string(tr("the cylinders not down to the tape's end"));
        f.text = trf("brake release %s; %s; %s", how.c_str(), er.c_str(), cylinders.c_str());
        if (!wrong.empty()) f.text += trf(": out of the norm: %s", wrong.c_str());
        out.push_back(std::move(f));
    }
}

// The brake test before a departure: on the standing before it, the pipe
// let down by so much (not past so much), held so long, then released. The
// tape's first departure, and those after standings of so long when given.
void find_brake_test(const TapeData& data, const Rule& rule, std::vector<Finding>& out) {
    const double least = rule.param("discharge_min_atm"), hold = rule.param("hold_min_s");
    const double most = rule.param("discharge_max_atm"), after = rule.param("standing_min_s");
    if (std::isnan(least) || std::isnan(hold)) return;
    const auto& r = data.records;
    const auto tested = [&](const std::size_t a, const std::size_t b) {
        float charged = 0.0f;
        for (std::size_t i = a; i <= b; ++i) {
            charged = (std::max)(charged, r[i].train_pipe);
            if (r[i].train_pipe > charged - static_cast<float>(least) || r[i].train_pipe < 1.0f) continue;
            std::size_t settled = i;
            while (settled < b && r[settled + 1].train_pipe < r[settled].train_pipe - 0.02f) ++settled;
            const double discharge = static_cast<double>(charged - r[settled].train_pipe);
            if (!std::isnan(most) && discharge > most + 1e-6) continue;
            std::size_t end = settled;
            while (end < b && std::abs(r[end + 1].train_pipe - r[settled].train_pipe) < 0.15f) ++end;
            if (static_cast<double>(end - settled + 1) < hold) continue;
            for (std::size_t m = end + 1; m <= b; ++m)
                if (r[m].train_pipe >= charged - 0.15f) return true;
        }
        return false;
    };
    bool first = true;
    for (std::size_t i = 0; i < r.size();) {
        if (!standing_at(r[i])) {
            first = false;
            ++i;
            continue;
        }
        std::size_t j = i;
        while (j + 1 < r.size() && standing_at(r[j + 1])) ++j;
        const bool departs = j + 1 < r.size();
        const bool wanted = (first && i == 0) || (!std::isnan(after) && static_cast<double>(j - i + 1) >= after);
        if (departs && wanted && !tested(i, j)) {
            Finding f;
            f.line = j + 1;
            f.last = j + 1;
            f.value = static_cast<double>(j - i + 1);
            f.text = trf("departure without the brake test (standing %s before it)", duration_text(j - i + 1).c_str());
            out.push_back(std::move(f));
        }
        first = false;
        i = j + 1;
    }
}

// --- The brakes checked in the way --------------------------------------------
// The testers (2026-12-19): after the brake test on a standing, the brakes'
// efficiency checked on the move (a step by the ER from above 30 km/h, the
// speed down by 10, released by I); in a passenger train at its first
// station the ЭПТ after it; by the end of the first section, or the second.

// The departures after which the brakes are checked in the way: the tape's
// first (begun standing: its first station), and those after standings of
// so long (a brake test due on them: standing_unbraked's) when given.
struct TestDeparture {
    std::size_t line{};
    bool first = false;
};
[[nodiscard]] std::vector<TestDeparture> test_departures(const std::vector<TapeRecord>& r, const double after) {
    std::vector<TestDeparture> out;
    for (std::size_t i = 0; i < r.size();) {
        if (!standing_at(r[i])) {
            ++i;
            continue;
        }
        std::size_t j = i;
        while (j + 1 < r.size() && standing_at(r[j + 1])) ++j;
        if (j + 1 < r.size() && (i == 0 || (!std::isnan(after) && static_cast<double>(j - i + 1) >= after))) out.push_back({j + 1, i == 0});
        i = j + 1;
    }
    return out;
}

// The check after a departure: the first braking begun above `least` km/h
// (at `least` too when `or_equal`) from `from` and before `until`, released
// with the train moving (a braking to a stop is none, an emergency none; by
// the pipe, one with the valve in V or VI, or not known).
[[nodiscard]] const Braking* check_braking(const std::vector<Braking>& brakings, const std::size_t from, const std::size_t until, const double least,
                                           const bool or_equal) {
    for (const auto& b : brakings) {
        if (b.start < from || b.start >= until || b.release == SIZE_MAX || b.stood || b.emergency || !b.valve_v) continue;
        if (or_equal ? b.speed < least - 1e-6 : b.speed <= least) continue;
        return &b;
    }
    return nullptr;
}

// The profile's element at each line (SIZE_MAX none).
struct ProfileView {
    const TapeProfile* profile = nullptr;
    std::vector<std::size_t> element;
    [[nodiscard]] bool ok() const { return profile && profile->status == TapeProfile::Status::ok && !profile->elements.empty(); }
};
[[nodiscard]] ProfileView profile_view(const TapeData& data) {
    ProfileView view;
    view.profile = data.profile;
    view.element.assign(data.records.size(), SIZE_MAX);
    if (!view.ok()) return view;
    const auto& elements = view.profile->elements;
    for (std::size_t e = 0; e < elements.size(); ++e)
        for (std::size_t i = elements[e].first; i <= elements[e].last && i < view.element.size(); ++i) view.element[i] = e;
    return view;
}

// A place bad for the check (the testers, 2026-12-19): on a rise (steeper
// than level_permille), or less than before_rise_m before a rise steeper
// than rise_permille and longer than rise_length_m (its elements one after
// another). Of what the tape's profile has.
struct BadPlace {
    bool on_rise = false;
    double grade{};   // per mille
    double length{};  // m, the rise ahead's
    double ahead{};   // m to it
};
[[nodiscard]] std::optional<BadPlace> bad_place(const TapeData& data, const ProfileView& view, const Rule& rule, const std::size_t line) {
    if (!view.ok() || line >= view.element.size() || view.element[line] == SIZE_MAX) return std::nullopt;
    const auto& elements = view.profile->elements;
    const auto e = view.element[line];
    if (elements[e].grade > rule.param("level_permille")) return BadPlace{true, elements[e].grade, elements[e].length, 0.0};
    const double rise = rule.param("rise_permille"), longest = rule.param("rise_length_m"), before = rule.param("before_rise_m");
    const auto at = [&](const std::size_t i) { return i < data.distances.size() ? data.distances[i] : 0.0; };
    for (std::size_t k = e + 1; k < elements.size(); ++k) {
        const double ahead = at(elements[k].first) - at(line);
        if (ahead >= before) break;
        if (!(elements[k].grade > rise)) continue;
        double length = 0.0, climb = 0.0;
        std::size_t m = k;
        for (; m < elements.size() && elements[m].grade > rise; ++m) {
            length += elements[m].length;
            climb += elements[m].length * elements[m].grade;
        }
        if (length > longest) return BadPlace{false, climb / length, length, (std::max)(0.0, ahead)};
        k = m - 1;
    }
    return std::nullopt;
}
// A place good for it: on a descent or a level stretch (level_permille at
// most) longer than favourable_length_m, not a bad one.
[[nodiscard]] bool good_place(const TapeData& data, const ProfileView& view, const Rule& rule, const std::size_t line) {
    if (!view.ok() || line >= view.element.size() || view.element[line] == SIZE_MAX) return false;
    const auto& el = view.profile->elements[view.element[line]];
    return el.grade <= rule.param("level_permille") && el.length > rule.param("favourable_length_m") && !bad_place(data, view, rule, line);
}

// When the check is due after a departure: the end of the first section
// after the station left when the next station is further than section_km,
// else of the second (the brake journal's станция). Freight
// (favourable_wait, openRTS's assumption): with no good place on the
// profile by then, the end of the first one after. Nullopt: not known (no
// stations; no profile where it waits for one); line SIZE_MAX: past the tape.
struct Due {
    std::size_t line = SIZE_MAX;
    double first_km{};
    bool second = false;
    bool waited = false;
};
[[nodiscard]] std::optional<Due> due_of(const TapeData& data, const ProfileView& view, const Rule& rule, const std::size_t departure) {
    const auto& r = data.records;
    if (!data.journal || std::none_of(data.journal->begin(), data.journal->end(), [](const JournalRow& row) { return row.station_known; }))
        return std::nullopt;
    const bool wait = rule.param("favourable_wait") >= 0.5;
    if (wait && !view.ok()) return std::nullopt;
    const auto in_station = [&](const std::size_t i) {
        const auto* row = row_at(data, i);
        return row && row->station_known && !row->station.empty();
    };
    std::size_t left = in_station(departure) ? SIZE_MAX : departure;
    std::size_t entries[2] = {SIZE_MAX, SIZE_MAX};
    int found = 0;
    bool inside = in_station(departure);
    for (std::size_t i = departure; i < r.size() && found < 2; ++i) {
        const bool in = in_station(i);
        if (inside && !in && left == SIZE_MAX) left = i;
        else if (!inside && in && left != SIZE_MAX) entries[found++] = i;
        inside = in;
    }
    Due due;
    if (left == SIZE_MAX || entries[0] == SIZE_MAX) return due;
    const auto at = [&](const std::size_t i) { return i < data.distances.size() ? data.distances[i] : 0.0; };
    due.first_km = (at(entries[0]) - at(left)) / 1000.0;
    due.second = !(due.first_km > rule.param("section_km"));
    due.line = due.second ? entries[1] : entries[0];
    if (!wait) return due;
    const std::size_t to = due.line == SIZE_MAX ? r.size() - 1 : due.line;
    for (std::size_t i = departure; i <= to; ++i)
        if (good_place(data, view, rule, i)) return due;
    if (due.line == SIZE_MAX) return due;
    due.waited = true;
    std::size_t i = due.line + 1;
    while (i < r.size() && !good_place(data, view, rule, i)) ++i;
    if (i >= r.size()) {
        due.line = SIZE_MAX;
        return due;
    }
    while (i + 1 < r.size() && good_place(data, view, rule, i + 1)) ++i;
    due.line = i;
    return due;
}

// The brake efficiency check after each departure of a brake test: its
// step by the ER (by the pipe without the ER on the tape; its least before
// the release), the speed's fall, the release's position and the ER after it
// against the norms; a fact within them.
void find_brake_efficiency(const TapeData& data, const Rule& rule, std::vector<Finding>& out) {
    const auto& r = data.records;
    const auto brakings = pipe_brakings(data, released_default);
    const auto departures = test_departures(r, rule.param("after_standing_s"));
    const double tolerance = rule.param("tolerance_atm"), least = rule.param("min_speed_kmh");
    const double step_least = rule.param("step_min_atm"), step_most = rule.param("step_max_atm");
    const double over_least = rule.param("overcharge_min_atm"), over_most = rule.param("overcharge_max_atm");
    const double drop_least = rule.param("speed_drop_min_kmh"), position = rule.param("position");
    const auto widened = [&](const double value, const double by) { return std::isnan(value) ? value : value + by; };
    for (std::size_t n = 0; n < departures.size(); ++n) {
        const std::size_t until = n + 1 < departures.size() ? departures[n + 1].line : r.size();
        const auto* b = check_braking(brakings, departures[n].line, until, least, false);
        if (!b) continue;
        const bool by_er = b->charged_er > 0.0f;
        const double step = by_er ? static_cast<double>(b->charged_er - b->least_er) : static_cast<double>(b->charged_pipe - b->least_pipe);
        const double drop = b->speed - b->least_speed;
        std::string wrong;
        const auto add = [&](const std::string& what) { wrong += (wrong.empty() ? "" : ", ") + what; };
        if (outside(step, widened(step_least, -tolerance), widened(step_most, tolerance)))
            add(trf("the step %.2f (the norm %s ±%.2f)", step, range_text(step_least, step_most).c_str(), tolerance));
        if (!std::isnan(drop_least) && drop < drop_least - 1e-6) add(trf("the speed down by %.0f km/h (the norm at least %.0f)", drop, drop_least));
        if (!std::isnan(position) && !b->by.empty()) {
            const char* asked = std::lround(position) == 1 ? "I" : "II";
            if (b->by != asked) add(trf("released by %s, the norm %s", b->by.c_str(), asked));
        }
        if (b->overcharge >= 0.0 && outside(b->overcharge, widened(over_least, -tolerance), widened(over_most, tolerance)))
            add(trf("the ER %.2f above (the norm %s ±%.2f)", b->overcharge, range_text(over_least, over_most).c_str(), tolerance));
        Finding f;
        f.line = b->start;
        f.last = b->last;
        f.value = step;
        f.fact = wrong.empty();
        const std::string how = b->by.empty() ? std::string(tr("the position not known (no valve in the journal)"))
                                : b->by == "I" ? trf("by position I, %.1f s in I", b->in_first)
                                               : std::string(tr("by position II"));
        const std::string er = b->overcharge >= 0.0 ? trf("the ER %.2f above the charged %.2f kgf/cm2", b->overcharge, static_cast<double>(b->charged_er))
                                                    : std::string(tr("the ER not on the tape"));
        f.text = trf("the brake efficiency check from %.0f km/h: a step of %.2f kgf/cm2 %s, the speed down by %.0f km/h; released %s; %s", b->speed, step,
                     by_er ? tr("by the ER") : tr("by the pipe"), drop, how.c_str(), er.c_str());
        if (!wrong.empty()) f.text += trf(": out of the norm: %s", wrong.c_str());
        out.push_back(std::move(f));
    }
}

// The check not made in time: none by the line it is due (due_of) after a
// departure of a brake test. Silent without the tape's stations.
void find_brake_efficiency_due(const TapeData& data, const Rule& rule, std::vector<Finding>& out) {
    const auto& r = data.records;
    const auto view = profile_view(data);
    const auto brakings = pipe_brakings(data, released_default);
    const auto departures = test_departures(r, rule.param("after_standing_s"));
    for (std::size_t n = 0; n < departures.size(); ++n) {
        const auto due = due_of(data, view, rule, departures[n].line);
        if (!due) return;
        const std::size_t until = n + 1 < departures.size() ? departures[n + 1].line : r.size();
        if (due->line == SIZE_MAX || due->line >= until) continue; // past the tape, or a new test before it
        const auto* b = check_braking(brakings, departures[n].line, until, rule.param("min_speed_kmh"), false);
        if (b && b->start <= due->line) continue;
        Finding f;
        f.line = due->line;
        f.last = due->line;
        f.value = path_between(data, departures[n].line, due->line) / 1000.0;
        f.text = due->second ? trf("no brake efficiency check by the end of the second section (%.1f km from the departure; the first %.1f km, not over %.0f)",
                                   f.value, due->first_km, rule.param("section_km"))
                             : trf("no brake efficiency check by the end of the first section (%.1f km from the departure; it is over %.0f km)", f.value,
                                   rule.param("section_km"));
        if (due->waited) f.text += tr(", waited to the first place good for it (no descent nor level stretch before)");
        out.push_back(std::move(f));
    }
}

// The check made where the profile is bad for it (freight; silent without
// the tape's profile).
void find_brake_efficiency_profile(const TapeData& data, const Rule& rule, std::vector<Finding>& out) {
    const auto& r = data.records;
    const auto view = profile_view(data);
    if (!view.ok()) return;
    const auto brakings = pipe_brakings(data, released_default);
    const auto departures = test_departures(r, rule.param("after_standing_s"));
    for (std::size_t n = 0; n < departures.size(); ++n) {
        const std::size_t until = n + 1 < departures.size() ? departures[n + 1].line : r.size();
        const auto* b = check_braking(brakings, departures[n].line, until, rule.param("min_speed_kmh"), false);
        if (!b) continue;
        const auto bad = bad_place(data, view, rule, b->start);
        if (!bad) continue;
        Finding f;
        f.line = b->start;
        f.last = b->last;
        f.value = bad->grade;
        f.text = bad->on_rise ? trf("the brake efficiency check on a rise of %.1f per mille", bad->grade)
                              : trf("the brake efficiency check %.0f m before a rise of %.1f per mille, %.1f km long", bad->ahead, bad->grade,
                                    bad->length / 1000.0);
        out.push_back(std::move(f));
    }
}

// One ЭПТ check against the norms (find_ep_check).
void judge_ep_check(const Rule& rule, const Braking& braking, const bool before_pneumatic, std::vector<Finding>& out) {
    const auto* b = &braking;
    const double tolerance = rule.param("tolerance_atm");
    const double bc_least = rule.param("bc_min_atm"), bc_most = rule.param("bc_max_atm");
    const double first_least = rule.param("first_min_s"), first_most = rule.param("first_max_s");
    const double drop_least = rule.param("speed_drop_min_kmh");
    const double drop = b->speed - b->least_speed;
    std::string wrong;
    const auto add = [&](const std::string& what) { wrong += (wrong.empty() ? "" : ", ") + what; };
    if (before_pneumatic) add(tr("made before the pneumatic one"));
    if (outside(static_cast<double>(b->cylinder_most), bc_least - tolerance, bc_most + tolerance))
        add(trf("the cylinders %.2f (the norm %s ±%.2f)", static_cast<double>(b->cylinder_most), range_text(bc_least, bc_most).c_str(), tolerance));
    if (drop < drop_least - 1e-6) add(trf("the speed down by %.0f km/h (the norm at least %.0f)", drop, drop_least));
    if (!b->by.empty() && b->by != "I") add(trf("released by %s, the norm %s", b->by.c_str(), "I"));
    if (b->by == "I" && outside(b->in_first, first_least, first_most))
        add(trf("%.1f s in I (the norm %s s)", b->in_first, range_text(first_least, first_most, 0).c_str()));
    Finding f;
    f.line = b->start;
    f.last = b->last;
    f.value = b->cylinder_most;
    f.fact = wrong.empty();
    const std::string how = b->by.empty() ? std::string(tr("the position not known (no valve in the journal)"))
                            : b->by == "I" ? trf("by position I, %.1f s in I", b->in_first)
                                           : std::string(tr("by position II"));
    f.text = trf("the ЭПТ check from %.0f km/h: the cylinders to %.2f kgf/cm2, the speed down by %.0f km/h; released %s", b->speed,
                 static_cast<double>(b->cylinder_most), drop, how.c_str());
    if (!wrong.empty()) f.text += trf(": out of the norm: %s", wrong.c_str());
    out.push_back(std::move(f));
}

// The ЭПТ check in the way (passenger, МВПС; the testers, 2026-12-19): after
// the departure from the first station (the tape's first, begun standing)
// only, not after a standing in the way (the pneumatic check alone there):
// the first electro-pneumatic braking from 30 km/h at least before the next
// standing of a test (standing_unbraked's), after the pneumatic check (first
// that, then the ЭПТ): the cylinders filled to 1.0..1.5 (±0.1), the speed
// down by 10, released by I for 1..2 s; a fact within the norms. Made
// before the pneumatic one, a violation; none made, nothing for now.
void find_ep_check(const TapeData& data, const Rule& rule, std::vector<Finding>& out) {
    const auto& r = data.records;
    const auto departures = test_departures(r, rule.param("after_standing_s"));
    if (departures.empty() || !departures.front().first) return;
    const std::size_t from = departures.front().line;
    const std::size_t until = departures.size() > 1 ? departures[1].line : r.size();
    const double least = rule.param("min_speed_kmh");
    const auto ep = ep_brakings(data, released_default);
    const auto* b = check_braking(ep, from, until, least, true);
    if (!b) return;
    const auto by_pipe = pipe_brakings(data, released_default);
    const auto* pneumatic = check_braking(by_pipe, from, until, least, false);
    judge_ep_check(rule, *b, !pneumatic || pneumatic->start > b->start, out);
}

const std::vector<Check>& check_table() {
    static const std::vector<Check> table = {
        {"set_overspeed",
         "the speed above the track's set speed (the brake journal's установленная_кмч: the posts' for the train's category, else the route's) by more than the margin (the speedometer's; with the КЛУБ, САУТ, КПД the smaller one), for so many seconds: the gravest",
         "km/h above the set speed, the most",
         {{"margin_kmh", 5.0, "margin by the speedometer, km/h"},
          {"device_margin_kmh", 1.0, "margin with the КЛУБ, САУТ, КПД, km/h"},
          {"min_seconds", 1.0, "for at least, s"}},
         find_set_overspeed},
        {"overspeed",
         "the speed above the limit in force (the tape's field 26) by more than the margin (the speedometer's; with the КЛУБ, САУТ, КПД the smaller one), for so many seconds; with the brake journal's set speed only under it (a scenario's limit)",
         "km/h above the limit, the most",
         {{"margin_kmh", 5.0, "margin by the speedometer, km/h"},
          {"device_margin_kmh", 1.0, "margin with the КЛУБ, САУТ, КПД, km/h"},
          {"min_seconds", 1.0, "for at least, s"}},
         find_overspeed},
        {"cab_red",
         "К on the cab signal (the brake journal's огонь_АЛСН, the ЭПК key on) with the train moving: a signal at stop passed; by the rules (a fact) after a stop, with the KLUB the ВК pressed (the brake journal's ВК), at most so much under К until the codes; else a violation",
         "km/h, the most",
         {{"min_speed_kmh", 1.0, "speed above, km/h"}, {"max_kmh", 20.0, "under К at most, km/h"}, {"min_seconds", 1.0, "for at least, s"}},
         find_cab_red,
         true},
        {"stop_signal",
         "a signal at stop (К) passed with the train moving: the distance to it fell to the reach, then the train went past it",
         "km/h when passing",
         {{"reach_m", 30.0, "the signal reached within, m"},
          {"min_speed_kmh", 0.5, "speed above, km/h"},
          {"stop_and_proceed", 0.0, "STOP_AND_PROCEED (RY) too: 1 yes, 0 no"}},
         find_stop_signal},
        {"red_approach",
         "within so many metres of a signal at stop the train comes to (the tape's aspect, the brake journal's; STOP_AND_PROCEED too, every signal: with the cab's signal known, when it shows КЖ or К), the speed above so much",
         "km/h, the most",
         {{"reach_m", 400.0, "within, m of the signal"},
          {"max_kmh", 20.0, "speed at most, km/h"},
          {"stop_and_proceed", 1.0, "STOP_AND_PROCEED (RY) too: 1 yes, 0 no"},
          {"min_seconds", 1.0, "for at least, s"}},
         find_red_approach},
        {"cab_kzh", "the speed above so much under КЖ on the cab signal (the brake journal's огонь_АЛСН, the ЭПК key on)", "km/h, the most",
         {{"max_kmh", 60.0, "speed at most, km/h"}, {"min_seconds", 1.0, "for at least, s"}},
         find_cab_kzh},
        {"emergency",
         "emergency braking: by the brake journal's events when there is one (by the ЭПК or the КОН a violation, by the driver's valve alone a fact; the cause not known, a violation); else the brake pipe falling by so much within so many seconds to below so much",
         "km/h at its start",
         {{"episode_s", 10.0, "journal events within, s, one braking"},
          {"min_speed_kmh", 1.0, "begun at a speed of at least, km/h (0: standing too)"},
          {"valve_fact", 1.0, "by the driver's valve alone: 1 a fact, 0 a violation"},
          {"drop_atm", 1.5, "without a journal: the pipe falls by, kgf/cm2"},
          {"window_s", 3.0, "within, s"},
          {"below_atm", 1.0, "to below, kgf/cm2"}},
         find_emergency},
        {"stop", "standings of so many seconds and more after the train moved", "s standing",
         {{"min_seconds", 10.0, "standing at least, s"}},
         find_stop},
        {"epk_off", "moving with the ЭПК key off (the brake journal's АЛСН_вкл 0) for so many seconds", "s moving",
         {{"min_speed_kmh", 1.0, "speed above, km/h"}, {"min_seconds", 3.0, "for at least, s"}},
         find_epk_off},
        {"klub_curve",
         "the speed above the KLUB's permitted (its curve to a signal or a limit, САУТ's; the tape's field 47) by more than the margin, where not above the limit in force nor the set speed; a remark, lighter than those; none without the electronic map",
         "km/h above the permitted, the most",
         {{"margin_kmh", 0.0, "margin above the permitted, km/h"}, {"min_seconds", 1.0, "for at least, s"}},
         find_klub_curve},
        {"no_map", "moving in the train mode with the КЛУБ or the БЛОК without its electronic map (the brake journal's ЭК 0)", "s moving",
         {{"min_speed_kmh", 1.0, "speed above, km/h"}, {"min_seconds", 10.0, "for at least, s"}},
         find_no_map},
        {"k799", "the КЛУБ's command К799 entered (the brake journal's К799), standing or moving: forbidden in RTS, with no exceptions", "km/h, the most",
         {},
         find_k799},
        {"wheel_slip", "wheel slip under traction (боксование): the brake journal's axles slipping, for so many seconds", "s slipping",
         {{"min_axles", 1.0, "axles slipping, at least"}, {"min_seconds", 2.0, "for at least, s"}},
         find_wheel_slip},
        {"wheel_slide", "wheel slide under the brakes (юз): the brake journal's bogies sliding, for so many seconds", "s sliding",
         {{"min_bogies", 1.0, "bogies sliding, at least"}, {"min_seconds", 1.0, "for at least, s"}},
         find_wheel_slide},
        {"standing_unbraked",
         "a departure longer than so much after the last brake release begun on the standing (from the stop, without one) with no brake test since: a braking and its release on the standing is the test (thresholds per kind of train)",
         "s from the last release to the departure",
         {{"max_seconds", none, "at most from the last release to the departure, s"}},
         find_standing_unbraked},
        {"moving_unbraked", "moving longer than so much without a brake application (the pipe let down by so much; thresholds per kind of train)",
         "s moving",
         {{"max_seconds", none, "longest without one, s"}, {"drop_atm", none, "an application: the pipe let down by, kgf/cm2"}},
         find_moving_unbraked},
        {"brake_steps",
         "the first step of each service braking: the pipe let down (by the pipe) and the cylinders filled (by the cylinders) against their ranges (per kind of train)",
         "kgf/cm2 let down",
         {{"first_min_atm", none, "the pipe let down at least, kgf/cm2"},
          {"first_max_atm", none, "the pipe let down at most, kgf/cm2"},
          {"bc_min_atm", none, "the cylinders at least, kgf/cm2"},
          {"bc_max_atm", none, "the cylinders at most, kgf/cm2"}},
         find_brake_steps},
        {"brake_test",
         "a departure without the brake test on the standing before it: the pipe let down by so much, held so long, released (per kind of train)",
         "s standing before",
         {{"discharge_min_atm", none, "the pipe let down at least, kgf/cm2"},
          {"discharge_max_atm", none, "the pipe let down at most, kgf/cm2"},
          {"hold_min_s", none, "held at least, s"},
          {"standing_min_s", none, "also after standings from, s (none: the tape's first departure only)"}},
         find_brake_test},
        {"brake_release",
         "each brake release after a braking: the position (I, and how long in I, or II; the brake journal's valve), the ER above the charged level (the ER before the braking, its most in I and after II), how long the cylinders took; facts, against the norms per kind of train",
         "kgf/cm2 the ER above the charged",
         {{"released_bc_atm", 0.1, "the cylinders down under, kgf/cm2 (openRTS's measure)"},
          {"position", none, "released by: 1 position I, 2 position II"},
          {"first_min_s", none, "in I at least, s"},
          {"first_max_s", none, "in I at most, s"},
          {"overcharge_min_atm", none, "the ER above the charged at least, kgf/cm2"},
          {"overcharge_max_atm", none, "the ER above the charged at most, kgf/cm2"},
          {"release_max_s", none, "the cylinders down in at most, s"}},
         find_brake_release,
         true},
        {"brake_efficiency",
         "the brake efficiency check after the brake test (the tape's first departure, and those after standings of so long): the first service braking begun above so much and released moving; its step by the ER, the speed's fall, released by I, the ER after it, against the norms (with the tolerance); a fact within them",
         "kgf/cm2 the step",
         {{"min_speed_kmh", 30.0, "begun above, km/h"},
          {"after_standing_s", none, "also after standings from, s (none: the tape's first departure only)"},
          {"step_min_atm", 0.5, "the ER let down at least, kgf/cm2"},
          {"step_max_atm", 0.7, "the ER let down at most, kgf/cm2"},
          {"tolerance_atm", 0.1, "tolerance of the pressures, kgf/cm2"},
          {"speed_drop_min_kmh", 10.0, "the speed down by at least, km/h"},
          {"position", 1.0, "released by: 1 position I, 2 position II"},
          {"overcharge_min_atm", none, "the ER above the charged at least, kgf/cm2"},
          {"overcharge_max_atm", none, "the ER above the charged at most, kgf/cm2"}},
         find_brake_efficiency,
         true},
        {"brake_efficiency_due",
         "no brake efficiency check after the brake test by the end of the first section after the station left when the next station is further than so much, else of the second (the brake journal's станция: silent without it); freight with favourable_wait: with no descent nor level stretch by then, to the end of the first one (openRTS's assumption)",
         "km from the departure",
         {{"min_speed_kmh", 30.0, "begun above, km/h"},
          {"after_standing_s", none, "also after standings from, s (none: the tape's first departure only)"},
          {"section_km", 20.0, "the first section longer than, km: by its end (else by the second's)"},
          {"favourable_wait", 0.0, "no good place in time: wait for the first one, 1 yes, 0 no"},
          {"level_permille", 1.0, "a level stretch: the grade at most, per mille"},
          {"favourable_length_m", 1000.0, "a good place: a descent or level stretch longer than, m"},
          {"rise_permille", 3.0, "a rise ahead steeper than, per mille"},
          {"rise_length_m", 1000.0, "a rise ahead longer than, m"},
          {"before_rise_m", 1000.0, "the rise closer than, m"}},
         find_brake_efficiency_due},
        {"brake_efficiency_profile",
         "the brake efficiency check made on a rise, or closer than so much to a rise steeper and longer than so much (the tape's profile: silent without it)",
         "per mille",
         {{"min_speed_kmh", 30.0, "begun above, km/h"},
          {"after_standing_s", none, "also after standings from, s (none: the tape's first departure only)"},
          {"level_permille", 1.0, "a level stretch: the grade at most, per mille"},
          {"rise_permille", 3.0, "a rise ahead steeper than, per mille"},
          {"rise_length_m", 1000.0, "a rise ahead longer than, m"},
          {"before_rise_m", 1000.0, "the rise closer than, m"}},
         find_brake_efficiency_profile},
        {"ep_check",
         "the ЭПТ check in the way after the departure from the first station (the tape's first; not after standings in the way, to the next standing of so long): the first electro-pneumatic braking (the valve in VЭ, the pipe not let down) from so much at least, after the pneumatic check (made before it a violation; none made, nothing); the cylinders, the speed's fall, released by I for so long, against the norms; a fact within them",
         "kgf/cm2 in the cylinders",
         {{"min_speed_kmh", 30.0, "begun at least at, km/h"},
          {"after_standing_s", none, "the next standing of a test from, s (none: to the tape's end)"},
          {"bc_min_atm", 1.0, "the cylinders at least, kgf/cm2"},
          {"bc_max_atm", 1.5, "the cylinders at most, kgf/cm2"},
          {"tolerance_atm", 0.1, "tolerance of the pressures, kgf/cm2"},
          {"speed_drop_min_kmh", 10.0, "the speed down by at least, km/h"},
          {"first_min_s", 1.0, "in I at least, s"},
          {"first_max_s", 2.0, "in I at most, s"}},
         find_ep_check,
         true},
    };
    return table;
}

[[nodiscard]] const char* source_name(const RuleSource source) { return source == RuleSource::testers ? "testers" : "openrts"; }
[[nodiscard]] const char* severity_name(const Severity severity) {
    return severity == Severity::note ? "note" : severity == Severity::warning ? "warning" : "violation";
}

} // namespace

std::span<const Check> checks() { return check_table(); }

const Check* find_check(const std::string_view id) {
    for (const auto& c : check_table())
        if (id == c.id) return &c;
    return nullptr;
}

double Rule::param(const std::string_view name) const {
    for (const auto& [key, value] : params)
        if (key == name) return value;
    if (const auto* c = find_check(check)) {
        for (const auto& p : c->params)
            if (name == p.name) return p.value;
    }
    return 0.0;
}

Rule Rule::for_kind(const TrainKind kind) const {
    Rule out = *this;
    for (const auto& [k, own] : by_kind) {
        if (k != kind) continue;
        for (const auto& [key, value] : own) {
            auto at = std::find_if(out.params.begin(), out.params.end(), [&](const auto& p) { return p.first == key; });
            if (at != out.params.end()) at->second = value;
            else out.params.emplace_back(key, value);
        }
    }
    return out;
}

bool Rule::pending_for(const TrainKind kind) const {
    return std::find(pending_kinds.begin(), pending_kinds.end(), kind) != pending_kinds.end();
}

bool Rule::applies_to(const TrainKind kind) const {
    return kinds.empty() || std::find(kinds.begin(), kinds.end(), kind) != kinds.end();
}

Severity severity_of(const Finding& finding, const std::vector<Rule>& rules) {
    if (finding.fact || finding.rule >= rules.size()) return Severity::note;
    return rules[finding.rule].severity;
}

bool is_violation(const Finding& finding, const std::vector<Rule>& rules) { return severity_of(finding, rules) == Severity::violation; }

std::string finding_value_text(const Finding& f, const std::vector<Rule>& rules) {
    const std::string_view check = f.rule < rules.size() ? std::string_view(rules[f.rule].check) : std::string_view();
    if (check == "overspeed" || check == "set_overspeed" || check == "klub_curve") return trf("+%.1f km/h", f.value);
    if (check == "brake_steps" || check == "brake_efficiency" || check == "ep_check") return trf("%.2f kgf/cm2", f.value);
    if (check == "brake_efficiency_due") return trf("%.1f km", f.value);
    if (check == "brake_efficiency_profile") return trf("%+.1f per mille", f.value);
    if (check == "brake_release") return f.value >= 0.0 ? trf("+%.2f kgf/cm2", f.value) : std::string();
    if (check == "stop" || check == "epk_off" || check == "no_map" || check == "wheel_slip" || check == "wheel_slide" ||
        check == "standing_unbraked" || check == "moving_unbraked" || check == "brake_test")
        return duration_text(static_cast<std::size_t>(f.value));
    return trf("%.0f km/h", f.value);
}

bool Rule::silent_for(const TrainKind kind) const {
    const auto* c = find_check(check);
    if (!c) return true;
    if (c->shows_facts) return false;
    const auto own = for_kind(kind);
    bool open = false; // thresholds with no built-in number
    for (const auto& p : c->params) {
        if (!std::isnan(p.value)) continue;
        open = true;
        if (!std::isnan(own.param(p.name))) return false;
    }
    return open;
}

const char* train_kind_title(const TrainKind kind) {
    switch (kind) {
    case TrainKind::freight: return tr("freight train");
    case TrainKind::passenger: return tr("passenger train");
    case TrainKind::multiple_unit: return tr("multiple unit (МВПС)");
    case TrainKind::other: return tr("other train (by its number)");
    default: return tr("kind not known");
    }
}

std::vector<Rule> default_rules() {
    const auto rule = [](const char* id, const char* title, const Severity severity) {
        Rule r;
        r.id = id;
        r.check = id;
        r.title = title;
        r.severity = severity;
        r.source = RuleSource::openrts;
        if (const auto* c = find_check(id))
            for (const auto& p : c->params)
                if (!std::isnan(p.value)) r.params.emplace_back(p.name, p.value);
        return r;
    };
    // Those on the journal's columns of 0.74.3 with openRTS's thresholds for
    // now, and those by the kind of train with none: wait for the testers.
    const auto waiting = [&](const char* id, const char* title, const Severity severity) {
        auto r = rule(id, title, severity);
        r.pending = true;
        return r;
    };
    // The testers' norms (2026-12-19); a multiple unit's as a passenger
    // train's for now (may yet change).
    using Values = std::vector<std::pair<std::string, double>>;
    const auto testers = [&](const char* id, const char* title, const Severity severity, std::vector<TrainKind> kinds = {},
                             std::vector<std::pair<TrainKind, Values>> by_kind = {}) {
        auto r = rule(id, title, severity);
        r.source = RuleSource::testers;
        r.kinds = std::move(kinds);
        r.by_kind = std::move(by_kind);
        if (std::any_of(r.by_kind.begin(), r.by_kind.end(), [](const auto& b) { return b.first == TrainKind::multiple_unit; }) ||
            std::find(r.kinds.begin(), r.kinds.end(), TrainKind::multiple_unit) != r.kinds.end())
            r.pending_kinds.push_back(TrainKind::multiple_unit);
        return r;
    };
    constexpr auto freight = TrainKind::freight, passenger = TrainKind::passenger, unit = TrainKind::multiple_unit;
    const std::vector<TrainKind> normed = {freight, passenger, unit};
    const Values passenger_due = {{"after_standing_s", 1200.0}};
    return {
        testers("set_overspeed", "Above the track's set speed", Severity::violation),
        testers("overspeed", "Above the limit in force", Severity::violation),
        testers("cab_red", "A signal at stop passed (К on the cab signal)", Severity::violation),
        rule("stop_signal", "A signal at stop passed", Severity::violation),
        testers("red_approach", "Too fast coming to a signal at stop", Severity::violation),
        testers("cab_kzh", "Above the speed under КЖ on the cab signal", Severity::violation),
        testers("emergency", "Emergency braking", Severity::violation),
        rule("stop", "Standings", Severity::note),
        waiting("epk_off", "Moving with the ЭПК off", Severity::violation),
        testers("klub_curve", "Above the KLUB's permitted speed", Severity::warning),
        waiting("no_map", "Moving without the electronic map", Severity::violation),
        testers("k799", "Command К799 entered", Severity::violation),
        waiting("wheel_slip", "Wheel slip", Severity::violation),
        waiting("wheel_slide", "Wheel slide", Severity::violation),
        testers("standing_unbraked", "Standing without a brake test", Severity::violation, {},
                {{passenger, {{"max_seconds", 1200.0}}}, {freight, {{"max_seconds", 1800.0}}}, {unit, {{"max_seconds", 1200.0}}}}),
        waiting("moving_unbraked", "Moving without a brake application", Severity::violation),
        waiting("brake_steps", "Brake steps", Severity::violation),
        waiting("brake_test", "Departure without the brake test", Severity::violation),
        waiting("brake_release", "Brake release", Severity::violation),
        testers("brake_efficiency", "Brake efficiency check", Severity::violation, normed,
                {{passenger, {{"after_standing_s", 1200.0}, {"overcharge_min_atm", 0.0}, {"overcharge_max_atm", 0.0}}},
                 {freight, {{"after_standing_s", 1800.0}, {"overcharge_min_atm", 0.5}, {"overcharge_max_atm", 0.6}}},
                 {unit, {{"after_standing_s", 1200.0}, {"overcharge_min_atm", 0.0}, {"overcharge_max_atm", 0.0}}}}),
        testers("brake_efficiency_due", "Brake efficiency check not made in time", Severity::violation, normed,
                {{passenger, passenger_due}, {freight, {{"after_standing_s", 1800.0}, {"favourable_wait", 1.0}}}, {unit, passenger_due}}),
        testers("brake_efficiency_profile", "Brake efficiency check on a bad profile", Severity::violation, {freight},
                {{freight, {{"after_standing_s", 1800.0}}}}),
        testers("ep_check", "ЭПТ check", Severity::violation, {passenger, unit}, {{passenger, passenger_due}, {unit, passenger_due}}),
    };
}

RulesLoad parse_rules(const std::string_view json5) {
    RulesLoad load;
    load.rules = default_rules();
    const auto parsed = core::json5::parse(json5);
    if (!parsed.ok()) {
        load.errors.push_back(parsed.error);
        return load;
    }
    const auto& root = *parsed.value;
    const auto* list = root.is_object() ? root.find("rules") : nullptr;
    if (!list || !list->is_array()) {
        load.errors.push_back(trf("%s: no rules: [ ... ] list", root.where().c_str()));
        return load;
    }
    for (const auto& item : list->items) {
        if (!item.is_object()) {
            load.errors.push_back(trf("%s: a rule is an object { id: ... }", item.where().c_str()));
            continue;
        }
        const auto* id = item.find("id");
        if (!id || !id->is_string() || id->string.empty()) {
            load.errors.push_back(trf("%s: a rule without its id", item.where().c_str()));
            continue;
        }
        auto it = std::find_if(load.rules.begin(), load.rules.end(), [&](const Rule& r) { return r.id == id->string; });
        Rule fresh;
        Rule* rule = it != load.rules.end() ? &*it : nullptr;
        if (!rule) {
            const auto* check = item.find("check");
            if (!check || !check->is_string() || !find_check(check->string)) {
                std::string known;
                for (const auto& c : check_table()) known += (known.empty() ? "" : ", ") + std::string(c.id);
                load.errors.push_back(trf("%s: rule %s: a new rule needs a known check (%s)", item.where().c_str(), id->string.c_str(),
                                          known.c_str()));
                continue;
            }
            fresh.id = id->string;
            fresh.check = check->string;
            fresh.title = id->string;
            rule = &fresh;
        }
        const auto* check = find_check(rule->check);
        for (const auto& [key, value] : item.members) {
            if (key == "id") continue;
            if (key == "check") {
                if (!value.is_string() || value.string != rule->check)
                    load.errors.push_back(trf("%s: rule %s: its check cannot change", value.where().c_str(), rule->id.c_str()));
            } else if (key == "title" && value.is_string()) {
                rule->title = value.string;
            } else if (key == "enabled" && value.is_boolean()) {
                rule->enabled = value.boolean;
            } else if (key == "pending" && value.is_boolean()) {
                rule->pending = value.boolean;
            } else if (key == "source" && value.is_string() && (value.string == "openrts" || value.string == "testers")) {
                rule->source = value.string == "testers" ? RuleSource::testers : RuleSource::openrts;
            } else if (key == "severity" && value.is_string() &&
                       (value.string == "violation" || value.string == "note" || value.string == "warning")) {
                rule->severity = value.string == "note"      ? Severity::note
                                 : value.string == "warning" ? Severity::warning
                                                             : Severity::violation;
            } else if (key == "kinds" && value.is_array()) {
                rule->kinds.clear();
                for (const auto& k : value.items) {
                    const auto kind = k.is_string() ? train_kind_from_id(k.string) : TrainKind::unknown;
                    if (kind == TrainKind::unknown) {
                        load.errors.push_back(trf("%s: rule %s: unknown or wrong %s", k.where().c_str(), rule->id.c_str(), key.c_str()));
                        continue;
                    }
                    if (std::find(rule->kinds.begin(), rule->kinds.end(), kind) == rule->kinds.end()) rule->kinds.push_back(kind);
                }
            } else if (train_kind_from_id(key) != TrainKind::unknown && value.is_object()) {
                // Its thresholds for a kind of train.
                const auto kind = train_kind_from_id(key);
                auto own = std::find_if(rule->by_kind.begin(), rule->by_kind.end(), [&](const auto& b) { return b.first == kind; });
                if (own == rule->by_kind.end()) {
                    rule->by_kind.emplace_back(kind, std::vector<std::pair<std::string, double>>{});
                    own = rule->by_kind.end() - 1;
                }
                for (const auto& [name, number] : value.members) {
                    if (name == "pending" && number.is_boolean()) {
                        const bool listed = rule->pending_for(kind);
                        if (number.boolean && !listed) rule->pending_kinds.push_back(kind);
                        if (!number.boolean && listed) std::erase(rule->pending_kinds, kind);
                        continue;
                    }
                    if (!number.is_number() || !check ||
                        std::none_of(check->params.begin(), check->params.end(), [&](const CheckParam& p) { return name == p.name; })) {
                        load.errors.push_back(trf("%s: rule %s: unknown or wrong %s", number.where().c_str(), rule->id.c_str(),
                                                  (key + "." + name).c_str()));
                        continue;
                    }
                    auto at = std::find_if(own->second.begin(), own->second.end(), [&](const auto& p) { return p.first == name; });
                    if (at != own->second.end()) at->second = number.number;
                    else own->second.emplace_back(name, number.number);
                }
            } else if (value.is_number() && check &&
                       std::any_of(check->params.begin(), check->params.end(), [&](const CheckParam& p) { return key == p.name; })) {
                auto at = std::find_if(rule->params.begin(), rule->params.end(), [&](const auto& p) { return p.first == key; });
                if (at != rule->params.end()) at->second = value.number;
                else rule->params.emplace_back(key, value.number);
            } else {
                load.errors.push_back(trf("%s: rule %s: unknown or wrong %s", value.where().c_str(), rule->id.c_str(), key.c_str()));
            }
        }
        if (rule == &fresh) {
            if (check)
                for (const auto& p : check->params)
                    if (!std::isnan(p.value) &&
                        std::none_of(fresh.params.begin(), fresh.params.end(), [&](const auto& q) { return q.first == p.name; }))
                        fresh.params.emplace_back(p.name, p.value);
            load.rules.push_back(std::move(fresh));
        }
    }
    return load;
}

RulesLoad load_rules(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        RulesLoad load;
        load.rules = default_rules();
        return load;
    }
    std::stringstream text;
    text << in.rdbuf();
    auto load = parse_rules(text.str());
    load.file_found = true;
    return load;
}

std::string write_rules(const std::vector<Rule>& rules) {
    std::string out;
    std::string known;
    for (const auto& c : check_table()) known += (known.empty() ? "" : ", ") + std::string(c.id);
    out += "// The tape's automatic analysis: its rules (docs/tape.md, \"Automatic analysis\").\n"
           "// An entry of a built-in id changes that rule; a new id with a check adds one.\n"
           "// Checks: " + known + ".\n"
           "// source: \"openrts\" (openRTS's own measure) or \"testers\" (as the testers who drive\n"
           "// for real told); severity: \"violation\", \"warning\" (a remark) or \"note\"; pending: its\n"
           "// thresholds wait for the testers' data.\n"
           "// kinds: [\"freight\", \"passenger\", \"multiple_unit\", \"other\"] only for those trains;\n"
           "// freight: { ... } its thresholds for one kind (pending: true in it: they may yet change; the kind: the\n"
           "// brake journal's, by the makeup, the number, the cars; or chosen for a tape without\n"
           "// it). A threshold with no number for the tape's kind keeps its rule silent.\n"
           "{\n  rules: [\n";
    for (const auto& r : rules) {
        out += "    { id: " + core::json5::quote(r.id) + ", check: " + core::json5::quote(r.check) + ", title: " + core::json5::quote(r.title) +
               ", source: " + core::json5::quote(source_name(r.source)) + ", severity: " + core::json5::quote(severity_name(r.severity)) +
               ", enabled: " + (r.enabled ? "true" : "false");
        if (r.pending) out += ", pending: true";
        for (const auto& [key, value] : r.params)
            if (!std::isnan(value)) out += ", " + core::json5::key(key) + ": " + core::json5::number(value);
        if (!r.kinds.empty()) {
            out += ", kinds: [";
            for (std::size_t k = 0; k < r.kinds.size(); ++k)
                out += (k ? ", " : "") + core::json5::quote(std::string(train_kind_id(r.kinds[k])));
            out += "]";
        }
        // Per kind: those given, and an empty place for each kind where the
        // check has thresholds with no built-in number.
        const auto* c = find_check(r.check);
        const bool open = c && std::any_of(c->params.begin(), c->params.end(), [](const CheckParam& p) { return std::isnan(p.value); });
        for (const auto kind : train_kinds) {
            const auto own = std::find_if(r.by_kind.begin(), r.by_kind.end(), [&](const auto& b) { return b.first == kind; });
            const bool given = own != r.by_kind.end() && !own->second.empty();
            const bool unsure = r.pending_for(kind);
            if (!given && !unsure && !(open && kind != TrainKind::other)) continue; // the three normed kinds' places
            out += ", " + std::string(train_kind_id(kind)) + ": {";
            if (unsure) out += " pending: true";
            if (given)
                for (std::size_t k = 0; k < own->second.size(); ++k)
                    out += (k || unsure ? ", " : " ") + core::json5::key(own->second[k].first) + ": " + core::json5::number(own->second[k].second);
            out += given || unsure ? " }" : "}";
        }
        out += " },\n";
    }
    out += "  ],\n}\n";
    return out;
}

bool save_rules(const std::filesystem::path& file, const std::vector<Rule>& rules, std::string& error) {
    std::error_code ignored;
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ignored);
    std::ofstream out(file, std::ios::binary);
    const auto text = write_rules(rules);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!out) {
        error = trf("cannot write %s", reinterpret_cast<const char*>(file.u8string().c_str()));
        return false;
    }
    return true;
}

std::vector<Finding> analyse(const TapeData& given, const std::vector<Rule>& rules) {
    // The journal's row in force at each line, once for every check.
    std::vector<std::size_t> by_line;
    TapeData data = given;
    if (!data.rows_by_line && data.journal && !data.journal->empty()) {
        by_line = journal_rows_by_line(*data.journal, data.records.size());
        data.rows_by_line = &by_line;
    }
    // The profile, for the checks of the brakes in the way.
    TapeProfile profile;
    if (!data.profile) {
        profile = tape_profile(data.records);
        data.profile = &profile;
    }
    std::vector<Finding> all;
    for (std::size_t k = 0; k < rules.size(); ++k) {
        if (!rules[k].enabled || !rules[k].applies_to(data.kind)) continue;
        const auto rule = rules[k].for_kind(data.kind);
        const auto* check = find_check(rule.check);
        if (!check || !check->find) continue;
        std::vector<Finding> found;
        check->find(data, rule, found);
        for (auto& f : found) {
            f.rule = k;
            if (f.last < f.line) f.last = f.line;
            all.push_back(std::move(f));
        }
    }
    std::stable_sort(all.begin(), all.end(), [](const Finding& a, const Finding& b) { return a.line < b.line; });
    return all;
}

std::string place_text(const TapeRecord& record, const double path) {
    if (record.ordinate >= 0.0f) {
        const double km = std::floor(static_cast<double>(record.ordinate));
        const int picket = static_cast<int>(std::floor((static_cast<double>(record.ordinate) - km) * 10.0)) + 1;
        return trf("%.0f km pk %d", km, (std::min)(picket, 10));
    }
    return trf("%.2f km from the start", path / 1000.0);
}

std::string duration_text(const std::size_t seconds) {
    char text[32];
    if (seconds >= 3600) {
        std::snprintf(text, sizeof text, "%zu:%02zu:%02zu", seconds / 3600, seconds % 3600 / 60, seconds % 60);
    } else {
        std::snprintf(text, sizeof text, "%zu:%02zu", seconds / 60, seconds % 60);
    }
    return text;
}

std::string clock_text(const std::int32_t t, const bool with_seconds) {
    const int day = static_cast<int>(((t % 86400) + 86400) % 86400);
    char text[16];
    if (with_seconds) {
        std::snprintf(text, sizeof text, "%02d:%02d:%02d", day / 3600, day % 3600 / 60, day % 60);
    } else {
        std::snprintf(text, sizeof text, "%02d:%02d", day / 3600, day % 3600 / 60);
    }
    return text;
}

// RTS's SignalAspect as lenta.xls's SignalType names it: 1 STOP_AND_PROCEED
// КЖ, 2 RESTRICTING Б, 3 and 5 Ж, 4 Ж-Ж, 6 and 7 З, 8 К; 0 is STOP or no
// signal (the line does not tell them apart).
const char* aspect_name(const std::uint32_t aspect) {
    switch (aspect) {
    case 0: return tr("R/-");
    case 1: return tr("RY");
    case 2: return tr("W");
    case 3:
    case 5: return tr("Y");
    case 4: return tr("YY");
    case 6:
    case 7: return tr("G");
    case 8: return tr("R");
    default: return "?";
    }
}

} // namespace openrts::tape
