// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/ui/fonts.hpp>

#include <openrts/core/system_fonts.hpp>
#include <openrts/ui/text.hpp>

#include <initializer_list>
#include <iostream>

#include <imgui.h>

namespace openrts::ui {
namespace {

std::filesystem::path& font_folder() {
    static std::filesystem::path folder;
    return folder;
}

// An optional face of the shell. Missing file: null, and the drawing code
// falls back to a system face of a close size.
ImFont* add(const std::filesystem::path& file, const float size, const ImWchar* ranges) {
    std::error_code error;
    if (file.empty() || !std::filesystem::is_regular_file(file, error)) return nullptr;
    // ImGui uses UTF-8 filenames (ImFileOpen converts to UTF-16 on Windows),
    // while filesystem::path::string() uses the Windows ANSI code page.
    // Keep the packaged DTRE faces in installations with non-ASCII paths.
    const auto utf8 = file.u8string();
    const std::string filename(utf8.begin(), utf8.end());
    return ImGui::GetIO().Fonts->AddFontFromFileTTF(filename.c_str(), size, nullptr, ranges);
}

// A face of the driver's summary: the shell's file, or a system face of the
// same size where the shell's folder is not there (openrts_viewer alone).
ImFont* add_with_fallback(const std::filesystem::path& shell, const char* const* system, const int count, const float size,
                          const ImWchar* ranges) {
    if (auto* font = add(shell, size, ranges)) return font;
    for (int i = 0; i < count; ++i) {
        if (auto* font = add(system[i], size, ranges)) return font;
    }
    return nullptr;
}

} // namespace

void set_font_folder(std::filesystem::path folder) { font_folder() = std::move(folder); }

ImFont*& brand_font() {
    static ImFont* font = nullptr;
    return font;
}
ImFont*& heading_font() {
    static ImFont* font = nullptr;
    return font;
}
ImFont*& clock_font() {
    static ImFont* font = nullptr;
    return font;
}
ImFont*& button_font() {
    static ImFont* font = nullptr;
    return font;
}
ImFont*& bold_text_font() {
    static ImFont* font = nullptr;
    return font;
}
ImFont*& body_font() {
    static ImFont* font = nullptr;
    return font;
}
ImFont*& small_font() {
    static ImFont* font = nullptr;
    return font;
}
ImFont*& hud_title_font() {
    static ImFont* font = nullptr;
    return font;
}
ImFont*& hud_label_font() {
    static ImFont* font = nullptr;
    return font;
}
ImFont*& hud_value_font() {
    static ImFont* font = nullptr;
    return font;
}
ImFont*& hud_pressure_font() {
    static ImFont* font = nullptr;
    return font;
}
ImFont*& hud_section_font() {
    static ImFont* font = nullptr;
    return font;
}
ImFont*& hud_text_font() {
    static ImFont* font = nullptr;
    return font;
}
ImFont*& hud_small_font() {
    static ImFont* font = nullptr;
    return font;
}
ImFont*& hud_tiny_font() {
    static ImFont* font = nullptr;
    return font;
}

using core::system_font_file;
using core::system_font_files;

// A system monospace font with Cyrillic (content names are often Russian),
// else a proportional one with Cyrillic; ImGui's built-in font, Latin only,
// when none is found (said in the log).
void load_fonts() {
    auto& io = ImGui::GetIO();
    static const ImWchar ranges[] = {
        0x0020, 0x00FF, // Latin + Latin-1
        0x0400, 0x052F, // Cyrillic + supplement
        0x2010, 0x205E, // punctuation (dashes, quotes, ellipsis)
        0x2116, 0x2116, // numero sign
        0x2190, 0x21FF, // arrows (the menu's ↗, → in the texts)
        0x2212, 0x2212, // minus sign (a switch in «−»)
        0,
    };
    // Monospace first (Consolas: by its usual file, then by its family under
    // any file name), else a proportional one with Cyrillic.
    bool loaded = false;
    for (const auto& file :
         system_font_files({"consola.ttf", "Consolas", "lucon.ttf", "Lucida Console", "cour.ttf", "Courier New", "DejaVuSansMono.ttf",
                            "segoeui.ttf", "Segoe UI", "tahoma.ttf", "Tahoma", "arial.ttf", "Arial", "verdana.ttf", "Verdana", "DejaVuSans.ttf"})) {
        if (io.Fonts->AddFontFromFileTTF(file.c_str(), 15.0f, nullptr, ranges)) {
            loaded = true;
            std::cout << trf("fonts: the interface's font is %s", file.c_str()) << std::endl;
            break;
        }
    }
    if (!loaded) {
        io.Fonts->AddFontDefault();
        std::cout << tr("fonts: no system font with Cyrillic found (Consolas, Segoe UI, Arial...); Russian letters show as question marks")
                  << std::endl;
    }
    if (const auto file = system_font_file({"consolab.ttf", "Consolas Bold", "courbd.ttf", "Courier New Bold", "DejaVuSansMono-Bold.ttf"});
        loaded && file) {
        if (auto* font = io.Fonts->AddFontFromFileTTF(file->c_str(), 15.0f, nullptr, ranges)) bold_font() = font;
    }
    // Map labels (Track control station names; RTS: Arial 16, here a little
    // larger for today's screens).
    if (const auto file = system_font_file({"arial.ttf", "Arial", "segoeui.ttf", "Segoe UI", "DejaVuSans.ttf"})) {
        if (auto* font = io.Fonts->AddFontFromFileTTF(file->c_str(), 20.0f, nullptr, ranges)) map_label_font() = font;
    }
    // The start menu's title and large button (Segoe UI Semibold).
    if (const auto file =
            system_font_file({"seguisb.ttf", "Segoe UI Semibold", "segoeui.ttf", "Segoe UI", "arial.ttf", "Arial", "DejaVuSans.ttf"})) {
        title_font() = io.Fonts->AddFontFromFileTTF(file->c_str(), 34.0f, nullptr, ranges);
        large_font() = io.Fonts->AddFontFromFileTTF(file->c_str(), 21.0f, nullptr, ranges);
    }

    // The shell's own faces (game/assets/menu, copied beside the program).
    const auto folder = font_folder();
    brand_font() = add(folder / "Montserrat-Bold.ttf", 33.0f, ranges);
    heading_font() = add(folder / "Montserrat-SemiBold.ttf", 32.0f, ranges);
    clock_font() = add(folder / "Montserrat-Bold.ttf", 30.0f, ranges);
    button_font() = add(folder / "Montserrat-Medium.ttf", 15.0f, ranges);
    bold_text_font() = add(folder / "Montserrat-SemiBold.ttf", 15.0f, ranges);
    body_font() = add(folder / "Onest-Regular.ttf", 15.0f, ranges);
    small_font() = add(folder / "Onest-Regular.ttf", 13.0f, ranges);
    // The driver's summary (F4): the same faces at the panel's own sizes.
    static const char* const bold_faces[] = {"C:/Windows/Fonts/arialbd.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"};
    static const char* const regular_faces[] = {"C:/Windows/Fonts/arial.ttf", "C:/Windows/Fonts/segoeui.ttf",
                                                "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"};
    hud_title_font() = add_with_fallback(folder / "Montserrat-SemiBold.ttf", bold_faces, 2, 32.0f, ranges);
    hud_value_font() = add_with_fallback(folder / "Onest-Regular.ttf", regular_faces, 3, 55.0f, ranges);
    hud_pressure_font() = add_with_fallback(folder / "Onest-Regular.ttf", regular_faces, 3, 35.0f, ranges);
    hud_label_font() = add_with_fallback(folder / "Montserrat-Medium.ttf", regular_faces, 3, 15.0f, ranges);
    hud_section_font() = hud_label_font();
    hud_text_font() = hud_label_font();
    hud_small_font() = hud_label_font();
    hud_tiny_font() = add_with_fallback(folder / "Onest-Regular.ttf", regular_faces, 3, 10.0f, ranges);
    if (!brand_font()) brand_font() = title_font();
    if (!heading_font()) heading_font() = large_font();
    if (!clock_font()) clock_font() = title_font();
    if (!button_font()) button_font() = large_font();
    if (!bold_text_font()) bold_text_font() = bold_font() ? bold_font() : button_font();
    if (!body_font()) body_font() = small_font() ? small_font() : large_font();
    if (!small_font()) small_font() = body_font();
}

} // namespace openrts::ui
