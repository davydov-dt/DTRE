// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// MSTS world files (.w) in the binary SIMIS form (JINX0w0b), most often
// zlib-packed (SIMISA@F): MSTS routes such as Malohitovka ship them so; RTS
// routes are text. They are turned into the text form the world parser
// reads (route_world.cpp), with only the blocks and fields it uses.
//
// A block: token u16, flags u16, length u32 (what follows), a name (u8
// count, UTF-16), then its data or its blocks. Tokens of world files are
// numbered from 300 in MSTS's table (Static is 303, written 3); the numbers
// below are as written, read off Malohitovka's world files.

#include "world_binary.hpp"

#include "simis_inflate.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>


namespace openrts::formats::detail {
namespace {

enum class Field { u32, hex, f1, f2, f3, f4, u32x2, text, track_sections, signal_units, sign_shape, skip };

struct Token {
    std::uint16_t id;
    const char* name;
    Field field;
};

// Objects (their fields below), by the name the text form gives them.
constexpr Token objects[] = {
    {3, "Static", Field::skip},       {5, "TrackObj", Field::skip},   {6, "Dyntrack", Field::skip},
    {8, "Forest", Field::skip},       {11, "CollideObject", Field::skip}, {17, "Signal", Field::skip},
    {56, "Static", Field::skip}, // telegraph poles: a shape with its place, drawn as a static
    {62, "LevelCr", Field::skip},     {64, "Speedpost", Field::skip},
};

constexpr Token fields[] = {
    {95, "FileName", Field::text},
    {97, "Position", Field::f3},
    {645, "QDirection", Field::f4},
    {108, "UiD", Field::u32},
    {283, "VDbId", Field::u32},
    {101, "StaticDetailLevel", Field::u32},
    {104, "StaticFlags", Field::hex},
    {105, "CollideFlags", Field::u32},
    {119, "SectionIdx", Field::u32},
    {193, "Elevation", Field::f1},
    {109, "TrackSections", Field::track_sections},
    {158, "SignalSubObj", Field::hex},
    {186, "SignalUnits", Field::signal_units},
    {200, "Population", Field::u32},
    {201, "Area", Field::f2},
    {203, "ScaleRange", Field::f2},
    {854, "TreeTexture", Field::text},
    {855, "TreeSize", Field::f2},
    {622, "TrItemId", Field::u32x2},
    {822, "LevelCrParameters", Field::f2},
    {823, "LevelCrData", Field::u32x2},
    {824, "LevelCrTiming", Field::f3},
    {1231, "CrashProbability", Field::u32},
    {831, "Speed_Sign_Shape", Field::sign_shape},
    {834, "Speed_Digit_Tex", Field::text},
    {839, "Speed_Text_Size", Field::f3},
};

constexpr std::uint16_t world_file = 75;
constexpr std::uint16_t track_section = 110;
constexpr std::uint16_t section_curve = 120;
constexpr std::uint16_t signal_unit = 187;

struct Reader {
    const unsigned char* data;
    std::size_t size;
    std::size_t at = 0;
    bool ok = true;

    [[nodiscard]] bool has(const std::size_t n) const noexcept { return ok && at + n <= size; }
    std::uint32_t u32() {
        if (!has(4)) {
            ok = false;
            return 0;
        }
        std::uint32_t v;
        std::memcpy(&v, data + at, 4);
        at += 4;
        return v;
    }
    std::uint16_t u16() {
        if (!has(2)) {
            ok = false;
            return 0;
        }
        std::uint16_t v;
        std::memcpy(&v, data + at, 2);
        at += 2;
        return v;
    }
    float f32() {
        const auto v = u32();
        float f;
        std::memcpy(&f, &v, 4);
        return f;
    }
};

struct Block {
    std::uint16_t id = 0;
    std::size_t data = 0; // after the name
    std::size_t end = 0;
};

// The block at r.at, r.at moved past its name.
[[nodiscard]] bool open_block(Reader& r, Block& b, const std::size_t limit) {
    if (r.at + 9 > limit) return false;
    b.id = r.u16();
    (void)r.u16();
    const auto length = r.u32();
    b.end = r.at + length;
    if (!r.ok || b.end > limit || length < 1) return false;
    const auto name = r.data[r.at];
    r.at += 1 + 2 * static_cast<std::size_t>(name);
    b.data = r.at;
    return r.at <= b.end;
}

void utf8(std::string& out, const std::uint32_t code) {
    if (code < 0x80) {
        out.push_back(static_cast<char>(code));
    } else if (code < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (code >> 6)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xE0 | (code >> 12)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
}

void number(std::string& out, const float v) {
    char text[32];
    std::snprintf(text, sizeof text, " %.9g", static_cast<double>(v));
    out += text;
}

void number(std::string& out, const std::uint32_t v, const bool hex = false) {
    char text[16];
    std::snprintf(text, sizeof text, hex ? " %08x" : " %u", v);
    out += text;
}

void write_text(Reader& r, std::string& out) {
    const auto count = r.u16();
    out += " \"";
    for (std::uint16_t i = 0; i < count && r.ok; ++i) {
        const auto c = r.u16();
        if (c == '"') continue;
        utf8(out, c);
    }
    out += '"';
}

void write_field(Reader& r, const Token& t, const std::size_t end, std::string& out) {
    out += ' ';
    out += t.name;
    out += " (";
    switch (t.field) {
    case Field::u32: number(out, r.u32()); break;
    case Field::hex: number(out, r.u32(), true); break;
    case Field::f1: number(out, r.f32()); break;
    case Field::f2:
        for (int i = 0; i < 2; ++i) number(out, r.f32());
        break;
    case Field::f3:
        for (int i = 0; i < 3; ++i) number(out, r.f32());
        break;
    case Field::f4:
        for (int i = 0; i < 4; ++i) number(out, r.f32());
        break;
    case Field::u32x2:
        number(out, r.u32());
        number(out, r.u32());
        break;
    case Field::text: write_text(r, out); break;
    case Field::sign_shape: {
        const auto n = r.u32();
        number(out, n);
        for (std::uint32_t i = 0; i < n * 4 && r.has(4); ++i) number(out, r.f32());
        break;
    }
    case Field::track_sections:
        // TrackSection ( SectionCurve ( c ) uid a b )
        while (r.at < end) {
            Block s;
            if (!open_block(r, s, end)) break;
            if (s.id == track_section) {
                Block c;
                std::uint32_t curve = 0;
                if (open_block(r, c, s.end) && c.id == section_curve) curve = r.u32();
                r.at = c.end;
                out += " TrackSection ( SectionCurve (";
                number(out, curve);
                out += " )";
                number(out, r.u32());
                number(out, r.f32());
                number(out, r.f32());
                out += " )";
            }
            r.at = s.end;
        }
        break;
    case Field::signal_units: {
        // n, then SignalUnit ( sub TrItemId ( db item ) )
        number(out, r.u32());
        while (r.at < end) {
            Block u;
            if (!open_block(r, u, end)) break;
            if (u.id == signal_unit) {
                out += " SignalUnit (";
                number(out, r.u32());
                Block item;
                if (open_block(r, item, u.end) && item.id == 622) {
                    out += " TrItemId (";
                    number(out, r.u32());
                    number(out, r.u32());
                    out += " )";
                }
                out += " )";
            }
            r.at = u.end;
        }
        break;
    }
    case Field::skip: break;
    }
    out += " )";
}

} // namespace

std::optional<std::string> world_text_from_binary(const std::string_view bytes, std::string& error) {
    std::string inflated;
    std::string_view body = bytes;
    if (bytes.starts_with("SIMISA@F")) {
        if (bytes.size() < 16) {
            error = "Truncated packed world file.";
            return std::nullopt;
        }
        std::uint32_t declared;
        std::memcpy(&declared, bytes.data() + 8, 4);
        auto unpacked = inflate_simis(bytes.substr(16), declared, error);
        if (!unpacked) {
            error = "Packed world file does not inflate (" + error + ").";
            return std::nullopt;
        }
        inflated = std::move(*unpacked);
        body = inflated;
    } else if (bytes.starts_with("SIMISA@@@@@@@@@@")) {
        body = bytes.substr(16);
    } else {
        return std::nullopt; // a text file
    }
    if (body.starts_with("JINX0w0t") || body.starts_with("JINX0w1t")) {
        // Packed text: UTF-16 without its mark, or 8-bit.
        if (body.size() > 17 && body[17] == '\0') {
            std::string marked = "\xFF\xFE";
            marked += body.substr(16);
            return marked;
        }
        return std::string(body.substr(16));
    }
    if (!body.starts_with("JINX0w0b") && !body.starts_with("JINX0w1b")) {
        error = "Unknown world file form.";
        return std::nullopt;
    }
    Reader r{reinterpret_cast<const unsigned char*>(body.data()), body.size(), 16};
    Block file;
    if (!open_block(r, file, r.size) || file.id != world_file) {
        error = "Binary world file has no Tr_Worldfile.";
        return std::nullopt;
    }
    std::string out;
    out.reserve(body.size() * 2);
    while (r.ok && r.at < file.end) {
        Block object;
        if (!open_block(r, object, file.end)) break;
        const Token* kind = nullptr;
        for (const auto& t : objects)
            if (t.id == object.id) kind = &t;
        if (kind) {
            out += kind->name;
            out += " (";
            while (r.ok && r.at < object.end) {
                Block f;
                if (!open_block(r, f, object.end)) break;
                for (const auto& t : fields)
                    if (t.id == f.id) {
                        write_field(r, t, f.end, out);
                        break;
                    }
                r.at = f.end;
            }
            out += " )\n";
        }
        r.at = object.end;
    }
    if (!r.ok) {
        error = "Binary world file is cut short.";
        return std::nullopt;
    }
    return out;
}

} // namespace openrts::formats::detail
