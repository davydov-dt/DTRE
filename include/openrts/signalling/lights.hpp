// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What a mast shows, by its lamps: the picture of the route's own signal and
// of the interlocking's aspect in the same words, and how far apart two
// pictures are (docs/server.md, "The two signallings compared"). Neither
// side is the right one.

#include <openrts/signalling/state.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace openrts::signalling {

// The heads of a mast light one set of lenses: of a colour lit by several
// heads the most any one of them lights.
struct MastLights {
    std::uint8_t red = 0, yellow = 0, green = 0, white = 0, blue = 0, stripe = 0;
    std::uint8_t yellow_flashing = 0, green_flashing = 0, white_flashing = 0;
    std::uint8_t other = 0;
    [[nodiscard]] bool dark() const noexcept { return *this == MastLights{}; }
    friend bool operator==(const MastLights&, const MastLights&) = default;
    friend auto operator<=>(const MastLights&, const MastLights&) = default;
};
[[nodiscard]] MastLights lights_of(Aspect aspect);
[[nodiscard]] MastLights joined(const MastLights& a, const MastLights& b);
// «Ж миг. + Ж», «К», «нет огней»: in the interface's language.
[[nodiscard]] std::string lights_text(const MastLights& lights);
// The same as a key of the journal's: "Y* Y", "R", "-"; and back (a word it does not know is left out).
[[nodiscard]] std::string lights_key(const MastLights& lights);
[[nodiscard]] MastLights lights_from(std::string_view key);

// What a picture lets past.
enum class MastPermit : std::uint8_t { closed, shunting, invitation, train };
[[nodiscard]] MastPermit permit_of(const MastLights& lights) noexcept;
[[nodiscard]] int yellows(const MastLights& lights) noexcept;

// What a train takes from a picture of the signal ahead of it: closed for it, open at a reduced speed past it, open.
[[nodiscard]] Seen seen_from(const MastLights& lights) noexcept;
[[nodiscard]] const char* words_of(Seen seen); // in the interface's language

// How far apart two pictures are, the worst first at the end.
enum class Difference : std::uint8_t {
    none,
    lamps,      // the same meaning by other lamps
    next,       // the same speed past it, another word about the next signal
    speed,      // another speed past it
    permission, // one lets a train (a shunting move) past, the other does not
};
[[nodiscard]] Difference difference(const MastLights& game, const MastLights& native);
[[nodiscard]] const char* key_of(Difference difference);
[[nodiscard]] Difference difference_from(std::string_view key) noexcept;
// In the interface's language: «один открыт, другой закрыт».
[[nodiscard]] const char* words_of(Difference difference);

} // namespace openrts::signalling
