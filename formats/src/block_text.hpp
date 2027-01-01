// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A text in RTS's brackets edited in place, the rest of it kept as it is
// written: what the consist's document (consist_document.cpp) and a car's
// companion (car_companion.cpp) share. A place is found as the game finds
// it (rts_text.hpp, on the text lower-cased with its comments blanked: the
// same length), a block added with the lines round it, taken out with the
// blank text that parted it.
// Internal to openrts_formats.

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "rts_text.hpp"

namespace openrts::formats::detail {

// The text as RTS searches it: lower case, comments blanked (the same
// length, so a place in it is the place in the text).
[[nodiscard]] inline std::string searched(const std::string& text) {
    std::string lower = text;
    for (auto& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    rts_blank_comments(lower);
    return lower;
}

// A block found by its content (rts_find): where its keyword starts and
// where it ends (past its closing bracket; its content's end when it has
// none before `limit`).
struct Extent {
    std::size_t begin{}, end{};
};
[[nodiscard]] inline Extent extent_of(const std::string_view t, const TextRange content, const std::size_t keyword_length, const std::size_t limit) {
    std::size_t open = content.begin;
    while (open > 0 && t[open - 1] != '(') --open;
    std::size_t k = open > 0 ? open - 1 : 0;
    while (k > 0 && rts_space(t[k - 1])) --k;
    Extent extent;
    extent.begin = k >= keyword_length ? k - keyword_length : 0;
    std::size_t close = content.end;
    while (close < limit && close < t.size() && rts_space(t[close])) ++close;
    extent.end = close < limit && close < t.size() && t[close] == ')' ? close + 1 : content.end;
    return extent;
}

[[nodiscard]] inline bool ascii(const std::string_view text) {
    return std::all_of(text.begin(), text.end(), [](const char c) { return static_cast<unsigned char>(c) < 0x80; });
}

// A file's or a folder's name as a .con writes it: quoted when it has a
// space or a bracket.
[[nodiscard]] inline std::string word(const std::string_view name) {
    std::string clean;
    for (const char c : name)
        if (c != '"' && c != '\r' && c != '\n') clean.push_back(c);
    const bool plain = !clean.empty() && std::none_of(clean.begin(), clean.end(), [](const char c) { return rts_space(c) || c == '(' || c == ')'; });
    return plain ? clean : '"' + clean + '"';
}

inline void put_unit(std::string& out, const std::uint32_t unit) {
    out.push_back(static_cast<char>(unit & 0xFF));
    out.push_back(static_cast<char>((unit >> 8) & 0xFF));
}

// UTF-8 as UTF-16LE with its byte order mark (a surrogate written as three
// bytes by decode_text goes back as the unit it was; a byte that is no
// UTF-8 as itself).
[[nodiscard]] inline std::string utf16_bytes(const std::string_view text) {
    std::string out;
    out.reserve(text.size() * 2 + 2);
    out.push_back('\xFF');
    out.push_back('\xFE');
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        const auto tail = [&](const std::size_t k) {
            return i + k < text.size() && (static_cast<unsigned char>(text[i + k]) & 0xC0) == 0x80 ? static_cast<unsigned char>(text[i + k]) & 0x3Fu : 0x100u;
        };
        std::uint32_t code = c;
        std::size_t length = 1;
        if (c >= 0xF0 && tail(1) < 0x100 && tail(2) < 0x100 && tail(3) < 0x100) {
            code = ((c & 0x07u) << 18) | (tail(1) << 12) | (tail(2) << 6) | tail(3);
            length = 4;
        } else if (c >= 0xE0 && c < 0xF0 && tail(1) < 0x100 && tail(2) < 0x100) {
            code = ((c & 0x0Fu) << 12) | (tail(1) << 6) | tail(2);
            length = 3;
        } else if (c >= 0xC0 && c < 0xE0 && tail(1) < 0x100) {
            code = ((c & 0x1Fu) << 6) | tail(1);
            length = 2;
        }
        i += length;
        if (code >= 0x10000) {
            code -= 0x10000;
            put_unit(out, 0xD800 + (code >> 10));
            put_unit(out, 0xDC00 + (code & 0x3FF));
        } else {
            put_unit(out, code);
        }
    }
    return out;
}

// The spaces and tabs a line starts with when `at` is its first word;
// nothing (and `own_line` false) when something stands before it.
[[nodiscard]] inline std::string indent_at(const std::string& text, const std::size_t at, bool& own_line) {
    std::size_t begin = at;
    while (begin > 0 && (text[begin - 1] == ' ' || text[begin - 1] == '\t')) --begin;
    own_line = begin == 0 || text[begin - 1] == '\n' || text[begin - 1] == '\r';
    return own_line ? text.substr(begin, at - begin) : std::string();
}

[[nodiscard]] inline bool blank(const std::string_view text) {
    return std::all_of(text.begin(), text.end(), [](const char c) { return rts_space(c); });
}

[[nodiscard]] inline std::string newline_of(const std::string& text) {
    return text.find('\n') != std::string::npos && text.find("\r\n") == std::string::npos ? "\n" : "\r\n";
}

[[nodiscard]] inline std::string in_quotes(const std::string_view name) {
    auto out = word(name);
    return out.starts_with('"') ? out : '"' + out + '"';
}

[[nodiscard]] inline std::string low(const std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// The end of the quoted word that begins at `at`: past its closing quote;
// where that is forgotten (RTS reads on to the next quote, however far: some
// files' Name), the bracket closing its block or the end of its line.
[[nodiscard]] inline std::size_t quoted_end(const std::string& text, const std::size_t at, const std::size_t limit) {
    const auto line = (std::min)(text.find_first_of("\r\n", at), limit);
    if (const auto close = text.find('"', at + 1); close < line) return close + 1;
    auto end = at + 1;
    for (int depth = 0; end < line && (text[end] != ')' || depth > 0); ++end) depth += text[end] == '(' ? 1 : text[end] == ')' ? -1 : 0;
    while (end > at + 1 && rts_space(text[end - 1])) --end;
    return end;
}

// A number as short as it reads back the same: 45, 0.43, -0.005.
[[nodiscard]] inline std::string number(const float value) {
    if (!std::isfinite(value)) return "0";
    char buffer[64];
    const auto done = std::to_chars(buffer, buffer + sizeof buffer, value, std::chars_format::fixed);
    return done.ec == std::errc() ? std::string(buffer, done.ptr) : std::string("0");
}

// A mass in kg as a .con writes one: in tonnes when that reads back the same.
[[nodiscard]] inline std::string mass_text(const float kilograms) {
    const auto tonnes = number(kilograms / 1000.0f) + "t";
    if (std::abs(kilograms) >= 1000.0f && static_cast<float>(rts_quantity(tonnes)) == kilograms) return tonnes;
    return number(kilograms);
}

// What parts a new block from the last thing in a block's `content`: a line
// of its own with their indent, or a space where they stand on one line.
[[nodiscard]] inline std::string gap_in(const std::string& text, const TextRange content) {
    bool own_line = false;
    auto indent = indent_at(text, content.begin, own_line);
    if (!own_line) {
        const auto last = content.empty() ? std::string::npos : text.rfind('\n', content.end - 1);
        if (last == std::string::npos || last < content.begin) return " ";
        auto end = last + 1;
        while (end < text.size() && (text[end] == ' ' || text[end] == '\t')) ++end;
        indent = text.substr(last + 1, end - last - 1);
    }
    return newline_of(text) + indent;
}

// `block` as the last thing of a block's `content`.
inline void add_block(std::string& text, const TextRange content, const std::string& block) {
    if (content.empty()) {
        const bool parted = content.begin > 0 && rts_space(text[content.begin - 1]);
        text.insert(content.begin, (parted ? "" : " ") + block + " ");
    } else {
        text.insert(content.end, gap_in(text, content) + block);
    }
}

// A block of `content` taken out with the blank text that parted it from
// what stands before it (the first one: from what follows).
inline void erase_block(std::string& text, const TextRange content, const Extent block) {
    auto begin = block.begin;
    auto end = block.end;
    while (begin > content.begin && rts_space(text[begin - 1])) --begin;
    if (begin <= content.begin) {
        begin = block.begin;
        const bool alone = block.end >= content.end;
        while (end < text.size() && (alone || end < content.end) && rts_space(text[end])) ++end;
    }
    text.erase(begin, end - begin);
}

// The first values of a block's content put in place of what it has there,
// the rest kept; those it has not after them.
inline void write_values(std::string& text, const std::string_view lower, const TextRange block, const std::vector<std::string>& values) {
    std::vector<TextRange> places;
    std::size_t at = block.begin;
    while (places.size() < values.size() && at < block.end) {
        auto end = at;
        if (lower[end] == '"') {
            ++end;
            while (end < block.end && lower[end] != '"') ++end;
            if (end < block.end) ++end;
        } else {
            while (end < block.end && !rts_space(lower[end]) && lower[end] != '(' && lower[end] != ')') ++end;
        }
        if (end == at) break; // a block of its own: no more values
        places.push_back({at, end});
        at = rts_next(lower, at, block.end);
    }
    std::string rest;
    for (auto i = places.size(); i < values.size(); ++i) rest += (rest.empty() ? "" : " ") + values[i];
    if (!rest.empty()) {
        if (places.empty()) {
            const bool parted = block.begin > 0 && rts_space(text[block.begin - 1]);
            text.insert(block.begin, (parted ? "" : " ") + rest + " ");
        } else {
            text.insert(places.back().end, " " + rest);
        }
    }
    for (auto i = places.size(); i-- > 0;) text.replace(places[i].begin, places[i].end - places[i].begin, values[i]);
}

} // namespace openrts::formats::detail
