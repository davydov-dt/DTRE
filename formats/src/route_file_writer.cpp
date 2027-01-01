// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A route's .trk written back from its values (the editor's Route
// component, docs/editor.md 2.5): what parse_route_definition reads, and
// the file's other blocks as they were.

#include <openrts/formats/route_world.hpp>

#include <cstdio>

#include "text_tokenizer.hpp"

namespace openrts::formats {

namespace {

bool known_block(const std::string_view name) {
    for (const auto* known : {"RouteID", "Name", "RouteStart", "Environment", "SpeedLimit", "TempRestrictedSpeed", "TimetableTollerance",
                              "Electrified", "ORTSAddMountRoutePath", "ORTSGeoAnchor"})
        if (detail::equals_ignore_case(name, known)) return true;
    return false;
}

bool space(const char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

// From `at` (an opening bracket) past its closing one; strings skipped.
std::size_t past_block(const std::string_view text, std::size_t at) {
    int depth = 0;
    for (; at < text.size(); ++at) {
        const char c = text[at];
        if (c == '"') {
            for (++at; at < text.size() && text[at] != '"'; ++at)
                if (text[at] == '\\') ++at;
        } else if (c == '(') {
            ++depth;
        } else if (c == ')') {
            if (--depth == 0) return at + 1;
        }
    }
    return text.size();
}

std::string trk_string(const std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') out.push_back('\\');
        out.push_back(c);
    }
    return out + "\"";
}

std::string number(const double value, const int digits) {
    char buffer[40];
    std::snprintf(buffer, sizeof buffer, "%.*g", digits, value);
    return buffer;
}

} // namespace

std::vector<std::string> route_file_other_blocks(const std::string_view trk_bytes, std::string* error) {
    std::vector<std::string> blocks;
    std::string decode_error;
    const auto decoded = detail::decode_text(trk_bytes, decode_error);
    if (!decoded) {
        if (error) *error = decode_error;
        return blocks;
    }
    const std::string_view text = *decoded;
    // Inside Tr_RouteFile ( ... ).
    std::size_t at = 0;
    for (;;) {
        const auto found = text.find("Tr_RouteFile", at);
        if (found == std::string_view::npos) {
            if (error) *error = "no Tr_RouteFile block";
            return blocks;
        }
        at = found + 12;
        while (at < text.size() && space(text[at])) ++at;
        if (at < text.size() && text[at] == '(') break;
    }
    const auto end = past_block(text, at) - 1; // its closing bracket
    ++at;
    while (at < end) {
        while (at < end && space(text[at])) ++at;
        if (at >= end) break;
        const auto start = at;
        if (text[at] == '"') {
            at = past_block(text, at); // a stray string: kept
        } else {
            while (at < end && !space(text[at]) && text[at] != '(' && text[at] != ')') ++at;
        }
        const auto name = text.substr(start, at - start);
        auto after = at;
        while (after < end && space(text[after])) ++after;
        if (after < end && text[after] == '(') at = past_block(text, after);
        if (at == start) ++at; // a stray bracket
        if (!known_block(name)) blocks.emplace_back(text.substr(start, at - start));
    }
    return blocks;
}

std::string route_file_text(const RouteDefinition& route, const std::vector<std::string>& other_blocks) {
    std::string out = "SIMISA@@@@@@@@@@JINX0r1t______\r\n\r\nTr_RouteFile (\r\n";
    out += "\tRouteID ( " + trk_string(route.route_id) + " )\r\n";
    if (!route.name.empty()) out += "\tName ( " + trk_string(route.name) + " )\r\n";
    if (route.start)
        out += "\tRouteStart ( " + std::to_string(route.start->tile_x) + " " + std::to_string(route.start->tile_z) + " "
               + number(route.start->x, 17) + " " + number(route.start->z, 17) + " )\r\n";
    if (!route.environments.empty()) {
        out += "\tEnvironment (\r\n";
        for (const auto& e : route.environments) out += "\t\t" + e.condition + " ( " + trk_string(e.file) + " )\r\n";
        out += "\t)\r\n";
    }
    if (route.speed_limit != 0.0f) out += "\tSpeedLimit ( " + number(route.speed_limit, 9) + " )\r\n";
    if (route.temp_restricted_speed != 0.0f) out += "\tTempRestrictedSpeed ( " + number(route.temp_restricted_speed, 9) + " )\r\n";
    if (route.timetable_tolerance != 0.0f) out += "\tTimetableTollerance ( " + number(route.timetable_tolerance, 9) + " )\r\n";
    if (route.electrified) out += "\tElectrified ( 00000001 )\r\n";
    for (const auto& m : route.mounted_routes) out += "\tORTSAddMountRoutePath ( " + trk_string(m) + " )\r\n";
    if (route.geo_anchor) {
        const auto& a = *route.geo_anchor;
        out += "\tORTSGeoAnchor ( " + std::to_string(a.tile_x) + " " + std::to_string(a.tile_z) + " " + number(a.x, 17) + " " + number(a.z, 17) + " "
               + number(a.latitude, 17) + " " + number(a.longitude, 17) + " )\r\n";
    }
    for (const auto& block : other_blocks) out += "\t" + block + "\r\n";
    out += ")\r\n";
    return out;
}

std::string utf16_file_bytes(const std::string_view utf8) {
    std::string out = "\xFF\xFE";
    out.reserve(2 + utf8.size() * 2);
    const auto unit = [&](const std::uint32_t u) {
        out.push_back(static_cast<char>(u & 0xFF));
        out.push_back(static_cast<char>((u >> 8) & 0xFF));
    };
    for (std::size_t i = 0; i < utf8.size();) {
        const auto c = static_cast<unsigned char>(utf8[i]);
        std::uint32_t code = c;
        std::size_t length = 1;
        if (c >= 0xF0 && i + 3 < utf8.size()) {
            code = (c & 0x07u) << 18 | (static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu) << 12 | (static_cast<unsigned char>(utf8[i + 2]) & 0x3Fu) << 6
                   | (static_cast<unsigned char>(utf8[i + 3]) & 0x3Fu);
            length = 4;
        } else if (c >= 0xE0 && i + 2 < utf8.size()) {
            code = (c & 0x0Fu) << 12 | (static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu) << 6 | (static_cast<unsigned char>(utf8[i + 2]) & 0x3Fu);
            length = 3;
        } else if (c >= 0xC0 && i + 1 < utf8.size()) {
            code = (c & 0x1Fu) << 6 | (static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu);
            length = 2;
        }
        i += length;
        if (code >= 0x10000) {
            code -= 0x10000;
            unit(0xD800 + (code >> 10));
            unit(0xDC00 + (code & 0x3FF));
        } else {
            unit(code);
        }
    }
    return out;
}

} // namespace openrts::formats
