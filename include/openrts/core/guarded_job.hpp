// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <exception>
#include <string>
#include <utility>

namespace openrts::core {

// A worker's job whose throw (no memory, a file system error, a parser's)
// becomes its own failed result: `failed(what)` makes it from the
// exception's text. Unguarded, the future's get() throws it again on the
// main thread and the game ends with 0xE06D7363 (testers: a network game's
// loading ended so on 2026-12-05 and 2026-12-15). A failed result is what
// the job gives for a file it cannot read, so its users already take it.
template <class Job, class Failed>
[[nodiscard]] auto guarded_job(Job&& job, Failed&& failed) -> decltype(std::forward<Job>(job)()) {
    try {
        return std::forward<Job>(job)();
    } catch (const std::exception& e) {
        return std::forward<Failed>(failed)(std::string(e.what()));
    } catch (...) {
        return std::forward<Failed>(failed)(std::string("an exception of an unknown type"));
    }
}

} // namespace openrts::core
