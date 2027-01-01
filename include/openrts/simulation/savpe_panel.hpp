// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/formats/cab_description.hpp>
#include <openrts/formats/rolling_stock.hpp>

// openRTS's САВПЭ, stage 3 (docs/savpe.md): the cab's screen, lamp and keys
// of the electric trains (ЭД4М, ЭД2Т and the others with the same САВПЭ),
// as the installed device shows them when it runs: its pages, its run
// screen's fields, its keys. It is drawn on the cab's own SCREEN display
// (USAVP_DISP) with the cab's font, so its texts are the font's alphabet:
// the lower-case letters are the font's capitals, "Х" an entry's empty
// place, "W" a full block.
namespace openrts::simulation {

// The САВПЭ's switches, lamp and screen as the .eng's AuxLibrary names them
// (its parameters USAVP_SW, USAVP_LAMP, USAVP_DISP, USAVP_START, USAVP_STB, USAVP_F1B ...
// USAVP_0B, USAVP_TRAIN): the same names on every train with this САВПЭ.
// -1: none.
struct SavpeControls {
    int power = -1;  // USAVP_SW: «САВПЭ Сеть»
    int lamp = -1;   // USAVP_LAMP: lit while it has power
    int screen = -1; // USAVP_DISP: its SCREEN display
    int go = -1;     // USAVP_STB: «ПУСК» on its keys
    // USAVP_START: «САВПЭ Пуск» on the desk (the cabs' ZT_00), the same ПУСК
    // (testers 2026-12-18 on the ЭД2Т: ПУСК pressed, no way counted).
    int go_desk = -1;
    int f1 = -1, f2 = -1;
    int limit = -1;  // OGRB: «ОГРАНИЧЕНИЕ»
    int extra = -1;  // DOPB: «ДОП.»
    int mode = -1;   // REGB: «РЕГ.»
    int test = -1;   // TESTB: «ТЕСТ»
    int pause = -1;  // PAUSB: «ПАУЗА»
    int minus = -1;  // MINB: «-»
    std::array<int, 10> digits{-1, -1, -1, -1, -1, -1, -1, -1, -1, -1}; // 0B .. 9B
    std::string train; // USAVP_TRAIN: the train's series its screen names (UTF-8)
    [[nodiscard]] bool any() const noexcept { return screen >= 0 || power >= 0; }
};
[[nodiscard]] SavpeControls savpe_controls(const std::vector<formats::EngineParameter>& parameters);

// An informer without a screen or keys of its own (docs/savpe.md): the same
// AuxLibrary with USAVP_MODE and none of the САВПЭ's (the ЭП2Д's). Its train
// number is the one entered on the КЛУБ, as the train's own screen shows it.
[[nodiscard]] bool savpe_informer(const std::vector<formats::EngineParameter>& parameters);
// The informer's button in its cab: the switch the .sd labels «ИНФОРМАТОР»
// (no parameter of the library names it, and nothing in RTS listens to it);
// -1: none.
[[nodiscard]] int informer_button(const formats::CabDescription& cab);
// Whether the cab's device is driven by a key (SavpeDevice::set_keyed): the
// САВПЭ's ПУСК on its keys or on the desk; in a cab with neither its screen
// nor its «Сеть», the informer's button (`informer_button`'s, -1: none),
// which works as ПУСК (a tester, 2026-12-28).
[[nodiscard]] bool savpe_keyed(const SavpeControls& controls, int informer_button = -1) noexcept;

// The number of such a train: which one entered on the КЛУБ is taken, once
// each time another is entered.
class InformerNumber {
public:
    // Each frame: the КЛУБ's number (0: none), the timetable's it goes by
    // now (0: none). Something to take: the number just entered.
    [[nodiscard]] std::optional<std::uint32_t> step(std::uint32_t entered, std::uint32_t going_by) noexcept;
    // Another train.
    void reset() noexcept { *this = {}; }

private:
    bool looked_ = false;
    std::uint32_t last_ = 0; // the number entered last, 0 none yet
};

enum class SavpeKey : std::uint8_t { go, f1, f2, limit, extra, mode, test, pause, minus, digit };

// What the screen shows of the train, each frame.
struct SavpePanelInputs {
    double clock{};               // the game's time of day, s
    float speed{};                // m/s
    float limit = -1.0f;          // m/s in force, the order's (simulation::without_tolerance), -1: none
    std::uint32_t aspect = 8;     // the cab's locomotive signal (Cabin::Signal: 0 К, 1 КЖ, 2 Б, 3-5 Ж, 6-7 З), 8: none
    float signal_distance = -1.0f; // m to the next signal, -1: none
    std::optional<double> place;  // the leading end in metres along the route (SavpeDevice's), none: not known
    std::optional<float> grade;   // under the train, per mille, + uphill the way it goes; none: not known
};
// The grade as the screen writes it: tenths, uphill without a sign, downhill
// with a minus (testers 2026-12-26).
[[nodiscard]] std::u16string savpe_grade_text(std::optional<float> grade);

// The device's screen and keys. Its pages as the installed one's: power on,
// some 10 s of its name with a blinking block, then the run screen (the
// installed one stops at «ошибка / нет файла / параметров» first; openRTS's
// has its parameters). F1 on the run screen goes through the entries, ДОП
// to the next: the driver's number, the date, the time, the route, the
// train, the stretch, a menu, back to the run screen. The digits fill the
// entry's empty places left to right. ТЕСТ turns the star of its bottom row
// on and off. ПУСК at a stop starts the count of the way to the next one
// (the installed one's and the real one's: without it the distance stands).
class SavpePanel {
public:
    static constexpr float boot_seconds = 9.5f;  // its name shown after power on
    static constexpr float blink_seconds = 0.5f; // the block's blink: shown, then not, each so long
    static constexpr std::size_t lines = 16;      // the screen's objects (the ЭД2Т's 15)
    static constexpr double passed_beyond = 200.0; // m past a stop's far end: gone from it (SavpeDevice::passed_beyond)
    static constexpr double passed_least = 50.0;
    static constexpr double start_reach = 1000.0; // m before the first stop still at it (SavpeDevice::start_reach)
    enum class Page : std::uint8_t { off, boot, run, staff, date, time, route, train, stretch, menu };

    explicit SavpePanel(std::string_view train_series = {});

    // The «Сеть» switch, each frame.
    void set_power(bool on);
    // Whether the cab has its ПУСК (USAVP_STB or USAVP_START): with it the
    // screen counts no way to the next stop, nor the time to it, before the
    // first ПУСК since the power came (the way 0, no times: "*", "00:00*";
    // 2026-12-20, testers: "it worked before ПУСК, the distance shown at
    // once, the time counted"); each ПУСК, the first too, counts both from
    // there. A train chosen and standing at a stop: the time to its
    // departure, ПУСК or not (a tester, 2026-12-31). Until 2026-12-28
    // the first gave the welcome alone (SavpeDevice::go) and a second one was
    // needed to count; a tester: one press does both. Without the key: as
    // before.
    void set_keyed(bool keyed) noexcept { keyed_ = keyed; }
    // A key pressed. True: the device takes it as ПУСК (on the run screen,
    // with power): SavpeDevice::go.
    bool press(SavpeKey key, int digit = 0);
    // The first ПУСК since the power came (or no ПУСК key).
    [[nodiscard]] bool started() const noexcept { return !keyed_ || started_; }
    void update(float dt, const SavpePanelInputs& in);

    // The stops it counts the way to (the device's: metres along the
    // route of each one's far end, its platform's length) and the
    // timetable's times at them (s of the day, -1 none: the first's
    // arrival, the last's departure; empty: no timetable); the train and
    // the route as a timetable gives them.
    void set_stops(std::vector<double> along, std::vector<double> lengths, std::vector<double> arrival = {},
                   std::vector<double> departure = {});
    // Another path for the same train (SavpeDevice::carry_on): its ПУСК
    // stays pressed, the way it counts goes on to the stop next after those
    // behind it. `were`: which of its stops till now each one is, -1 none.
    void change_stops(std::vector<double> along, std::vector<double> lengths, std::vector<double> arrival,
                      std::vector<double> departure, const std::vector<int>& were);
    // The same stops, their platforms where the train really goes
    // (SavpeDevice::set_platforms): the count goes on.
    void move_stops(const std::vector<double>& along, std::vector<double> lengths) {
        if (along.size() != along_.size() || lengths.size() != along.size()) return;
        along_ = along;
        lengths_ = std::move(lengths);
    }
    void set_train(std::uint32_t number) noexcept { train_ = number; }
    void set_route(int route) noexcept { route_ = route; }
    // The dates of its date page («dd.mm.yy»): today's and its base's.
    void set_dates(std::string_view today, std::string_view base);

    [[nodiscard]] bool powered() const noexcept { return page_ != Page::off; }
    // ТЕСТ's pause, its star on the run screen: "следующая" waits while it
    // is on (SavpeDevice::set_paused, testers 2026-12-21).
    [[nodiscard]] bool paused() const noexcept { return star_; }
    [[nodiscard]] Page page() const noexcept { return page_; }
    [[nodiscard]] const std::array<std::u16string, lines>& texts() const noexcept { return texts_; }
    [[nodiscard]] std::uint32_t train() const noexcept { return train_; }
    [[nodiscard]] int route() const noexcept { return route_; }
    [[nodiscard]] bool counting() const noexcept { return counting_; }
    // The train's number entered on the keys since the last call (the game
    // takes the timetable saved under it), else none.
    [[nodiscard]] std::optional<std::uint32_t> take_entered_train() noexcept;
    // The device's time of day (the game's, moved by the time entered).
    [[nodiscard]] double clock(double game_clock) const noexcept;

private:
    void start_entry(Page page);
    void commit_entry();
    void show(const SavpePanelInputs& in);
    // At stop `i` (by its platform, as the device takes it: SavpeDevice).
    [[nodiscard]] bool at_stop(std::size_t i, double at) const noexcept;
    // How far past stop i's far end it is still at it (SavpeDevice::beyond).
    [[nodiscard]] double beyond(std::size_t i) const noexcept;

    std::u16string series_;
    Page page_ = Page::off;
    float since_ = 0.0f; // s on this page (the boot's, the blink's)
    std::array<std::u16string, lines> texts_;
    std::u16string entry_;  // the entry's place holders and digits (line 13)
    std::uint32_t staff_ = 0, train_ = 0, stretch_ = 0;
    int route_ = 0;
    double clock_offset_ = 0.0;
    double last_clock_ = 0.0;
    std::optional<double> last_place_;
    bool star_ = true; // ТЕСТ's
    std::optional<std::uint32_t> entered_train_;
    std::u16string today_ = u"11.12.21", base_ = u"10.12.21";
    std::vector<double> along_, lengths_, arrival_, departure_;
    bool counting_ = false;
    std::size_t target_ = 0;
    bool keyed_ = false;
    bool started_ = false;
};

// The series as the screen writes it: lower case (the font's capitals),
// UTF-8 in.
[[nodiscard]] std::u16string savpe_screen_text(std::string_view utf8);

} // namespace openrts::simulation
