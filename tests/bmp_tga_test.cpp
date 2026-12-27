// BMP and TGA (formats/bmp_tga.cpp): the kinds in use read texel for texel,
// headers that say what is not so refused before any memory is taken. Then
// all of them with bytes spoilt and cut at every place: an error or a whole
// image, never a fall, and nothing read past the file's end.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <new>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/formats/bmp_tga.hpp>

using namespace openrts;

namespace {

int failures = 0;
void check(const bool condition, const std::string& what) {
    if (condition) return;
    if (++failures <= 40) std::cerr << "FAIL: " << what << '\n';
}

std::size_t largest = 0; // the most memory asked for at once

} // namespace

void* operator new(const std::size_t size) {
    largest = (std::max)(largest, size);
    if (void* const memory = std::malloc(size ? size : 1)) return memory;
    throw std::bad_alloc();
}
void operator delete(void* const memory) noexcept { std::free(memory); }
void operator delete(void* const memory, std::size_t) noexcept { std::free(memory); }

namespace {

using Texel = std::array<std::uint8_t, 4>;
enum class Kind { bmp, tga };

// The image each file holds: 5 x 3 texels in pairs, of the first `of` of
// these colours; the fourth half clear where the file keeps an alpha.
constexpr std::uint32_t wide = 5, high = 3;
const std::vector<Texel> colours{{0, 0, 0, 255}, {255, 255, 255, 255}, {255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {255, 255, 0, 255}, {0, 255, 255, 255}, {255, 0, 255, 255}};
std::uint32_t index_at(const std::uint32_t x, const std::uint32_t y, const std::uint32_t of) { return ((x / 2) * 3 + y) % of; }
Texel colour_at(const std::uint32_t x, const std::uint32_t y, const std::uint32_t of, const bool alpha) {
    const auto index = index_at(x, y, of);
    auto c = colours[index];
    if (alpha && index == 3) c[3] = 128;
    return c;
}

void number(std::string& out, std::uint32_t value, int bytes) {
    for (; bytes > 0; --bytes, value >>= 8) out.push_back(static_cast<char>(value & 0xFFu));
}
std::uint32_t five(const std::uint8_t channel) { return channel ? 31u : 0u; }

struct Bmp {
    std::uint32_t header = 40, bits = 24, compression = 0;
    bool top_down = false;
    bool alpha = false; // the fourth byte kept, else left 0
};
std::uint32_t colours_of(const Bmp& o) { return o.bits < 3 ? 1u << o.bits : 8u; }

std::string make_bmp(const Bmp& o) {
    std::string head;
    number(head, o.header, 4);
    const int side = o.header == 12 ? 2 : 4;
    number(head, wide, side);
    number(head, o.top_down ? 0u - high : high, side);
    number(head, 1, 2);
    number(head, o.bits, 2);
    const std::array<std::uint32_t, 4> masks = o.bits == 16 ? std::array<std::uint32_t, 4>{0xF800u, 0x07E0u, 0x001Fu, 0u} : std::array<std::uint32_t, 4>{0x00FF0000u, 0x0000FF00u, 0x000000FFu, 0xFF000000u};
    if (o.header > 16) {
        number(head, o.compression, 4);
        head.append(20, '\0');
        if (o.header > 40)
            for (const auto mask : masks) number(head, mask, 4);
        head.resize(o.header, '\0');
        if (o.header == 40 && o.compression == 3)
            for (std::size_t i = 0; i < 3; ++i) number(head, masks[i], 4);
    }
    if (o.bits <= 8) {
        for (std::uint32_t i = 0; i < (1u << o.bits); ++i) {
            const auto c = i < colours.size() ? colours[i] : Texel{};
            head += {static_cast<char>(c[2]), static_cast<char>(c[1]), static_cast<char>(c[0])};
            if (o.header != 12) head.push_back('\0');
        }
    }
    std::string pixels;
    for (std::uint32_t k = 0; k < high; ++k) {
        const auto y = o.top_down ? k : high - 1 - k;
        std::string row;
        std::uint32_t kept = 0, held = 0; // bits under a byte
        for (std::uint32_t x = 0; x < wide; ++x) {
            const auto c = colour_at(x, y, colours_of(o), o.alpha);
            if (o.bits <= 8) {
                kept = (kept << o.bits) | index_at(x, y, colours_of(o));
                if ((held += o.bits) == 8) {
                    number(row, kept, 1);
                    kept = held = 0;
                }
            } else if (o.bits == 16) {
                const bool six = o.compression == 3; // 5:6:5
                number(row, six ? (five(c[0]) << 11) | (c[1] ? 0x07E0u : 0u) | five(c[2]) : (five(c[0]) << 10) | (five(c[1]) << 5) | five(c[2]), 2);
            } else {
                number(row, c[2] | (c[1] << 8) | (c[0] << 16) | (o.alpha ? std::uint32_t{c[3]} << 24 : 0u), static_cast<int>(o.bits / 8));
            }
        }
        if (held) number(row, kept << (8 - held), 1);
        row.resize((row.size() + 3) / 4 * 4, '\0');
        pixels += row;
    }
    std::string out = "BM";
    number(out, static_cast<std::uint32_t>(14 + head.size() + pixels.size()), 4);
    number(out, 0, 4);
    number(out, static_cast<std::uint32_t>(14 + head.size()), 4);
    return out + head + pixels;
}

struct Tga {
    std::uint32_t kind = 2, bits = 24; // 1 by a palette, 2 colours, 3 grey
    std::uint32_t map_bits = 0;        // a palette's
    bool rle = false, top = false, right = false, alpha = false;
    std::string note{}; // its own text before the pixels
};
std::uint32_t colours_of(const Tga& o) { return o.kind == 3 ? 2u : 8u; }

std::string make_tga(const Tga& o) {
    const auto colour = [&](std::string& out, const Texel& c, const std::uint32_t bits) {
        if (bits == 8) return number(out, c[0], 1);
        if (bits <= 16) return number(out, (c[3] > 127 ? 0x8000u : 0u) | (five(c[0]) << 10) | (five(c[1]) << 5) | five(c[2]), 2);
        number(out, c[2] | (c[1] << 8) | (c[0] << 16) | (std::uint32_t{c[3]} << 24), static_cast<int>(bits / 8));
    };
    constexpr std::uint32_t first = 2; // of the palette's numbers
    std::string out;
    number(out, static_cast<std::uint32_t>(o.note.size()), 1);
    number(out, o.map_bits ? 1u : 0u, 1);
    number(out, o.kind + (o.rle ? 8u : 0u), 1);
    number(out, o.map_bits ? first : 0u, 2);
    number(out, o.map_bits ? 8u : 0u, 2);
    number(out, o.map_bits, 1);
    number(out, 0, 4);
    number(out, wide, 2);
    number(out, high, 2);
    number(out, o.bits, 1);
    number(out, (o.top ? 0x20u : 0u) | (o.right ? 0x10u : 0u) | (o.alpha ? (o.bits == 32 ? 8u : 1u) : 0u), 1);
    out += o.note;
    if (o.map_bits)
        for (const auto& c : colours) colour(out, c, o.map_bits);
    std::vector<std::string> texels;
    for (std::uint32_t j = 0; j < high; ++j) {
        for (std::uint32_t i = 0; i < wide; ++i) {
            const auto x = o.right ? wide - 1 - i : i, y = o.top ? j : high - 1 - j;
            texels.emplace_back();
            if (o.kind == 1) number(texels.back(), first + index_at(x, y, 8), static_cast<int>(o.bits / 8));
            else colour(texels.back(), colour_at(x, y, colours_of(o), o.alpha), o.bits);
        }
    }
    if (!o.rle) {
        for (const auto& t : texels) out += t;
        return out;
    }
    // The first four as they are, then those alike together.
    out.push_back('\x03');
    for (std::size_t i = 0; i < 4; ++i) out += texels[i];
    for (std::size_t i = 4, run = 1; i < texels.size(); i += run) {
        for (run = 1; i + run < texels.size() && texels[i + run] == texels[i];) ++run;
        number(out, 0x80u | static_cast<std::uint32_t>(run - 1), 1);
        out += texels[i];
    }
    return out;
}

// Decoded twice with other bytes after the file's end: they change nothing.
formats::PngDecodeResult decoded(const Kind kind, const std::string& bytes) {
    const auto decode = [&](const std::string& all) {
        const auto file = std::string_view(all).substr(0, bytes.size());
        return kind == Kind::bmp ? formats::decode_bmp(file) : formats::decode_tga(file);
    };
    largest = 0;
    auto one = decode(bytes + std::string(256, '\0'));
    const auto other = decode(bytes + std::string(256, '\xFF'));
    check(one.error == other.error && one.ok() == other.ok() && (!one.ok() || one.image->pixels == other.image->pixels), "read past the file's end: " + one.error);
    // A texel takes a bit of the file at the least, 128 alike two bytes.
    check(largest < bytes.size() * 300 + (1u << 20), "memory beyond what the file can hold: " + std::to_string(largest) + " for " + std::to_string(bytes.size()));
    return one;
}

struct Good {
    std::string name;
    Kind kind = Kind::bmp;
    std::string bytes;
    std::uint32_t colours = 8;
    bool alpha = false;
};

std::vector<Good> good_files() {
    std::vector<Good> out;
    const auto bmp = [&](const std::string& name, const Bmp& o) { out.push_back({name + " BMP", Kind::bmp, make_bmp(o), colours_of(o), o.alpha}); };
    for (const auto bits : {1u, 2u, 4u, 8u, 16u, 24u, 32u}) {
        bmp(std::to_string(bits) + "-bit", {.bits = bits});
        bmp(std::to_string(bits) + "-bit top down", {.bits = bits, .top_down = true});
    }
    for (const auto bits : {1u, 8u, 24u}) bmp("OS/2's " + std::to_string(bits) + "-bit", {.header = 12, .bits = bits});
    bmp("OS/2's second, cut short,", {.header = 16, .bits = 24});
    bmp("5:6:5", {.bits = 16, .compression = 3});
    bmp("32-bit with masks", {.bits = 32, .compression = 3});
    bmp("version 4 with alpha", {.header = 108, .bits = 32, .compression = 3, .alpha = true});
    bmp("version 5 with alpha", {.header = 124, .bits = 32, .compression = 3, .alpha = true});
    const auto tga = [&](const std::string& name, Tga o) {
        for (const bool rle : {false, true}) {
            o.rle = rle;
            out.push_back({name + (rle ? " packed TGA" : " TGA"), Kind::tga, make_tga(o), colours_of(o), o.alpha});
        }
    };
    for (const auto bits : {15u, 16u, 24u, 32u}) tga(std::to_string(bits) + "-bit", {.bits = bits});
    tga("32-bit with alpha", {.bits = 32, .top = true, .alpha = true});
    tga("grey", {.kind = 3, .bits = 8});
    for (const auto bits : {16u, 24u, 32u}) tga("palette of " + std::to_string(bits) + " bits", {.kind = 1, .bits = 8, .map_bits = bits});
    tga("palette by 16-bit numbers", {.kind = 1, .bits = 16, .map_bits = 24});
    tga("top down", {.top = true});
    tga("right to left", {.right = true, .note = "a note"});
    tga("one with a palette it needs not", {.map_bits = 24});
    return out;
}

void test_good(const std::vector<Good>& files) {
    for (const auto& file : files) {
        const auto image = decoded(file.kind, file.bytes);
        check(image.ok(), file.name + " reads: " + image.error);
        if (!image.ok()) continue;
        check(image.image->width == wide && image.image->height == high && image.image->pixels.size() == wide * high * 4, file.name + ": its size");
        if (image.image->pixels.size() != wide * high * 4) continue;
        for (std::uint32_t y = 0; y < high; ++y)
            for (std::uint32_t x = 0; x < wide; ++x) {
                const auto want = colour_at(x, y, file.colours, file.alpha);
                const auto* const got = image.image->pixels.data() + (y * wide + x) * 4;
                check(std::equal(want.begin(), want.end(), got), file.name + ": the texel " + std::to_string(x) + ", " + std::to_string(y) + " is " + std::to_string(got[0]) + " "
                                                                     + std::to_string(got[1]) + " " + std::to_string(got[2]) + " " + std::to_string(got[3]));
            }
    }
}

// A good file with one number of its header another.
void test_refused() {
    const auto with = [](std::string bytes, const std::size_t at, const std::uint32_t value, const int length) {
        std::string number_bytes;
        number(number_bytes, value, length);
        return bytes.replace(at, number_bytes.size(), number_bytes);
    };
    const auto refused = [](const Kind kind, const std::string& bytes, const std::string& what) {
        const auto image = decoded(kind, bytes);
        check(!image.ok() && !image.error.empty() && !image.image, what + " is refused" + (image.ok() ? "" : ": " + image.error));
        check(largest < (1u << 20), what + ": no memory taken for it: " + std::to_string(largest));
    };
    const auto bmp = make_bmp({});
    for (const auto header : {0u, 11u, 13u, 15u, 0x7FFFFFFFu, 0xFFFFFFFFu}) refused(Kind::bmp, with(bmp, 14, header, 4), "a BMP with a header of " + std::to_string(header));
    for (const auto bits : {0u, 3u, 5u, 12u, 48u, 64u, 65535u}) refused(Kind::bmp, with(bmp, 28, bits, 2), "a BMP of " + std::to_string(bits) + " bits");
    for (const auto side : {0u, 0x80000000u, 16385u, 65536u, 0x7FFFFFFFu})
        for (const auto at : {18u, 22u}) refused(Kind::bmp, with(bmp, at, side, 4), "a BMP of a side " + std::to_string(side));
    refused(Kind::bmp, with(bmp, 30, 1, 4), "a BMP packed by runs");
    for (const auto data : {0xFFFFFFF0u, static_cast<std::uint32_t>(bmp.size()), 56u}) refused(Kind::bmp, with(bmp, 10, data, 4), "a BMP with its pixels from " + std::to_string(data));
    // The largest there may be, in 58 bytes.
    for (const auto bits : {1u, 8u, 24u, 32u}) {
        auto small = make_bmp({.bits = bits}).substr(0, 58);
        small = with(with(small, 18, 16384, 4), 22, 16384, 4);
        refused(Kind::bmp, small, "a " + std::to_string(bits) + "-bit BMP of 58 bytes that says 16384 x 16384");
    }
    const auto tga = make_tga({}), packed = make_tga({.rle = true}), mapped = make_tga({.kind = 1, .bits = 8, .map_bits = 24});
    for (const auto kind : {0u, 4u, 5u, 8u, 12u, 32u, 255u}) refused(Kind::tga, with(tga, 2, kind, 1), "a TGA of the kind " + std::to_string(kind));
    for (const auto bits : {0u, 1u, 7u, 12u, 25u, 64u, 255u}) refused(Kind::tga, with(tga, 16, bits, 1), "a TGA of " + std::to_string(bits) + " bits");
    for (const auto bits : {24u, 32u}) refused(Kind::tga, with(mapped, 16, bits, 1), "a palette's TGA of " + std::to_string(bits) + " bits");
    for (const auto bits : {0u, 5u, 255u}) refused(Kind::tga, with(mapped, 7, bits, 1), "a TGA with a palette of " + std::to_string(bits) + " bits");
    refused(Kind::tga, with(mapped, 1, 0, 1), "a palette's TGA without it");
    for (const auto& file : {tga, packed, mapped})
        for (const auto side : {0u, 16384u, 16385u, 65535u}) refused(Kind::tga, with(with(file, 12, side, 2), 14, side, 2), "a small TGA that says " + std::to_string(side) + " a side");
}

// Cut at every place, each byte of its header another, a few bytes anywhere.
void spoil(const std::vector<Good>& files, const Kind kind, const int times) {
    std::mt19937 random(20261225u);
    std::size_t taken = 0, refused = 0;
    const auto attempt = [&](const Good& file, const std::string& bytes) {
        const auto image = decoded(kind, bytes);
        ++(image.ok() ? taken : refused);
        if (image.ok())
            check(image.image->width > 0 && image.image->height > 0 && image.image->pixels.size() == std::size_t{image.image->width} * image.image->height * 4, file.name + ": spoilt and taken, its size");
        else
            check(!image.error.empty() && !image.image, file.name + ": refused with no reason");
    };
    for (const auto& file : files) {
        if (file.kind != kind) continue;
        for (std::size_t length = 0; length < file.bytes.size(); ++length) attempt(file, file.bytes.substr(0, length));
        for (std::size_t at = 0; at < (std::min<std::size_t>)(file.bytes.size(), 140); ++at)
            for (const int value : {0, 1, 2, 3, 8, 15, 16, 24, 32, 64, 127, 128, 254, 255}) {
                auto bytes = file.bytes;
                bytes[at] = static_cast<char>(value);
                attempt(file, bytes);
            }
        for (int i = 0; i < times; ++i) {
            auto bytes = file.bytes;
            for (auto k = 1 + random() % 4; k > 0; --k) bytes[random() % (random() % 2 ? bytes.size() : (std::min<std::size_t>)(bytes.size(), 70))] = static_cast<char>(random() & 0xFFu);
            attempt(file, bytes);
        }
    }
    std::cout << (kind == Kind::bmp ? "BMP: " : "TGA: ") << taken << " taken, " << refused << " refused\n";
}

} // namespace

int main(const int argc, char** argv) {
    const int times = argc > 1 ? std::atoi(argv[1]) : 1500;
    const auto files = good_files();
    test_good(files);
    test_refused();
    spoil(files, Kind::bmp, times);
    spoil(files, Kind::tga, times);
    if (failures == 0) std::cout << "BMP and TGA: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
