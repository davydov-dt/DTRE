// Characters a screen's font lacks (viewer/src/screen_glyphs): look-alikes,
// and I and V put together from Т, Н and Х, on a 5 x 7 dot font drawn here
// and, with an installation (argument), on the КЛУБ font of the 2ТЭ10's cab.
#include <cmath>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/ace_file.hpp>

#include "../viewer/src/screen_glyphs.hpp"

namespace {

using namespace openrts;
using viewer::GlyphGrid;
using viewer::GlyphImage;
using viewer::GlyphPiece;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

// The dot font: dots of 3 x 3 px, 4 px apart, a glyph's cell 20 x 28 px,
// the cells 24 px apart in one row.
constexpr int dot = 3, pitch = 4, cell_w = 20, cell_h = 28, step = 24;
const std::u32string alphabet = U"\u0422\u041D\u0425\u0406\u0413"; // Т Н Х І(empty) Г
const char* const patterns[] = {
    "XXXXX..X....X....X....X....X....X..", // Т
    "X...XX...XX...XXXXXXX...XX...XX...X", // Н
    "X...XX...X.X.X...X...X.X.X...XX...X", // Х
    "",                                     // І: nothing drawn
    "XXXXXX....X....X....X....X....X....", // Г
};

GlyphImage dot_font() {
    GlyphImage image{.width = static_cast<std::uint32_t>(step * 5), .height = 32};
    image.coverage.assign(std::size_t{image.width} * image.height, 0);
    for (int g = 0; g < 5; ++g) {
        const std::string pattern = patterns[g];
        for (std::size_t i = 0; i < pattern.size(); ++i) {
            if (pattern[i] != 'X') continue;
            const int col = static_cast<int>(i % 5), row = static_cast<int>(i / 5);
            for (int y = 0; y < dot; ++y)
                for (int x = 0; x < dot; ++x)
                    image.coverage[static_cast<std::size_t>(row * pitch + y) * image.width + static_cast<std::size_t>(g * step + col * pitch + x)] = 255;
        }
    }
    return image;
}

GlyphGrid grid_of(const GlyphImage& image, const std::u32string& letters) {
    const auto w = static_cast<float>(image.width), h = static_cast<float>(image.height);
    return GlyphGrid{.alphabet = letters,
                     .per_row = 5,
                     .width = cell_w / w,
                     .height = cell_h / h,
                     .step_u = step / w,
                     .step_v = 32.0f / h};
}

// The pieces drawn into a box of the cell's size, nearest pixel: ink or not.
std::vector<std::vector<bool>> render(const GlyphImage& image, const GlyphGrid& grid, const std::vector<GlyphPiece>& pieces, const int w,
                                      const int h) {
    std::vector<std::vector<bool>> out(static_cast<std::size_t>(h), std::vector<bool>(static_cast<std::size_t>(w), false));
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const float fx = (static_cast<float>(x) + 0.5f) / static_cast<float>(w), fy = (static_cast<float>(y) + 0.5f) / static_cast<float>(h);
            for (const auto& p : pieces) {
                if (fx < p.to[0] || fx >= p.to[2] || fy < p.to[1] || fy >= p.to[3]) continue;
                const float sx = p.from[0] + (fx - p.to[0]) / (p.to[2] - p.to[0]) * (p.from[2] - p.from[0]);
                const float sy = p.from[1] + (fy - p.to[1]) / (p.to[3] - p.to[1]) * (p.from[3] - p.from[1]);
                const float u = grid.origin_u + static_cast<float>(p.glyph % grid.per_row) * grid.step_u + sx * grid.width;
                const float v = grid.origin_v + static_cast<float>(p.glyph / grid.per_row) * grid.step_v + sy * grid.height;
                const auto px = static_cast<long>(std::floor(u * static_cast<float>(image.width)));
                const auto py = static_cast<long>(std::floor(v * static_cast<float>(image.height)));
                if (px < 0 || py < 0 || px >= static_cast<long>(image.width) || py >= static_cast<long>(image.height)) continue;
                if (image.coverage[static_cast<std::size_t>(py) * image.width + static_cast<std::size_t>(px)] >= 64) out[static_cast<std::size_t>(y)][static_cast<std::size_t>(x)] = true;
            }
        }
    }
    return out;
}

// The 5 x 7 dots of a box rendered from the dot font: the middle of each.
std::string dots(const std::vector<std::vector<bool>>& box) {
    std::string pattern;
    for (int row = 0; row < 7; ++row)
        for (int col = 0; col < 5; ++col) pattern += box[static_cast<std::size_t>(row * pitch + 1)][static_cast<std::size_t>(col * pitch + 1)] ? 'X' : '.';
    return pattern;
}

void print(const std::vector<std::vector<bool>>& box, const int every) {
    for (std::size_t y = 0; y < box.size(); y += static_cast<std::size_t>(every)) {
        std::string line;
        for (std::size_t x = 0; x < box[y].size(); x += static_cast<std::size_t>(every)) line += box[y][x] ? '#' : '.';
        std::cout << "    " << line << '\n';
    }
}

void test_dot_font() {
    const auto image = dot_font();
    const auto grid = grid_of(image, alphabet);
    const auto own = viewer::glyph_pieces(U'\u0422', grid, &image);
    check(own.size() == 1 && own[0].glyph == 0 && own[0].from == std::array<float, 4>{0, 0, 1, 1} && own[0].to == own[0].from,
          "Т: its own glyph, whole");
    check(viewer::glyph_pieces(U'H', grid, &image).size() == 1 && viewer::glyph_pieces(U'H', grid, &image)[0].glyph == 1, "Latin H: as Н");
    check(viewer::glyph_pieces(U'\u0401', grid, &image).empty(), "Ё: no Е in the font, nothing");
    check(!viewer::glyph_has_stand_in(U'\u0427') && viewer::glyph_has_stand_in(U'I') && viewer::glyph_has_stand_in(U'V'), "which have stand-ins");

    const auto stem = "..X....X....X....X....X....X....X..";
    for (const char32_t c : {U'I', U'\u0406', U'\u2160'}) {
        const auto pieces = viewer::glyph_pieces(c, grid, &image);
        check(pieces.size() == 1 && pieces[0].glyph == 0, "I-like: from Т (the І of the font is empty)");
        check(dots(render(image, grid, pieces, cell_w, cell_h)) == stem, "I: one column of dots in the middle");
    }
    const auto vee = viewer::glyph_pieces(U'V', grid, &image);
    check(vee.size() == 2 && vee[0].glyph == 1 && vee[1].glyph == 2, "V: from Н and Х");
    const auto drawn = render(image, grid, vee, cell_w, cell_h);
    const auto got = dots(drawn);
    check(got == "X...XX...XX...XX...XX...X.X.X...X..", "V: 5 x 7, got " + got);
    std::cout << "  V from the dot font:\n";
    print(drawn, 1);

    // The image unknown: the alphabet trusted, nothing put together.
    check(viewer::glyph_pieces(U'\u0406', grid, nullptr).size() == 1 && viewer::glyph_pieces(U'\u0406', grid, nullptr)[0].glyph == 3,
          "no image: І as the alphabet has it");
    check(viewer::glyph_pieces(U'I', grid, nullptr).size() == 1 && viewer::glyph_pieces(U'I', grid, nullptr)[0].glyph == 3, "no image: I as І");
    check(viewer::glyph_pieces(U'V', grid, nullptr).empty(), "no image: no V");

    // Only Г to take a stem from: in the middle of the glyph.
    const std::u32string only_g = U"\u0413";
    auto g_grid = grid_of(image, only_g);
    g_grid.origin_u = 4.0f * g_grid.step_u; // Г is the fifth cell
    const auto from_g = viewer::glyph_pieces(U'I', g_grid, &image);
    check(from_g.size() == 1 && dots(render(image, g_grid, from_g, cell_w, cell_h)) == stem, "I from Г: its stem, in the middle");
}

void test_klub_font(const std::filesystem::path& root) {
    core::Vfs vfs;
    core::mount_installation(vfs, root, core::load_installation_config(root));
    const auto file = core::VirtualPath::parse("TRAINS/TRAINSET/mdd_2TE10-Alias/CAB/stanc.ace");
    if (!file || !vfs.exists(*file)) {
        std::cout << "2TE10 cab font: not installed, skipped" << std::endl;
        return;
    }
    const auto decoded = formats::decode_ace_rgba(vfs, *file);
    check(decoded.ok(), "stanc.ace decodes");
    if (!decoded.ok()) return;
    const auto image = viewer::glyph_image(decoded.image->width, decoded.image->height, decoded.image->pixels);
    // The cab's label 22 (the target's name): its alphabet lists ІЇЄҐ with nothing drawn.
    const std::u32string letters = U"АБВГДЕЁЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯ0123456789.,-ІЇЄҐ";
    const GlyphGrid grid{.alphabet = letters,
                         .per_row = 10,
                         .width = 0.04595f,
                         .height = 0.15683f,
                         .step_u = 0.04595f + 0.05394f,
                         .step_v = 0.15683f + 0.05279f};
    const int w = static_cast<int>(std::lround(0.04595 * decoded.image->width)), h = static_cast<int>(std::lround(0.15683 * decoded.image->height));
    const auto i = viewer::glyph_pieces(U'I', grid, &image);
    check(i.size() == 1 && i[0].glyph == static_cast<std::uint32_t>(letters.find(U'Т')), "КЛУБ font: I from Т");
    const auto v = viewer::glyph_pieces(U'V', grid, &image);
    check(v.size() == 2, "КЛУБ font: V from Н and Х");
    if (i.empty() || v.size() != 2) return;
    const auto drawn_i = render(image, grid, i, w, h);
    const auto drawn_v = render(image, grid, v, w, h);
    std::cout << "  КЛУБ font, I:\n";
    print(drawn_i, 3);
    std::cout << "  КЛУБ font, V:\n";
    print(drawn_v, 3);
    // V: ink at both top corners and the bottom's middle, none at the bottom's corners.
    const auto ink_near = [&](const std::vector<std::vector<bool>>& box, const float fx, const float fy) {
        const int cx = static_cast<int>(fx * static_cast<float>(w)), cy = static_cast<int>(fy * static_cast<float>(h));
        for (int y = cy - 3; y <= cy + 3; ++y)
            for (int x = cx - 3; x <= cx + 3; ++x)
                if (y >= 0 && x >= 0 && y < h && x < w && box[static_cast<std::size_t>(y)][static_cast<std::size_t>(x)]) return true;
        return false;
    };
    check(ink_near(drawn_v, 0.08f, 0.15f) && ink_near(drawn_v, 0.92f, 0.15f), "КЛУБ V: top corners");
    check(ink_near(drawn_v, 0.47f, 0.82f) && !ink_near(drawn_v, 0.08f, 0.82f) && !ink_near(drawn_v, 0.92f, 0.82f), "КЛУБ V: the bottom's middle only");
    check(ink_near(drawn_i, 0.45f, 0.15f) && ink_near(drawn_i, 0.45f, 0.8f) && !ink_near(drawn_i, 0.08f, 0.5f), "КЛУБ I: a stem in the middle");
}

} // namespace

int main(int argc, char** argv) {
    test_dot_font();
    if (argc > 1) test_klub_font(argv[1]);
    std::cout << (failures ? "FAILED" : "passed") << '\n';
    return failures ? 1 : 0;
}
