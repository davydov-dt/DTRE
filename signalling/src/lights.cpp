// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// What a mast shows, by its lamps (include/openrts/signalling/lights.hpp).

#include <openrts/signalling/lights.hpp>

#include <openrts/ui/text.hpp>

#include <algorithm>

namespace openrts::signalling {

using ui::tr;

namespace {

// What it says of the next signal: closed, open at a reduced speed, open.
int next_word(const MastLights& l) {
    if (l.yellow_flashing > 0) return 1;
    if (l.green_flashing > 0) return 2;
    return l.green > 0 ? 3 : 0;
}

} // namespace

MastPermit permit_of(const MastLights& l) noexcept {
    if (l.yellow + l.yellow_flashing + l.green + l.green_flashing + l.stripe > 0) return MastPermit::train;
    if (l.white_flashing > 0) return MastPermit::invitation;
    return l.white > 0 ? MastPermit::shunting : MastPermit::closed;
}
int yellows(const MastLights& l) noexcept { return l.yellow + l.yellow_flashing; }

Seen seen_from(const MastLights& l) noexcept {
    if (permit_of(l) != MastPermit::train) return Seen::closed;
    return yellows(l) > 1 ? Seen::reduced : Seen::open;
}
const char* words_of(const Seen seen) {
    switch (seen) {
    case Seen::closed: return tr("closed (a signal seen)");
    case Seen::reduced: return tr("open, a reduced speed past it (a signal seen)");
    case Seen::open: return tr("open (a signal seen)");
    }
    return "?";
}

MastLights lights_of(const Aspect aspect) {
    using A = Aspect;
    switch (aspect) {
    case A::red: return {.red = 1};
    case A::yellow: return {.yellow = 1};
    case A::two_yellow: return {.yellow = 2};
    case A::two_yellow_flashing: return {.yellow = 1, .yellow_flashing = 1};
    case A::green: return {.green = 1};
    case A::white: return {.white = 1};
    case A::blue: return {.blue = 1};
    case A::invitation: return {.red = 1, .white_flashing = 1};
    case A::off: return {};
    case A::yellow_flashing: return {.yellow_flashing = 1};
    case A::yellow_white: return {.yellow = 1, .white = 1};
    case A::green_white: return {.green = 1, .white = 1};
    case A::two_yellow_white: return {.yellow = 2, .white = 1};
    case A::two_yellow_flashing_white: return {.yellow = 1, .white = 1, .yellow_flashing = 1};
    case A::three_yellow: return {.yellow = 3};
    case A::yellow_green: return {.yellow = 1, .green = 1};
    }
    return {};
}

MastLights joined(const MastLights& a, const MastLights& b) {
    MastLights l;
    l.red = (std::max)(a.red, b.red);
    l.yellow = (std::max)(a.yellow, b.yellow);
    l.green = (std::max)(a.green, b.green);
    l.white = (std::max)(a.white, b.white);
    l.blue = (std::max)(a.blue, b.blue);
    l.stripe = (std::max)(a.stripe, b.stripe);
    l.yellow_flashing = (std::max)(a.yellow_flashing, b.yellow_flashing);
    l.green_flashing = (std::max)(a.green_flashing, b.green_flashing);
    l.white_flashing = (std::max)(a.white_flashing, b.white_flashing);
    l.other = (std::max)(a.other, b.other);
    return l;
}

std::string lights_text(const MastLights& l) {
    std::string text;
    const auto add = [&](const int count, const char* word) {
        for (int i = 0; i < count; ++i) text += (text.empty() ? "" : " + ") + std::string(word);
    };
    add(l.red, tr("red (a light)"));
    add(l.yellow_flashing, tr("yellow flashing (a light)"));
    add(l.yellow, tr("yellow (a light)"));
    add(l.green_flashing, tr("green flashing (a light)"));
    add(l.green, tr("green (a light)"));
    add(l.stripe, tr("green stripe (a light)"));
    add(l.blue, tr("blue (a light)"));
    add(l.white_flashing, tr("white flashing (a light)"));
    add(l.white, tr("white (a light)"));
    add(l.other, tr("another colour (a light)"));
    return text.empty() ? std::string(tr("no lights")) : text;
}

std::string lights_key(const MastLights& l) {
    std::string text;
    const auto add = [&](const int count, const char* key) {
        for (int i = 0; i < count; ++i) text += (text.empty() ? "" : " ") + std::string(key);
    };
    add(l.red, "R");
    add(l.yellow_flashing, "Y*");
    add(l.yellow, "Y");
    add(l.green_flashing, "G*");
    add(l.green, "G");
    add(l.stripe, "stripe");
    add(l.blue, "B");
    add(l.white_flashing, "W*");
    add(l.white, "W");
    add(l.other, "?");
    return text.empty() ? "-" : text;
}

Difference difference(const MastLights& game, const MastLights& native) {
    if (game == native) return Difference::none;
    const auto a = permit_of(game), b = permit_of(native);
    if (a != b) return Difference::permission;
    if (a == MastPermit::closed) {
        // A closed mast's red or blue: which of the two it has is the mast's.
        return game.dark() == native.dark() ? Difference::none : Difference::lamps;
    }
    if (a != MastPermit::train) return Difference::lamps;
    if (yellows(game) != yellows(native) && (yellows(game) > 1 || yellows(native) > 1)) return Difference::speed;
    if ((game.stripe > 0) != (native.stripe > 0)) return Difference::speed;
    if (next_word(game) != next_word(native)) return Difference::next;
    return Difference::lamps;
}

MastLights lights_from(const std::string_view key) {
    MastLights l;
    std::size_t at = 0;
    while (at < key.size()) {
        const auto end = std::min(key.find(' ', at), key.size());
        const auto word = key.substr(at, end - at);
        at = end + 1;
        if (word == "R") ++l.red;
        else if (word == "Y*") ++l.yellow_flashing;
        else if (word == "Y") ++l.yellow;
        else if (word == "G*") ++l.green_flashing;
        else if (word == "G") ++l.green;
        else if (word == "stripe") ++l.stripe;
        else if (word == "B") ++l.blue;
        else if (word == "W*") ++l.white_flashing;
        else if (word == "W") ++l.white;
        else if (word == "?") ++l.other;
    }
    return l;
}

const char* key_of(const Difference d) {
    switch (d) {
    case Difference::none: return "none";
    case Difference::lamps: return "lamps";
    case Difference::next: return "next";
    case Difference::speed: return "speed";
    case Difference::permission: return "permission";
    }
    return "?";
}

Difference difference_from(const std::string_view key) noexcept {
    for (const auto d : {Difference::lamps, Difference::next, Difference::speed, Difference::permission})
        if (key == key_of(d)) return d;
    return Difference::none;
}

const char* words_of(const Difference d) {
    switch (d) {
    case Difference::none: return tr("the same");
    case Difference::lamps: return tr("other lamps");
    case Difference::next: return tr("another word of the next signal");
    case Difference::speed: return tr("another speed");
    case Difference::permission: return tr("one is open, the other closed");
    }
    return "?";
}

} // namespace openrts::signalling
