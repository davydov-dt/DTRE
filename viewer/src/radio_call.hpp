// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The radio call's sound (chat_window.cpp, docs/net.md, "The radio call",
// 2026-12-13): the tone of the locomotive radio station's "ДСП" button as
// RTS's locomotives play it (their cab sounds' "Радиостанция" stream:
// tchm_dcp.wav, 1400 Hz for 2.3 s then 900 Hz for 1.8 s), read from the
// installation (never shipped with openRTS); a mod's
// SOUND/OPENRTS/RADIO/radio_call.wav before it; with neither, a short
// two-tone call made here.

#include <cstdint>
#include <memory>
#include <string>

#include <openrts/audio/sound_bank.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/net/v2/messages.hpp>

namespace openrts::viewer {

// Who calls, as the chat and the console's notices show it: "Calling:
// Ivan, train 2104" (its number, its name after it or alone), "Calling:
// dispatcher D", "Calling: Ivan" (on foot); with `channel` (a server with
// the station radio's) the channel it came on after it.
[[nodiscard]] std::string radio_caller_text(const net::v2::RadioCall& call, bool channel = false);

// 1400 Hz for 0.5 s, then 900 Hz for 0.4 s, soft edges (the content's
// call's two tones, shorter).
[[nodiscard]] std::shared_ptr<const audio::AudioClip> make_radio_call_tone();

// The call's sound as above; `from` gets where it came from (a virtual
// path, or empty for the tone made here).
[[nodiscard]] std::shared_ptr<const audio::AudioClip> radio_call_sound(const std::shared_ptr<const core::Vfs>& vfs, std::string* from = nullptr);

} // namespace openrts::viewer
