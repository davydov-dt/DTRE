// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The printed sheets' font (hump_sheets.hpp): read from the system's own files, measured by ImGui's stb_truetype.

#include <openrts/dispatch/hump_sheets.hpp>

#include <openrts/core/system_fonts.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <utility>

#if defined(_MSC_VER)
#pragma warning(push, 0)
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "imstb_truetype.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace openrts::dispatch {

namespace {

constexpr double plain_advance = 0.56; // ems: a character with no font to ask

[[nodiscard]] const stbtt_fontinfo* info_of(const std::shared_ptr<const void>& info) { return static_cast<const stbtt_fontinfo*>(info.get()); }

// The next character of an UTF-8 text; what does not read as one: U+FFFD, a byte.
[[nodiscard]] char32_t next(const std::string_view text, std::size_t& at) {
    const auto byte = static_cast<unsigned char>(text[at++]);
    int more = byte < 0x80 ? 0 : (byte & 0xE0) == 0xC0 ? 1 : (byte & 0xF0) == 0xE0 ? 2 : (byte & 0xF8) == 0xF0 ? 3 : -1;
    if (more <= 0) return more == 0 ? byte : U'\uFFFD';
    char32_t c = byte & (0x3F >> more);
    for (; more > 0; --more) {
        if (at >= text.size() || (static_cast<unsigned char>(text[at]) & 0xC0) != 0x80) return U'\uFFFD';
        c = (c << 6) | (static_cast<unsigned char>(text[at++]) & 0x3F);
    }
    return c;
}

} // namespace

std::u32string sheet_characters(const std::string_view text) {
    std::u32string out;
    for (std::size_t at = 0; at < text.size();) out += next(text, at);
    return out;
}

std::shared_ptr<const SheetFont> SheetFont::system() {
    static const std::shared_ptr<const SheetFont> kept = [] {
        auto font = std::make_shared<SheetFont>();
        // A file and the family Windows knows it by.
        for (const auto& [name, family] : {std::pair{"arial.ttf", "Arial"}, {"segoeui.ttf", "Segoe UI"}, {"tahoma.ttf", "Tahoma"}, {"verdana.ttf", "Verdana"},
                                           {"LiberationSans-Regular.ttf", "Liberation Sans"}, {"DejaVuSans.ttf", "DejaVu Sans"}}) {
            const auto path = core::system_font_file({name, family});
            if (!path) continue;
            std::ifstream in(std::filesystem::path(reinterpret_cast<const char8_t*>(path->c_str())), std::ios::binary);
            std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
            if (bytes.size() < 100) continue;
            font->file_ = std::move(bytes);
            auto info = std::make_shared<stbtt_fontinfo>();
            const int offset = stbtt_GetFontOffsetForIndex(font->file_.data(), 0);
            // With outlines of its own kind alone (`glyf`): the PDF takes them out one by one.
            if (offset != 0 || !stbtt_InitFont(info.get(), font->file_.data(), offset) || info->glyf == 0 || stbtt_FindGlyphIndex(info.get(), 0x416) == 0) {
                font->file_.clear();
                continue;
            }
            int ascent = 0, descent = 0, gap = 0;
            stbtt_GetFontVMetrics(info.get(), &ascent, &descent, &gap);
            font->scale_ = static_cast<double>(stbtt_ScaleForMappingEmToPixels(info.get(), 1.0f));
            font->ascent_ = ascent * font->scale_;
            font->height_ = (ascent - descent) * font->scale_;
            font->family_ = family;
            font->info_ = std::move(info);
            break;
        }
        return font;
    }();
    return kept;
}

int SheetFont::glyph(const char32_t c) const { return info_ ? stbtt_FindGlyphIndex(info_of(info_), static_cast<int>(c)) : 0; }

double SheetFont::advance_em(const char32_t c) const {
    if (!info_) return plain_advance;
    int advance = 0, side = 0;
    stbtt_GetGlyphHMetrics(info_of(info_), glyph(c), &advance, &side);
    return advance * scale_;
}

double SheetFont::width_mm(const std::string_view text, const double size_pt) const {
    double ems = 0.0;
    for (std::size_t at = 0; at < text.size();) ems += advance_em(next(text, at));
    return ems * size_pt * millimetres_a_point;
}

} // namespace openrts::dispatch
