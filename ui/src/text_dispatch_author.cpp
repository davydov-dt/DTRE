// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The dispatchers' consoles' texts: the signals' editor and the topology (sheets 38-45).

#include "text_dispatch_parts.hpp"

namespace openrts::ui {

std::span<const TextPair> dispatch_author_texts() {
    // The first text makes this a table:
    //     static constexpr TextPair texts[] = {
    //         {"English key", "Русский текст"},
    //     };
    //     return texts;
    return {};
}

} // namespace openrts::ui
