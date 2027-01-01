// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::core {

// A path as UTF-8 text, for logs, messages and names. path::string()
// converts by the system's code page for programs and throws on a
// character it lacks: a Russian save's name, a Cyrillic folder on a Windows
// whose code page is not Cyrillic (testers 2026-12-09: F2 crashed the game).
[[nodiscard]] inline std::string path_text(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

// UTF-8 text as a path, path_text's reverse: path(std::string) converts
// by the code page for programs, which garbles Cyrillic.
[[nodiscard]] inline std::filesystem::path utf8_path(const std::string_view text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

// The program's command line as UTF-8. Windows hands main() the code page
// for programs, which loses names such as "Куосс-Яурэ" (a players' route,
// 2026-12-11: openrts-track-check found "No .tdb in ROUTES/?????-????");
// elsewhere argv as it is.
[[nodiscard]] std::vector<std::string> utf8_arguments(int argc, char** argv);
// utf8_arguments in place of main()'s argc and argv, for a program that
// reads them as they are: `core::Utf8CommandLine command_line(argc, argv);`
// first in main(). They point into it while it lives.
class Utf8CommandLine {
public:
    Utf8CommandLine(int& argc, char**& argv) : text_(utf8_arguments(argc, argv)) {
        for (auto& argument : text_) pointers_.push_back(argument.data());
        pointers_.push_back(nullptr);
        argc = static_cast<int>(text_.size());
        argv = pointers_.data();
    }
    Utf8CommandLine(const Utf8CommandLine&) = delete;
    Utf8CommandLine& operator=(const Utf8CommandLine&) = delete;

private:
    std::vector<std::string> text_;
    std::vector<char*> pointers_;
};
// The console's output in UTF-8 on Windows, so the names a program prints
// read as they are (output redirected to a file is UTF-8 either way).
void utf8_console();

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
