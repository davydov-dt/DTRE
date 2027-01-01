// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The two printed papers of a hump's sorting list (docs/native-signalling-implementation.md, "The hump"): the
// «сортировочный листок», a row a cut, and the «натурно-сортировочный лист», a row a car, each with the sums of the
// tracks at its end. Portrait A4, laid out here once as lines and texts in millimetres; what draws them (the preview
// of the console, the PDF, the printer) only follows: the texts' widths are measured by one font everywhere.
//
// What is not known stays empty: the paper is printed to be written on. No ImGui and no Windows here but in
// draw_sheet_page() and SheetPrinter.

#include <openrts/signalling/hump.hpp>
#include <openrts/signalling/train_papers.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::dispatch {

// --- The marks of a car («особые отметки»), only those openRTS knows for sure by the car's kind and its cargo's code;
// the others (a guard, a fault, a long car, ...) are the ДСПГ's to write.
[[nodiscard]] std::string car_marks(const signalling::PaperCar& car);
// ... and what they say of its humping («отметка об условиях роспуска»): a letter each, those that have one.
[[nodiscard]] std::string humping_letters(std::string_view marks);
// The marks of several cars together, each once.
[[nodiscard]] std::string joined_marks(std::span<const signalling::HumpCar> cars);

// --- The font: a system's own file (the same for the screen, the PDF and the printer).
class SheetFont {
public:
    SheetFont() = default; // none: every character is taken for as wide as another; no PDF of it
    [[nodiscard]] static std::shared_ptr<const SheetFont> system(); // read once; without a file where the system has none

    [[nodiscard]] double width_mm(std::string_view text, double size_pt) const;
    [[nodiscard]] double advance_em(char32_t c) const; // in ems
    [[nodiscard]] double height_em() const { return height_; } // from its highest to its lowest
    [[nodiscard]] double ascent_em() const { return ascent_; }
    [[nodiscard]] const std::string& family() const { return family_; } // "Arial"; empty: no file
    [[nodiscard]] const std::vector<std::uint8_t>& file() const { return file_; }
    [[nodiscard]] int glyph(char32_t c) const;

private:
    std::vector<std::uint8_t> file_;
    std::string family_;
    std::shared_ptr<const void> info_; // stb_truetype's
    double scale_ = 0.0;               // its units in ems
    double height_ = 1.12, ascent_ = 0.9;
};

// The characters of an UTF-8 text; what does not read as one is U+FFFD.
[[nodiscard]] std::u32string sheet_characters(std::string_view text);

// --- The document
inline constexpr double millimetres_a_point = 25.4 / 72.0;

struct SheetLine {
    double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0; // millimetres from the page's upper left corner
    double width = 0.2;
};
struct SheetText {
    double x = 0.0, y = 0.0; // the beginning of its base line
    double size_pt = 0.0;
    double width = 0.0;      // as it was measured
    std::string text;
};
struct SheetPage {
    std::vector<SheetLine> lines;
    std::vector<SheetText> texts;
};
struct SheetDocument {
    std::string title; // the file's and the print job's name
    double width = 210.0, height = 297.0;
    std::vector<SheetPage> pages;
};

enum class HumpSheet : std::uint8_t {
    cuts, // «сортировочный листок»
    cars, // «натурно-сортировочный лист»
};
struct HumpSheetData {
    std::string station, code;    // its name and its ЕСР code
    std::string park;             // where the cuts go: "Чётный с/п"; empty: not known
    std::vector<signalling::HumpCut> cuts;
    signalling::HumpPaper paper;  // its cars, as many as the cuts have; else none is known
    friend bool operator==(const HumpSheetData&, const HumpSheetData&) = default;
};
[[nodiscard]] SheetDocument hump_sheet(HumpSheet kind, const HumpSheetData& data, const SheetFont& font);

// The columns' edges of a sheet's table, millimetres: one more than its columns.
[[nodiscard]] std::vector<double> hump_sheet_columns(HumpSheet kind);

// A text in lines of at most that width, `most` of them: broken at spaces and after hyphens, what does not go in is cut
// off with «…».
[[nodiscard]] std::vector<std::string> sheet_lines(std::string_view text, double width_mm, double size_pt, int most, const SheetFont& font);

// --- A file
// The document as a PDF, with the letters of the font it has. Empty with `error`.
[[nodiscard]] std::string sheet_pdf(const SheetDocument& document, const SheetFont& font, std::string& error);
// ... written in that folder under the document's title; an older one of the name stays, the new one gets a number.
[[nodiscard]] std::filesystem::path save_sheet_pdf(const SheetDocument& document, const SheetFont& font, const std::filesystem::path& folder, std::string& error);

// --- Paper: Windows alone
// A page on a device context (an HDC), its dots an inch; `left`, `top`: the dots of the sheet's edge it does not reach.
bool draw_sheet_page(void* device, const SheetDocument& document, std::size_t page, const SheetFont& font, double dots_x, double dots_y, int left = 0, int top = 0);

class SheetPrinter {
public:
    [[nodiscard]] static bool there(); // the system has a printing window here
    // The system's printing window over `window` (an HWND), then the pages to the printer chosen there; in a thread of
    // its own, so the console goes on working meanwhile.
    void print(SheetDocument document, std::shared_ptr<const SheetFont> font, void* window);
    [[nodiscard]] bool busy() const;
    [[nodiscard]] std::string said(bool& error) const; // how the last one has ended

private:
    struct Job;
    std::shared_ptr<Job> job_;
};

} // namespace openrts::dispatch
