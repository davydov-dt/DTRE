// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/savpe_panel.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

#include <openrts/simulation/signal_reading.hpp>

namespace openrts::simulation {

namespace {

[[nodiscard]] std::string upper_ascii(std::string_view s) {
    std::string out(s);
    for (auto& c : out)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return out;
}

[[nodiscard]] std::u16string ascii16(std::string_view s) { return {s.begin(), s.end()}; }

[[nodiscard]] std::u16string number16(const long long n) { return ascii16(std::to_string(n)); }

// hh:mm:ss (or hh:mm) of a time of day.
[[nodiscard]] std::u16string clock16(const double seconds, const bool with_seconds) {
    auto s = static_cast<long long>(std::floor(seconds));
    s = ((s % 86400) + 86400) % 86400;
    char text[16];
    if (with_seconds) std::snprintf(text, sizeof text, "%02lld:%02lld:%02lld", s / 3600, s / 60 % 60, s % 60);
    else std::snprintf(text, sizeof text, "%02lld:%02lld", s / 3600, s / 60 % 60);
    return ascii16(text);
}

// The empty places of an entry (line 13): "Х" and "х".
[[nodiscard]] bool place_holder(const char16_t c) noexcept { return c == u'Х' || c == u'х'; }

// The locomotive signal's letter: к (К, КЖ), б (Б), ж (Ж), з (З).
[[nodiscard]] std::u16string signal_letter(const std::uint32_t aspect) {
    switch (cab_light(aspect)) {
    case CabLight::red:
    case CabLight::red_yellow: return u"к";
    case CabLight::white: return u"б";
    case CabLight::yellow: return u"ж";
    case CabLight::green: return u"з";
    case CabLight::none: break;
    }
    return {};
}

} // namespace

std::u16string savpe_grade_text(const std::optional<float> grade) {
    // Rounded first: no "-0.0".
    const long tenths = grade && std::isfinite(*grade) ? std::lround(std::clamp(*grade, -999.0f, 999.0f) * 10.0f) : 0L;
    char text[16];
    std::snprintf(text, sizeof text, "%s%ld.%ld", tenths < 0 ? "-" : "", std::abs(tenths) / 10, std::abs(tenths) % 10);
    return ascii16(text);
}

SavpeControls savpe_controls(const std::vector<formats::EngineParameter>& parameters) {
    SavpeControls c;
    for (const auto& p : parameters) {
        // All of them USAVP_<name> (the ЭД4М's .eng has its ИТП's keys
        // beside them, ITP_<name>).
        auto name = upper_ascii(p.name);
        if (!name.starts_with("USAVP_")) continue;
        name.erase(0, 6);
        const int id = static_cast<int>(std::lround(p.value));
        if (name == "SW") c.power = id;
        else if (name == "LAMP") c.lamp = id;
        else if (name == "DISP") c.screen = id;
        else if (name == "STB") c.go = id;
        else if (name == "START") c.go_desk = id;
        else if (name == "F1B") c.f1 = id;
        else if (name == "F2B") c.f2 = id;
        else if (name == "OGRB") c.limit = id;
        else if (name == "DOPB") c.extra = id;
        else if (name == "REGB") c.mode = id;
        else if (name == "TESTB") c.test = id;
        else if (name == "PAUSB") c.pause = id;
        else if (name == "MINB") c.minus = id;
        else if (name == "TRAIN") c.train = p.text;
        else if (name.size() == 2 && name[0] >= '0' && name[0] <= '9' && name[1] == 'B') c.digits[static_cast<std::size_t>(name[0] - '0')] = id;
    }
    return c;
}

bool savpe_informer(const std::vector<formats::EngineParameter>& parameters) {
    if (savpe_controls(parameters).any()) return false;
    return std::any_of(parameters.begin(), parameters.end(),
                       [](const auto& p) { return upper_ascii(p.name) == "USAVP_MODE" && std::lround(p.value) != 0; });
}

int informer_button(const formats::CabDescription& cab) {
    for (const auto& s : cab.switches) {
        auto label = core::fold_case(s.hint);
        while (!label.empty() && label.back() == ' ') label.pop_back();
        label.erase(0, label.find_first_not_of(' ') == std::string::npos ? label.size() : label.find_first_not_of(' '));
        if (label == "информатор") return static_cast<int>(s.id);
    }
    return -1;
}

bool savpe_keyed(const SavpeControls& controls, const int informer_button) noexcept {
    return controls.go >= 0 || controls.go_desk >= 0 || (!controls.any() && informer_button >= 0);
}

std::optional<std::uint32_t> InformerNumber::step(const std::uint32_t entered, const std::uint32_t going_by) noexcept {
    const bool first = !std::exchange(looked_, true);
    // None entered (the other cab's КЛУБ, one just switched on): the train
    // goes on by what it had.
    if (entered == 0 || entered == last_) return std::nullopt;
    last_ = entered;
    // A saved game's: its timetable is taken with it, whatever the КЛУБ has.
    if (entered == going_by || (first && going_by != 0)) return std::nullopt;
    return entered;
}

std::u16string savpe_screen_text(const std::string_view utf8) {
    std::u16string out;
    for (std::size_t i = 0; i < utf8.size();) {
        const auto c = static_cast<unsigned char>(utf8[i]);
        char32_t code = c;
        std::size_t n = 1;
        if (c >= 0xF0 && i + 3 < utf8.size()) {
            code = ((c & 0x07u) << 18) | ((utf8[i + 1] & 0x3Fu) << 12) | ((utf8[i + 2] & 0x3Fu) << 6) | (utf8[i + 3] & 0x3Fu);
            n = 4;
        } else if (c >= 0xE0 && i + 2 < utf8.size()) {
            code = ((c & 0x0Fu) << 12) | ((utf8[i + 1] & 0x3Fu) << 6) | (utf8[i + 2] & 0x3Fu);
            n = 3;
        } else if (c >= 0xC0 && i + 1 < utf8.size()) {
            code = ((c & 0x1Fu) << 6) | (utf8[i + 1] & 0x3Fu);
            n = 2;
        }
        i += n;
        if (code >= 0x0410 && code <= 0x042F) code += 0x20;          // А-Я: the font's capitals are the lower case
        else if (code == 0x0401 || code == 0x0451) code = 0x0435;    // Ё, ё: е (the font has no ё)
        else if (code >= 'A' && code <= 'Z') code += 'a' - 'A';
        if (code <= 0xFFFF) out.push_back(static_cast<char16_t>(code));
    }
    return out;
}

SavpePanel::SavpePanel(const std::string_view train_series) : series_(savpe_screen_text(train_series)) {}

void SavpePanel::set_power(const bool on) {
    if (on == powered()) return;
    page_ = on ? Page::boot : Page::off;
    since_ = 0.0f;
    counting_ = false;
    started_ = false;
    // ТЕСТ's star lit at power on: the pause, taken off by ТЕСТ when the
    // train is to leave its first stop (testers 2026-12-21, the old one's).
    if (on) star_ = true;
    entry_.clear();
    for (auto& t : texts_) t.clear();
}

void SavpePanel::set_stops(std::vector<double> along, std::vector<double> lengths, std::vector<double> arrival,
                           std::vector<double> departure) {
    along_ = std::move(along);
    lengths_ = std::move(lengths);
    lengths_.resize(along_.size(), 0.0);
    arrival_ = std::move(arrival);
    departure_ = std::move(departure);
    if (arrival_.size() != along_.size() || departure_.size() != along_.size()) {
        arrival_.clear();
        departure_.clear();
    }
    counting_ = false;
    started_ = false;
}

void SavpePanel::change_stops(std::vector<double> along, std::vector<double> lengths, std::vector<double> arrival,
                              std::vector<double> departure, const std::vector<int>& were) {
    const bool counting = counting_, started = started_;
    std::size_t target = 0;
    for (std::size_t i = 0; i < were.size(); ++i)
        if (were[i] >= 0 && static_cast<std::size_t>(were[i]) < target_) target = i + 1;
    set_stops(std::move(along), std::move(lengths), std::move(arrival), std::move(departure));
    started_ = started;
    target_ = target;
    counting_ = counting && target_ < along_.size();
    last_place_.reset(); // metres of the path before
}

void SavpePanel::set_dates(const std::string_view today, const std::string_view base) {
    today_ = ascii16(today);
    base_ = ascii16(base);
}

bool SavpePanel::at_stop(const std::size_t i, const double at) const noexcept {
    if (i >= along_.size()) return false;
    const double length = (std::max)(i < lengths_.size() ? lengths_[i] : 0.0, 50.0);
    const double from = along_[i] - length - 20.0 - (i == 0 ? start_reach : 0.0);
    return at >= from && at <= along_[i] + beyond(i);
}

double SavpePanel::beyond(const std::size_t i) const noexcept {
    if (i + 1 >= along_.size()) return passed_beyond;
    const double next_from = along_[i + 1] - (std::max)(i + 1 < lengths_.size() ? lengths_[i + 1] : 0.0, 50.0) - 20.0;
    return std::clamp(next_from - along_[i], passed_least, passed_beyond);
}

std::optional<std::uint32_t> SavpePanel::take_entered_train() noexcept {
    const auto out = entered_train_;
    entered_train_.reset();
    return out;
}

double SavpePanel::clock(const double game_clock) const noexcept {
    const double t = std::fmod(game_clock + clock_offset_, 86400.0);
    return t < 0.0 ? t + 86400.0 : t;
}

void SavpePanel::start_entry(const Page page) {
    page_ = page;
    since_ = 0.0f;
    switch (page) {
    case Page::staff: entry_ = u"ХХХхх"; break;
    case Page::date: entry_ = u"деньХХмесХХгодХХ"; break;
    case Page::time: entry_ = u"ХХ:ХХ"; break;
    case Page::route: entry_ = u"Хх"; break;
    case Page::train: entry_ = u"ХХХХ"; break;
    case Page::stretch: entry_ = u"Ххх"; break;
    default: entry_.clear(); break;
    }
}

void SavpePanel::commit_entry() {
    std::string digits;
    for (const auto c : entry_)
        if (c >= u'0' && c <= u'9') digits.push_back(static_cast<char>(c));
    const bool given = !digits.empty();
    const auto number = given ? static_cast<std::uint32_t>(std::stoul(digits.substr(0, 9))) : 0u;
    switch (page_) {
    case Page::staff:
        if (given) staff_ = number;
        start_entry(Page::date);
        break;
    case Page::date: start_entry(Page::time); break; // the date is the computer's
    case Page::time:
        if (digits.size() == 4) {
            const int hours = std::stoi(digits.substr(0, 2)), minutes = std::stoi(digits.substr(2, 2));
            if (hours < 24 && minutes < 60) {
                double offset = hours * 3600.0 + minutes * 60.0 - std::fmod(last_clock_, 86400.0);
                offset = std::fmod(offset, 86400.0);
                if (offset > 43200.0) offset -= 86400.0;
                if (offset < -43200.0) offset += 86400.0;
                clock_offset_ = offset;
            }
        }
        start_entry(Page::route);
        break;
    case Page::route:
        if (given) route_ = static_cast<int>(number);
        start_entry(Page::train);
        break;
    case Page::train:
        if (given) {
            train_ = number;
            entered_train_ = number;
        }
        start_entry(Page::stretch);
        break;
    case Page::stretch:
        if (given) stretch_ = number;
        start_entry(Page::menu);
        break;
    default: break;
    }
}

bool SavpePanel::press(const SavpeKey key, const int digit) {
    if (page_ == Page::off || page_ == Page::boot) return false;
    if (page_ == Page::run) {
        if (key == SavpeKey::f1) {
            start_entry(Page::staff);
        } else if (key == SavpeKey::test) {
            star_ = !star_;
        } else if (key == SavpeKey::go) {
            // ПУСК: the way from the stop it stands at to the next one (or
            // between two, to the one ahead). The first since the power came
            // as any: the welcome is the device's (SavpeDevice::go).
            started_ = true;
            counting_ = false;
            if (last_place_) {
                std::optional<std::size_t> here;
                for (std::size_t i = 0; i < along_.size(); ++i)
                    if (at_stop(i, *last_place_)) here = i;
                target_ = here ? *here + 1 : along_.size();
                if (!here)
                    for (std::size_t i = 0; i < along_.size(); ++i)
                        if (along_[i] > *last_place_) {
                            target_ = i;
                            break;
                        }
                counting_ = target_ < along_.size();
            }
            return true;
        }
        return false;
    }
    if (page_ == Page::menu) {
        if (key == SavpeKey::extra) {
            page_ = Page::run;
            entry_.clear();
        }
        return false;
    }
    if (key == SavpeKey::digit && digit >= 0 && digit <= 9) {
        for (auto& c : entry_)
            if (place_holder(c)) {
                c = static_cast<char16_t>(u'0' + digit);
                break;
            }
    } else if (key == SavpeKey::extra) {
        commit_entry();
    }
    return false;
}

void SavpePanel::update(const float dt, const SavpePanelInputs& in) {
    last_clock_ = in.clock;
    last_place_ = in.place;
    if (page_ == Page::off) return;
    since_ += dt;
    if (page_ == Page::boot && since_ >= boot_seconds) {
        page_ = Page::run;
        since_ = 0.0f;
    }
    // Past the stop it counted to: the count stands at 0 till the next ПУСК.
    if (counting_ && (target_ >= along_.size() || (in.place && *in.place > along_[target_] + beyond(target_)))) counting_ = false;
    show(in);
}

void SavpePanel::show(const SavpePanelInputs& in) {
    for (auto& t : texts_) t.clear();
    auto& t = texts_;
    const double now = clock(in.clock);
    switch (page_) {
    case Page::off: return;
    case Page::boot:
        t[11] = u"савпэ мвпс";
        if (std::fmod(since_, 2.0f * blink_seconds) < blink_seconds) t[14] = u"W";
        return;
    case Page::staff:
        t[11] = u"таб.номер- " + number16(staff_);
        t[13] = entry_;
        return;
    case Page::date:
        t[11] = u"дата - " + today_;
        t[12] = u"базы - " + base_;
        t[13] = entry_;
        return;
    case Page::time:
        t[11] = u"время    отклон.";
        t[12] = clock16(now, false) + u"    от расп";
        t[13] = entry_;
        return;
    case Page::route:
        t[11] = u"маршрут-" + number16(route_);
        t[13] = entry_;
        return;
    case Page::train:
        t[11] = u"поезд-" + (train_ ? number16(train_) : std::u16string(u"мнвр")) + u"  " + series_;
        t[13] = entry_;
        return;
    case Page::stretch:
        t[11] = u"перегон-" + number16(arrival_.empty() || along_.empty() ? 0 : static_cast<long long>(along_.size() - 1));
        t[13] = entry_;
        return;
    case Page::menu:
        t[11] = u"1-настройка";
        t[12] = u"2-режим";
        return;
    case Page::run: break;
    }
    // The run screen: the time and the speed; with a train chosen the
    // rest (the installed one's, as it shows them).
    t[0] = clock16(now, true);
    t[2] = number16(std::lround(std::abs(in.speed) * 3.6f));
    if (!train_) {
        t[4] = u"0";
        t[9] = u"     *";
        return;
    }
    const auto kmh = [](const double v) { return number16(std::lround(v * 3.6)); };
    if (in.limit > 0.0f) t[1] = kmh(in.limit);
    if (star_) t[3] = u"*";
    t[4] = u"0";
    if (counting_ && in.place && target_ < along_.size()) t[4] = number16((std::max)(0L, std::lround((along_[target_] - *in.place) / 100.0)));
    t[5] = savpe_grade_text(in.grade);
    t[6] = signal_letter(in.aspect);
    t[7] = in.signal_distance >= 0.0f ? number16((std::min)(9999L, std::lround(in.signal_distance))) : std::u16string(u"0");
    // The timetable: the time left to the departure (standing at a stop)
    // or to the arrival at the next one, the star when late, the speed it
    // takes to be there in time.
    t[8] = u"*";
    t[9] = u"00:00*";
    if (in.limit > 0.0f) t[10] = kmh(in.limit);
    if (arrival_.empty() || !in.place) return;
    const double at = *in.place;
    const bool standing = std::abs(in.speed) < 0.3f;
    double due = -1.0, way = 0.0;
    std::optional<std::size_t> here;
    if (standing)
        for (std::size_t i = 0; i < along_.size(); ++i)
            if (at_stop(i, at)) here = i;
    // The train chosen, at a stop: the time to its departure, ПУСК pressed
    // there or not (ПУСК shows the way to the next one at once; the time to
    // it comes once the train has left: a tester, 2026-12-31). Before the
    // first ПУСК none on the way (as without a timetable).
    if (here) {
        due = departure_[*here];
    } else if (!started()) {
        return;
    } else {
        for (std::size_t i = 0; i < along_.size(); ++i)
            if (along_[i] > at) {
                due = arrival_[i];
                way = along_[i] - at;
                break;
            }
    }
    if (due < 0.0) {
        t[8].clear();
        return;
    }
    double left = due - now;
    if (left > 43200.0) left -= 86400.0;
    if (left < -43200.0) left += 86400.0;
    const bool late = left < 0.0;
    if (!late) t[8].clear();
    const auto shown = static_cast<long long>(std::floor((std::max)(0.0, left)));
    char text[16];
    std::snprintf(text, sizeof text, "%02lld:%02lld*", (std::min)(99LL, shown / 60), shown % 60);
    t[9] = ascii16(text);
    if (!late && way > 0.0 && left >= 1.0) {
        double v = way / left;
        if (in.limit > 0.0f) v = (std::min)(v, static_cast<double>(in.limit));
        t[10] = kmh(v);
    }
}

} // namespace openrts::simulation
