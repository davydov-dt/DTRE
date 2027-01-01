// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "screen_glyphs.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

namespace openrts::viewer {
namespace {

// Coverage from which a pixel counts as ink.
constexpr std::uint8_t ink_level = 64;

// A glyph's cell sampled at the image's resolution, in the font's own
// direction: ink or not, by column and row.
struct Cell {
    int columns = 0, rows = 0;
    std::vector<std::uint8_t> ink;
    [[nodiscard]] bool at(const int x, const int y) const {
        return ink[static_cast<std::size_t>(y) * static_cast<std::size_t>(columns) + static_cast<std::size_t>(x)] != 0;
    }
};

// The ink's bounds, inclusive; x1 < x0: none.
struct Box {
    int x0 = 0, y0 = 0, x1 = -1, y1 = -1;
    [[nodiscard]] bool empty() const { return x1 < x0; }
    [[nodiscard]] int width() const { return x1 - x0 + 1; }
    [[nodiscard]] int height() const { return y1 - y0 + 1; }
};

std::optional<std::uint32_t> index_of(const GlyphGrid& grid, const char32_t c) {
    const auto at = grid.alphabet.find(c);
    if (at == std::u32string_view::npos) return std::nullopt;
    return static_cast<std::uint32_t>(at);
}

Cell sample(const GlyphGrid& grid, const GlyphImage& image, const std::uint32_t k) {
    Cell cell;
    if (grid.per_row == 0 || image.width == 0 || image.height == 0 || image.coverage.size() < std::size_t{image.width} * image.height)
        return cell;
    const float u = grid.origin_u + static_cast<float>(k % grid.per_row) * grid.step_u;
    const float v = grid.origin_v + static_cast<float>(k / grid.per_row) * grid.step_v;
    const auto w = static_cast<float>(image.width), h = static_cast<float>(image.height);
    cell.columns = std::clamp(static_cast<int>(std::lround(std::abs(grid.width) * w)), 1, 1024);
    cell.rows = std::clamp(static_cast<int>(std::lround(std::abs(grid.height) * h)), 1, 1024);
    cell.ink.assign(static_cast<std::size_t>(cell.columns) * static_cast<std::size_t>(cell.rows), 0);
    for (int y = 0; y < cell.rows; ++y) {
        const float fv = v + (static_cast<float>(y) + 0.5f) / static_cast<float>(cell.rows) * grid.height;
        const auto py = static_cast<long>(std::floor(fv * h));
        if (py < 0 || py >= static_cast<long>(image.height)) continue;
        for (int x = 0; x < cell.columns; ++x) {
            const float fu = u + (static_cast<float>(x) + 0.5f) / static_cast<float>(cell.columns) * grid.width;
            const auto px = static_cast<long>(std::floor(fu * w));
            if (px < 0 || px >= static_cast<long>(image.width)) continue;
            const auto c = image.coverage[static_cast<std::size_t>(py) * image.width + static_cast<std::size_t>(px)];
            cell.ink[static_cast<std::size_t>(y) * static_cast<std::size_t>(cell.columns) + static_cast<std::size_t>(x)] = c >= ink_level;
        }
    }
    return cell;
}

// The ink of rows y0 .. y1 (inclusive).
Box bounds(const Cell& cell, const int y0, const int y1) {
    Box box{.x0 = cell.columns, .y0 = cell.rows, .x1 = -1, .y1 = -1};
    for (int y = (std::max)(y0, 0); y <= (std::min)(y1, cell.rows - 1); ++y) {
        for (int x = 0; x < cell.columns; ++x) {
            if (!cell.at(x, y)) continue;
            box.x0 = (std::min)(box.x0, x);
            box.x1 = (std::max)(box.x1, x);
            box.y0 = (std::min)(box.y0, y);
            box.y1 = (std::max)(box.y1, y);
        }
    }
    if (box.x1 < 0) return {};
    return box;
}
Box bounds(const Cell& cell) { return bounds(cell, 0, cell.rows - 1); }

// A cell with a few pixels of ink: its glyph is drawn.
bool inked(const Cell& cell) {
    return std::count(cell.ink.begin(), cell.ink.end(), std::uint8_t{1}) >= 2;
}

// Look-alikes, in the order tried: Latin, Cyrillic and Roman numerals.
std::u32string_view alikes(const char32_t c) {
    switch (c) {
    case U'I': return U"ІӀⅠ";
    case U'І': return U"IӀⅠ";      // І
    case U'Ӏ': return U"IІⅠ";      // Ӏ
    case U'Ⅰ': return U"IІӀ";      // Ⅰ
    case U'V': return U"Ⅴ";
    case U'Ⅴ': return U"V";                  // Ⅴ
    case U'X': return U"ХⅩ";
    case U'Х': return U"XⅩ";            // Х
    case U'Ⅹ': return U"XХ";            // Ⅹ
    case U'A': return U"А";
    case U'А': return U"A";                  // А
    case U'B': return U"В";
    case U'В': return U"B";                  // В
    case U'C': return U"С";
    case U'С': return U"C";                  // С
    case U'E': return U"Е";
    case U'Е': return U"E";                  // Е
    case U'Ё': return U"ЕE";            // Ё as Е
    case U'H': return U"Н";
    case U'Н': return U"H";                  // Н
    case U'K': return U"К";
    case U'К': return U"K";                  // К
    case U'M': return U"М";
    case U'М': return U"M";                  // М
    case U'O': return U"О";
    case U'О': return U"O";                  // О
    case U'P': return U"Р";
    case U'Р': return U"P";                  // Р
    case U'T': return U"Т";
    case U'Т': return U"T";                  // Т
    default: return {};
    }
}

bool i_like(const char32_t c) { return c == U'I' || c == U'І' || c == U'Ӏ' || c == U'Ⅰ'; }
bool v_like(const char32_t c) { return c == U'V' || c == U'Ⅴ'; }

float fraction(const int at, const int of) { return static_cast<float>(at) / static_cast<float>(of); }

// I: the stem of Т (T, Г): the columns its lower half has ink in, the
// whole height of its ink, put in the middle of the glyph.
std::optional<GlyphPiece> stem(const GlyphGrid& grid, const GlyphImage& image, const std::uint32_t k) {
    const auto cell = sample(grid, image, k);
    const auto box = bounds(cell);
    if (box.empty() || box.height() < 3) return std::nullopt;
    const auto lower = bounds(cell, box.y0 + box.height() / 2, box.y1);
    if (lower.empty() || lower.width() * 5 > box.width() * 2) return std::nullopt; // not one stroke
    const float centre = fraction(box.x0 + box.x1 + 1, 2 * cell.columns);
    const float half = fraction(lower.width(), 2 * cell.columns);
    const float top = fraction(box.y0, cell.rows), bottom = fraction(box.y1 + 1, cell.rows);
    return GlyphPiece{.glyph = k,
                      .from = {fraction(lower.x0, cell.columns), top, fraction(lower.x1 + 1, cell.columns), bottom},
                      .to = {centre - half, top, centre + half, bottom}};
}

// V: the stems of Н (H) above its bar, then Х (X) from its top down to
// where its strokes cross: a dot font's 5 x 7 V, a drawn one's too.
std::vector<GlyphPiece> vee(const GlyphGrid& grid, const GlyphImage& image, const std::uint32_t kh, const std::uint32_t kx) {
    const auto h = sample(grid, image, kh);
    const auto hb = bounds(h);
    if (hb.empty() || hb.height() < 4) return {};
    // The bar: the first row of the middle half with ink across most of it.
    int bar = -1;
    for (int y = hb.y0 + hb.height() / 4; y <= hb.y1 - hb.height() / 4 && bar < 0; ++y) {
        int across = 0;
        for (int x = hb.x0; x <= hb.x1; ++x) across += h.at(x, y) ? 1 : 0;
        if (across * 5 >= hb.width() * 3) bar = y;
    }
    // Up to the bar's first ink (a dot font's dots are round: the row found
    // may be into them).
    const int third = hb.width() / 3;
    const auto bar_ink = [&](const int y) {
        for (int i = hb.x0 + third; i <= hb.x1 - third; ++i)
            if (h.at(i, y)) return true;
        return false;
    };
    while (bar - 1 > hb.y0 && bar_ink(bar - 1)) --bar;
    if (bar <= hb.y0) return {};
    const auto x = sample(grid, image, kx);
    const auto xb = bounds(x);
    if (xb.empty() || xb.height() < 4) return {};
    // Where the strokes cross: in the middle of the height, the first row
    // whose ink is one narrow run about the middle, down to the last row of
    // one run (below it the strokes part).
    const auto one_run = [&](const int y) {
        int runs = 0;
        for (int i = xb.x0; i <= xb.x1; ++i)
            if (x.at(i, y) && (i == xb.x0 || !x.at(i - 1, y))) ++runs;
        return runs == 1;
    };
    int cross = -1;
    for (int y = xb.y0 + xb.height() * 3 / 10; y <= xb.y0 + xb.height() * 7 / 10 && cross < 0; ++y) {
        const auto row = bounds(x, y, y);
        if (row.empty() || !one_run(y) || row.width() * 3 > xb.width()) continue;
        const int offset = row.x0 + row.x1 - xb.x0 - xb.x1; // twice the offset from the middle
        if (std::abs(offset) * 3 > xb.width()) continue;
        cross = y;
    }
    if (cross < 0) return {};
    while (cross + 1 <= xb.y1 && one_run(cross + 1)) ++cross;
    // Both parts in the height of Н's ink.
    const float top = fraction(hb.y0, h.rows), bottom = fraction(hb.y1 + 1, h.rows);
    const float upper = fraction(bar - hb.y0, h.rows), lower = fraction(cross + 1 - xb.y0, x.rows);
    const float middle = top + (bottom - top) * upper / (upper + lower);
    const float left = fraction(hb.x0, h.columns), right = fraction(hb.x1 + 1, h.columns);
    return {GlyphPiece{.glyph = kh, .from = {left, top, right, fraction(bar, h.rows)}, .to = {left, top, right, middle}},
            GlyphPiece{.glyph = kx,
                       .from = {fraction(xb.x0, x.columns), fraction(xb.y0, x.rows), fraction(xb.x1 + 1, x.columns), fraction(cross + 1, x.rows)},
                       .to = {left, middle, right, bottom}}};
}

} // namespace

GlyphImage glyph_image(const std::uint32_t width, const std::uint32_t height, const std::vector<std::uint8_t>& rgba) {
    GlyphImage image{.width = width, .height = height};
    const std::size_t count = std::size_t{width} * height;
    if (rgba.size() < count * 4) return {};
    bool transparent = false;
    for (std::size_t i = 0; i < count && !transparent; ++i) transparent = rgba[i * 4 + 3] < 255;
    image.coverage.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto* p = &rgba[i * 4];
        image.coverage[i] = transparent ? p[3] : (std::max)({p[0], p[1], p[2]});
    }
    return image;
}

bool glyph_has_stand_in(const char32_t c) { return !alikes(c).empty() || i_like(c) || v_like(c); }

std::vector<GlyphPiece> glyph_pieces(const char32_t c, const GlyphGrid& grid, const GlyphImage* image) {
    const auto drawn = [&](const std::uint32_t k) { return !image || inked(sample(grid, *image, k)); };
    if (const auto k = index_of(grid, c); k && drawn(*k)) return {GlyphPiece{.glyph = *k}};
    for (const char32_t other : alikes(c)) {
        if (const auto k = index_of(grid, other); k && drawn(*k)) return {GlyphPiece{.glyph = *k}};
    }
    if (!image) return {};
    if (i_like(c)) {
        for (const char32_t from : {U'Т', U'T', U'Г'}) { // Т, T, Г
            const auto k = index_of(grid, from);
            if (!k || !drawn(*k)) continue;
            if (const auto piece = stem(grid, *image, *k)) return {*piece};
        }
    }
    if (v_like(c)) {
        for (const char32_t from_h : {U'Н', U'H'}) {   // Н, H
            for (const char32_t from_x : {U'Х', U'X'}) { // Х, X
                const auto kh = index_of(grid, from_h), kx = index_of(grid, from_x);
                if (!kh || !kx) continue;
                if (auto pieces = vee(grid, *image, *kh, *kx); !pieces.empty()) return pieces;
            }
        }
    }
    return {};
}

} // namespace openrts::viewer
