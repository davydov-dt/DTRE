// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/editor/overlays.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <numbers>
#include <set>
#include <sstream>

#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/editor/map_marks.hpp>
#include <openrts/formats/png_file.hpp>

namespace openrts::editor {
namespace fs = std::filesystem;
namespace json5 = core::json5;

namespace {

constexpr double tile_size = 2048.0;
constexpr double max_latitude = 85.05112878;

[[nodiscard]] double number_or(const json5::Value& object, const std::string_view key, const double fallback) {
    const auto* v = object.find(key);
    return v && v->is_number() ? v->number : fallback;
}

[[nodiscard]] std::optional<std::string> slurp(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// Written beside, then put in place (a crash leaves the old file).
bool write_atomically(const fs::path& file, const std::string& bytes, std::string& error) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    auto temp = file;
    temp += ".writing";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!out) {
            error = "cannot write " + file.string();
            return false;
        }
    }
    fs::rename(temp, file, ec);
    if (ec) {
        fs::remove(temp, ec);
        error = "cannot write " + file.string();
        return false;
    }
    return true;
}

[[nodiscard]] std::optional<TileImage> decode_image(const std::string_view bytes) {
    const bool jpeg = bytes.size() > 3 && static_cast<unsigned char>(bytes[0]) == 0xFF && static_cast<unsigned char>(bytes[1]) == 0xD8;
    auto decoded = jpeg ? formats::decode_jpeg(bytes) : formats::decode_png(bytes);
    if (!decoded.ok()) return std::nullopt;
    TileImage out;
    out.width = decoded.image->width;
    out.height = decoded.image->height;
    out.pixels = std::move(decoded.image->pixels);
    if (out.pixels.size() != static_cast<std::size_t>(out.width) * out.height * 4) return std::nullopt;
    return out;
}

// FNV-1a: a source's folder name the same in every build.
[[nodiscard]] std::string short_hash(const std::string_view text) {
    std::uint64_t h = 1469598103934665603ull;
    for (const char c : text) {
        h ^= static_cast<unsigned char>(c);
        h *= 1099511628211ull;
    }
    char out[17];
    std::snprintf(out, sizeof(out), "%016llx", static_cast<unsigned long long>(h));
    return std::string(out, 8);
}

[[nodiscard]] std::string host_of(const std::string_view url) {
    auto rest = url.substr(url.find("://") == std::string_view::npos ? 0 : url.find("://") + 3);
    rest = rest.substr(0, rest.find('/'));
    std::string out;
    for (const char c : rest) out += std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' ? c : '_';
    return out.empty() ? std::string("tiles") : out;
}

[[nodiscard]] std::int64_t days_from_civil(std::int64_t y, const unsigned m, const unsigned d) {
    y -= m <= 2;
    const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
    const auto yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

// Straight RGBA8 at a pixel point (pixel centres at +0.5), bilinear,
// clamped at the edges.
void sample(const TileImage& image, const double u, const double v, double out[4]) {
    const double x = std::clamp(u - 0.5, 0.0, static_cast<double>(image.width - 1));
    const double y = std::clamp(v - 0.5, 0.0, static_cast<double>(image.height - 1));
    const auto x0 = static_cast<std::uint32_t>(x), y0 = static_cast<std::uint32_t>(y);
    const auto x1 = (std::min)(x0 + 1, image.width - 1), y1 = (std::min)(y0 + 1, image.height - 1);
    const double fx = x - x0, fy = y - y0;
    const auto at = [&](const std::uint32_t px, const std::uint32_t py, const int c) {
        return static_cast<double>(image.pixels[(static_cast<std::size_t>(py) * image.width + px) * 4 + c]);
    };
    for (int c = 0; c < 4; ++c)
        out[c] = (at(x0, y0, c) * (1 - fx) + at(x1, y0, c) * fx) * (1 - fy) + (at(x0, y1, c) * (1 - fx) + at(x1, y1, c) * fx) * fy;
}

// The same longitude, the turn of it nearest to `middle`.
[[nodiscard]] double near_longitude(const double longitude, const double middle) {
    return middle + std::remainder(longitude - middle, 360.0);
}

// Straight colour `rgba` (0..255) over the premultiplied texel by `opacity`.
void blend(std::uint8_t* texel, const double rgba[4], const double opacity) {
    const double a = rgba[3] / 255.0 * opacity;
    if (a <= 0.0) return;
    for (int c = 0; c < 3; ++c) texel[c] = static_cast<std::uint8_t>(std::lround(std::clamp(rgba[c] * a + texel[c] * (1.0 - a), 0.0, 255.0)));
    texel[3] = static_cast<std::uint8_t>(std::lround(std::clamp(a * 255.0 + texel[3] * (1.0 - a), 0.0, 255.0)));
}

} // namespace

bool overlay_name_ok(const std::string_view name) {
    if (name.empty() || name.size() > 80 || name.front() == ' ' || name.back() == ' ') return false;
    return std::all_of(name.begin(), name.end(), [](const char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == ' ' || static_cast<unsigned char>(c) >= 0x80;
    });
}

std::string overlay_name_of(const std::string_view text) {
    std::string out;
    for (const char c : text) {
        const bool good = std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || static_cast<unsigned char>(c) >= 0x80;
        if (good) out += c;
        else if (!out.empty() && out.back() != ' ') out += ' ';
    }
    // 60 bytes, whole characters (room for a number after it).
    if (out.size() > 60) {
        std::size_t end = 60;
        while (end > 0 && (static_cast<unsigned char>(out[end]) & 0xC0) == 0x80) --end;
        out.resize(end);
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out.empty() ? std::string("marks") : out;
}

std::optional<Overlay> read_overlay(const std::string_view text, const std::string& name, std::string& error) {
    const auto parsed = json5::parse(text);
    if (!parsed.ok() || !parsed.value->is_object()) {
        error = parsed.ok() ? "not an object" : parsed.error;
        return std::nullopt;
    }
    const auto& v = *parsed.value;
    Overlay o;
    o.name = name;
    const auto* kind = v.find("kind");
    const std::string kind_text = kind && kind->is_string() ? kind->string : std::string("image");
    if (kind_text == "tiles") o.kind = OverlayKind::tiles;
    else if (kind_text == "marks") o.kind = OverlayKind::marks;
    else if (kind_text != "image") {
        error = "kind: image, tiles or marks";
        return std::nullopt;
    }
    if (const auto* shown = v.find("shown"); shown && shown->is_boolean()) o.shown = shown->boolean;
    o.opacity = std::clamp(number_or(v, "opacity", 0.6), 0.0, 1.0);
    o.order = static_cast<int>(number_or(v, "order", 0.0));
    if (o.kind == OverlayKind::image) {
        if (const auto* image = v.find("image"); image && image->is_string()) o.image = image->string;
        if (o.image.empty()) {
            error = "image: the picture's file";
            return std::nullopt;
        }
        if (const auto* corners = v.find("corners"); corners && corners->is_object()) {
            GeoBox box{.north = number_or(*corners, "north", 0.0),
                       .south = number_or(*corners, "south", 0.0),
                       .west = number_or(*corners, "west", 0.0),
                       .east = number_or(*corners, "east", 0.0)};
            if (!(box.north > box.south) || !(box.east > box.west) || std::abs(box.north) > 85.0 || std::abs(box.south) > 85.0) {
                error = "corners: north above south, east of west, within 85 degrees";
                return std::nullopt;
            }
            o.corners = box;
        }
        if (const auto* projection = v.find("projection"); projection && projection->is_string())
            o.projection = projection->string == "degrees" ? OverlayProjection::degrees : OverlayProjection::mercator;
        if (const auto* pins = v.find("pins"); pins && pins->is_array()) {
            for (const auto& p : pins->items) {
                if (!p.is_object()) continue;
                o.pins.push_back({.u = number_or(p, "u", 0.0),
                                  .v = number_or(p, "v", 0.0),
                                  .place = {number_or(p, "tile_x", 0.0) * tile_size + number_or(p, "x", 0.0),
                                            number_or(p, "tile_z", 0.0) * tile_size + number_or(p, "z", 0.0)}});
            }
        }
        if (!o.corners) {
            std::string why;
            if (!pin_map(o.pins, why)) {
                error = "tied by neither its corners nor its pins: " + why;
                return std::nullopt;
            }
        }
    } else if (o.kind == OverlayKind::marks) {
        if (const auto* file = v.find("file"); file && file->is_string()) o.file = file->string;
        if (o.file.empty()) {
            error = "file: a .gpx, .kml or .kmz";
            return std::nullopt;
        }
        if (const auto* colour = v.find("colour"); colour && colour->is_string()) {
            const auto value = colour_of(colour->string);
            if (!value) {
                error = "colour: \"#rrggbb\"";
                return std::nullopt;
            }
            o.colour = *value;
        }
        if (const auto* own = v.find("own_colours"); own && own->is_boolean()) o.own_colours = own->boolean;
    } else {
        if (const auto* url = v.find("url"); url && url->is_string()) o.url = url->string;
        if (!tile_url_ok(o.url, error)) return std::nullopt;
        o.max_zoom = std::clamp(static_cast<int>(number_or(v, "max_zoom", 19.0)), 0, 22);
        if (const auto* attribution = v.find("attribution"); attribution && attribution->is_string()) o.attribution = attribution->string;
    }
    return o;
}

std::string write_overlay(const Overlay& o) {
    std::ostringstream out;
    out << "// openRTS map editor overlay (docs/editor.md 3.4): the editor's only, never built into a route.\n{\n";
    out << "  kind: " << json5::quote(o.kind == OverlayKind::tiles ? "tiles" : o.kind == OverlayKind::marks ? "marks" : "image") << ",\n";
    out << "  shown: " << (o.shown ? "true" : "false") << ",\n";
    out << "  opacity: " << json5::number(o.opacity) << ",\n";
    out << "  order: " << o.order << ",\n";
    if (o.kind == OverlayKind::image) {
        out << "  image: " << json5::quote(o.image) << ",\n";
        if (o.corners) {
            out << "  corners: { north: " << json5::number(o.corners->north) << ", south: " << json5::number(o.corners->south)
                << ", west: " << json5::number(o.corners->west) << ", east: " << json5::number(o.corners->east) << " },\n";
            out << "  projection: " << json5::quote(o.projection == OverlayProjection::degrees ? "degrees" : "mercator") << ",\n";
        }
        if (!o.pins.empty()) {
            out << "  pins: [\n";
            for (const auto& p : o.pins) {
                const auto place = route_position(p.place);
                out << "    { u: " << json5::number(p.u) << ", v: " << json5::number(p.v) << ", tile_x: " << place.tile_x
                    << ", tile_z: " << place.tile_z << ", x: " << json5::number(std::round(place.x * 1000.0) / 1000.0)
                    << ", z: " << json5::number(std::round(place.z * 1000.0) / 1000.0) << " },\n";
            }
            out << "  ],\n";
        }
    } else if (o.kind == OverlayKind::marks) {
        out << "  file: " << json5::quote(o.file) << ",\n";
        out << "  colour: " << json5::quote(colour_text(o.colour)) << ",\n";
        out << "  own_colours: " << (o.own_colours ? "true" : "false") << ",\n";
    } else {
        out << "  url: " << json5::quote(o.url) << ",\n";
        out << "  max_zoom: " << o.max_zoom << ",\n";
        out << "  attribution: " << json5::quote(o.attribution) << ",\n";
    }
    out << "}\n";
    return out.str();
}

std::vector<Overlay> read_overlays(const fs::path& folder, std::vector<std::string>& errors) {
    std::vector<Overlay> out;
    std::error_code ec;
    if (!fs::is_directory(folder, ec)) return out;
    constexpr std::string_view suffix = ".overlay.json5";
    for (const auto& entry : fs::directory_iterator(folder, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const auto file = entry.path().filename().u8string();
        const std::string name(reinterpret_cast<const char*>(file.data()), file.size());
        if (name.size() <= suffix.size() || name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0) continue;
        const auto stem = name.substr(0, name.size() - suffix.size());
        const auto text = slurp(entry.path());
        std::string error;
        auto overlay = text ? read_overlay(*text, stem, error) : std::nullopt;
        if (!text) error = "cannot read";
        if (overlay) out.push_back(std::move(*overlay));
        else errors.push_back(name + ": " + error);
    }
    std::sort(out.begin(), out.end(), [](const Overlay& a, const Overlay& b) { return a.order != b.order ? a.order < b.order : a.name < b.name; });
    return out;
}

bool save_overlay(const fs::path& folder, const Overlay& overlay, std::string& error) {
    if (!overlay_name_ok(overlay.name)) {
        error = "a name of letters, digits, '-', '_' and spaces";
        return false;
    }
    return write_atomically(folder / core::utf8_path(overlay.name + ".overlay.json5"), write_overlay(overlay), error);
}

bool delete_overlay(const fs::path& folder, const std::string& name, std::string& error) {
    std::error_code ec;
    if (!overlay_name_ok(name) || !fs::remove(folder / core::utf8_path(name + ".overlay.json5"), ec)) {
        error = "no overlay " + name;
        return false;
    }
    return true;
}

bool osm_server(const std::string_view url) {
    return url.find("tile.openstreetmap.org") != std::string_view::npos;
}

std::string overlay_attribution(const Overlay& overlay) {
    if (overlay.kind != OverlayKind::tiles) return {};
    if (osm_server(overlay.url) && overlay.attribution.find("OpenStreetMap") == std::string::npos)
        return overlay.attribution.empty() ? std::string(osm_attribution) : std::string(osm_attribution) + "; " + overlay.attribution;
    return overlay.attribution;
}

std::string overlay_user_agent() {
    return "openRTS-editor/" + std::string(core::version()) + " (+https://openrts.dev)";
}

std::optional<std::array<double, 6>> pin_map(const std::span<const OverlayPin> pins, std::string& error) {
    if (pins.size() == 2) {
        // Complex numbers: the place x - i z (north up) to the pixel u + i v.
        const double px = pins[1].place.x - pins[0].place.x, pz = -(pins[1].place.z - pins[0].place.z);
        const double wu = pins[1].u - pins[0].u, wv = pins[1].v - pins[0].v;
        const double d = px * px + pz * pz;
        if (d < 1e-6 || wu * wu + wv * wv < 1e-9) {
            error = "the two pins on one place";
            return std::nullopt;
        }
        // a = w / p
        const double ar = (wu * px + wv * pz) / d, ai = (wv * px - wu * pz) / d;
        // b = w0 - a p0, p0 = x0 - i z0
        const double x0 = pins[0].place.x, z0 = -pins[0].place.z;
        const double br = pins[0].u - (ar * x0 - ai * z0), bi = pins[0].v - (ar * z0 + ai * x0);
        // u + i v = a (x - i z) + b
        return std::array<double, 6>{ar, ai, br, ai, -ar, bi};
    }
    if (pins.size() == 3) {
        // [x z 1] m = u, v: Cramer's rule, about the first pin (metres far
        // from the map's origin lose nothing).
        const double x1 = pins[1].place.x - pins[0].place.x, z1 = pins[1].place.z - pins[0].place.z;
        const double x2 = pins[2].place.x - pins[0].place.x, z2 = pins[2].place.z - pins[0].place.z;
        const double det = x1 * z2 - x2 * z1;
        if (std::abs(det) < 1e-3) {
            error = "the three pins on one line";
            return std::nullopt;
        }
        const auto solve = [&](const double w0, const double w1, const double w2) {
            const double d1 = w1 - w0, d2 = w2 - w0;
            const double a = (d1 * z2 - d2 * z1) / det, b = (x1 * d2 - x2 * d1) / det;
            return std::array<double, 3>{a, b, w0 - a * pins[0].place.x - b * pins[0].place.z};
        };
        const auto u = solve(pins[0].u, pins[1].u, pins[2].u), v = solve(pins[0].v, pins[1].v, pins[2].v);
        return std::array<double, 6>{u[0], u[1], u[2], v[0], v[1], v[2]};
    }
    error = std::to_string(pins.size()) + " pins: 2 or 3";
    return std::nullopt;
}

std::array<double, 2> mercator_pixel(const double latitude, const double longitude, const int zoom) {
    const double n = 256.0 * std::ldexp(1.0, zoom);
    const double lat = std::clamp(latitude, -max_latitude, max_latitude) * std::numbers::pi / 180.0;
    return {(longitude + 180.0) / 360.0 * n, (1.0 - std::asinh(std::tan(lat)) / std::numbers::pi) * 0.5 * n};
}

formats::GeoPoint mercator_geo(const double x, const double y, const int zoom) {
    const double n = 256.0 * std::ldexp(1.0, zoom);
    return {.latitude = std::atan(std::sinh(std::numbers::pi * (1.0 - 2.0 * y / n))) * 180.0 / std::numbers::pi, .longitude = x / n * 360.0 - 180.0};
}

int zoom_for(const double metres, const double latitude, const int max_zoom) {
    const double at_0 = 156543.03392804097 * std::cos(std::clamp(latitude, -max_latitude, max_latitude) * std::numbers::pi / 180.0);
    const double z = std::ceil(std::log2(at_0 / (std::max)(metres, 0.01)) - 1e-9);
    return std::clamp(static_cast<int>(z), 0, (std::max)(max_zoom, 0));
}

std::string tile_url(const std::string_view url_template, const TileKey& key) {
    std::string out(url_template);
    const auto put = [&](const std::string_view name, const int value) {
        for (auto at = out.find(name); at != std::string::npos; at = out.find(name)) out.replace(at, name.size(), std::to_string(value));
    };
    put("{z}", key.z);
    put("{x}", key.x);
    put("{y}", key.y);
    return out;
}

bool tile_url_ok(const std::string_view url_template, std::string& error) {
    if (url_template.rfind("https://", 0) != 0) {
        error = "the tiles' address must start with https://";
        return false;
    }
    for (const char* part : {"{z}", "{x}", "{y}"}) {
        if (url_template.find(part) == std::string_view::npos) {
            error = std::string("the tiles' address has no ") + part;
            return false;
        }
    }
    return true;
}

std::optional<std::int64_t> parse_http_date(std::string_view text) {
    // "Sun, 06 Nov 1994 08:49:37 GMT"
    if (const auto comma = text.find(','); comma != std::string_view::npos) text.remove_prefix(comma + 1);
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    // Its numbers and the month's name, each read in turn.
    const auto number = [&](int& value, const char after) {
        const auto [end, failed] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (failed != std::errc{} || end == text.data() + text.size() || *end != after) return false;
        text.remove_prefix(static_cast<std::size_t>(end - text.data()) + 1);
        return true;
    };
    int day = 0, year = 0, hour = 0, minute = 0, second = 0;
    if (!number(day, ' ') || text.size() < 4 || text[3] != ' ') return std::nullopt;
    const auto month_name = text.substr(0, 3);
    text.remove_prefix(4);
    if (!number(year, ' ') || !number(hour, ':') || !number(minute, ':') || !number(second, ' ')) return std::nullopt;
    static constexpr std::string_view months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    unsigned month = 0;
    for (unsigned i = 0; i < 12; ++i)
        if (month_name == months[i]) month = i + 1;
    if (month == 0 || day < 1 || day > 31 || year < 1970) return std::nullopt;
    return days_from_civil(year, month, static_cast<unsigned>(day)) * 86400 + hour * 3600 + minute * 60 + second;
}

std::int64_t tile_fresh_until(const platform::HttpResponse& response, const std::int64_t now) {
    // What the server allows: max-age less the copy's age, else Expires
    // against Date, else 7 days. A copy stale already when it comes (a
    // CDN's, served under stale-while-revalidate: asking again at once
    // brings the same copy) or one the server wants checked each time
    // (no-cache) is shown until the least wait, never asked for in a loop.
    std::int64_t lifetime = tile_default_seconds;
    std::int64_t least = tile_least_seconds;
    if (const auto control = response.header("cache-control")) {
        std::string lower;
        for (const char c : *control) lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const auto directive = [&](const std::string_view name) -> std::optional<std::int64_t> {
            const auto at = lower.find(name);
            if (at == std::string::npos) return std::nullopt;
            return static_cast<std::int64_t>(std::atoll(lower.c_str() + at + name.size()));
        };
        if (const auto stale = directive("stale-while-revalidate=")) least = std::clamp<std::int64_t>(*stale, tile_least_seconds, tile_most_least_seconds);
        if (lower.find("no-cache") != std::string::npos || lower.find("no-store") != std::string::npos) return now + tile_least_seconds;
        if (const auto max_age = directive("max-age=")) {
            std::int64_t age = 0;
            if (const auto a = response.header("age")) age = static_cast<std::int64_t>(std::atoll(a->c_str()));
            return now + (std::max)(*max_age - age, least);
        }
    }
    if (const auto expires = response.header("expires")) {
        const auto until = parse_http_date(*expires);
        const auto date = response.header("date") ? parse_http_date(*response.header("date")) : std::nullopt;
        lifetime = until ? *until - date.value_or(now) : 0; // an invalid date: already stale
    }
    return now + (std::max)(lifetime, least);
}

// The cache

TileCache::TileCache(fs::path folder, Fetch fetch, Clock clock, const bool threaded)
    : folder_(std::move(folder)), fetch_(std::move(fetch)), clock_(std::move(clock)) {
    if (!fetch_) fetch_ = [](const platform::HttpRequest& request) { return platform::http_get(request); };
    if (!clock_)
        clock_ = [] { return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count(); };
    if (threaded) worker_ = std::thread([this] { run(); });
}

TileCache::~TileCache() {
    {
        const std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    if (worker_.joinable()) worker_.join();
}

fs::path TileCache::file_of(const std::string& url_template, const TileKey& key) const {
    return folder_ / (host_of(url_template) + "-" + short_hash(url_template)) / std::to_string(key.z) / std::to_string(key.x) /
           (std::to_string(key.y) + ".tile");
}

std::shared_ptr<const TileImage> TileCache::peek(const std::string& url_template, const TileKey& key) const {
    const std::lock_guard lock(mutex_);
    const auto found = memory_.find({url_template, key});
    return found == memory_.end() ? nullptr : found->second.image;
}

void TileCache::put(const Key& key, std::shared_ptr<const TileImage> image, const std::int64_t fresh_until) {
    {
        const std::lock_guard lock(mutex_);
        auto& entry = memory_[key];
        const bool arrived = !entry.image && image;
        entry.image = std::move(image);
        entry.fresh_until = fresh_until;
        entry.failed = !entry.image;
        entry.used = ++use_clock_;
        if (arrived) arrived_.push_back(key);
        // At most 256 tiles in memory (64 MB): the longest unused go.
        constexpr std::size_t most = 256;
        while (memory_.size() > most) {
            auto oldest = memory_.begin();
            for (auto it = memory_.begin(); it != memory_.end(); ++it)
                if (it->second.used < oldest->second.used) oldest = it;
            memory_.erase(oldest);
        }
        if (!arrived) return;
    }
    ++generation_;
}

bool TileCache::load(const std::string& url_template, const TileKey& key, std::string& error) {
    const Key id{url_template, key};
    const auto now = clock_();
    {
        const std::lock_guard lock(mutex_);
        if (const auto found = memory_.find(id); found != memory_.end()) {
            found->second.used = ++use_clock_;
            if (found->second.image && found->second.fresh_until > now) return true;
            if (found->second.failed && found->second.fresh_until > now) {
                error = "failed a little while ago";
                return false;
            }
        }
    }
    const auto file = file_of(url_template, key);
    auto meta_file = file;
    meta_file.replace_extension(".json5");
    std::string etag, modified;
    std::int64_t fresh_until = 0;
    if (const auto meta_text = slurp(meta_file)) {
        if (const auto meta = json5::parse(*meta_text); meta.ok() && meta.value->is_object()) {
            fresh_until = static_cast<std::int64_t>(number_or(*meta.value, "fresh_until", 0.0));
            if (const auto* e = meta.value->find("etag"); e && e->is_string()) etag = e->string;
            if (const auto* m = meta.value->find("last_modified"); m && m->is_string()) modified = m->string;
        }
    }
    const auto on_disk = slurp(file);
    std::optional<TileImage> disk_image;
    if (on_disk) disk_image = decode_image(*on_disk);
    if (disk_image && fresh_until > now) {
        put(id, std::make_shared<const TileImage>(std::move(*disk_image)), fresh_until);
        return true;
    }
    const auto source = host_of(url_template);
    {
        const std::lock_guard lock(mutex_);
        if (const auto refused = refused_until_.find(source); refused != refused_until_.end() && refused->second > now) {
            error = "the tile server refused: waiting before asking again";
            if (disk_image) {
                put(id, std::make_shared<const TileImage>(std::move(*disk_image)), now + 600);
                return true;
            }
            return false;
        }
    }
    platform::HttpRequest request{.url = tile_url(url_template, key), .user_agent = overlay_user_agent(), .most = 4u << 20};
    if (disk_image) {
        if (!etag.empty()) request.headers.emplace_back("If-None-Match", etag);
        if (!modified.empty()) request.headers.emplace_back("If-Modified-Since", modified);
    }
    const auto response = fetch_(request);
    const auto write_meta = [&](const std::int64_t until, const std::string& tag, const std::string& last) {
        std::string ignored;
        const std::string text = "{ fetched: " + std::to_string(now) + ", fresh_until: " + std::to_string(until) + ", etag: " + json5::quote(tag) +
                                 ", last_modified: " + json5::quote(last) + " }\n";
        (void)write_atomically(meta_file, text, ignored);
    };
    const auto fail = [&](const std::string& why) {
        error = why;
        {
            const std::lock_guard lock(mutex_);
            ++counts_.failed;
            counts_.last_error = tile_url(url_template, key) + ": " + why;
        }
        if (disk_image) {
            // The stale copy shown meanwhile (asked again in ten minutes).
            put(id, std::make_shared<const TileImage>(std::move(*disk_image)), now + 600);
            return true;
        }
        const std::lock_guard lock(mutex_);
        auto& entry = memory_[id];
        entry.failed = true;
        entry.fresh_until = now + tile_least_seconds; // asked again after the least wait
        entry.used = ++use_clock_;
        return false;
    };
    if (!response.error.empty()) return fail(response.error);
    if (response.status == 304 && disk_image) {
        const auto until = tile_fresh_until(response, now);
        write_meta(until, response.header("etag").value_or(etag), response.header("last-modified").value_or(modified));
        {
            const std::lock_guard lock(mutex_);
            ++counts_.revalidated;
        }
        put(id, std::make_shared<const TileImage>(std::move(*disk_image)), until);
        return true;
    }
    if (response.status == 403 || response.status == 429 || response.status >= 500) {
        std::int64_t wait = response.status == 403 ? 3600 : 300;
        if (const auto retry = response.header("retry-after")) wait = (std::max)(wait, static_cast<std::int64_t>(std::atoll(retry->c_str())));
        {
            const std::lock_guard lock(mutex_);
            refused_until_[source] = now + wait;
        }
        return fail("HTTP " + std::to_string(response.status));
    }
    if (response.status != 200) return fail("HTTP " + std::to_string(response.status));
    auto image = decode_image(response.body);
    if (!image) return fail("not a PNG or JPEG");
    const auto until = tile_fresh_until(response, now);
    const bool store = response.header("cache-control").value_or("").find("no-store") == std::string::npos;
    if (store) {
        std::string ignored;
        if (write_atomically(file, response.body, ignored))
            write_meta(until, response.header("etag").value_or(""), response.header("last-modified").value_or(""));
    }
    {
        const std::lock_guard lock(mutex_);
        ++counts_.fetched;
    }
    put(id, std::make_shared<const TileImage>(std::move(*image)), until);
    return true;
}

void TileCache::want(const std::string& url_template, std::vector<TileKey> keys) {
    const auto now = clock_();
    {
        const std::lock_guard lock(mutex_);
        // This source's queue replaced (others' kept).
        std::erase_if(queue_, [&](const Key& k) { return k.first == url_template; });
        for (const auto& key : keys) {
            const auto found = memory_.find({url_template, key});
            if (found != memory_.end()) {
                found->second.used = ++use_clock_;
                if (found->second.fresh_until > now) continue;
            }
            queue_.emplace_back(url_template, key);
        }
    }
    wake_.notify_all();
}

std::vector<std::pair<std::string, TileKey>> TileCache::take_arrived() {
    const std::lock_guard lock(mutex_);
    return std::exchange(arrived_, {});
}

TileCache::Status TileCache::status() const {
    const std::lock_guard lock(mutex_);
    auto out = counts_;
    out.in_memory = 0;
    for (const auto& [_, entry] : memory_) out.in_memory += entry.image ? 1 : 0;
    out.waiting = queue_.size();
    return out;
}

void TileCache::run() {
    for (;;) {
        Key next;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [&] { return stop_ || !queue_.empty(); });
            if (stop_) return;
            next = queue_.front();
            queue_.erase(queue_.begin());
        }
        std::string error;
        (void)load(next.first, next.second, error);
    }
}

// The view's tiles

std::vector<TileKey> visible_tiles(const OverlayView& view, const int max_zoom, const std::size_t most) {
    const auto tile_x = static_cast<std::int32_t>(std::floor((view.eye.x + tile_size * 0.5) / tile_size));
    const auto tile_z = static_cast<std::int32_t>(std::floor((view.eye.z + tile_size * 0.5) / tile_size));
    constexpr double block = 64.0;
    const double per_pixel = 2.0 * std::tan(view.fov * 0.5) / (std::max)(view.screen_height, 1.0);
    std::map<TileKey, double> nearest;
    const auto in_view = [&](const double x, const double z) {
        const glm::dvec4 clip = view.view_projection * glm::dvec4(x - view.eye.x, view.ground - view.eye_height, z - view.eye.z, 1.0);
        if (clip.w <= 1e-6) return false;
        return std::abs(clip.x / clip.w) <= 1.1 && std::abs(clip.y / clip.w) <= 1.1;
    };
    const double west = (tile_x - 1.5) * tile_size, north = (tile_z + 1.5) * tile_size;
    const int blocks = static_cast<int>(3 * tile_size / block);
    for (int j = 0; j < blocks; ++j) {
        for (int i = 0; i < blocks; ++i) {
            const double x0 = west + i * block, z0 = north - j * block;
            const std::array<std::array<double, 2>, 5> points{{{x0, z0}, {x0 + block, z0}, {x0, z0 - block}, {x0 + block, z0 - block},
                                                               {x0 + block * 0.5, z0 - block * 0.5}}};
            bool seen = false;
            for (const auto& p : points) seen = seen || in_view(p[0], p[1]);
            if (!seen) continue;
            const double cx = x0 + block * 0.5, cz = z0 - block * 0.5;
            const double dx = cx - view.eye.x, dy = view.ground - view.eye_height, dz = cz - view.eye.z;
            const double distance = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (distance > view.distance) continue;
            const auto centre = route_position({cx, cz});
            const auto geo = view.geo.geo_point(centre.tile_x, centre.tile_z, centre.x, centre.z);
            if (!geo) continue;
            const int zoom = zoom_for((std::max)(distance * per_pixel, 2.0), geo->latitude, max_zoom);
            for (const auto& p : points) {
                const auto at = route_position({p[0], p[1]});
                const auto g = view.geo.geo_point(at.tile_x, at.tile_z, at.x, at.z);
                if (!g) continue;
                const auto pixel = mercator_pixel(g->latitude, g->longitude, zoom);
                const int count = 1 << zoom;
                const TileKey key{zoom, std::clamp(static_cast<int>(pixel[0] / 256.0), 0, count - 1),
                                  std::clamp(static_cast<int>(pixel[1] / 256.0), 0, count - 1)};
                auto [it, made] = nearest.emplace(key, distance);
                if (!made) it->second = (std::min)(it->second, distance);
            }
        }
    }
    std::vector<std::pair<double, TileKey>> sorted;
    sorted.reserve(nearest.size());
    for (const auto& [key, distance] : nearest) sorted.emplace_back(distance, key);
    std::sort(sorted.begin(), sorted.end());
    std::vector<TileKey> out;
    for (const auto& [_, key] : sorted) {
        if (out.size() >= most) break;
        out.push_back(key);
    }
    return out;
}

// The pictures

std::optional<GeoBox> terrain_tile_box(const formats::RouteGeo& geo, const std::int32_t tile_x, const std::int32_t tile_z) {
    GeoBox box{.north = -90.0, .south = 90.0, .west = 180.0, .east = -180.0};
    for (const double x : {-1024.0, 1024.0}) {
        for (const double z : {-1024.0, 1024.0}) {
            const auto g = geo.geo_point(tile_x, tile_z, x, z);
            if (!g) return std::nullopt;
            box.north = (std::max)(box.north, g->latitude);
            box.south = (std::min)(box.south, g->latitude);
            box.west = (std::min)(box.west, g->longitude);
            box.east = (std::max)(box.east, g->longitude);
        }
    }
    return box;
}

GeoBox map_tile_box(const TileKey& key) {
    const auto nw = mercator_geo(key.x * 256.0, key.y * 256.0, key.z);
    const auto se = mercator_geo((key.x + 1) * 256.0, (key.y + 1) * 256.0, key.z);
    return {.north = nw.latitude, .south = se.latitude, .west = nw.longitude, .east = se.longitude};
}

std::vector<std::uint8_t> overlay_picture(const formats::RouteGeo& route, const std::int32_t tile_x, const std::int32_t tile_z,
                                          const std::uint32_t size, const std::span<const OverlayLayer> layers) {
    std::vector<std::uint8_t> out(static_cast<std::size_t>(size) * size * 4, 0);
    if (size == 0 || size % 16 != 0) return out;
    constexpr std::uint32_t block = 16;
    const std::uint32_t blocks = size / block;
    const double texel = tile_size / size;
    // The blocks' corners on the globe (an image by its corners, the tiles).
    std::vector<std::optional<formats::GeoPoint>> geo;
    const bool needs_geo = std::any_of(layers.begin(), layers.end(), [](const OverlayLayer& l) { return l.cache || (l.image && !l.pins); });
    if (needs_geo) {
        geo.resize(static_cast<std::size_t>(blocks + 1) * (blocks + 1));
        for (std::uint32_t j = 0; j <= blocks; ++j)
            for (std::uint32_t i = 0; i <= blocks; ++i) {
                auto& g = geo[static_cast<std::size_t>(j) * (blocks + 1) + i];
                g = route.geo_point(tile_x, tile_z, -1024.0 + i * block * texel, 1024.0 - j * block * texel);
                // Even across 180 degrees (a longitude past it goes on).
                if (g && geo[0]) g->longitude = near_longitude(g->longitude, geo[0]->longitude);
            }
    }
    const auto corner = [&](const std::uint32_t i, const std::uint32_t j) -> const std::optional<formats::GeoPoint>& {
        return geo[static_cast<std::size_t>(j) * (blocks + 1) + i];
    };
    for (const auto& layer : layers) {
        if (layer.opacity <= 0.0) continue;
        // The tiles this picture takes (looked up once each).
        std::map<TileKey, std::shared_ptr<const TileImage>> tiles;
        const auto tile_at = [&](const TileKey& key) -> const TileImage* {
            auto [it, made] = tiles.try_emplace(key);
            if (made) it->second = layer.cache->peek(layer.url, key);
            return it->second.get();
        };
        for (std::uint32_t bj = 0; bj < blocks; ++bj) {
            for (std::uint32_t bi = 0; bi < blocks; ++bi) {
                // Each texel's place in the layer: (u, v) bilinear over the
                // block from its corners (exact for the pins' affine map).
                std::array<std::array<double, 2>, 4> at{};
                int zoom = -1;
                const TileImage* image = layer.image.get();
                if (layer.image && layer.pins) {
                    const auto& m = *layer.pins;
                    for (int k = 0; k < 4; ++k) {
                        const double x = tile_x * tile_size - 1024.0 + (bi + (k & 1)) * block * texel;
                        const double z = tile_z * tile_size + 1024.0 - (bj + (k >> 1)) * block * texel;
                        at[k] = {m[0] * x + m[1] * z + m[2], m[3] * x + m[4] * z + m[5]};
                    }
                } else {
                    bool off = false;
                    for (int k = 0; k < 4 && !off; ++k) off = !corner(bi + (k & 1), bj + (k >> 1));
                    if (off) continue;
                    if (layer.image) {
                        const auto& box = *layer.corners;
                        const auto top = mercator_pixel(box.north, box.west, 0), bottom = mercator_pixel(box.south, box.east, 0);
                        for (int k = 0; k < 4; ++k) {
                            const auto& g = *corner(bi + (k & 1), bj + (k >> 1));
                            const double longitude = near_longitude(g.longitude, (box.west + box.east) * 0.5);
                            const double u = (longitude - box.west) / (box.east - box.west) * image->width;
                            double v = 0.0;
                            if (layer.projection == OverlayProjection::degrees) {
                                v = (box.north - g.latitude) / (box.north - box.south) * image->height;
                            } else {
                                const auto p = mercator_pixel(g.latitude, g.longitude, 0);
                                v = (p[1] - top[1]) / (bottom[1] - top[1]) * image->height;
                            }
                            at[k] = {u, v};
                        }
                    } else {
                        // The finest zoom whose tiles under the block are all in memory.
                        for (int z = (std::min)(layer.max_zoom, 22); z >= 0 && zoom < 0; --z) {
                            int lo_x = 1 << 30, lo_y = 1 << 30, hi_x = -1, hi_y = -1;
                            for (int k = 0; k < 4; ++k) {
                                const auto& g = *corner(bi + (k & 1), bj + (k >> 1));
                                at[k] = mercator_pixel(g.latitude, g.longitude, z);
                                lo_x = (std::min)(lo_x, static_cast<int>(std::floor(at[k][0] / 256.0)));
                                hi_x = (std::max)(hi_x, static_cast<int>(std::floor(at[k][0] / 256.0)));
                                lo_y = (std::min)(lo_y, static_cast<int>(at[k][1] / 256.0));
                                hi_y = (std::max)(hi_y, static_cast<int>(at[k][1] / 256.0));
                            }
                            const int count = 1 << z;
                            if (hi_x - lo_x > 1 || hi_y - lo_y > 1) continue; // a block over more than 2 x 2 tiles: coarser
                            bool all = true;
                            for (int ty = lo_y; ty <= hi_y && all; ++ty)
                                for (int tx = lo_x; tx <= hi_x && all; ++tx) all = tile_at({z, ((tx % count) + count) % count, std::clamp(ty, 0, count - 1)}) != nullptr;
                            if (all) zoom = z;
                        }
                        if (zoom < 0) continue;
                    }
                }
                for (std::uint32_t r = 0; r < block; ++r) {
                    const double fy = (r + 0.5) / block;
                    for (std::uint32_t c = 0; c < block; ++c) {
                        const double fx = (c + 0.5) / block;
                        const double u = (at[0][0] * (1 - fx) + at[1][0] * fx) * (1 - fy) + (at[2][0] * (1 - fx) + at[3][0] * fx) * fy;
                        const double v = (at[0][1] * (1 - fx) + at[1][1] * fx) * (1 - fy) + (at[2][1] * (1 - fx) + at[3][1] * fx) * fy;
                        double rgba[4];
                        if (zoom >= 0) {
                            const int count = 1 << zoom;
                            const int tx = static_cast<int>(std::floor(u / 256.0)), ty = static_cast<int>(std::floor(v / 256.0));
                            const auto* t = tile_at({zoom, ((tx % count) + count) % count, std::clamp(ty, 0, count - 1)});
                            if (!t || t->width == 0) continue;
                            sample(*t, (u - tx * 256.0) * t->width / 256.0, (v - ty * 256.0) * t->height / 256.0, rgba);
                        } else {
                            if (u < 0.0 || v < 0.0 || u >= image->width || v >= image->height) continue;
                            sample(*image, u, v, rgba);
                        }
                        const auto row = bj * block + r, column = bi * block + c;
                        blend(&out[(static_cast<std::size_t>(row) * size + column) * 4], rgba, layer.opacity);
                    }
                }
            }
        }
    }
    return out;
}

std::vector<std::vector<std::uint8_t>> picture_levels(std::vector<std::uint8_t> picture, std::uint32_t size) {
    std::vector<std::vector<std::uint8_t>> levels;
    levels.push_back(std::move(picture));
    while (size > 1) {
        const auto& last = levels.back();
        const std::uint32_t half = size / 2;
        std::vector<std::uint8_t> next(static_cast<std::size_t>(half) * half * 4);
        for (std::uint32_t r = 0; r < half; ++r) {
            for (std::uint32_t c = 0; c < half; ++c) {
                for (int k = 0; k < 4; ++k) {
                    const auto at = [&](const std::uint32_t rr, const std::uint32_t cc) {
                        return static_cast<unsigned>(last[(static_cast<std::size_t>(rr) * size + cc) * 4 + k]);
                    };
                    next[(static_cast<std::size_t>(r) * half + c) * 4 + k] =
                        static_cast<std::uint8_t>((at(2 * r, 2 * c) + at(2 * r, 2 * c + 1) + at(2 * r + 1, 2 * c) + at(2 * r + 1, 2 * c + 1) + 2) / 4);
                }
            }
        }
        levels.push_back(std::move(next));
        size = half;
    }
    return levels;
}

} // namespace openrts::editor
