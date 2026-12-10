#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace openrts::core {

// A path as UTF-8 text, for logs, messages and names. path::string()
// converts by the system's code page for programs and throws on a
// character it lacks: a Russian save's name, a Cyrillic folder on a Windows
// whose code page is not Cyrillic (testers 2026-12-09: F2 crashed the game).
[[nodiscard]] inline std::string path_text(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

[[nodiscard]] std::string_view module_name() noexcept;
// openRTS's version, CMake's project version ("0.4.2"): the update check
// compares it with the releases' tags.
[[nodiscard]] std::string_view version() noexcept;
// What kind of build this is, from CMake's OPENRTS_BUILD_LABEL: "nightly
// f1a6b90" for CI's nightly build (a push to master, its commit), empty
// for a version release or a local build.
[[nodiscard]] std::string_view build_label() noexcept;
// The version with the label for the windows' titles and the menu:
// "0.6.2 (nightly f1a6b90)", or "0.6.2".
[[nodiscard]] std::string version_text();

} // namespace openrts::core
