// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The dispatcher's approach bell (docs/server.md, "The dispatcher's
// console (in the game)", 2026-12-10): half a second of an electric bell
// (its hammer striking a small gong some 22 times a second), rung at the
// console as a train takes an approach section of a station (0x45DC). The
// content's SOUND/OPENRTS/CONSOLE/approach_bell.wav (a mod's) when there,
// else this one. The section right before the home signal (the signal in
// front of it passed) has a bell of its own, approach_bell_home.wav or
// made: three short rings of a lower gong (testers, 2026-12-09).

#include <cstdint>
#include <memory>

#include <openrts/audio/sound_bank.hpp>

namespace openrts::viewer {

[[nodiscard]] std::shared_ptr<const audio::AudioClip> make_approach_bell(std::uint32_t seed = 1);
[[nodiscard]] std::shared_ptr<const audio::AudioClip> make_home_bell(std::uint32_t seed = 1);

} // namespace openrts::viewer
