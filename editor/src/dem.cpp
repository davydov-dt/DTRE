// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/editor/dem.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <numbers>
#include <set>

#include <zlib.h>

#include <openrts/core/core.hpp>
#include <openrts/core/user_data.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::editor {

namespace fs = std::filesystem;
using ui::tr;
using ui::trf;

namespace {

constexpr float void_value = std::numeric_limits<float>::quiet_NaN();
constexpr double metres_a_degree = 111320.0; // of latitude, about
constexpr double pi = std::numbers::pi;
constexpr double radians = pi / 180.0;

[[nodiscard]] std::optional<std::string> slurp(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

[[nodiscard]] std::string lower(std::string text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

[[nodiscard]] bool boxes_meet(const GeoBox& a, const GeoBox& b) noexcept {
    return a.west <= b.east && b.west <= a.east && a.south <= b.north && b.south <= a.north;
}

[[nodiscard]] bool box_holds(const GeoBox& box, const double latitude, const double longitude) noexcept {
    constexpr double slack = 1e-9;
    return latitude >= box.south - slack && latitude <= box.north + slack && longitude >= box.west - slack && longitude <= box.east + slack;
}

// zlib's inflate of a whole buffer: `window_bits` 15 (zlib), 31 (gzip);
// `expected` the size when known (0 not).
[[nodiscard]] std::optional<std::string> inflate_all(const std::string_view bytes, const int window_bits, const std::size_t expected) {
    z_stream stream{};
    if (inflateInit2(&stream, window_bits) != Z_OK) return std::nullopt;
    std::string out;
    out.resize(expected > 0 ? expected : (std::max)(bytes.size() * 4, std::size_t{1} << 16));
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(bytes.data()));
    stream.avail_in = static_cast<uInt>(bytes.size());
    std::size_t written = 0;
    for (;;) {
        if (written == out.size()) {
            if (expected > 0) break; // as much as wanted
            out.resize(out.size() * 2);
        }
        stream.next_out = reinterpret_cast<Bytef*>(out.data() + written);
        stream.avail_out = static_cast<uInt>((std::min)(out.size() - written, std::size_t{1} << 30));
        const auto before = stream.avail_out;
        const int status = inflate(&stream, Z_NO_FLUSH);
        written += before - stream.avail_out;
        if (status == Z_STREAM_END) {
            // gzip: members one after another (a file joined of pieces).
            if (window_bits == 31 && stream.avail_in > 0) {
                inflateReset(&stream);
                continue;
            }
            break;
        }
        if (status == Z_BUF_ERROR && stream.avail_in == 0) break; // cut short: what came
        if (status != Z_OK && status != Z_BUF_ERROR) {
            inflateEnd(&stream);
            return std::nullopt;
        }
    }
    inflateEnd(&stream);
    out.resize(written);
    return out;
}

// TIFF's LZW: codes MSB first, 9 to 12 bits, Clear 256, the end 257; the
// width grows one code early (at 511, 1023, 2047 entries), as TIFF's own
// writers do.
[[nodiscard]] std::optional<std::string> lzw_decode(const std::string_view bytes, const std::size_t expected) {
    struct Entry {
        std::int32_t prefix = -1;
        std::uint8_t last = 0;
        std::uint8_t first = 0;
        std::uint32_t length = 0;
    };
    std::vector<Entry> table(4096);
    for (int i = 0; i < 256; ++i) table[static_cast<std::size_t>(i)] = {-1, static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(i), 1};
    std::string out;
    out.reserve(expected);
    std::uint32_t next = 258;
    int width = 9;
    std::uint64_t bit = 0;
    const std::uint64_t bits = static_cast<std::uint64_t>(bytes.size()) * 8;
    const auto read = [&]() -> std::uint32_t {
        if (bit + static_cast<std::uint64_t>(width) > bits) return 257; // past the end: as the end
        std::uint32_t code = 0;
        for (int i = 0; i < width; ++i, ++bit)
            code = code << 1 | ((static_cast<unsigned char>(bytes[static_cast<std::size_t>(bit >> 3)]) >> (7 - (bit & 7))) & 1u);
        return code;
    };
    std::string piece;
    const auto emit = [&](std::uint32_t code) {
        const auto length = table[code].length;
        piece.resize(length);
        for (auto i = length; i-- > 0;) {
            piece[i] = static_cast<char>(table[code].last);
            code = static_cast<std::uint32_t>(table[code].prefix);
        }
        out += piece;
    };
    std::int32_t old = -1;
    while (expected == 0 || out.size() < expected) {
        const auto code = read();
        if (code == 257) break;
        if (code == 256) {
            next = 258;
            width = 9;
            old = -1;
            continue;
        }
        if (old < 0) {
            if (code > 255) return std::nullopt;
            emit(code);
            old = static_cast<std::int32_t>(code);
            continue;
        }
        if (code > next || (code == next && next >= 4096)) return std::nullopt;
        if (next < 4096) {
            const auto& before = table[static_cast<std::size_t>(old)];
            // The new entry: the last string and the first letter of this one
            // (of itself when it is the entry being made: KwKwK).
            const std::uint8_t first = code < next ? table[code].first : before.first;
            table[next] = {old, first, before.first, before.length + 1};
            ++next;
        }
        emit(code);
        old = static_cast<std::int32_t>(code);
        if (next + 1 >= (1u << width) && width < 12) ++width;
    }
    return out;
}

// A TIFF's numbers in its byte order.
struct TiffReader {
    std::string_view bytes;
    bool big = false; // "MM"
    [[nodiscard]] bool has(const std::uint64_t at, const std::uint64_t size) const noexcept {
        return at <= bytes.size() && size <= bytes.size() - at;
    }
    [[nodiscard]] std::uint64_t unsigned_at(const std::uint64_t at, const int size) const noexcept {
        std::uint64_t v = 0;
        for (int i = 0; i < size; ++i) {
            const auto b = static_cast<std::uint64_t>(static_cast<unsigned char>(bytes[static_cast<std::size_t>(at) + static_cast<std::size_t>(i)]));
            v |= big ? b << (8 * (size - 1 - i)) : b << (8 * i);
        }
        return v;
    }
};

struct TiffEntry {
    std::uint16_t tag = 0;
    std::uint16_t type = 0;
    std::uint64_t count = 0;
    std::uint64_t at = 0; // where its values are
};

[[nodiscard]] int tiff_type_size(const std::uint16_t type) noexcept {
    switch (type) {
    case 1: case 2: case 6: case 7: return 1;
    case 3: case 8: return 2;
    case 4: case 9: case 11: case 13: return 4;
    case 5: case 10: case 12: case 16: case 17: case 18: return 8;
    default: return 0;
    }
}

// An entry's values as numbers (nullopt: not numbers, or past the file).
[[nodiscard]] std::optional<std::vector<double>> tiff_numbers(const TiffReader& r, const TiffEntry& e, const std::uint64_t most = 1u << 24) {
    const int size = tiff_type_size(e.type);
    if (size == 0 || e.type == 2 || e.count > most || !r.has(e.at, e.count * static_cast<std::uint64_t>(size))) return std::nullopt;
    std::vector<double> out;
    out.reserve(static_cast<std::size_t>(e.count));
    for (std::uint64_t i = 0; i < e.count; ++i) {
        const auto at = e.at + i * static_cast<std::uint64_t>(size);
        switch (e.type) {
        case 1: case 7: out.push_back(static_cast<double>(r.unsigned_at(at, 1))); break;
        case 6: out.push_back(static_cast<double>(static_cast<std::int8_t>(r.unsigned_at(at, 1)))); break;
        case 3: out.push_back(static_cast<double>(r.unsigned_at(at, 2))); break;
        case 8: out.push_back(static_cast<double>(static_cast<std::int16_t>(r.unsigned_at(at, 2)))); break;
        case 4: case 13: out.push_back(static_cast<double>(r.unsigned_at(at, 4))); break;
        case 9: out.push_back(static_cast<double>(static_cast<std::int32_t>(r.unsigned_at(at, 4)))); break;
        case 16: case 18: out.push_back(static_cast<double>(r.unsigned_at(at, 8))); break;
        case 17: out.push_back(static_cast<double>(static_cast<std::int64_t>(r.unsigned_at(at, 8)))); break;
        case 11: {
            const auto bits = static_cast<std::uint32_t>(r.unsigned_at(at, 4));
            float f;
            std::memcpy(&f, &bits, 4);
            out.push_back(f);
            break;
        }
        case 12: {
            const auto bits = r.unsigned_at(at, 8);
            double d;
            std::memcpy(&d, &bits, 8);
            out.push_back(d);
            break;
        }
        case 5: {
            const auto n = r.unsigned_at(at, 4), d = r.unsigned_at(at + 4, 4);
            out.push_back(d == 0 ? 0.0 : static_cast<double>(n) / static_cast<double>(d));
            break;
        }
        case 10: {
            const auto n = static_cast<std::int32_t>(r.unsigned_at(at, 4)), d = static_cast<std::int32_t>(r.unsigned_at(at + 4, 4));
            out.push_back(d == 0 ? 0.0 : static_cast<double>(n) / static_cast<double>(d));
            break;
        }
        default: return std::nullopt;
        }
    }
    return out;
}

[[nodiscard]] std::string tiff_text(const TiffReader& r, const TiffEntry& e) {
    if (e.type != 2 || !r.has(e.at, e.count)) return {};
    std::string text(r.bytes.substr(static_cast<std::size_t>(e.at), static_cast<std::size_t>(e.count)));
    while (!text.empty() && (text.back() == '\0' || text.back() == ' ')) text.pop_back();
    return text;
}

// What a GeoTIFF's first image is: its size and layout, where its posts lie.
struct TiffImage {
    TiffReader reader;
    std::map<std::uint16_t, TiffEntry> entries;
    std::uint32_t width = 0, height = 0;
    int bits = 0, format = 1, compression = 1, predictor = 1;
    bool tiled = false;
    std::uint32_t chunk_width = 0, chunk_height = 0;
    std::vector<double> offsets, counts;
    std::optional<double> nodata;
    double vertical = 1.0; // metres a unit of height
    // The full image's posts (DemGrid's x0, y0, dx, dy; crs).
    DemGrid place;
};

[[nodiscard]] const TiffEntry* entry_of(const TiffImage& image, const std::uint16_t tag) {
    const auto it = image.entries.find(tag);
    return it == image.entries.end() ? nullptr : &it->second;
}

[[nodiscard]] std::optional<double> first_number(const TiffImage& image, const std::uint16_t tag) {
    const auto* e = entry_of(image, tag);
    if (!e) return std::nullopt;
    const auto values = tiff_numbers(image.reader, *e, 16);
    if (!values || values->empty()) return std::nullopt;
    return values->front();
}

// The GeoTIFF's header, its first image's tags and where it lies; nothing decoded.
[[nodiscard]] std::optional<TiffImage> open_tiff(const std::string_view bytes, std::string& error) {
    TiffImage image;
    image.reader.bytes = bytes;
    if (bytes.size() < 16 || !((bytes[0] == 'I' && bytes[1] == 'I') || (bytes[0] == 'M' && bytes[1] == 'M'))) {
        error = tr("not a TIFF file");
        return std::nullopt;
    }
    auto& r = image.reader;
    r.big = bytes[0] == 'M';
    const auto magic = r.unsigned_at(2, 2);
    const bool bigtiff = magic == 43;
    if (magic != 42 && !bigtiff) {
        error = tr("not a TIFF file");
        return std::nullopt;
    }
    const std::uint64_t ifd = bigtiff ? r.unsigned_at(8, 8) : r.unsigned_at(4, 4);
    const int count_size = bigtiff ? 8 : 2, entry_size = bigtiff ? 20 : 12, inline_size = bigtiff ? 8 : 4;
    if (!r.has(ifd, static_cast<std::uint64_t>(count_size))) {
        error = tr("the TIFF file is damaged");
        return std::nullopt;
    }
    const auto entries = r.unsigned_at(ifd, count_size);
    if (entries > 4096 || !r.has(ifd + static_cast<std::uint64_t>(count_size), entries * static_cast<std::uint64_t>(entry_size))) {
        error = tr("the TIFF file is damaged");
        return std::nullopt;
    }
    for (std::uint64_t i = 0; i < entries; ++i) {
        const auto at = ifd + static_cast<std::uint64_t>(count_size) + i * static_cast<std::uint64_t>(entry_size);
        TiffEntry e;
        e.tag = static_cast<std::uint16_t>(r.unsigned_at(at, 2));
        e.type = static_cast<std::uint16_t>(r.unsigned_at(at + 2, 2));
        e.count = bigtiff ? r.unsigned_at(at + 4, 8) : r.unsigned_at(at + 4, 4);
        const auto value_at = at + (bigtiff ? 12 : 8);
        const auto size = static_cast<std::uint64_t>(tiff_type_size(e.type)) * e.count;
        e.at = size <= static_cast<std::uint64_t>(inline_size) ? value_at : r.unsigned_at(value_at, inline_size);
        image.entries[e.tag] = e;
    }
    const auto number = [&](const std::uint16_t tag, const double otherwise) { return first_number(image, tag).value_or(otherwise); };
    image.width = static_cast<std::uint32_t>(number(256, 0));
    image.height = static_cast<std::uint32_t>(number(257, 0));
    image.bits = static_cast<int>(number(258, 1));
    image.format = static_cast<int>(number(339, 1));
    image.compression = static_cast<int>(number(259, 1));
    image.predictor = static_cast<int>(number(317, 1));
    if (image.width < 2 || image.height < 2 || image.width > 200000 || image.height > 200000) {
        error = tr("the TIFF image's size is wrong");
        return std::nullopt;
    }
    if (const int bands = static_cast<int>(number(277, 1)); bands != 1) {
        error = trf("the image has %d bands; heights need one", bands);
        return std::nullopt;
    }
    const bool known_format = (image.format == 1 || image.format == 2) ? (image.bits == 8 || image.bits == 16 || image.bits == 32)
                              : image.format == 3                       ? (image.bits == 32 || image.bits == 64)
                                                                        : false;
    if (!known_format) {
        error = trf("its numbers (%d bits, kind %d) are not read: 16-bit integers or 32-bit floats are", image.bits, image.format);
        return std::nullopt;
    }
    if (image.compression != 1 && image.compression != 5 && image.compression != 8 && image.compression != 32946) {
        error = trf("its compression (%d) is not read: none, LZW and Deflate are", image.compression);
        return std::nullopt;
    }
    if (image.predictor < 1 || image.predictor > 3) {
        error = trf("its predictor (%d) is not read", image.predictor);
        return std::nullopt;
    }
    image.tiled = entry_of(image, 322) != nullptr;
    const auto* offsets = entry_of(image, image.tiled ? 324 : 273);
    const auto* counts = entry_of(image, image.tiled ? 325 : 279);
    if (!offsets || !counts) {
        error = tr("the TIFF file is damaged");
        return std::nullopt;
    }
    image.chunk_width = image.tiled ? static_cast<std::uint32_t>(number(322, 0)) : image.width;
    image.chunk_height = image.tiled ? static_cast<std::uint32_t>(number(323, 0)) : static_cast<std::uint32_t>((std::min)(number(278, image.height), static_cast<double>(image.height)));
    if (image.chunk_width == 0 || image.chunk_height == 0) {
        error = tr("the TIFF file is damaged");
        return std::nullopt;
    }
    auto o = tiff_numbers(r, *offsets);
    auto c = tiff_numbers(r, *counts);
    const std::uint64_t across = (image.width + image.chunk_width - 1) / image.chunk_width;
    const std::uint64_t down = (image.height + image.chunk_height - 1) / image.chunk_height;
    if (!o || !c || o->size() < across * down || c->size() < across * down) {
        error = tr("the TIFF file is damaged");
        return std::nullopt;
    }
    image.offsets = std::move(*o);
    image.counts = std::move(*c);
    if (const auto* e = entry_of(image, 42113)) {
        const auto text = tiff_text(r, *e);
        if (lower(text) == "nan") image.nodata = std::numeric_limits<double>::quiet_NaN();
        else if (!text.empty()) {
            char* end = nullptr;
            const double v = std::strtod(text.c_str(), &end);
            if (end != text.c_str()) image.nodata = v;
        }
    }

    // Where it lies: GeoTIFF's keys.
    std::map<int, int> keys;
    if (const auto* e = entry_of(image, 34735)) {
        const auto values = tiff_numbers(r, *e, 4096);
        if (values && values->size() >= 4) {
            const auto n = static_cast<std::size_t>((*values)[3]);
            for (std::size_t i = 0; i < n && 4 + i * 4 + 3 < values->size(); ++i) {
                const auto* k = &(*values)[4 + i * 4];
                if (k[1] == 0) keys[static_cast<int>(k[0])] = static_cast<int>(k[3]);
            }
        }
    }
    const auto key = [&](const int id) -> std::optional<int> {
        const auto it = keys.find(id);
        return it == keys.end() ? std::nullopt : std::optional(it->second);
    };
    if (keys.empty() && !entry_of(image, 33922) && !entry_of(image, 34264)) {
        error = tr("the TIFF has no place on the globe (not a GeoTIFF)");
        return std::nullopt;
    }
    auto& place = image.place;
    const int model = key(1024).value_or(2);
    if (model == 2) {
        // Latitude and longitude: WGS 84 and the datums within metres of it.
        const int datum = key(2048).value_or(4326);
        static constexpr int near_wgs84[] = {4326, 4258, 4269, 4283, 4167, 4617, 4619, 4612, 6326, 32767};
        if (std::find(std::begin(near_wgs84), std::end(near_wgs84), datum) == std::end(near_wgs84)) {
            error = trf("its coordinates (EPSG:%d) are not read: WGS 84 latitude and longitude, UTM or Web Mercator are", datum);
            return std::nullopt;
        }
        place.crs = DemCrs::geographic;
    } else if (model == 1) {
        const int system = key(3072).value_or(32767);
        if (system >= 32601 && system <= 32660) {
            place.crs = DemCrs::utm, place.utm_zone = system - 32600, place.utm_south = false;
        } else if (system >= 32701 && system <= 32760) {
            place.crs = DemCrs::utm, place.utm_zone = system - 32700, place.utm_south = true;
        } else if (system >= 25828 && system <= 25838) {
            place.crs = DemCrs::utm, place.utm_zone = system - 25800, place.utm_south = false; // ETRS89
        } else if (system >= 26901 && system <= 26923) {
            place.crs = DemCrs::utm, place.utm_zone = system - 26900, place.utm_south = false; // NAD83
        } else if (system == 3857 || system == 3785 || system == 900913) {
            place.crs = DemCrs::mercator;
        } else if (const auto projection = key(3074); system == 32767 && projection && *projection >= 16001 && *projection <= 16060) {
            place.crs = DemCrs::utm, place.utm_zone = *projection - 16000, place.utm_south = false;
        } else if (projection && system == 32767 && *projection >= 16101 && *projection <= 16160) {
            place.crs = DemCrs::utm, place.utm_zone = *projection - 16100, place.utm_south = true;
        } else {
            error = trf("its coordinates (EPSG:%d) are not read: WGS 84 latitude and longitude, UTM or Web Mercator are", system);
            return std::nullopt;
        }
        if (const int unit = key(3076).value_or(9001); unit != 9001) {
            error = trf("its distances are not in metres (unit %d)", unit);
            return std::nullopt;
        }
    } else {
        error = tr("its coordinates are not read: WGS 84 latitude and longitude, UTM or Web Mercator are");
        return std::nullopt;
    }
    switch (key(4099).value_or(9001)) {
    case 9002: image.vertical = 0.3048; break;
    case 9003: image.vertical = 1200.0 / 3937.0; break;
    default: break;
    }
    // A pixel is its area (the post at its middle), or a point.
    const double half = key(1025).value_or(1) == 2 ? 0.0 : 0.5;
    if (const auto* t = entry_of(image, 34264)) {
        const auto m = tiff_numbers(r, *t, 16);
        if (!m || m->size() < 16 || std::abs((*m)[1]) > 1e-12 || std::abs((*m)[4]) > 1e-12) {
            error = tr("the image is turned on the globe: such a GeoTIFF is not read");
            return std::nullopt;
        }
        place.dx = (*m)[0];
        place.dy = -(*m)[5];
        place.x0 = (*m)[3] + half * (*m)[0];
        place.y0 = (*m)[7] + half * (*m)[5];
    } else {
        const auto* s = entry_of(image, 33550);
        const auto* p = entry_of(image, 33922);
        const auto scale = s ? tiff_numbers(r, *s, 16) : std::nullopt;
        const auto tie = p ? tiff_numbers(r, *p, 6000) : std::nullopt;
        if (!scale || scale->size() < 2 || !tie || tie->size() < 6) {
            error = tr("the TIFF has no place on the globe (not a GeoTIFF)");
            return std::nullopt;
        }
        place.dx = (*scale)[0];
        place.dy = (*scale)[1];
        place.x0 = (*tie)[3] + (half - (*tie)[0]) * place.dx;
        place.y0 = (*tie)[4] - (half - (*tie)[1]) * place.dy;
    }
    if (!(place.dx > 0.0) || !std::isfinite(place.dy) || place.dy == 0.0) {
        error = tr("the TIFF's pixel size is wrong");
        return std::nullopt;
    }
    return image;
}

// The window's posts of a grid placed as `place` (w x h): columns c0..c1,
// rows r0..r1, two more each way; false when it misses the grid.
struct PostRange {
    std::uint32_t c0 = 0, c1 = 0, r0 = 0, r1 = 0;
};
[[nodiscard]] std::optional<PostRange> window_posts(const DemGrid& place, const std::uint32_t w, const std::uint32_t h, const DemWindow& window) {
    PostRange range{0, w - 1, 0, h - 1};
    if (!window) return range;
    double x_lo = 1e300, x_hi = -1e300, y_lo = 1e300, y_hi = -1e300;
    constexpr int steps = 8;
    for (int side = 0; side < 4; ++side)
        for (int i = 0; i <= steps; ++i) {
            const double t = static_cast<double>(i) / steps;
            double lat = 0.0, lon = 0.0;
            switch (side) {
            case 0: lat = window->north, lon = window->west + (window->east - window->west) * t; break;
            case 1: lat = window->south, lon = window->west + (window->east - window->west) * t; break;
            case 2: lat = window->south + (window->north - window->south) * t, lon = window->west; break;
            default: lat = window->south + (window->north - window->south) * t, lon = window->east; break;
            }
            double x = lon, y = lat;
            if (place.crs == DemCrs::utm) {
                const auto p = utm_from_geo(lat, lon, place.utm_zone, place.utm_south);
                x = p.easting, y = p.northing;
            } else if (place.crs == DemCrs::mercator) {
                constexpr double r = 6378137.0;
                x = r * lon * radians;
                y = r * std::log(std::tan(pi / 4.0 + std::clamp(lat, -85.0511, 85.0511) * radians / 2.0));
            }
            x_lo = (std::min)(x_lo, x), x_hi = (std::max)(x_hi, x), y_lo = (std::min)(y_lo, y), y_hi = (std::max)(y_hi, y);
        }
    const double c_lo = std::floor((x_lo - place.x0) / place.dx) - 2.0, c_hi = std::ceil((x_hi - place.x0) / place.dx) + 2.0;
    double r_lo = std::floor((place.y0 - y_hi) / place.dy) - 2.0, r_hi = std::ceil((place.y0 - y_lo) / place.dy) + 2.0;
    if (place.dy < 0.0) {
        r_lo = std::floor((place.y0 - y_lo) / place.dy) - 2.0;
        r_hi = std::ceil((place.y0 - y_hi) / place.dy) + 2.0;
    }
    if (c_hi < 0.0 || r_hi < 0.0 || c_lo > w - 1.0 || r_lo > h - 1.0) return std::nullopt;
    range.c0 = static_cast<std::uint32_t>((std::max)(c_lo, 0.0));
    range.c1 = static_cast<std::uint32_t>((std::min)(c_hi, w - 1.0));
    range.r0 = static_cast<std::uint32_t>((std::max)(r_lo, 0.0));
    range.r1 = static_cast<std::uint32_t>((std::min)(r_hi, h - 1.0));
    if (range.c1 <= range.c0) range.c1 = (std::min)(range.c0 + 1, w - 1), range.c0 = range.c1 - 1;
    if (range.r1 <= range.r0) range.r1 = (std::min)(range.r0 + 1, h - 1), range.r0 = range.r1 - 1;
    return range;
}

// A grid with rows from the south (dy < 0) turned to rows from the north.
void rows_from_north(DemGrid& grid) {
    if (grid.dy >= 0.0) return;
    for (std::uint32_t r = 0; r < grid.height / 2; ++r)
        std::swap_ranges(grid.values.begin() + static_cast<std::ptrdiff_t>(r) * grid.width,
                         grid.values.begin() + static_cast<std::ptrdiff_t>(r + 1) * grid.width,
                         grid.values.begin() + static_cast<std::ptrdiff_t>(grid.height - 1 - r) * grid.width);
    grid.y0 = grid.y0 - (grid.height - 1.0) * grid.dy;
    grid.dy = -grid.dy;
}

} // namespace

// The grid

std::optional<double> DemGrid::sample(const double latitude, const double longitude) const {
    if (width < 2 || height < 2 || values.size() != static_cast<std::size_t>(width) * height) return std::nullopt;
    double x = longitude, y = latitude;
    if (crs == DemCrs::utm) {
        const auto p = utm_from_geo(latitude, longitude, utm_zone, utm_south);
        x = p.easting, y = p.northing;
    } else if (crs == DemCrs::mercator) {
        constexpr double r = 6378137.0;
        x = r * longitude * radians;
        y = r * std::log(std::tan(pi / 4.0 + std::clamp(latitude, -85.0511, 85.0511) * radians / 2.0));
    }
    double fc = (x - x0) / dx, fr = (y0 - y) / dy;
    constexpr double slack = 1e-7;
    if (!(fc >= -slack && fr >= -slack && fc <= width - 1.0 + slack && fr <= height - 1.0 + slack)) return std::nullopt;
    fc = std::clamp(fc, 0.0, width - 1.0);
    fr = std::clamp(fr, 0.0, height - 1.0);
    const auto c = (std::min)(static_cast<std::uint32_t>(fc), width - 2), r = (std::min)(static_cast<std::uint32_t>(fr), height - 2);
    const double tx = fc - c, ty = fr - r;
    const float v[4] = {at(c, r), at(c + 1, r), at(c, r + 1), at(c + 1, r + 1)};
    const double w[4] = {(1 - tx) * (1 - ty), tx * (1 - ty), (1 - tx) * ty, tx * ty};
    double sum = 0.0, weight = 0.0, plain = 0.0;
    int count = 0;
    for (int i = 0; i < 4; ++i) {
        if (std::isnan(v[i])) continue;
        sum += w[i] * v[i];
        weight += w[i];
        plain += v[i];
        ++count;
    }
    if (count == 0) return std::nullopt;
    if (weight > 1e-6) return sum / weight;
    return plain / count;
}

GeoBox DemGrid::bounds() const {
    if (crs == DemCrs::geographic)
        return {.north = y0, .south = y0 - (height - 1.0) * dy, .west = x0, .east = x0 + (width - 1.0) * dx};
    GeoBox box{-90.0, 90.0, 180.0, -180.0};
    constexpr int steps = 16;
    for (int side = 0; side < 4; ++side)
        for (int i = 0; i <= steps; ++i) {
            const double t = static_cast<double>(i) / steps;
            double c = 0.0, r = 0.0;
            switch (side) {
            case 0: c = t * (width - 1.0), r = 0.0; break;
            case 1: c = t * (width - 1.0), r = height - 1.0; break;
            case 2: c = 0.0, r = t * (height - 1.0); break;
            default: c = width - 1.0, r = t * (height - 1.0); break;
            }
            const double x = x0 + c * dx, y = y0 - r * dy;
            formats::GeoPoint g;
            if (crs == DemCrs::utm) {
                g = geo_from_utm(x, y, utm_zone, utm_south);
            } else {
                constexpr double radius = 6378137.0;
                g.longitude = x / radius / radians;
                g.latitude = (2.0 * std::atan(std::exp(y / radius)) - pi / 2.0) / radians;
            }
            box.north = (std::max)(box.north, g.latitude);
            box.south = (std::min)(box.south, g.latitude);
            box.west = (std::min)(box.west, g.longitude);
            box.east = (std::max)(box.east, g.longitude);
        }
    return box;
}

std::pair<double, double> DemGrid::step_degrees() const {
    if (crs == DemCrs::geographic) return {dy, dx};
    const auto box = bounds();
    const double latitude = (box.north + box.south) * 0.5;
    double sx = dx, sy = dy;
    if (crs == DemCrs::mercator) {
        const double k = std::cos(latitude * radians);
        sx *= k, sy *= k;
    }
    return {sy / metres_a_degree, sx / (metres_a_degree * (std::max)(std::cos(latitude * radians), 0.01))};
}

// gzip

bool is_gzip(const std::string_view bytes) noexcept {
    return bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0x1F && static_cast<unsigned char>(bytes[1]) == 0x8B;
}

std::optional<std::string> gunzip(const std::string_view bytes, std::string& error) {
    if (!is_gzip(bytes)) {
        error = tr("not a gzip file");
        return std::nullopt;
    }
    auto out = inflate_all(bytes, 31, 0);
    if (!out) error = tr("the gzip file is damaged");
    return out;
}

// Cells and names

std::string hgt_name(const DemCell& cell) {
    char text[16];
    std::snprintf(text, sizeof text, "%c%02d%c%03d", cell.south < 0 ? 'S' : 'N', std::abs(cell.south), cell.west < 0 ? 'W' : 'E', std::abs(cell.west));
    return text;
}

std::optional<DemCell> hgt_cell(const std::string_view file_name) {
    if (file_name.size() < 7) return std::nullopt;
    const auto up = [&](const std::size_t i) { return static_cast<char>(std::toupper(static_cast<unsigned char>(file_name[i]))); };
    const char ns = up(0), ew = up(3);
    if ((ns != 'N' && ns != 'S') || (ew != 'E' && ew != 'W')) return std::nullopt;
    for (const std::size_t i : {1u, 2u, 4u, 5u, 6u})
        if (!std::isdigit(static_cast<unsigned char>(file_name[i]))) return std::nullopt;
    const int lat = (file_name[1] - '0') * 10 + (file_name[2] - '0');
    const int lon = (file_name[4] - '0') * 100 + (file_name[5] - '0') * 10 + (file_name[6] - '0');
    if (lat > 90 || lon > 180) return std::nullopt;
    return DemCell{ns == 'S' ? -lat : lat, ew == 'W' ? -lon : lon};
}

std::vector<DemCell> dem_cells(const GeoBox& box) {
    std::vector<DemCell> out;
    const int s = static_cast<int>(std::floor(box.south)), n = static_cast<int>(std::floor(box.north - 1e-12));
    const int w = static_cast<int>(std::floor(box.west)), e = static_cast<int>(std::floor(box.east - 1e-12));
    for (int lat = (std::max)(s, -90); lat <= (std::min)((std::max)(n, s), 89); ++lat)
        for (int lon = (std::max)(w, -180); lon <= (std::min)((std::max)(e, w), 179); ++lon) out.push_back({lat, lon});
    return out;
}

// HGT

std::optional<DemGrid> read_hgt(const std::string_view bytes, const DemCell& cell, std::string& error, const DemWindow& window) {
    const auto posts = bytes.size() / 2;
    const auto side = static_cast<std::uint32_t>(std::llround(std::sqrt(static_cast<double>(posts))));
    if (bytes.size() % 2 != 0 || static_cast<std::size_t>(side) * side != posts || side < 2) {
        error = trf("%s: %zu bytes, not an HGT file (1201 or 3601 posts a side)", hgt_name(cell).c_str(), bytes.size());
        return std::nullopt;
    }
    DemGrid grid;
    grid.name = hgt_name(cell) + ".hgt";
    grid.crs = DemCrs::geographic;
    grid.dx = grid.dy = 1.0 / (side - 1.0);
    grid.x0 = cell.west;
    grid.y0 = cell.south + 1.0;
    const auto range = window_posts(grid, side, side, window);
    if (!range) {
        error = trf("%s does not reach the place wanted", grid.name.c_str());
        return std::nullopt;
    }
    grid.width = range->c1 - range->c0 + 1;
    grid.height = range->r1 - range->r0 + 1;
    grid.x0 += range->c0 * grid.dx;
    grid.y0 -= range->r0 * grid.dy;
    grid.values.resize(static_cast<std::size_t>(grid.width) * grid.height);
    const auto* data = reinterpret_cast<const unsigned char*>(bytes.data());
    for (std::uint32_t r = 0; r < grid.height; ++r)
        for (std::uint32_t c = 0; c < grid.width; ++c) {
            const auto i = (static_cast<std::size_t>(range->r0 + r) * side + range->c0 + c) * 2;
            const auto v = static_cast<std::int16_t>(static_cast<std::uint16_t>(data[i] << 8 | data[i + 1]));
            grid.values[static_cast<std::size_t>(r) * grid.width + c] = v == -32768 ? void_value : static_cast<float>(v);
        }
    return grid;
}

// GeoTIFF

std::optional<DemGrid> read_geotiff(const std::string_view bytes, std::string& error, const DemWindow& window) {
    auto image = open_tiff(bytes, error);
    if (!image) return std::nullopt;
    const auto& r = image->reader;
    DemGrid grid = image->place;
    // Rows from the south: the window in the file's rows, turned at the end.
    const auto range = window_posts(grid, image->width, image->height, window);
    if (!range) {
        error = tr("the file does not reach the place wanted");
        return std::nullopt;
    }
    grid.width = range->c1 - range->c0 + 1;
    grid.height = range->r1 - range->r0 + 1;
    grid.x0 += range->c0 * grid.dx;
    grid.y0 -= range->r0 * grid.dy;
    grid.values.assign(static_cast<std::size_t>(grid.width) * grid.height, void_value);
    const int size = image->bits / 8;
    const std::uint32_t cw = image->chunk_width, ch = image->chunk_height;
    const std::uint32_t across = (image->width + cw - 1) / cw;
    const std::uint32_t first_x = range->c0 / cw, last_x = range->c1 / cw, first_y = range->r0 / ch, last_y = range->r1 / ch;
    std::vector<std::uint8_t> row_bytes;
    for (std::uint32_t ty = first_y; ty <= last_y; ++ty)
        for (std::uint32_t tx = first_x; tx <= last_x; ++tx) {
            const std::size_t index = static_cast<std::size_t>(ty) * across + tx;
            const auto offset = static_cast<std::uint64_t>(image->offsets[index]);
            const auto count = static_cast<std::uint64_t>(image->counts[index]);
            // A strip's rows (the last one shorter); a tile is always whole.
            const std::uint32_t rows = image->tiled ? ch : (std::min)(ch, image->height - ty * ch);
            const std::uint32_t columns = cw;
            const std::size_t need = static_cast<std::size_t>(columns) * rows * static_cast<std::size_t>(size);
            if (count == 0) continue; // a chunk with nothing: voids
            if (!r.has(offset, count)) {
                error = tr("the TIFF file is damaged");
                return std::nullopt;
            }
            const auto packed = r.bytes.substr(static_cast<std::size_t>(offset), static_cast<std::size_t>(count));
            std::string unpacked;
            switch (image->compression) {
            case 1: unpacked.assign(packed); break;
            case 5:
                if (auto out = lzw_decode(packed, need)) unpacked = std::move(*out);
                break;
            default:
                if (auto out = inflate_all(packed, 15, need)) unpacked = std::move(*out);
                break;
            }
            if (unpacked.size() < need) {
                error = tr("the TIFF file is damaged");
                return std::nullopt;
            }
            auto* data = reinterpret_cast<std::uint8_t*>(unpacked.data());
            const std::size_t row_size = static_cast<std::size_t>(columns) * static_cast<std::size_t>(size);
            for (std::uint32_t y = 0; y < rows; ++y) {
                const std::uint32_t image_row = ty * ch + y;
                if (image_row < range->r0 || image_row > range->r1) continue;
                auto* row = data + static_cast<std::size_t>(y) * row_size;
                // The value of column x as the file's bytes say (in its byte
                // order), or, after the floating point predictor, most
                // significant byte first.
                const auto value_at = [&](const std::uint32_t x, const bool big) -> double {
                    std::uint64_t u = 0;
                    for (int b = 0; b < size; ++b) {
                        const std::uint64_t byte = row[static_cast<std::size_t>(x) * static_cast<std::size_t>(size) + static_cast<std::size_t>(b)];
                        u |= big ? byte << (8 * (size - 1 - b)) : byte << (8 * b);
                    }
                    if (image->format == 3) {
                        if (size == 4) {
                            const auto bits = static_cast<std::uint32_t>(u);
                            float f;
                            std::memcpy(&f, &bits, 4);
                            return f;
                        }
                        double d;
                        std::memcpy(&d, &u, 8);
                        return d;
                    }
                    if (image->format == 2) {
                        const int shift = 64 - 8 * size;
                        return static_cast<double>(static_cast<std::int64_t>(u << shift) >> shift);
                    }
                    return static_cast<double>(u);
                };
                bool big = r.big;
                if (image->predictor == 2) {
                    // Each sample the difference from the one before it (as integers).
                    const std::uint64_t mask = size == 8 ? ~std::uint64_t{0} : (std::uint64_t{1} << (8 * size)) - 1;
                    std::uint64_t last = 0;
                    for (std::uint32_t x = 0; x < columns; ++x) {
                        std::uint64_t u = 0;
                        auto* p = row + static_cast<std::size_t>(x) * static_cast<std::size_t>(size);
                        for (int b = 0; b < size; ++b) u |= static_cast<std::uint64_t>(p[b]) << (8 * (r.big ? size - 1 - b : b));
                        u = (u + last) & mask;
                        last = u;
                        for (int b = 0; b < size; ++b) p[b] = static_cast<std::uint8_t>(u >> (8 * (r.big ? size - 1 - b : b)));
                    }
                } else if (image->predictor == 3) {
                    // The floating point predictor: the bytes differenced along
                    // the row, after being laid out as the most significant
                    // bytes of every sample, then the next ... (Adobe's
                    // technical note 3).
                    for (std::size_t i = 1; i < row_size; ++i) row[i] = static_cast<std::uint8_t>(row[i] + row[i - 1]);
                    row_bytes.assign(row, row + row_size);
                    for (std::uint32_t x = 0; x < columns; ++x)
                        for (int b = 0; b < size; ++b)
                            row[static_cast<std::size_t>(x) * static_cast<std::size_t>(size) + static_cast<std::size_t>(b)] =
                                row_bytes[static_cast<std::size_t>(b) * columns + x];
                    big = true;
                }
                for (std::uint32_t x = 0; x < columns; ++x) {
                    const std::uint32_t image_column = tx * cw + x;
                    if (image_column >= image->width || image_column < range->c0 || image_column > range->c1) continue;
                    double v = value_at(x, big);
                    bool none = !std::isfinite(v) || (image->nodata && (std::isnan(*image->nodata) ? std::isnan(v) : v == *image->nodata));
                    if (image->format == 2 && size == 2 && v == -32768.0) none = true; // SRTM's void
                    if (image->format == 3 && v < -1e20) none = true;
                    grid.values[static_cast<std::size_t>(image_row - range->r0) * grid.width + (image_column - range->c0)] =
                        none ? void_value : static_cast<float>(v * image->vertical);
                }
            }
        }
    rows_from_north(grid);
    return grid;
}

std::optional<DemGrid> read_dem_file(const fs::path& file, std::string& error, const DemWindow& window) {
    const auto name = core::path_text(file.filename());
    auto bytes = slurp(file);
    if (!bytes) {
        error = trf("%s cannot be read", name.c_str());
        return std::nullopt;
    }
    // Its kind by its name (a .gz must be gzip, a .tif a TIFF), else by its bytes.
    const auto low = lower(name);
    if (is_gzip(*bytes)) {
        auto unpacked = gunzip(*bytes, error);
        if (!unpacked) {
            error = name + ": " + error;
            return std::nullopt;
        }
        bytes = std::move(unpacked);
    } else if (low.ends_with(".gz")) {
        error = name + ": " + tr("not a gzip file");
        return std::nullopt;
    }
    const bool tiff = bytes->size() >= 4 && (bytes->starts_with("II") || bytes->starts_with("MM"));
    const bool tiff_named = low.ends_with(".tif") || low.ends_with(".tiff") || low.ends_with(".tif.gz");
    std::optional<DemGrid> grid;
    if (tiff || tiff_named) {
        grid = read_geotiff(*bytes, error, window);
    } else if (const auto cell = hgt_cell(name)) {
        grid = read_hgt(*bytes, *cell, error, window);
    } else {
        error = tr("not an HGT file named by its place (N53E087.hgt) nor a GeoTIFF");
    }
    if (!grid) {
        if (error.find(name) == std::string::npos) error = name + ": " + error;
        return std::nullopt;
    }
    grid->name = name;
    return grid;
}

std::optional<GeoBox> dem_file_bounds(const fs::path& file, std::string& error) {
    const auto name = core::path_text(file.filename());
    const auto low = lower(name);
    if (low.ends_with(".hgt") || low.ends_with(".hgt.gz")) {
        const auto cell = hgt_cell(name);
        if (!cell) {
            error = trf("%s: an HGT file's name says its place (N53E087.hgt)", name.c_str());
            return std::nullopt;
        }
        return GeoBox{.north = cell->south + 1.0, .south = static_cast<double>(cell->south), .west = static_cast<double>(cell->west),
                      .east = cell->west + 1.0};
    }
    // A GeoTIFF: its header and tags only (the start of the file, more if they lie further).
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        error = trf("%s cannot be read", name.c_str());
        return std::nullopt;
    }
    std::string head(1 << 20, '\0');
    in.read(head.data(), static_cast<std::streamsize>(head.size()));
    head.resize(static_cast<std::size_t>(in.gcount()));
    std::string tags_error;
    auto image = open_tiff(head, tags_error);
    if (!image) {
        // The tags further in the file: read whole.
        const auto bytes = slurp(file);
        if (bytes) image = open_tiff(*bytes, tags_error);
        if (!image) {
            error = name + ": " + tags_error;
            return std::nullopt;
        }
        auto grid = image->place;
        grid.width = image->width, grid.height = image->height;
        rows_from_north(grid);
        return grid.bounds();
    }
    auto grid = image->place;
    grid.width = image->width, grid.height = image->height;
    rows_from_north(grid);
    return grid.bounds();
}

// UTM (Snyder, Map Projections: A Working Manual, 1987, pp. 57-64)

namespace {
constexpr double wgs84_a = 6378137.0;
constexpr double wgs84_f = 1.0 / 298.257223563;
constexpr double wgs84_e2 = wgs84_f * (2.0 - wgs84_f);
constexpr double utm_k0 = 0.9996;

[[nodiscard]] double meridian_arc(const double phi) noexcept {
    const double e2 = wgs84_e2, e4 = e2 * e2, e6 = e4 * e2;
    return wgs84_a * ((1.0 - e2 / 4.0 - 3.0 * e4 / 64.0 - 5.0 * e6 / 256.0) * phi - (3.0 * e2 / 8.0 + 3.0 * e4 / 32.0 + 45.0 * e6 / 1024.0) * std::sin(2.0 * phi)
                      + (15.0 * e4 / 256.0 + 45.0 * e6 / 1024.0) * std::sin(4.0 * phi) - (35.0 * e6 / 3072.0) * std::sin(6.0 * phi));
}
} // namespace

int utm_zone_of(const double longitude) noexcept {
    const auto zone = static_cast<int>(std::floor((longitude + 180.0) / 6.0)) + 1;
    return std::clamp(zone, 1, 60);
}

UtmPoint utm_from_geo(const double latitude, const double longitude, const int zone, const bool south) noexcept {
    const double phi = latitude * radians;
    const double lambda0 = ((zone - 1) * 6.0 - 180.0 + 3.0) * radians;
    double dl = longitude * radians - lambda0;
    while (dl > pi) dl -= 2.0 * pi;
    while (dl < -pi) dl += 2.0 * pi;
    const double ep2 = wgs84_e2 / (1.0 - wgs84_e2);
    const double s = std::sin(phi), c = std::cos(phi), t = std::tan(phi);
    const double n = wgs84_a / std::sqrt(1.0 - wgs84_e2 * s * s);
    const double tt = t * t, cc = ep2 * c * c, a = c * dl;
    const double m = meridian_arc(phi);
    const double a2 = a * a, a3 = a2 * a, a4 = a3 * a, a5 = a4 * a, a6 = a5 * a;
    const double x = utm_k0 * n * (a + (1.0 - tt + cc) * a3 / 6.0 + (5.0 - 18.0 * tt + tt * tt + 72.0 * cc - 58.0 * ep2) * a5 / 120.0);
    const double y = utm_k0 * (m + n * t * (a2 / 2.0 + (5.0 - tt + 9.0 * cc + 4.0 * cc * cc) * a4 / 24.0
                                            + (61.0 - 58.0 * tt + tt * tt + 600.0 * cc - 330.0 * ep2) * a6 / 720.0));
    return {x + 500000.0, y + (south ? 10000000.0 : 0.0)};
}

formats::GeoPoint geo_from_utm(const double easting, const double northing, const int zone, const bool south) noexcept {
    const double e2 = wgs84_e2, e4 = e2 * e2, e6 = e4 * e2;
    const double ep2 = e2 / (1.0 - e2);
    const double x = easting - 500000.0, y = northing - (south ? 10000000.0 : 0.0);
    const double m = y / utm_k0;
    const double mu = m / (wgs84_a * (1.0 - e2 / 4.0 - 3.0 * e4 / 64.0 - 5.0 * e6 / 256.0));
    const double e1 = (1.0 - std::sqrt(1.0 - e2)) / (1.0 + std::sqrt(1.0 - e2));
    const double phi1 = mu + (3.0 * e1 / 2.0 - 27.0 * e1 * e1 * e1 / 32.0) * std::sin(2.0 * mu)
                        + (21.0 * e1 * e1 / 16.0 - 55.0 * e1 * e1 * e1 * e1 / 32.0) * std::sin(4.0 * mu)
                        + (151.0 * e1 * e1 * e1 / 96.0) * std::sin(6.0 * mu) + (1097.0 * e1 * e1 * e1 * e1 / 512.0) * std::sin(8.0 * mu);
    const double s = std::sin(phi1), c = std::cos(phi1), t = std::tan(phi1);
    const double c1 = ep2 * c * c, t1 = t * t;
    const double n1 = wgs84_a / std::sqrt(1.0 - e2 * s * s);
    const double r1 = wgs84_a * (1.0 - e2) / std::pow(1.0 - e2 * s * s, 1.5);
    const double d = x / (n1 * utm_k0);
    const double d2 = d * d, d3 = d2 * d, d4 = d3 * d, d5 = d4 * d, d6 = d5 * d;
    const double phi = phi1 - (n1 * t / r1) * (d2 / 2.0 - (5.0 + 3.0 * t1 + 10.0 * c1 - 4.0 * c1 * c1 - 9.0 * ep2) * d4 / 24.0
                                              + (61.0 + 90.0 * t1 + 298.0 * c1 + 45.0 * t1 * t1 - 252.0 * ep2 - 3.0 * c1 * c1) * d6 / 720.0);
    const double lambda0 = (zone - 1) * 6.0 - 180.0 + 3.0;
    const double dl = (d - (1.0 + 2.0 * t1 + c1) * d3 / 6.0 + (5.0 - 2.0 * c1 + 28.0 * t1 - 3.0 * c1 * c1 + 8.0 * ep2 + 24.0 * t1 * t1) * d5 / 120.0) / c;
    return {phi / radians, lambda0 + dl / radians};
}

// Voids and smoothing

std::size_t fill_voids(std::vector<float>& values, const std::uint32_t width, const std::uint32_t height) {
    if (width == 0 || height == 0 || values.size() != static_cast<std::size_t>(width) * height) return 0;
    const auto filled = static_cast<std::size_t>(std::count_if(values.begin(), values.end(), [](const float v) { return std::isnan(v); }));
    if (filled == 0) return 0;
    if (filled == values.size()) {
        std::fill(values.begin(), values.end(), 0.0f);
        return filled;
    }
    // Coarser and coarser: each post the mean of the posts with data under it.
    struct Level {
        std::uint32_t w = 0, h = 0;
        std::vector<float> v;
    };
    std::vector<Level> levels;
    levels.push_back({width, height, values});
    while (true) {
        const auto& fine = levels.back();
        if (std::none_of(fine.v.begin(), fine.v.end(), [](const float v) { return std::isnan(v); })) break;
        if (fine.w == 1 && fine.h == 1) break;
        Level coarse{(fine.w + 1) / 2, (fine.h + 1) / 2, {}};
        coarse.v.assign(static_cast<std::size_t>(coarse.w) * coarse.h, void_value);
        for (std::uint32_t y = 0; y < coarse.h; ++y)
            for (std::uint32_t x = 0; x < coarse.w; ++x) {
                double sum = 0.0;
                int n = 0;
                for (std::uint32_t j = 0; j < 2; ++j)
                    for (std::uint32_t i = 0; i < 2; ++i) {
                        const auto fx = x * 2 + i, fy = y * 2 + j;
                        if (fx >= fine.w || fy >= fine.h) continue;
                        const float v = fine.v[static_cast<std::size_t>(fy) * fine.w + fx];
                        if (std::isnan(v)) continue;
                        sum += v;
                        ++n;
                    }
                if (n > 0) coarse.v[static_cast<std::size_t>(y) * coarse.w + x] = static_cast<float>(sum / n);
            }
        levels.push_back(std::move(coarse));
    }
    // Back down: a void takes the coarser level's height there (bilinear).
    for (auto k = levels.size() - 1; k-- > 0;) {
        auto& fine = levels[k];
        const auto& coarse = levels[k + 1];
        for (std::uint32_t y = 0; y < fine.h; ++y)
            for (std::uint32_t x = 0; x < fine.w; ++x) {
                auto& v = fine.v[static_cast<std::size_t>(y) * fine.w + x];
                if (!std::isnan(v)) continue;
                const double cx = std::clamp((x + 0.5) / 2.0 - 0.5, 0.0, coarse.w - 1.0), cy = std::clamp((y + 0.5) / 2.0 - 0.5, 0.0, coarse.h - 1.0);
                const auto x0 = static_cast<std::uint32_t>(cx), y0 = static_cast<std::uint32_t>(cy);
                const auto x1 = (std::min)(x0 + 1, coarse.w - 1), y1 = (std::min)(y0 + 1, coarse.h - 1);
                const double tx = cx - x0, ty = cy - y0;
                const auto at = [&](const std::uint32_t i, const std::uint32_t j) { return static_cast<double>(coarse.v[static_cast<std::size_t>(j) * coarse.w + i]); };
                v = static_cast<float>((at(x0, y0) * (1 - tx) + at(x1, y0) * tx) * (1 - ty) + (at(x0, y1) * (1 - tx) + at(x1, y1) * tx) * ty);
            }
    }
    values = std::move(levels.front().v);
    return filled;
}

void smooth_heights(std::vector<float>& values, const std::uint32_t width, const std::uint32_t height, const int passes) {
    if (passes <= 0 || width < 3 || height < 3 || values.size() != static_cast<std::size_t>(width) * height) return;
    std::vector<float> line(values.size());
    for (int pass = 0; pass < passes; ++pass) {
        // Along the rows, then along the columns (1 2 1, the edges held).
        for (int axis = 0; axis < 2; ++axis) {
            line = values;
            for (std::uint32_t y = 0; y < height; ++y)
                for (std::uint32_t x = 0; x < width; ++x) {
                    const auto i = static_cast<std::size_t>(y) * width + x;
                    if (std::isnan(line[i])) continue;
                    const bool edge = axis == 0 ? (x == 0 || x + 1 == width) : (y == 0 || y + 1 == height);
                    if (edge) continue;
                    const std::size_t step = axis == 0 ? 1 : width;
                    const float a = line[i - step], b = line[i + step];
                    if (std::isnan(a) || std::isnan(b)) continue;
                    values[i] = 0.25f * a + 0.5f * line[i] + 0.25f * b;
                }
        }
    }
}

// Coordinates typed or pasted

std::optional<formats::GeoPoint> parse_coordinates(const std::string_view text, std::string& error) {
    // The text in plain marks: d (degrees), m, s; letters N S E W (Russian
    // С Ю В З as well); ',' and ';' as separators, or a decimal comma.
    std::string plain;
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        const auto two = text.substr(i, 2), three = text.substr(i, 3);
        if (two == "\xC2\xB0" || two == "\xC2\xBA") plain += " d ", i += 2;                    // ° º
        else if (three == "\xE2\x80\xB2") plain += " m ", i += 3;                              // ′
        else if (three == "\xE2\x80\xB3") plain += " s ", i += 3;                              // ″
        else if (two == "\xD0\xA1" || two == "\xD1\x81") plain += " N ", i += 2;               // С с
        else if (two == "\xD0\xAE" || two == "\xD1\x8E") plain += " S ", i += 2;               // Ю ю
        else if (two == "\xD0\x92" || two == "\xD0\xB2") plain += " E ", i += 2;               // В в
        else if (two == "\xD0\x97" || two == "\xD0\xB7") plain += " W ", i += 2;               // З з
        else if (two == "\xD1\x88" || two == "\xD0\xA8" || two == "\xD0\xB4" || two == "\xD0\x94") plain += ' ', i += 2; // ш Ш д Д: с.ш., в.д.
        else if (c == '\'') plain += " m ", ++i;
        else if (c == '"') plain += " s ", ++i;
        else if (c == 'n' || c == 'N') plain += " N ", ++i;
        else if (c == 's' || c == 'S') plain += " S ", ++i;
        else if (c == 'e' || c == 'E') plain += " E ", ++i;
        else if (c == 'w' || c == 'W') plain += " W ", ++i;
        else if (c < 0x80) plain += static_cast<char>(c), ++i;
        else {
            error = tr("Not a place: type latitude and longitude, like 53.76, 87.13");
            return std::nullopt;
        }
    }
    // A point with no digit beside it ("с.ш.", "N. "): only a mark.
    for (std::size_t i = 0; i < plain.size(); ++i)
        if (plain[i] == '.') {
            const bool before = i > 0 && std::isdigit(static_cast<unsigned char>(plain[i - 1]));
            const bool after = i + 1 < plain.size() && std::isdigit(static_cast<unsigned char>(plain[i + 1]));
            if (!before && !after) plain[i] = ' ';
        }
    // A comma between digits is a decimal comma when no point is written
    // and something else parts the two numbers ("53,76 87,13").
    const bool points = plain.find('.') != std::string::npos;
    const bool other_parting = plain.find(';') != std::string::npos || plain.find(' ') != std::string::npos;
    for (std::size_t i = 1; i + 1 < plain.size(); ++i)
        if (plain[i] == ',' && !points && other_parting && std::isdigit(static_cast<unsigned char>(plain[i - 1])) &&
            std::isdigit(static_cast<unsigned char>(plain[i + 1])))
            plain[i] = '.';
    struct Coordinate {
        double parts[3]{0.0, 0.0, 0.0};
        int count = 0;       // numbers in it
        bool marked = false; // its numbers carry d m s
        bool negative = false;
        char letter = 0;
        bool closed = false; // a separator came after it
    };
    std::vector<Coordinate> found(1);
    char pending = 0; // a letter before a coordinate's numbers
    bool bad = false;
    std::size_t i = 0;
    while (i < plain.size() && !bad) {
        const char c = plain[i];
        if (c == ' ' || c == '\t') {
            ++i;
            continue;
        }
        auto& current = found.back();
        if (c == ',' || c == ';') {
            if (current.count > 0) {
                current.closed = true;
                found.emplace_back();
            }
            ++i;
            continue;
        }
        if (c == 'N' || c == 'S' || c == 'E' || c == 'W') {
            if (current.count > 0 && current.letter == 0 && !pending) current.letter = c;
            else pending = c;
            ++i;
            continue;
        }
        if (c == 'd' || c == 'm' || c == 's') {
            // A mark after a number: which part it was.
            if (current.count == 0) {
                bad = true;
                break;
            }
            const int part = c == 'd' ? 0 : c == 'm' ? 1 : 2;
            if (part < current.count - 1) {
                bad = true;
                break;
            }
            if (part != current.count - 1) {
                current.parts[part] = current.parts[current.count - 1];
                current.parts[current.count - 1] = 0.0;
                current.count = part + 1;
            }
            current.marked = true;
            ++i;
            continue;
        }
        if (c == '-' || c == '+' || c == '.' || std::isdigit(static_cast<unsigned char>(c))) {
            const char* begin = plain.data() + i;
            const char* end = plain.data() + plain.size();
            bool negative = false;
            if (*begin == '-' || *begin == '+') negative = *begin == '-', ++begin;
            double value = 0.0;
            const auto [ptr, ec] = std::from_chars(begin, end, value);
            if (ec != std::errc() || !std::isfinite(value)) {
                bad = true;
                break;
            }
            i = static_cast<std::size_t>(ptr - plain.data());
            // A new coordinate: the current has a number and no marks (a
            // decimal degree), or it ended with a letter, or it has three.
            Coordinate* target = &found.back();
            if (target->count > 0 && (!target->marked || target->letter != 0 || target->count == 3)) {
                found.emplace_back();
                target = &found.back();
            }
            if (target->count == 0) {
                target->negative = negative;
                if (pending) target->letter = pending, pending = 0;
            } else if (negative) {
                bad = true;
                break;
            }
            target->parts[target->count++] = value;
            continue;
        }
        bad = true;
    }
    if (pending && found.back().count > 0 && found.back().letter == 0) found.back().letter = pending, pending = 0;
    std::erase_if(found, [](const Coordinate& c) { return c.count == 0; });
    if (bad || pending) {
        error = tr("Not a place: type latitude and longitude, like 53.76, 87.13");
        return std::nullopt;
    }
    if (found.size() != 2) {
        error = tr("Two numbers are needed, latitude and longitude, like 53.76, 87.13");
        return std::nullopt;
    }
    double values[2];
    for (int k = 0; k < 2; ++k) {
        const auto& f = found[static_cast<std::size_t>(k)];
        if (f.parts[1] >= 60.0 || f.parts[2] >= 60.0 || f.parts[1] < 0.0 || f.parts[2] < 0.0 || (f.count > 1 && f.parts[0] != std::floor(f.parts[0]))) {
            error = tr("Not a place: minutes and seconds go from 0 to 59");
            return std::nullopt;
        }
        double v = f.parts[0] + f.parts[1] / 60.0 + f.parts[2] / 3600.0;
        if (f.negative) v = -v;
        if ((f.letter == 'S' || f.letter == 'W') && v > 0.0) v = -v;
        values[k] = v;
    }
    const bool first_longitude = found[0].letter == 'E' || found[0].letter == 'W' || found[1].letter == 'N' || found[1].letter == 'S';
    if ((found[0].letter == 'E' || found[0].letter == 'W') && (found[1].letter == 'E' || found[1].letter == 'W')) {
        error = tr("Not a place: both numbers say east or west");
        return std::nullopt;
    }
    if ((found[0].letter == 'N' || found[0].letter == 'S') && (found[1].letter == 'N' || found[1].letter == 'S')) {
        error = tr("Not a place: both numbers say north or south");
        return std::nullopt;
    }
    formats::GeoPoint point{first_longitude ? values[1] : values[0], first_longitude ? values[0] : values[1]};
    if (std::abs(point.latitude) > 90.0) {
        error = trf("Latitude %.4f is past 90 degrees", point.latitude);
        return std::nullopt;
    }
    if (std::abs(point.longitude) > 180.0) {
        error = trf("Longitude %.4f is past 180 degrees", point.longitude);
        return std::nullopt;
    }
    return point;
}

// The sources

namespace {

constexpr DemSource sources[] = {
    {DemSourceKind::terrain_tiles, "terrain_tiles", "Terrain Tiles (SRTM and others, 30 m)", "terrain-tiles",
     "Elevation: Terrain Tiles (Mapzen, a Linux Foundation project; AWS Open Data, registry.opendata.aws/terrain-tiles). "
     "ArcticDEM terrain data DEM(s) were created from DigitalGlobe, Inc., imagery and funded under National Science Foundation awards "
     "1043681, 1559691, and 1542736; Australia terrain data \xC2\xA9 Commonwealth of Australia (Geoscience Australia) 2017; Austria terrain "
     "data \xC2\xA9 offene Daten \xC3\x96sterreichs \xE2\x80\x93 Digitales Gel\xC3\xA4ndemodell (DGM) \xC3\x96sterreich; Canada terrain data "
     "contains information licensed under the Open Government Licence \xE2\x80\x93 Canada; Europe terrain data produced using Copernicus data "
     "and information funded by the European Union - EU-DEM layers; Global ETOPO1 terrain data U.S. National Oceanic and Atmospheric "
     "Administration; Mexico terrain data source: INEGI, Continental relief, 2016; New Zealand terrain data Copyright 2011 Crown copyright (c) "
     "Land Information New Zealand and the New Zealand Government (All rights reserved); Norway terrain data \xC2\xA9 Kartverket; United "
     "Kingdom terrain data \xC2\xA9 Environment Agency copyright and/or database right 2015. All rights reserved; United States 3DEP "
     "(formerly NED) and global GMTED2010 and SRTM terrain data courtesy of the U.S. Geological Survey.",
     "https://github.com/tilezen/joerd/blob/master/docs/attribution.md"},
    {DemSourceKind::copernicus, "copernicus", "Copernicus GLO-30 (30 m, with trees and buildings)", "copernicus-glo30",
     "Elevation: produced using Copernicus WorldDEM-30 \xC2\xA9 DLR e.V. 2010-2014 and \xC2\xA9 Airbus Defence and Space GmbH 2014-2018 "
     "provided under COPERNICUS by the European Union and ESA; all rights reserved. The organisations in charge of the Copernicus programme "
     "by law or by delegation do not incur any liability for any use of the Copernicus WorldDEM-30.",
     "https://documentation.dataspace.copernicus.eu/APIs/SentinelHub/Data/DEM/resources/license/License-COPDEM-30.pdf"},
    {DemSourceKind::files, "files", "My own files (.hgt, .tif)", "", "", ""},
};

} // namespace

std::span<const DemSource> dem_sources() noexcept {
    return sources;
}

const DemSource& dem_source(const DemSourceKind kind) noexcept {
    for (const auto& s : sources)
        if (s.kind == kind) return s;
    return sources[0];
}

std::optional<DemSourceKind> dem_source_of(const std::string_view key) noexcept {
    for (const auto& s : sources)
        if (key == s.key) return s.kind;
    return std::nullopt;
}

std::string dem_cell_url(const DemSourceKind source, const DemCell& cell) {
    const auto name = hgt_name(cell);
    if (source == DemSourceKind::terrain_tiles)
        return "https://s3.amazonaws.com/elevation-tiles-prod/skadi/" + name.substr(0, 3) + "/" + name + ".hgt.gz";
    if (source == DemSourceKind::copernicus) {
        char stem[96];
        std::snprintf(stem, sizeof stem, "Copernicus_DSM_COG_10_%c%02d_00_%c%03d_00_DEM", cell.south < 0 ? 'S' : 'N', std::abs(cell.south),
                      cell.west < 0 ? 'W' : 'E', std::abs(cell.west));
        return "https://copernicus-dem-30m.s3.amazonaws.com/" + std::string(stem) + "/" + stem + ".tif";
    }
    return {};
}

std::string dem_cell_file(const DemSourceKind source, const DemCell& cell) {
    const auto name = hgt_name(cell);
    if (source == DemSourceKind::terrain_tiles) return std::string(dem_source(source).folder) + "/" + name.substr(0, 3) + "/" + name + ".hgt.gz";
    if (source == DemSourceKind::copernicus) return std::string(dem_source(source).folder) + "/" + name.substr(0, 3) + "/" + name + ".tif";
    return {};
}

fs::path default_dem_cache() {
    auto base = core::per_user_directory();
    if (base.empty()) base = core::find_user_data_directory();
    return base / "dem";
}

std::uint64_t dem_cache_bytes(const fs::path& folder) {
    std::uint64_t total = 0;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(folder, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        if (it->is_regular_file(ec)) total += it->file_size(ec);
    return total;
}

bool clear_dem_cache(const fs::path& folder, std::string& error) {
    // Only what the cache keeps (the sources' folders), never anything else
    // a folder typed in might hold.
    std::error_code ec;
    for (const auto& s : sources) {
        if (!*s.folder) continue;
        fs::remove_all(folder / s.folder, ec);
        if (ec) {
            error = trf("the cache is not emptied: %s", ec.message().c_str());
            return false;
        }
    }
    return true;
}

// The area on the route

std::optional<TerrainKey> tile_at(const formats::RouteGeo& geo, const double latitude, const double longitude) {
    const auto place = geo.route_position(latitude, longitude);
    if (!place) return std::nullopt;
    return TerrainKey{place->tile_x, place->tile_z};
}

std::vector<TerrainKey> tiles_in_box(const formats::RouteGeo& geo, const GeoBox& box) {
    std::set<TerrainKey> found;
    const double middle = (box.north + box.south) * 0.5;
    const double lat_step = 128.0 / metres_a_degree;
    const double lon_step = 128.0 / (metres_a_degree * (std::max)(std::cos(middle * radians), 0.05));
    const int rows = (std::min)(2048, static_cast<int>(std::ceil((box.north - box.south) / lat_step)) + 1);
    const int columns = (std::min)(2048, static_cast<int>(std::ceil((box.east - box.west) / lon_step)) + 1);
    for (int j = 0; j < rows; ++j)
        for (int i = 0; i < columns; ++i) {
            const double lat = rows == 1 ? box.south : box.south + (box.north - box.south) * j / (rows - 1.0);
            const double lon = columns == 1 ? box.west : box.west + (box.east - box.west) * i / (columns - 1.0);
            if (const auto key = tile_at(geo, lat, lon)) found.insert(*key);
        }
    return {found.begin(), found.end()};
}

std::optional<GeoBox> box_of_tiles(const formats::RouteGeo& geo, const std::span<const TerrainKey> tiles, const double margin) {
    std::optional<GeoBox> box;
    constexpr int steps = 16;
    constexpr double half = formats::route_tile_size * 0.5;
    for (const auto& [tx, tz] : tiles)
        for (int side = 0; side < 4; ++side)
            for (int i = 0; i <= steps; ++i) {
                const double t = -half + formats::route_tile_size * i / steps;
                double x = 0.0, z = 0.0;
                switch (side) {
                case 0: x = t, z = half; break;
                case 1: x = t, z = -half; break;
                case 2: x = -half, z = t; break;
                default: x = half, z = t; break;
                }
                const auto g = geo.geo_point(tx, tz, x, z);
                if (!g) return std::nullopt;
                if (!box) box = GeoBox{g->latitude, g->latitude, g->longitude, g->longitude};
                box->north = (std::max)(box->north, g->latitude);
                box->south = (std::min)(box->south, g->latitude);
                box->west = (std::min)(box->west, g->longitude);
                box->east = (std::max)(box->east, g->longitude);
            }
    if (box) {
        box->north = (std::min)(box->north + margin, 90.0);
        box->south = (std::max)(box->south - margin, -90.0);
        box->west = (std::max)(box->west - margin, -180.0);
        box->east = (std::min)(box->east + margin, 180.0);
    }
    return box;
}

// The work

namespace {

// Every file of one's own the request names (folders: their .hgt, .hgt.gz,
// .tif, .tiff, two levels down).
[[nodiscard]] std::vector<fs::path> own_files(const std::vector<fs::path>& named) {
    std::vector<fs::path> out;
    const auto wanted = [](const fs::path& p) {
        const auto name = lower(core::path_text(p.filename()));
        return name.ends_with(".hgt") || name.ends_with(".hgt.gz") || name.ends_with(".tif") || name.ends_with(".tiff");
    };
    std::error_code ec;
    for (const auto& path : named) {
        if (fs::is_directory(path, ec)) {
            for (auto it = fs::recursive_directory_iterator(path, fs::directory_options::skip_permission_denied, ec);
                 !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (it.depth() > 2) {
                    it.disable_recursion_pending();
                    continue;
                }
                if (it->is_regular_file(ec) && wanted(it->path())) out.push_back(it->path());
                if (out.size() > 4000) break;
            }
        } else if (fs::is_regular_file(path, ec)) {
            out.push_back(path);
        }
    }
    return out;
}

// A downloaded file looks like what it should be.
[[nodiscard]] bool looks_right(const DemSourceKind source, const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    char head[4]{};
    in.read(head, 4);
    if (in.gcount() < 4) return false;
    const std::string_view h(head, 4);
    if (source == DemSourceKind::terrain_tiles) return is_gzip(h);
    return h.starts_with("II") || h.starts_with("MM");
}

} // namespace

DemResult load_dem(const DemRequest& request, const DemFetch& fetch_given, const std::atomic<bool>& cancel,
                   const std::function<void(const DemProgress&)>& progress) {
    DemResult result;
    DemProgress state;
    const auto tell = [&] {
        if (progress) progress(state);
    };
    const auto cancelled = [&] {
        if (!cancel.load()) return false;
        result.error = tr("Cancelled.");
        return true;
    };
    // The area: the tiles, or those the box touches.
    std::vector<TerrainKey> tiles = request.tiles;
    std::sort(tiles.begin(), tiles.end());
    tiles.erase(std::unique(tiles.begin(), tiles.end()), tiles.end());
    if (tiles.empty() && request.box) tiles = tiles_in_box(request.geo, *request.box);
    if (tiles.empty()) {
        result.error = tr("Nothing is chosen: click a tile or drag a box.");
        return result;
    }
    if (tiles.size() > dem_most_tiles) {
        result.error = trf("%zu tiles is too many at once: at most %zu.", tiles.size(), dem_most_tiles);
        return result;
    }
    const auto need = box_of_tiles(request.geo, tiles, 0.002);
    if (!need) {
        result.error = tr("The place is off the project's map.");
        return result;
    }
    // Tiles either side of 180 degrees: the box round them goes the long way.
    if (need->east - need->west > 180.0) {
        result.error = tr("Relief is not loaded across the 180th meridian: choose tiles on one side of it.");
        return result;
    }
    std::vector<DemGrid> grids;
    std::set<DemCell> none; // cells with no data (the sea): 0 m
    const auto cells = dem_cells(*need);
    const auto& source = dem_source(request.source);
    if (request.source == DemSourceKind::files) {
        const auto files = own_files(request.files);
        std::string folders;
        for (const auto& f : request.files) folders += (folders.empty() ? "" : "; ") + core::path_text(f);
        if (folders.empty()) {
            result.error = tr("No files are given: name a folder with .hgt or .tif files.");
            return result;
        }
        state.cells = files.size();
        state.reading = true;
        tell();
        for (const auto& file : files) {
            if (cancelled()) return result;
            std::string error;
            const auto bounds = dem_file_bounds(file, error);
            ++state.cells_done;
            tell();
            if (!bounds || !boxes_meet(*bounds, *need)) continue;
            auto grid = read_dem_file(file, error, *need);
            if (!grid) {
                result.error = error;
                return result;
            }
            grids.push_back(std::move(*grid));
        }
        // Each cell's part of the area covered by some file (its corners,
        // middle and edges' middles looked at); else the file it needs named.
        for (const auto& cell : cells) {
            const GeoBox part{(std::min)(need->north, cell.south + 1.0), (std::max)(need->south, static_cast<double>(cell.south)),
                              (std::max)(need->west, static_cast<double>(cell.west)), (std::min)(need->east, cell.west + 1.0)};
            bool covered = true;
            for (int j = 0; j <= 2 && covered; ++j)
                for (int i = 0; i <= 2 && covered; ++i) {
                    const double lat = part.south + (part.north - part.south) * (0.02 + 0.48 * j), lon = part.west + (part.east - part.west) * (0.02 + 0.48 * i);
                    covered = std::any_of(grids.begin(), grids.end(), [&](const DemGrid& g) { return box_holds(g.bounds(), lat, lon); });
                }
            if (!covered) {
                result.error = trf("No file for this place: %s.hgt (or a GeoTIFF over it) is needed in %s", hgt_name(cell).c_str(), folders.c_str());
                return result;
            }
        }
    } else {
        const auto cache = request.cache.empty() ? default_dem_cache() : request.cache;
        const DemFetch fetch = fetch_given ? fetch_given : DemFetch([](const platform::HttpRequest& r, const std::function<bool(const char*, std::size_t)>& sink) {
            return platform::http_get(r, sink);
        });
        state.cells = cells.size();
        tell();
        std::vector<std::pair<DemCell, fs::path>> have;
        for (const auto& cell : cells) {
            if (cancelled()) return result;
            const auto file = cache / core::utf8_path(dem_cell_file(request.source, cell));
            auto marker = file;
            marker += ".none";
            std::error_code ec;
            if (fs::exists(file, ec)) {
                ++result.cached;
                have.emplace_back(cell, file);
            } else if (fs::exists(marker, ec)) {
                none.insert(cell);
            } else {
                // Downloaded beside it, then put in place (a broken download
                // never stays in the cache).
                fs::create_directories(file.parent_path(), ec);
                auto part = file;
                part += ".part";
                const auto name = core::path_text(file.filename());
                state.current = name;
                state.received = 0;
                tell();
                bool write_failed = false;
                platform::HttpResponse response;
                {
                    std::ofstream out(part, std::ios::binary | std::ios::trunc);
                    if (!out) {
                        result.error = trf("The cache folder cannot be written: %s", core::path_text(file.parent_path()).c_str());
                        return result;
                    }
                    platform::HttpRequest http{.url = dem_cell_url(request.source, cell), .user_agent = overlay_user_agent(), .most = std::size_t{512} << 20};
                    response = fetch(http, [&](const char* data, const std::size_t size) {
                        if (cancel.load()) return false;
                        out.write(data, static_cast<std::streamsize>(size));
                        if (!out) {
                            write_failed = true;
                            return false;
                        }
                        state.received += size;
                        tell();
                        return true;
                    });
                }
                if (cancel.load()) {
                    fs::remove(part, ec);
                    result.error = tr("Cancelled.");
                    return result;
                }
                if (write_failed) {
                    fs::remove(part, ec);
                    result.error = trf("The cache folder cannot be written (is the disk full?): %s", core::path_text(file.parent_path()).c_str());
                    return result;
                }
                if (response.status == 404 || response.status == 403) {
                    // No file there: the sea (the sources have none over it).
                    fs::remove(part, ec);
                    std::ofstream(marker, std::ios::binary) << "no data here\n";
                    none.insert(cell);
                } else if (!response.error.empty() && response.status == 0) {
                    fs::remove(part, ec);
                    result.error = trf("%s did not download: %s. Check the connection and try again.", name.c_str(), response.error.c_str());
                    return result;
                } else if (response.status != 200 || !response.error.empty() || !looks_right(request.source, part)) {
                    fs::remove(part, ec);
                    result.error = trf("%s did not download (the server answered %d). Try again later.", name.c_str(), response.status);
                    return result;
                } else {
                    fs::rename(part, file, ec);
                    if (ec) {
                        fs::remove(part, ec);
                        result.error = trf("The cache folder cannot be written: %s", core::path_text(file.parent_path()).c_str());
                        return result;
                    }
                    ++result.downloaded;
                    have.emplace_back(cell, file);
                }
                state.current.clear();
            }
            ++state.cells_done;
            tell();
        }
        state.reading = true;
        tell();
        for (const auto& [cell, file] : have) {
            if (cancelled()) return result;
            std::string error;
            auto grid = read_dem_file(file, error, *need);
            if (!grid) {
                // A damaged copy: gone from the cache, downloaded again next time.
                std::error_code ec;
                fs::remove(file, ec);
                result.error = trf("%s is damaged and is removed from the cache: try again. (%s)", core::path_text(file.filename()).c_str(), error.c_str());
                return result;
            }
            grids.push_back(std::move(*grid));
        }
    }
    if (grids.empty() && none.empty()) {
        result.error = tr("No elevation data covers the place.");
        return result;
    }
    for (const auto& cell : none) result.none.push_back(hgt_name(cell));

    // The heightmap: posts as fine as the finest data (a degree's share each
    // way), at most dem_most_side a side; on the first grid's posts when it
    // is as fine (its heights taken as they are).
    double lat_step = 1.0 / 3600.0, lon_step = 1.0 / 3600.0;
    if (!grids.empty()) {
        lat_step = lon_step = 1.0;
        for (const auto& g : grids) {
            const auto [sy, sx] = g.step_degrees();
            lat_step = (std::min)(lat_step, sy);
            lon_step = (std::min)(lon_step, sx);
        }
    }
    lat_step = (std::max)(lat_step, (need->north - need->south) / (dem_most_side - 1.0));
    lon_step = (std::max)(lon_step, (need->east - need->west) / (dem_most_side - 1.0));
    double north = need->north, west = need->west;
    if (!grids.empty() && grids.front().crs == DemCrs::geographic) {
        const auto& g = grids.front();
        if (std::abs(g.dy - lat_step) < 1e-12) north = g.y0 - std::floor((g.y0 - north) / g.dy) * g.dy;
        if (std::abs(g.dx - lon_step) < 1e-12) west = g.x0 + std::floor((west - g.x0) / g.dx) * g.dx;
    }
    const auto rows = static_cast<std::uint32_t>(std::ceil((north - need->south) / lat_step - 1e-9)) + 1;
    const auto columns = static_cast<std::uint32_t>(std::ceil((need->east - west) / lon_step - 1e-9)) + 1;
    auto& image = result.image;
    image.width = (std::max)(columns, 2u);
    image.height = (std::max)(rows, 2u);
    image.values.assign(static_cast<std::size_t>(image.width) * image.height, void_value);
    for (std::uint32_t r = 0; r < image.height; ++r) {
        if (r % 64 == 0 && cancelled()) return result;
        const double lat = north - r * lat_step;
        for (std::uint32_t c = 0; c < image.width; ++c) {
            const double lon = west + c * lon_step;
            std::optional<double> v;
            for (const auto& g : grids)
                if ((v = g.sample(lat, lon))) break;
            if (!v && none.contains(DemCell{static_cast<int>(std::floor(lat)), static_cast<int>(std::floor(lon))})) v = 0.0;
            if (v) image.values[static_cast<std::size_t>(r) * image.width + c] = static_cast<float>(*v);
        }
    }
    const auto voids = static_cast<std::size_t>(std::count_if(image.values.begin(), image.values.end(), [](const float v) { return std::isnan(v); }));
    if (voids == image.values.size()) {
        result.error = tr("No elevation data covers the place.");
        return result;
    }
    if (request.fill_voids) result.voids = fill_voids(image.values, image.width, image.height);
    else {
        result.voids = voids;
        for (auto& v : image.values)
            if (std::isnan(v)) v = 0.0f;
    }
    smooth_heights(image.values, image.width, image.height, std::clamp(request.smoothing, 0, 8));
    const auto [low, high] = std::minmax_element(image.values.begin(), image.values.end());
    result.lowest = request.multiplier * *low + request.offset;
    result.highest = request.multiplier * *high + request.offset;
    if (result.lowest > result.highest) std::swap(result.lowest, result.highest);

    auto& s = result.settings;
    s.geographic = true;
    s.geo = request.geo;
    s.north = north;
    s.south = north - (image.height - 1.0) * lat_step;
    s.west = west;
    s.east = west + (image.width - 1.0) * lon_step;
    s.multiplier = request.multiplier;
    s.offset = request.offset;
    s.blend = HeightmapBlend::replace;
    s.feather = (std::max)(request.feather, 0.0);
    s.tiles = tiles;
    if (request.box) {
        s.clip = true;
        s.clip_north = request.box->north;
        s.clip_south = request.box->south;
        s.clip_west = request.box->west;
        s.clip_east = request.box->east;
    }
    if (*source.credit) result.credits.emplace_back(source.credit);
    else if (request.source == DemSourceKind::files) {
        std::string names;
        for (const auto& g : grids) names += (names.empty() ? "" : ", ") + g.name;
        result.credits.push_back("Elevation: own files (" + names + ")");
    }
    return result;
}

// The loader's thread

DemLoader::DemLoader(DemFetch fetch) : fetch_(std::move(fetch)) {}

DemLoader::~DemLoader() {
    cancel();
    join();
}

void DemLoader::join() {
    if (worker_.joinable()) worker_.join();
}

void DemLoader::start(DemRequest request) {
    cancel();
    join();
    cancel_ = false;
    {
        const std::lock_guard lock(mutex_);
        progress_ = {};
        result_.reset();
    }
    busy_ = true;
    worker_ = std::thread([this, request = std::move(request)] {
        auto result = load_dem(request, fetch_, cancel_, [this](const DemProgress& p) {
            const std::lock_guard lock(mutex_);
            progress_ = p;
        });
        {
            const std::lock_guard lock(mutex_);
            result_ = std::move(result);
        }
        busy_ = false;
    });
}

void DemLoader::cancel() {
    cancel_ = true;
}

bool DemLoader::busy() const {
    return busy_.load();
}

DemProgress DemLoader::progress() const {
    const std::lock_guard lock(mutex_);
    return progress_;
}

std::optional<DemResult> DemLoader::take() {
    if (busy_.load()) return std::nullopt;
    join();
    const std::lock_guard lock(mutex_);
    return std::exchange(result_, std::nullopt);
}

void DemLoader::wait() {
    join();
}

} // namespace openrts::editor
