// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openrts::ui {

// The language of openRTS's interface (the viewer, the game, the server's
// window and messages and log). Russian by default (the content is
// mostly from the former USSR railways); English selectable, remembered in
// viewer_state.ini ("language").
enum class UiLanguage : unsigned char { russian, english };

void set_ui_language(UiLanguage language) noexcept;
[[nodiscard]] UiLanguage ui_language() noexcept;

// The text in the interface language. The key is the English text as it is
// written in the code; a "label##id" key keeps its id. Unknown text comes back
// as it is (also when it is not a literal).
[[nodiscard]] const char* tr(const char* english);

// tr() of a printf format, formatted (any length). The Russian text keeps
// the key's conversions in their order (tests/ui_text_test checks it).
// Clang checks each call's arguments against the key (-Wformat; MSVC does
// not for a function of ours: a "%s" given a number compiles and crashes).
#if defined(__clang__) || defined(__GNUC__)
[[nodiscard]] std::string trf(const char* english, ...) __attribute__((format(printf, 1, 2)));
#else
[[nodiscard]] std::string trf(const char* english, ...);
#endif

// Every key with its Russian text (the interface's and the server's
// messages; tests).
[[nodiscard]] std::vector<std::pair<std::string_view, std::string_view>> russian_texts();

// A name as a search compares it: its case folded, Cyrillic too, and the
// Cyrillic letters as the Latin ones typed for them, so "2es6" and "2эс6"
// both find "2ЭС6-114", "vl80" "ВЛ80с", "chs4" "ЧС4т". A name matches a
// search when search_form(name) contains search_form(typed).
[[nodiscard]] std::string search_form(std::string_view text);

} // namespace openrts::ui
