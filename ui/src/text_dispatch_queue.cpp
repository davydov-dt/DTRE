// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The dispatchers' consoles' texts: the queue, the switches, the big station and the views (sheets 13-19, 46, 47, 49).

#include "text_dispatch_parts.hpp"

namespace openrts::ui {

std::span<const TextPair> dispatch_queue_texts() {
    // The first text makes this a table:
    //     static constexpr TextPair texts[] = {
    //         {"English key", "Русский текст"},
    //     };
    //     return texts;
    return {};
}

} // namespace openrts::ui
