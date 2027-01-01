// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// openRTS's own (the new renderer; docs/experimental-effects.md, "The lamps
// warm up and cool down"): a signal's lamp as its filament burns. What a
// signal shows changes at once, as the signalling has it (signal_reading.hpp);
// here only the picture follows: a filament is warmed by the current and
// cools by what it radiates.
//
//   dx/dt = (current x^-1.2 - x^5) / filament_seconds
//
// x its temperature over the burning one's: tungsten's resistance grows as
// T^1.2, what it radiates as T^5. Its light in red, green and blue by Wien's
// law, so a lamp going out turns yellow and red by itself.
//
// How long: the heat a filament holds over the power it takes, 0.17 s for a
// 12 V 15 W lamp and 0.23 s for a 25 W one (the ЖС12-15 and ЖС12-25 of
// signals; worked out from tungsten's resistance, heat and radiation at the
// lamp's power). With 0.2 s the light is first seen after some 45 ms, is nine
// tenths there after 160; going out, its red is a tenth after 75 ms, a
// hundredth after 210 and a thousandth after 430.
// Measured on a car's stop lamp, near in power: seen after some 50 ms, nine
// tenths after some 250 (arXiv 2010.10584).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include <glm/vec3.hpp>

namespace openrts::renderer {

inline constexpr float filament_seconds = 0.2f;
inline constexpr float filament_kelvin = 2600.0f; // burning: 9 lm/W
inline constexpr float filament_cold = 0.11f;     // 290 K of them

// A filament's temperature `elapsed` s on, with the current or without.
[[nodiscard]] inline float filament_after(float heat, const bool current, float elapsed) noexcept {
    heat = std::clamp(heat, filament_cold, 1.0f);
    if (!(elapsed > 0.0f)) return heat;
    if (!current) { // solved: x^-4 grows evenly
        const float square = heat * heat;
        return (std::max)(1.0f / std::sqrt(std::sqrt(1.0f / (square * square) + 4.0f * elapsed / filament_seconds)), filament_cold);
    }
    if (elapsed >= 4.0f * filament_seconds) return 1.0f;
    // By steps of 4 ms at most, each by its middle; the last thousandth done.
    const int steps = static_cast<int>(std::ceil(elapsed / 0.004f));
    const float step = elapsed / static_cast<float>(steps) / filament_seconds;
    const auto rate = [](const float x) {
        const float square = x * x;
        return std::pow(x, -1.2f) - square * square * x;
    };
    for (int i = 0; i < steps && heat < 1.0f; ++i) {
        const float middle = (std::min)(heat + 0.5f * step * rate(heat), 1.0f);
        heat = (std::min)(heat + step * rate(middle), 1.0f);
        if (heat > 0.9995f) heat = 1.0f;
    }
    return heat;
}

// Its light over the burning one's, in a screen's red, green and blue
// (linear): 1 burning.
[[nodiscard]] inline glm::vec3 filament_light(const float heat) noexcept {
    if (heat >= 1.0f) return glm::vec3{1.0f};
    // Wien: 14388 um K over the wavelength (0.61, 0.55, 0.465 um) and the
    // burning filament's temperature.
    constexpr float red = 14388.0f / (0.61f * filament_kelvin), green = 14388.0f / (0.55f * filament_kelvin),
                    blue = 14388.0f / (0.465f * filament_kelvin);
    const float cooler = 1.0f - 1.0f / (std::max)(heat, filament_cold);
    return {std::exp(red * cooler), std::exp(green * cooler), std::exp(blue * cooler)};
}

// Dark: of a lens at a three-thousandth of its light nothing is seen.
[[nodiscard]] inline bool filament_dark(const float heat) noexcept { return heat < 0.53f; }

// The lamps of the signals' masts, each with its filament. A mast's lamps
// are stepped where it is drawn, once a frame however often it is asked for.
// One that was not drawn in the frame before (come into the distance, a tile
// just loaded, the eye moved elsewhere) has its lamps as they burn, none
// lighting up. The game standing still, its lamps do too.
class SignalFilaments {
public:
    struct Lamp {
        float heat = filament_cold;
        bool burns = false;  // now: set before step()
        bool burned = false; // at the last step
    };
    struct Mast {
        std::vector<Lamp> lamps;
        std::uint64_t frame = 0; // last stepped in
    };

    // A frame, `elapsed` s of the game's time after the one before. Not
    // `gradual`: every lamp at once as it burns.
    void begin(const float elapsed, const bool gradual) noexcept {
        ++frame_;
        elapsed_ = (std::max)(elapsed, 0.0f);
        at_once_ = !gradual || settling_ > 0.0f;
        settling_ = (std::max)(settling_ - elapsed_, 0.0f);
    }
    // For `seconds` of the game's every lamp at once as it burns: a game
    // loaded, a server's state taken, whose signals are found again.
    void settle(const float seconds = 1.0f) noexcept { settling_ = (std::max)(settling_, seconds); }
    // Whether a lamp may be other than it burns (else: as before the filaments).
    [[nodiscard]] bool gradual() const noexcept { return !at_once_; }

    void step(Mast& mast) const noexcept {
        if (mast.frame == frame_) return;
        const bool seen = mast.frame + 1 == frame_ && !at_once_;
        mast.frame = frame_;
        for (auto& lamp : mast.lamps) {
            const float rest = lamp.burns ? 1.0f : filament_cold;
            // The current came or went somewhere in this frame: half of it
            // (a frame of 0.1 s would show the change half gone by).
            const float current = lamp.burns == lamp.burned ? elapsed_ : 0.5f * elapsed_;
            lamp.burned = lamp.burns;
            if (lamp.heat == rest) continue; // nearly all of them, nearly always
            lamp.heat = seen ? filament_after(lamp.heat, lamp.burns, current) : rest;
            // Long dark: cold (lit again it is seen 5 ms later than it would be).
            if (!lamp.burns && lamp.heat < 0.3f) lamp.heat = filament_cold;
        }
    }

private:
    std::uint64_t frame_ = 1; // a mast's 0: never
    float elapsed_ = 0.0f;
    float settling_ = 0.0f;
    bool at_once_ = true;
};

} // namespace openrts::renderer
