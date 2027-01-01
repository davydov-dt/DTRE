// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A printed sheet as a PDF (hump_sheets.hpp): lines and texts, with the letters it needs of its font. Nothing of it is
// packed: a page is a few kilobytes, the letters some tens.

#include <openrts/dispatch/hump_sheets.hpp>

#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <set>
#include <system_error>

namespace openrts::dispatch {

using ui::trf;

namespace {

using Bytes = std::vector<std::uint8_t>;

[[nodiscard]] std::uint32_t u16(const Bytes& b, const std::size_t at) { return at + 2 <= b.size() ? (std::uint32_t{b[at]} << 8) | b[at + 1] : 0; }
[[nodiscard]] std::uint32_t u32(const Bytes& b, const std::size_t at) { return (u16(b, at) << 16) | u16(b, at + 2); }
void put16(std::string& out, const std::uint32_t v) {
    out += static_cast<char>(v >> 8 & 0xFF);
    out += static_cast<char>(v & 0xFF);
}
void put32(std::string& out, const std::uint32_t v) {
    put16(out, v >> 16);
    put16(out, v & 0xFFFF);
}

struct Table {
    std::size_t at = 0, size = 0;
};

// The font's file with the outlines of those glyphs alone, their numbers as they were.
[[nodiscard]] std::string letters_of(const Bytes& file, std::set<int> glyphs) {
    std::map<std::string, Table> tables;
    for (std::size_t t = 0; t < u16(file, 4); ++t) {
        const std::size_t at = 12 + t * 16;
        if (at + 16 > file.size()) return {};
        const Table table{u32(file, at + 8), u32(file, at + 12)};
        if (table.at > file.size() || table.size > file.size() - table.at) return {};
        tables[std::string(file.begin() + static_cast<std::ptrdiff_t>(at), file.begin() + static_cast<std::ptrdiff_t>(at + 4))] = table;
    }
    for (const char* need : {"head", "hhea", "hmtx", "maxp", "loca", "glyf"})
        if (!tables.contains(need)) return {};
    const bool wide = u16(file, tables["head"].at + 50) != 0;
    const int count = static_cast<int>(u16(file, tables["maxp"].at + 4));
    const auto glyf = tables["glyf"];
    const auto outline = [&](const int glyph) -> Table {
        if (glyph < 0 || glyph >= count) return {};
        const auto place = [&](const int g) { return wide ? std::size_t{u32(file, tables["loca"].at + static_cast<std::size_t>(g) * 4)} : std::size_t{u16(file, tables["loca"].at + static_cast<std::size_t>(g) * 2)} * 2; };
        const auto from = place(glyph), to = place(glyph + 1);
        return from < to && to <= glyf.size ? Table{glyf.at + from, to - from} : Table{};
    };
    // A letter made of others («Ё», «Й») takes them with it.
    glyphs.insert(0);
    for (std::vector<int> look(glyphs.begin(), glyphs.end()); !look.empty();) {
        const auto o = outline(look.back());
        look.pop_back();
        if (o.size < 12 || u16(file, o.at) < 0x8000) continue;
        for (std::size_t at = o.at + 10; at + 4 <= o.at + o.size;) {
            const auto flags = u16(file, at);
            const int part = static_cast<int>(u16(file, at + 2));
            if (glyphs.insert(part).second) look.push_back(part);
            at += 4 + ((flags & 1) != 0 ? 4 : 2) + ((flags & 8) != 0 ? 2 : (flags & 0x40) != 0 ? 4 : (flags & 0x80) != 0 ? 8 : 0);
            if ((flags & 0x20) == 0) break;
        }
    }
    std::map<std::string, std::string> made;
    for (const char* name : {"cvt ", "fpgm", "head", "hhea", "hmtx", "maxp", "prep"})
        if (const auto it = tables.find(name); it != tables.end()) made[name].assign(reinterpret_cast<const char*>(file.data()) + it->second.at, it->second.size);
    std::string places, outlines;
    for (int g = 0; g < count; ++g) {
        put32(places, static_cast<std::uint32_t>(outlines.size()));
        if (!glyphs.contains(g)) continue;
        const auto o = outline(g);
        outlines.append(reinterpret_cast<const char*>(file.data()) + o.at, o.size);
        while (outlines.size() % 4 != 0) outlines += '\0';
    }
    put32(places, static_cast<std::uint32_t>(outlines.size()));
    made["loca"] = std::move(places);
    made["glyf"] = std::move(outlines);
    if (made["head"].size() < 54) return {};
    made["head"][50] = 0;
    made["head"][51] = 1; // long places

    const auto sum = [](const std::string& of) {
        std::uint32_t total = 0;
        for (std::size_t at = 0; at < of.size(); at += 4)
            for (std::size_t k = 0; k < 4; ++k) total += (at + k < of.size() ? std::uint32_t{static_cast<std::uint8_t>(of[at + k])} : 0u) << (24 - 8 * k);
        return total;
    };
    std::string out;
    put32(out, 0x00010000);
    std::uint32_t power = 1, exponent = 0;
    while (power * 2 <= made.size()) power *= 2, ++exponent;
    put16(out, static_cast<std::uint32_t>(made.size()));
    put16(out, power * 16);
    put16(out, exponent);
    put16(out, static_cast<std::uint32_t>(made.size()) * 16 - power * 16);
    auto at = static_cast<std::uint32_t>(12 + made.size() * 16);
    for (const auto& [name, body] : made) {
        out += name;
        put32(out, sum(body));
        put32(out, at);
        put32(out, static_cast<std::uint32_t>(body.size()));
        at += static_cast<std::uint32_t>((body.size() + 3) / 4 * 4);
    }
    for (const auto& [name, body] : made) {
        out += body;
        while (out.size() % 4 != 0) out += '\0';
    }
    return out;
}

[[nodiscard]] std::string number(const double v) {
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%.3f", v);
    std::string out = text.data();
    std::replace(out.begin(), out.end(), ',', '.'); // whatever the program's locale
    return out;
}
[[nodiscard]] std::string hex(const std::uint32_t v) {
    std::array<char, 16> text{};
    std::snprintf(text.data(), text.size(), "%04X", v);
    return text.data();
}
[[nodiscard]] std::string utf16(const std::u32string& text) {
    std::string out;
    for (const auto c : text) {
        if (c < 0x10000) out += hex(static_cast<std::uint32_t>(c));
        else out += hex(0xD800 + (static_cast<std::uint32_t>(c) - 0x10000) / 0x400) + hex(0xDC00 + (static_cast<std::uint32_t>(c) - 0x10000) % 0x400);
    }
    return out;
}

} // namespace

std::string sheet_pdf(const SheetDocument& document, const SheetFont& font, std::string& error) {
    if (font.file().empty()) {
        error = trf("No PDF: this system has no font with Russian letters for it.");
        return {};
    }
    std::map<int, std::u32string> used; // a glyph and what it is read as
    std::vector<std::string> pages;
    constexpr double points = 1.0 / millimetres_a_point;
    for (const auto& page : document.pages) {
        std::string body = "0 G 0 g\n";
        for (const auto& l : page.lines)
            body += number(l.width * points) + " w " + number(l.x0 * points) + " " + number((document.height - l.y0) * points) + " m " + number(l.x1 * points) + " " +
                    number((document.height - l.y1) * points) + " l S\n";
        for (const auto& t : page.texts) {
            body += "BT /F1 " + number(t.size_pt) + " Tf " + number(t.x * points) + " " + number((document.height - t.y) * points) + " Td <";
            for (const auto c : sheet_characters(t.text)) {
                const int glyph = font.glyph(c);
                used.try_emplace(glyph, std::u32string(1, c));
                body += hex(static_cast<std::uint32_t>(glyph));
            }
            body += "> Tj ET\n";
        }
        pages.push_back(std::move(body));
    }
    std::set<int> glyphs;
    for (const auto& [glyph, read] : used) glyphs.insert(glyph);
    const auto letters = letters_of(font.file(), glyphs);
    if (letters.empty()) {
        error = trf("No PDF: the font %s is not read.", font.family().c_str());
        return {};
    }

    std::vector<std::string> objects; // the first is number 1
    const auto stream = [](const std::string& body, const std::string& more = {}) { return "<< /Length " + std::to_string(body.size()) + more + " >>\nstream\n" + body + "\nendstream"; };
    // 1 the catalogue, 2 the pages, 3 the title, 4..8 the font, then two a page.
    const std::size_t first_page = 9;
    std::string kids;
    for (std::size_t p = 0; p < pages.size(); ++p) kids += std::to_string(first_page + p * 2) + " 0 R ";
    std::string name = font.family(); // the letters of a font of that name
    std::erase(name, ' ');
    name = "ORTSAA+" + name;
    objects.push_back("<< /Type /Catalog /Pages 2 0 R >>");
    objects.push_back("<< /Type /Pages /Kids [ " + kids + "] /Count " + std::to_string(pages.size()) + " >>");
    objects.push_back("<< /Title <FEFF" + utf16(sheet_characters(document.title)) + "> /Producer (openRTS) >>");
    objects.push_back("<< /Type /Font /Subtype /Type0 /BaseFont /" + name + " /Encoding /Identity-H /DescendantFonts [ 5 0 R ] /ToUnicode 8 0 R >>");
    std::string widths;
    for (const auto& [glyph, read] : used) widths += std::to_string(glyph) + " [ " + number(font.advance_em(read.front()) * 1000.0) + " ] ";
    objects.push_back("<< /Type /Font /Subtype /CIDFontType2 /BaseFont /" + name +
                      " /CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) /Supplement 0 >> /FontDescriptor 6 0 R /CIDToGIDMap /Identity /DW 500 /W [ " + widths + "] >>");
    objects.push_back("<< /Type /FontDescriptor /FontName /" + name + " /Flags 4 /FontBBox [ -500 -300 1500 1100 ] /ItalicAngle 0 /Ascent " + number(font.ascent_em() * 1000.0) + " /Descent " +
                      number((font.ascent_em() - font.height_em()) * 1000.0) + " /CapHeight 716 /StemV 80 /FontFile2 7 0 R >>");
    objects.push_back(stream(letters, " /Length1 " + std::to_string(letters.size())));
    std::string reads = "/CIDInit /ProcSet findresource begin\n12 dict begin\nbegincmap\n/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) /Supplement 0 >> def\n"
                        "/CMapName /Adobe-Identity-UCS def\n/CMapType 2 def\n1 begincodespacerange\n<0000> <FFFF>\nendcodespacerange\n";
    for (auto it = used.begin(); it != used.end();) {
        const auto some = std::min<std::ptrdiff_t>(100, std::distance(it, used.end()));
        reads += std::to_string(some) + " beginbfchar\n";
        for (std::ptrdiff_t i = 0; i < some; ++i, ++it) reads += "<" + hex(static_cast<std::uint32_t>(it->first)) + "> <" + utf16(it->second) + ">\n";
        reads += "endbfchar\n";
    }
    reads += "endcmap\nCMapName currentdict /CMap defineresource pop\nend\nend";
    objects.push_back(stream(reads));
    for (std::size_t p = 0; p < pages.size(); ++p) {
        objects.push_back("<< /Type /Page /Parent 2 0 R /MediaBox [ 0 0 " + number(document.width * points) + " " + number(document.height * points) +
                          " ] /Resources << /Font << /F1 4 0 R >> >> /Contents " + std::to_string(first_page + p * 2 + 1) + " 0 R >>");
        objects.push_back(stream(pages[p]));
    }

    std::string out = "%PDF-1.5\n%\xE2\xE3\xCF\xD3\n";
    std::vector<std::size_t> places;
    for (std::size_t i = 0; i < objects.size(); ++i) {
        places.push_back(out.size());
        out += std::to_string(i + 1) + " 0 obj\n" + objects[i] + "\nendobj\n";
    }
    const auto table = out.size();
    out += "xref\n0 " + std::to_string(objects.size() + 1) + "\n0000000000 65535 f \n";
    for (const auto place : places) {
        std::array<char, 32> line{};
        std::snprintf(line.data(), line.size(), "%010zu 00000 n \n", place);
        out += line.data();
    }
    out += "trailer\n<< /Size " + std::to_string(objects.size() + 1) + " /Root 1 0 R /Info 3 0 R >>\nstartxref\n" + std::to_string(table) + "\n%%EOF\n";
    return out;
}

std::filesystem::path save_sheet_pdf(const SheetDocument& document, const SheetFont& font, const std::filesystem::path& folder, std::string& error) {
    const auto body = sheet_pdf(document, font, error);
    if (body.empty()) return {};
    std::string name = document.title;
    for (auto& c : name)
        if (static_cast<unsigned char>(c) < 0x20 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos) c = '_';
    if (name.empty()) name = "sheet";
    std::error_code failed;
    std::filesystem::create_directories(folder, failed);
    const auto path_of = [&](const std::string& words) { return folder / std::filesystem::path(reinterpret_cast<const char8_t*>(words.c_str())); };
    auto path = path_of(name + ".pdf");
    for (int n = 2; std::filesystem::exists(path, failed) && n < 10000; ++n) path = path_of(name + " (" + std::to_string(n) + ").pdf");
    std::ofstream file(path, std::ios::binary);
    file.write(body.data(), static_cast<std::streamsize>(body.size()));
    file.close();
    if (!file) {
        const auto words = path.u8string();
        error = trf("The PDF is not written: %s", reinterpret_cast<const char*>(words.c_str()));
        return {};
    }
    return path;
}

} // namespace openrts::dispatch
