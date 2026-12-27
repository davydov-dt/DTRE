// Relief from geodata (docs/editor.md, stage 7; editor/dem.hpp), offline:
// HGT files made by the test (1201 posts a side, gzipped as the Terrain
// Tiles' are) read and sampled at a latitude and longitude; GeoTIFFs in UTM
// and in degrees (none, Deflate, LZW; the horizontal and the floating point
// predictors; strips, tiles; little and big endian; a pixel as an area or a
// point) giving the HGT's heights at the same places; voids filled; UTM
// against known values; coordinates as typed or pasted, and refused; the
// sources' addresses; the cache (a second load with no network at all), a
// cell with no data (the sea), the User-Agent, a cancel; one's own files
// (a missing one named); the heights on an MSTS tile's grid where the data
// says, only the tiles chosen, fading into ground left beside them, only
// inside a box; and the Ground tool in a project with no ground: the place
// clicked is its start tile 0, 0, tied there in the same step of the undo as
// the relief, its shape on the ground's own metres (the heights at known
// metres against the ellipsoid's), a second piece beside it from the same
// point, the place kept, built, read back by the game; a project already on
// MSTS's map (its ground, its start) as before: the route's start moved to
// the relief, tied by hand and undone; the credits written; MCP.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

#include <zlib.h>

#include <imgui.h>

#include <openrts/assets/route_content.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/dem.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/editor/overlays.hpp>
#include <openrts/editor/terrain_edit.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/formats/msts_geo.hpp>
#include <openrts/formats/route_geo.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/ui/text.hpp>

#include "terrain_tools.hpp"

using namespace openrts;
using namespace openrts::editor;
namespace fs = std::filesystem;

namespace {

int failures = 0;

void check(const bool condition, const std::string& message) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL: " << message << "\n";
}

bool near(const double a, const double b, const double tolerance) {
    return std::abs(a - b) <= tolerance;
}

void write(const fs::path& file, const std::string& bytes) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << bytes;
}

// The test's land: a slope, 100 m a degree north, 50 m a degree east.
double land(const double latitude, const double longitude) {
    return 200.0 + 100.0 * (latitude - 53.0) + 50.0 * (longitude - 87.0);
}

// Steep land for the places of things: 5.4 cm a metre north, 6.7 east at 53.2 N.
double steep(const double latitude, const double longitude) {
    return 1000.0 + 6000.0 * (latitude - 53.2) + 4500.0 * (longitude - 87.13);
}

// Where RTS's routes lie (no point of their own).
const formats::RouteGeo on_msts;

// An HGT of a cell (n posts a side) of the land, rounded as SRTM's are.
std::string hgt_of(const DemCell& cell, const int n = 1201, double (*const ground)(double, double) = land) {
    std::string bytes(static_cast<std::size_t>(n) * n * 2, '\0');
    for (int r = 0; r < n; ++r)
        for (int c = 0; c < n; ++c) {
            const double latitude = cell.south + 1.0 - static_cast<double>(r) / (n - 1);
            const double longitude = cell.west + static_cast<double>(c) / (n - 1);
            const auto v = static_cast<std::int16_t>(std::lround(ground(latitude, longitude)));
            const auto i = (static_cast<std::size_t>(r) * n + c) * 2;
            bytes[i] = static_cast<char>((static_cast<std::uint16_t>(v) >> 8) & 0xFF);
            bytes[i + 1] = static_cast<char>(static_cast<std::uint16_t>(v) & 0xFF);
        }
    return bytes;
}

std::string deflate_of(const std::string& bytes, const int window_bits) {
    z_stream s{};
    deflateInit2(&s, Z_BEST_SPEED, Z_DEFLATED, window_bits, 8, Z_DEFAULT_STRATEGY);
    std::string out(deflateBound(&s, static_cast<uLong>(bytes.size())) + 32, '\0');
    s.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(bytes.data()));
    s.avail_in = static_cast<uInt>(bytes.size());
    s.next_out = reinterpret_cast<Bytef*>(out.data());
    s.avail_out = static_cast<uInt>(out.size());
    deflate(&s, Z_FINISH);
    out.resize(s.total_out);
    deflateEnd(&s);
    return out;
}
std::string gzip_of(const std::string& bytes) {
    return deflate_of(bytes, 31);
}

// TIFF's LZW as its writers make it: codes MSB first, Clear first, the
// width one more as the table reaches 512, 1024, 2048; Clear at 4094.
std::string lzw_of(const std::string& bytes) {
    std::string out;
    std::uint32_t buffer = 0;
    int held = 0, width = 9;
    const auto put = [&](const std::uint32_t code) {
        buffer = (buffer << width) | code;
        held += width;
        while (held >= 8) {
            out += static_cast<char>((buffer >> (held - 8)) & 0xFF);
            held -= 8;
        }
    };
    std::map<std::pair<int, int>, int> table;
    int next = 258;
    put(256);
    int w = -1;
    for (const char ch : bytes) {
        const int c = static_cast<unsigned char>(ch);
        if (w < 0) {
            w = c;
            continue;
        }
        if (const auto it = table.find({w, c}); it != table.end()) {
            w = it->second;
            continue;
        }
        put(static_cast<std::uint32_t>(w));
        table[{w, c}] = next++;
        if (next >= 4094) {
            put(256);
            table.clear();
            next = 258;
            width = 9;
        } else if (next >= (1 << width) && width < 12) {
            ++width;
        }
        w = c;
    }
    if (w >= 0) put(static_cast<std::uint32_t>(w));
    put(257);
    if (held > 0) out += static_cast<char>((buffer << (8 - held)) & 0xFF);
    return out;
}

// A GeoTIFF of one band, written by the test.
struct Tiff {
    std::uint32_t width = 0, height = 0;
    std::vector<double> values; // rows from the north
    bool floats = true;         // float32, else int16
    int compression = 1;        // 1, 5 (LZW), 8 (Deflate)
    int predictor = 1;
    bool big = false;
    std::uint32_t tile = 0;     // 0: strips
    std::uint32_t rows_per_strip = 0;
    // Where: UTM zone (0: degrees), its first post's corner, pixel size.
    int utm_zone = 0;
    double x0 = 0.0, y0 = 0.0, dx = 1.0, dy = 1.0;
    bool point = false; // PixelIsPoint
    std::optional<double> nodata;
};

std::string tiff_of(const Tiff& t) {
    const int size = t.floats ? 4 : 2;
    const auto number = [&](std::string& out, const std::uint64_t v, const int bytes) {
        for (int i = 0; i < bytes; ++i) out += static_cast<char>((v >> (8 * (t.big ? bytes - 1 - i : i))) & 0xFF);
    };
    // The chunks.
    const std::uint32_t cw = t.tile ? t.tile : t.width;
    const std::uint32_t ch = t.tile ? t.tile : (t.rows_per_strip ? t.rows_per_strip : t.height);
    const std::uint32_t across = (t.width + cw - 1) / cw, down = (t.height + ch - 1) / ch;
    std::vector<std::string> chunks;
    for (std::uint32_t ty = 0; ty < down; ++ty)
        for (std::uint32_t tx = 0; tx < across; ++tx) {
            const std::uint32_t rows = t.tile ? ch : (std::min)(ch, t.height - ty * ch);
            std::string raw;
            for (std::uint32_t y = 0; y < rows; ++y) {
                std::vector<std::uint64_t> samples(cw, 0);
                for (std::uint32_t x = 0; x < cw; ++x) {
                    const std::uint32_t r = ty * ch + y, c = tx * cw + x;
                    const double v = r < t.height && c < t.width ? t.values[static_cast<std::size_t>(r) * t.width + c] : 0.0;
                    if (t.floats) {
                        const auto f = static_cast<float>(v);
                        std::uint32_t bits;
                        std::memcpy(&bits, &f, 4);
                        samples[x] = bits;
                    } else {
                        samples[x] = static_cast<std::uint16_t>(static_cast<std::int16_t>(std::lround(v)));
                    }
                }
                std::string row;
                if (t.predictor == 2) {
                    const std::uint64_t mask = (std::uint64_t{1} << (8 * size)) - 1;
                    for (std::uint32_t x = cw; x-- > 1;) samples[x] = (samples[x] - samples[x - 1]) & mask;
                    for (const auto s : samples) number(row, s, size);
                } else if (t.predictor == 3) {
                    std::string planes(static_cast<std::size_t>(cw) * size, '\0');
                    for (std::uint32_t x = 0; x < cw; ++x)
                        for (int b = 0; b < size; ++b) planes[static_cast<std::size_t>(b) * cw + x] = static_cast<char>((samples[x] >> (8 * (size - 1 - b))) & 0xFF);
                    for (std::size_t i = planes.size(); i-- > 1;) planes[i] = static_cast<char>(static_cast<unsigned char>(planes[i]) - static_cast<unsigned char>(planes[i - 1]));
                    row = planes;
                } else {
                    for (const auto s : samples) number(row, s, size);
                }
                raw += row;
            }
            chunks.push_back(t.compression == 8 ? deflate_of(raw, 15) : t.compression == 5 ? lzw_of(raw) : raw);
        }
    // The tags (type, values).
    struct Tag {
        std::uint16_t tag, type;
        std::vector<double> values;
        std::string text;
    };
    std::vector<Tag> tags;
    tags.push_back({256, 4, {static_cast<double>(t.width)}, {}});
    tags.push_back({257, 4, {static_cast<double>(t.height)}, {}});
    tags.push_back({258, 3, {static_cast<double>(size * 8)}, {}});
    tags.push_back({259, 3, {static_cast<double>(t.compression)}, {}});
    tags.push_back({262, 3, {1.0}, {}});
    std::vector<double> counts;
    for (const auto& c : chunks) counts.push_back(static_cast<double>(c.size()));
    std::vector<double> offsets(chunks.size(), 0.0);
    if (!t.tile) {
        tags.push_back({273, 4, offsets, {}});
        tags.push_back({277, 3, {1.0}, {}});
        tags.push_back({278, 4, {static_cast<double>(ch)}, {}});
        tags.push_back({279, 4, counts, {}});
    } else {
        tags.push_back({277, 3, {1.0}, {}});
    }
    tags.push_back({284, 3, {1.0}, {}});
    if (t.predictor != 1) tags.push_back({317, 3, {static_cast<double>(t.predictor)}, {}});
    if (t.tile) {
        tags.push_back({322, 3, {static_cast<double>(t.tile)}, {}});
        tags.push_back({323, 3, {static_cast<double>(t.tile)}, {}});
        tags.push_back({324, 4, offsets, {}});
        tags.push_back({325, 4, counts, {}});
    }
    tags.push_back({339, 3, {t.floats ? 3.0 : 2.0}, {}});
    tags.push_back({33550, 12, {t.dx, t.dy, 0.0}, {}});
    tags.push_back({33922, 12, {0.0, 0.0, 0.0, t.x0, t.y0, 0.0}, {}});
    std::vector<double> keys = {1, 1, 0, 0};
    const auto key = [&](const int id, const int value) {
        keys.insert(keys.end(), {static_cast<double>(id), 0.0, 1.0, static_cast<double>(value)});
        keys[3] += 1;
    };
    key(1024, t.utm_zone ? 1 : 2);
    key(1025, t.point ? 2 : 1);
    if (t.utm_zone) key(3072, 32600 + t.utm_zone);
    else key(2048, 4326);
    tags.push_back({34735, 3, keys, {}});
    if (t.nodata) tags.push_back({42113, 2, {}, std::to_string(static_cast<int>(*t.nodata))});
    // The layout: the header, the IFD, the values that do not fit, the chunks.
    const auto type_size = [](const std::uint16_t type) { return type == 3 ? 2 : type == 4 ? 4 : type == 12 ? 8 : 1; };
    std::size_t at = 8 + 2 + tags.size() * 12 + 4;
    std::vector<std::size_t> value_at(tags.size(), 0);
    for (std::size_t i = 0; i < tags.size(); ++i) {
        const auto bytes = tags[i].type == 2 ? tags[i].text.size() + 1 : tags[i].values.size() * type_size(tags[i].type);
        if (bytes > 4) {
            value_at[i] = at;
            at += bytes + (bytes & 1);
        }
    }
    for (std::size_t i = 0; i < chunks.size(); ++i) {
        offsets[i] = static_cast<double>(at);
        at += chunks[i].size();
    }
    for (auto& tag : tags)
        if (tag.tag == 273 || tag.tag == 324) tag.values = offsets;
    std::string out = t.big ? "MM" : "II";
    number(out, 42, 2);
    number(out, 8, 4);
    number(out, tags.size(), 2);
    std::string extra;
    const auto encode = [&](const Tag& tag) {
        std::string bytes;
        if (tag.type == 2) {
            bytes = tag.text;
            bytes += '\0';
            return bytes;
        }
        for (const double v : tag.values) {
            if (tag.type == 12) {
                std::uint64_t bits;
                std::memcpy(&bits, &v, 8);
                number(bytes, bits, 8);
            } else {
                number(bytes, static_cast<std::uint64_t>(static_cast<std::int64_t>(v)), type_size(tag.type));
            }
        }
        return bytes;
    };
    for (std::size_t i = 0; i < tags.size(); ++i) {
        const auto& tag = tags[i];
        number(out, tag.tag, 2);
        number(out, tag.type, 2);
        number(out, tag.type == 2 ? tag.text.size() + 1 : tag.values.size(), 4);
        auto bytes = encode(tag);
        if (bytes.size() <= 4) {
            bytes.resize(4, '\0');
            out += bytes;
        } else {
            number(out, value_at[i], 4);
            if (bytes.size() & 1) bytes += '\0';
            extra += bytes;
        }
    }
    number(out, 0, 4);
    out += extra;
    for (const auto& c : chunks) out += c;
    return out;
}

// A fetch serving the land's cells gzipped (cells north of 54 none: the
// sea), counting its calls and keeping the User-Agent asked with.
struct FakeServer {
    std::atomic<int> calls{0};
    double (*ground)(double, double) = land;
    std::string user_agent;
    std::vector<std::string> urls;
    DemFetch fetch() {
        return [this](const platform::HttpRequest& request, const std::function<bool(const char*, std::size_t)>& sink) {
            ++calls;
            user_agent = request.user_agent;
            urls.push_back(request.url);
            platform::HttpResponse response;
            const auto slash = request.url.rfind('/');
            const auto cell = hgt_cell(request.url.substr(slash + 1));
            if (!cell || cell->south >= 54) {
                response.status = 404;
                (void)sink("<Error>NoSuchKey</Error>", 24);
                return response;
            }
            const auto body = gzip_of(hgt_of(*cell, 1201, ground));
            response.status = 200;
            for (std::size_t i = 0; i < body.size(); i += 65536)
                if (!sink(body.data() + i, (std::min)(body.size() - i, std::size_t{65536}))) {
                    response.error = "stopped by the receiver";
                    return response;
                }
            return response;
        };
    }
};

void hgt() {
    const DemCell cell{53, 87};
    check(hgt_name(cell) == "N53E087" && hgt_name({-34, -71}) == "S34W071" && hgt_name({0, -1}) == "N00W001", "HGT names");
    check(hgt_cell("N53E087.hgt") == cell && hgt_cell("s34w071.HGT.gz") == DemCell{-34, -71} && !hgt_cell("X53E087.hgt") && !hgt_cell("N9"),
          "HGT names read");
    const auto cells = dem_cells({.north = 54.2, .south = 53.5, .west = 86.9, .east = 87.1});
    check(cells.size() == 4, "a box's cells: " + std::to_string(cells.size()));
    const auto bytes = hgt_of(cell);
    std::string error;
    const auto grid = read_hgt(bytes, cell, error);
    check(grid && grid->width == 1201 && grid->height == 1201, "HGT read: " + error);
    if (!grid) return;
    for (const auto& [lat, lon] : {std::pair{53.76, 87.13}, std::pair{53.0, 87.0}, std::pair{54.0, 88.0}, std::pair{53.5004, 87.9999}}) {
        const auto v = grid->sample(lat, lon);
        check(v && near(*v, land(lat, lon), 0.51), "HGT sampled at " + std::to_string(lat) + ", " + std::to_string(lon));
    }
    check(!grid->sample(52.9, 87.5) && !grid->sample(53.5, 88.1), "outside the cell: nothing");
    // A part of it only (the window): the same heights.
    const auto part = read_hgt(bytes, cell, error, GeoBox{.north = 53.8, .south = 53.7, .west = 87.1, .east = 87.2});
    check(part && part->width < 200 && part->height < 200 && near(*part->sample(53.76, 87.13), *grid->sample(53.76, 87.13), 1e-9), "a window of it");
    // 3601 a side (one second).
    const auto fine = read_hgt(hgt_of(cell, 3601), cell, error);
    check(fine && fine->width == 3601 && near(*fine->sample(53.76, 87.13), land(53.76, 87.13), 0.51), "1\" HGT: " + error);
    check(!read_hgt(std::string(1000, '\0'), cell, error) && error.find("N53E087") != std::string::npos, "a wrong size refused: " + error);
    // gzipped, as a file named by its place.
    const auto folder = fs::temp_directory_path() / "openrts-editor-dem-hgt";
    std::error_code ec;
    fs::remove_all(folder, ec);
    write(folder / "N53E087.hgt.gz", gzip_of(bytes));
    const auto read = read_dem_file(folder / "N53E087.hgt.gz", error);
    check(read && near(*read->sample(53.76, 87.13), *grid->sample(53.76, 87.13), 1e-9), "gzipped HGT read: " + error);
    const auto bounds = dem_file_bounds(folder / "N53E087.hgt.gz", error);
    check(bounds && bounds->north == 54.0 && bounds->south == 53.0 && bounds->west == 87.0 && bounds->east == 88.0, "its bounds by its name");
    fs::remove_all(folder, ec);
}

void voids() {
    const DemCell cell{53, 87};
    auto bytes = hgt_of(cell);
    // A hole of 5 x 5 posts round row 300, column 400.
    for (int r = 298; r <= 302; ++r)
        for (int c = 398; c <= 402; ++c) {
            const auto i = (static_cast<std::size_t>(r) * 1201 + c) * 2;
            bytes[i] = static_cast<char>(0x80);
            bytes[i + 1] = 0;
        }
    std::string error;
    auto grid = read_hgt(bytes, cell, error);
    check(grid && std::isnan(grid->at(400, 300)), "a void read as none");
    if (!grid) return;
    const double lat = 54.0 - 300.0 / 1200.0, lon = 87.0 + 400.0 / 1200.0;
    const auto filled = fill_voids(grid->values, grid->width, grid->height);
    check(filled == 25, "25 posts filled: " + std::to_string(filled));
    check(!std::isnan(grid->at(400, 300)) && near(grid->at(400, 300), land(lat, lon), 3.0),
          "filled from round it: " + std::to_string(grid->at(400, 300)) + " for " + std::to_string(land(lat, lon)));
    check(near(grid->at(10, 10), land(54.0 - 10.0 / 1200.0, 87.0 + 10.0 / 1200.0), 0.51), "the rest as it was");
    // Smoothing keeps a slope.
    std::vector<float> slope(25);
    for (int i = 0; i < 25; ++i) slope[static_cast<std::size_t>(i)] = static_cast<float>(i % 5 * 2 + i / 5);
    const auto before = slope;
    smooth_heights(slope, 5, 5, 2);
    check(slope == before, "a slope stays smoothed");
}

void utm() {
    const auto a = utm_from_geo(0.0, 3.0, 31, false);
    check(near(a.easting, 500000.0, 1e-6) && near(a.northing, 0.0, 1e-6), "UTM: the zone's middle on the equator");
    const auto b = utm_from_geo(45.0, 3.0, 31, false);
    check(near(b.easting, 500000.0, 1e-6) && near(b.northing, 4982950.40, 0.02), "UTM: 45 N on the middle: " + std::to_string(b.northing));
    const auto c = utm_from_geo(-33.9, 151.2, 56, true);
    const auto back_c = geo_from_utm(c.easting, c.northing, 56, true);
    check(near(back_c.latitude, -33.9, 1e-8) && near(back_c.longitude, 151.2, 1e-8), "UTM south and back");
    check(utm_zone_of(87.13) == 45 && utm_zone_of(-179.9) == 1 && utm_zone_of(180.0) == 60, "UTM zones");
    const auto d = utm_from_geo(53.76, 87.13, 45, false);
    const auto back = geo_from_utm(d.easting, d.northing, 45, false);
    check(near(back.latitude, 53.76, 1e-8) && near(back.longitude, 87.13, 1e-8), "UTM there and back");
    // Known points (Krueger's series, worked out apart from the code).
    check(near(d.easting, 508570.378, 0.05) && near(d.northing, 5956827.525, 0.05),
          "UTM near Novokuznetsk: " + std::to_string(d.easting) + " " + std::to_string(d.northing));
    check(near(c.easting, 333568.941, 0.05) && near(c.northing, 6247473.337, 0.05),
          "UTM south: " + std::to_string(c.easting) + " " + std::to_string(c.northing));
}

void geotiffs() {
    const DemCell cell{53, 87};
    std::string error;
    const auto hgt = read_hgt(hgt_of(cell), cell, error);
    if (!hgt) return;
    const auto centre = utm_from_geo(53.76, 87.13, 45, false);
    const double spacing = 30.0;
    const std::vector<std::pair<double, double>> places = {{53.76, 87.13}, {53.7615, 87.1281}, {53.7585, 87.1322}};
    struct Case {
        const char* name;
        bool floats;
        int compression, predictor;
        bool big;
        std::uint32_t tile, rows;
        bool point;
    };
    const Case cases[] = {
        {"float32, Deflate, floating point predictor, tiles 64", true, 8, 3, false, 64, 0, false},
        {"int16, LZW, horizontal predictor, strips of 7 rows", false, 5, 2, false, 0, 7, false},
        {"float32, LZW, big endian, a pixel a point", true, 5, 1, true, 0, 16, true},
        {"int16, none, big endian, tiles 48", false, 1, 1, true, 48, 0, false},
        {"float32, Deflate, horizontal predictor", true, 8, 1, false, 0, 0, false},
    };
    for (const auto& k : cases) {
        Tiff t;
        t.width = 150;
        t.height = 110;
        t.floats = k.floats;
        t.compression = k.compression;
        t.predictor = k.predictor;
        t.big = k.big;
        t.tile = k.tile;
        t.rows_per_strip = k.rows;
        t.point = k.point;
        t.utm_zone = 45;
        t.dx = t.dy = spacing;
        t.x0 = centre.easting - 75.0 * spacing;
        t.y0 = centre.northing + 55.0 * spacing;
        const double half = k.point ? 0.0 : 0.5;
        t.values.resize(static_cast<std::size_t>(t.width) * t.height);
        for (std::uint32_t r = 0; r < t.height; ++r)
            for (std::uint32_t c = 0; c < t.width; ++c) {
                const auto g = geo_from_utm(t.x0 + (c + half) * spacing, t.y0 - (r + half) * spacing, 45, false);
                t.values[static_cast<std::size_t>(r) * t.width + c] = land(g.latitude, g.longitude);
            }
        const auto bytes = tiff_of(t);
        const auto grid = read_geotiff(bytes, error);
        check(grid.has_value(), std::string(k.name) + ": read: " + error);
        if (!grid) continue;
        check(grid->crs == DemCrs::utm && grid->utm_zone == 45 && !grid->utm_south, std::string(k.name) + ": in UTM 45 N");
        const double tolerance = k.floats ? 0.01 : 0.51;
        for (const auto& [lat, lon] : places) {
            const auto v = grid->sample(lat, lon);
            const auto h = hgt->sample(lat, lon);
            check(v && near(*v, land(lat, lon), tolerance) && h && near(*v, *h, tolerance + 0.51),
                  std::string(k.name) + ": where the HGT has it: " + (v ? std::to_string(*v) : "none") + " / " + std::to_string(land(lat, lon)));
        }
        const auto box = grid->bounds();
        check(box.south < 53.76 && box.north > 53.76 && box.west < 87.13 && box.east > 87.13, std::string(k.name) + ": its bounds");
        // A window of it.
        const auto part = read_geotiff(bytes, error, GeoBox{.north = 53.7605, .south = 53.7595, .west = 87.1295, .east = 87.1305});
        check(part && part->width < t.width && near(*part->sample(53.76, 87.13), *grid->sample(53.76, 87.13), 1e-6), std::string(k.name) + ": a window");
    }
    // In degrees, rows from the north, its voids by GDAL's nodata.
    {
        Tiff t;
        t.width = 61;
        t.height = 41;
        t.floats = false;
        t.compression = 8;
        t.dx = t.dy = 1.0 / 3600.0;
        t.x0 = 87.12;
        t.y0 = 53.77;
        t.point = true;
        t.nodata = -9999.0;
        t.values.resize(static_cast<std::size_t>(t.width) * t.height);
        for (std::uint32_t r = 0; r < t.height; ++r)
            for (std::uint32_t c = 0; c < t.width; ++c)
                t.values[static_cast<std::size_t>(r) * t.width + c] = land(t.y0 - r * t.dy, t.x0 + c * t.dx);
        t.values[5] = -9999.0;
        const auto grid = read_geotiff(tiff_of(t), error);
        check(grid && grid->crs == DemCrs::geographic && std::isnan(grid->at(5, 0)), "degrees: nodata as a void: " + error);
        check(grid && near(*grid->sample(53.765, 87.13), land(53.765, 87.13), 0.51), "degrees: sampled");
    }
    check(!read_geotiff("II*\0garbage", error), "a broken TIFF refused");
    check(!read_geotiff(std::string("II\x2A\0\x08\0\0\0\0\0", 10), error), "an empty one refused");
}

void coordinates() {
    std::string error;
    const auto same = [&](const char* text, const double lat, const double lon) {
        const auto p = parse_coordinates(text, error);
        check(p && near(p->latitude, lat, 1e-6) && near(p->longitude, lon, 1e-6), std::string("coordinates: ") + text + ": " + error);
    };
    same("53.76, 87.13", 53.76, 87.13);
    same("53.76 87.13", 53.76, 87.13);
    same(" 53.76;87.13 ", 53.76, 87.13);
    same("53,76 87,13", 53.76, 87.13);
    same("53,76; 87,13", 53.76, 87.13);
    same("N53.76 E87.13", 53.76, 87.13);
    same("53.76N, 87.13E", 53.76, 87.13);
    same("87.13E 53.76N", 53.76, 87.13);
    same("53.76\xC2\xB0 N, 87.13\xC2\xB0 E", 53.76, 87.13);
    same("53\xC2\xB0" "45'36\"N 87\xC2\xB0" "07'48\"E", 53.76, 87.13);
    same("53\xC2\xB0" "45\xE2\x80\xB2" "36\xE2\x80\xB3 \xD1\x81.\xD1\x88. 87\xC2\xB0" "07\xE2\x80\xB2" "48\xE2\x80\xB3 \xD0\xB2.\xD0\xB4.", 53.76, 87.13);
    same("-33.9, 151.2", -33.9, 151.2);
    same("33.9S 151.2E", -33.9, 151.2);
    same("\xD0\xA1" "53.76 \xD0\x92" "87.13", 53.76, 87.13);
    for (const char* bad : {"", "abc", "91, 10", "10, 181", "53.76", "53 76 87", "53\xC2\xB0" "75' 87", "N53 N87", "53.76, 87.13, 5", "1e999, 1"}) {
        error.clear();
        const auto p = parse_coordinates(bad, error);
        check(!p && !error.empty() && error.find('\n') == std::string::npos, std::string("refused: \"") + bad + "\"");
    }
}

void sources() {
    check(dem_cell_url(DemSourceKind::terrain_tiles, {53, 87}) == "https://s3.amazonaws.com/elevation-tiles-prod/skadi/N53/N53E087.hgt.gz",
          "Terrain Tiles' address");
    check(dem_cell_url(DemSourceKind::copernicus, {53, 87}) ==
              "https://copernicus-dem-30m.s3.amazonaws.com/Copernicus_DSM_COG_10_N53_00_E087_00_DEM/Copernicus_DSM_COG_10_N53_00_E087_00_DEM.tif",
          "Copernicus' address");
    check(dem_cell_url(DemSourceKind::copernicus, {-34, -71}).find("S34_00_W071_00") != std::string::npos, "south and west");
    check(dem_cell_file(DemSourceKind::terrain_tiles, {53, 87}) == "terrain-tiles/N53/N53E087.hgt.gz", "the cache's file");
    for (const auto& s : dem_sources()) {
        check(dem_source_of(s.key) == s.kind, std::string("a source by its key: ") + s.key);
        if (s.kind != DemSourceKind::files) check(std::strlen(s.credit) > 40 && std::strlen(s.terms) > 10, std::string("its credit and terms: ") + s.key);
    }
    check(std::string(dem_source(DemSourceKind::copernicus).credit).find("DLR e.V. 2010-2014") != std::string::npos, "Copernicus' credit as its licence asks");
    check(std::string(dem_source(DemSourceKind::terrain_tiles).credit).find("U.S. Geological Survey") != std::string::npos, "Terrain Tiles' credit");
}

// The tile (x, z) of the place, a request for it into `cache`.
DemRequest request_for(const TerrainKey& tile, const fs::path& cache) {
    DemRequest r;
    r.tiles = {tile};
    r.cache = cache;
    return r;
}

void loading_and_cache() {
    const auto cache = fs::temp_directory_path() / "openrts-editor-dem-cache";
    std::error_code ec;
    fs::remove_all(cache, ec);
    const auto tile = tile_at(on_msts, 53.76, 87.13);
    check(tile.has_value(), "Novokuznetsk on MSTS's map");
    if (!tile) return;
    std::atomic<bool> cancel{false};
    FakeServer server;
    const auto first = load_dem(request_for(*tile, cache), server.fetch(), cancel);
    check(first.ok() && first.downloaded == 1 && first.cached == 0 && server.calls == 1, "downloaded once: " + first.error);
    check(server.user_agent == overlay_user_agent() && server.user_agent.starts_with("openRTS-editor/"), "the program's own User-Agent: " + server.user_agent);
    check(!server.urls.empty() && server.urls[0] == dem_cell_url(DemSourceKind::terrain_tiles, {53, 87}), "Terrain Tiles asked");
    check(fs::exists(cache / "terrain-tiles" / "N53" / "N53E087.hgt.gz") && !fs::exists(cache / "terrain-tiles" / "N53" / "N53E087.hgt.gz.part"),
          "kept in the cache");
    check(first.credits.size() == 1 && first.credits[0].find("Terrain Tiles") != std::string::npos, "its credit");
    check(first.settings.geographic && first.settings.tiles.size() == 1 && first.image.width > 20 && first.image.height > 20,
          "a heightmap in degrees: " + std::to_string(first.image.width) + " x " + std::to_string(first.image.height));
    check(near(first.lowest, land(53.74, 87.1), 15.0) && first.highest > first.lowest, "its heights");
    // Again: no network at all.
    int asked = 0;
    const DemFetch offline = [&](const platform::HttpRequest&, const std::function<bool(const char*, std::size_t)>&) {
        ++asked;
        return platform::HttpResponse{.status = 0, .error = "offline"};
    };
    const auto second = load_dem(request_for(*tile, cache), offline, cancel);
    check(second.ok() && second.cached == 1 && second.downloaded == 0 && asked == 0, "from the cache, the network not asked: " + second.error);
    check(second.image.values == first.image.values, "the same heights");
    // Offline with the cell missing: one line saying so.
    const auto other = tile_at(on_msts, 53.2, 86.4);
    const auto failed = load_dem(request_for(*other, cache), offline, cancel);
    check(!failed.ok() && failed.error.find("N53E086") != std::string::npos && failed.error.find('\n') == std::string::npos,
          "offline, not in the cache: " + failed.error);
    // A tile across 54 N: the cell north of it has no data (the sea): 0 m there, remembered.
    const auto edge = tile_at(on_msts, 54.0, 87.5);
    server.calls = 0;
    const auto sea = load_dem(request_for(*edge, cache), server.fetch(), cancel);
    check(sea.ok() && sea.none.size() == 1 && sea.none[0] == "N54E087", "a cell with no data: " + sea.error);
    check(sea.lowest <= 0.5 && fs::exists(cache / "terrain-tiles" / "N54" / "N54E087.hgt.gz.none"), "0 m there, remembered");
    server.calls = 0;
    (void)load_dem(request_for(*edge, cache), server.fetch(), cancel);
    check(server.calls == 0, "not asked again");
    // Too many tiles, nothing chosen.
    DemRequest many = request_for(*tile, cache);
    for (int i = 0; i < 70; ++i) many.tiles.push_back({tile->first + i, tile->second});
    check(!load_dem(many, server.fetch(), cancel).ok(), "too many tiles refused");
    check(!load_dem(DemRequest{.cache = cache}, server.fetch(), cancel).ok(), "nothing chosen refused");
    // Cancelled while it downloads.
    {
        std::atomic<bool> started{false};
        DemLoader loader([&](const platform::HttpRequest&, const std::function<bool(const char*, std::size_t)>& sink) {
            started = true;
            const std::string chunk(4096, 'x');
            while (sink(chunk.data(), chunk.size())) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return platform::HttpResponse{.status = 200, .error = "stopped by the receiver"};
        });
        loader.start(request_for(*tile_at(on_msts, 52.5, 85.5), cache));
        while (!started) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        check(loader.busy(), "busy while it downloads");
        loader.cancel();
        loader.wait();
        const auto result = loader.take();
        check(result && !result->ok() && !fs::exists(cache / "terrain-tiles" / "N52" / "N52E085.hgt.gz")
                  && !fs::exists(cache / "terrain-tiles" / "N52" / "N52E085.hgt.gz.part"),
              "cancelled: nothing left in the cache");
    }
    // A damaged copy in the cache: removed, said in a line.
    write(cache / "terrain-tiles" / "N53" / "N53E087.hgt.gz", "not gzip");
    const auto damaged = load_dem(request_for(*tile, cache), offline, cancel);
    check(!damaged.ok() && !fs::exists(cache / "terrain-tiles" / "N53" / "N53E087.hgt.gz"), "a damaged copy removed: " + damaged.error);
    check(dem_cache_bytes(cache) > 0, "the cache's size");
    std::string error;
    check(clear_dem_cache(cache, error) && dem_cache_bytes(cache) == 0, "the cache emptied: " + error);
    fs::remove_all(cache, ec);
}

void own_files() {
    const auto folder = fs::temp_directory_path() / "openrts-editor-dem-own";
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder / "empty");
    const auto tile = *tile_at(on_msts, 53.76, 87.13);
    std::atomic<bool> cancel{false};
    DemRequest r;
    r.source = DemSourceKind::files;
    r.tiles = {tile};
    r.files = {folder / "empty"};
    const auto missing = load_dem(r, {}, cancel);
    check(!missing.ok() && missing.error.find("N53E087.hgt") != std::string::npos && missing.error.find("empty") != std::string::npos
              && missing.error.find('\n') == std::string::npos,
          "a missing file named, and where: " + missing.error);
    write(folder / "data" / "N53E087.hgt", hgt_of({53, 87}));
    r.files = {folder / "data"};
    const auto found = load_dem(r, {}, cancel);
    check(found.ok() && found.credits.size() == 1 && found.credits[0].find("N53E087.hgt") != std::string::npos, "own files read: " + found.error);
    fs::remove_all(folder, ec);
}

void onto_tiles() {
    const auto tile = *tile_at(on_msts, 53.76, 87.13);
    const auto cache = fs::temp_directory_path() / "openrts-editor-dem-tiles";
    std::error_code ec;
    fs::remove_all(cache, ec);
    std::atomic<bool> cancel{false};
    FakeServer server;
    auto request = request_for(tile, cache);
    const auto loaded = load_dem(request, server.fetch(), cancel);
    check(loaded.ok(), "loaded: " + loaded.error);
    if (!loaded.ok()) return;
    const auto expected = [&](const TerrainKey& key, const double x, const double z) {
        const auto g = formats::msts_geo_point(key.first, key.second, x, z);
        return g ? land(g->latitude, g->longitude) : -1e9;
    };
    const auto made = [](const std::int32_t x, const std::int32_t z) { return std::make_shared<assets::TerrainTile>(assets::flat_terrain_tile(x, z, 0.0)); };
    // No ground: the tile made of the data, only it.
    {
        TerrainTiles tiles([](std::int32_t, std::int32_t) { return std::shared_ptr<assets::TerrainTile>(); });
        TerrainEdit edit(tiles, {});
        std::string error;
        check(edit.heightmap(loaded.settings, loaded.image, nullptr, made, error), "onto the grid: " + error);
        (void)edit.take_changes();
        double worst = 0.0;
        for (const auto& [x, z] : {std::pair{0.0, 0.0}, std::pair{-1000.0, 900.0}, std::pair{1022.0, -1022.0}, std::pair{512.0, 256.0}, std::pair{-1024.0, 1024.0}}) {
            const auto h = tiles.height({tile.first * formats::route_tile_size + x, tile.second * formats::route_tile_size + z});
            worst = (std::max)(worst, h ? std::abs(*h - expected(tile, x, z)) : 1e9);
        }
        check(worst < 1.0, "the tile's heights where the data says: off by " + std::to_string(worst) + " m at most");
        check(!tiles.loaded(tile.first + 1, tile.second) && !tiles.loaded(tile.first, tile.second - 1), "only the tile chosen made");
    }
    // Ground beside it left as it is (flat at 0 m, west): the tile fades
    // into it over the feather, the shared edge as that ground has it.
    {
        const TerrainKey west{tile.first - 1, tile.second};
        TerrainTiles tiles([west](const std::int32_t x, const std::int32_t z) {
            return TerrainKey{x, z} == west ? std::make_shared<assets::TerrainTile>(assets::flat_terrain_tile(x, z, 0.0)) : std::shared_ptr<assets::TerrainTile>();
        });
        TerrainEdit edit(tiles, {});
        std::string error;
        check(edit.heightmap(loaded.settings, loaded.image, nullptr, made, error), "beside ground: " + error);
        (void)edit.take_changes();
        const double x0 = tile.first * formats::route_tile_size - 1024.0, z = tile.second * formats::route_tile_size;
        check(near(*tiles.height({x0, z}), 0.0, 0.05), "the shared edge as the ground beside has it");
        check(near(*tiles.height({x0 + 300.0, z}), expected(tile, -724.0, 0.0), 1.0), "past the feather, the data's");
        const double halfway = *tiles.height({x0 + 50.0, z});
        check(halfway > 1.0 && halfway < expected(tile, -974.0, 0.0) - 1.0, "fading in between: " + std::to_string(halfway));
        check(near(*tiles.height({x0 - 10.0, z}), 0.0, 0.01), "the ground beside unchanged");
    }
    // Ground there: only inside a box, the rest kept.
    {
        TerrainTiles tiles([tile](const std::int32_t x, const std::int32_t z) {
            return TerrainKey{x, z} == tile ? std::make_shared<assets::TerrainTile>(assets::flat_terrain_tile(x, z, 0.0)) : std::shared_ptr<assets::TerrainTile>();
        });
        const auto middle = formats::msts_geo_point(tile.first, tile.second, 0.0, 0.0);
        auto boxed = request;
        boxed.box = GeoBox{middle->latitude + 0.004, middle->latitude - 0.004, middle->longitude - 0.006, middle->longitude + 0.006};
        boxed.feather = 50.0;
        const auto in_box = load_dem(boxed, server.fetch(), cancel);
        check(in_box.ok() && in_box.settings.clip, "a box: " + in_box.error);
        TerrainEdit edit(tiles, {});
        std::string error;
        check(edit.heightmap(in_box.settings, in_box.image, nullptr, made, error), "inside a box: " + error);
        (void)edit.take_changes();
        const double cx = tile.first * formats::route_tile_size, cz = tile.second * formats::route_tile_size;
        check(near(*tiles.height({cx, cz}), expected(tile, 0.0, 0.0), 1.0), "inside: the data's");
        check(near(*tiles.height({cx + 900.0, cz + 900.0}), 0.0, 0.01), "outside: kept");
    }
    fs::remove_all(cache, ec);
}

// A project open in the Ground tool, its settings read, the server's data.
struct Opened {
    fs::path work;
    project::Project made;
    core::Vfs vfs; // outlives the content read through it
    std::shared_ptr<assets::RouteContent> content;
    World world;
    FrameState frame;
    Bridge bridge;
    TerrainTools tools;
    FakeServer server;
    TerrainFrame terrain_frame;
    std::string error;

    // `before`: the project changed before its route scene is written.
    Opened(const std::string& name, const std::function<void(project::Project&)>& before = {}) : work(fs::temp_directory_path() / name) {
        std::error_code ec;
        fs::remove_all(work, ec);
        auto created = project::create_project(work / "p", "Relief", "Relief_test", error);
        check(created.has_value(), "a project is made: " + error);
        if (!created) return;
        made = *created;
        if (before) before(made);
        check(project::write_route_scene(made, error), "its route scene: " + error);
        build();
        vfs.mount_directory(work / "out" / "Relief_test", {.mount_point = *core::VirtualPath::parse("ROUTES/Relief_test")});
        vfs.build_index();
        content = assets::RouteContent::open(vfs, *core::VirtualPath::parse("ROUTES/Relief_test"));
        check(content && world.attach(made, content, error) && world.active(), "the world attaches: " + error);
        frame.route_content = content;
        terrain_frame = {.frame = &frame,
                         .bridge = &bridge,
                         .project = &made,
                         .world = &world,
                         .tab = Tab::edit,
                         .tool = Tool::terrain,
                         .set_start_tile = [this](const std::int32_t x, const std::int32_t z, std::string& e) {
                             auto next = made;
                             next.start_tile_x = x;
                             next.start_tile_z = z;
                             if (!project::save_project(next, e)) return false;
                             made = next;
                             return true;
                         }};
        tools.update(terrain_frame);
        const auto settings =
            core::json5::parse("{geodata: {cache: " + core::json5::quote(core::path_text(work / "dem-cache")) + ", smoothing: 0}}");
        tools.load_settings(*settings.value);
        check(tools.geodata_request().smoothing == 0, "the settings read");
        tools.set_geodata_fetch(server.fetch());
        tools.set_mode(TerrainMode::geodata);
    }
    ~Opened() {
        tools.update({.frame = nullptr, .bridge = &bridge, .project = nullptr, .world = &world});
        world.detach();
        content.reset();
        std::error_code ec;
        fs::remove_all(work, ec);
    }
    void build() {
        const auto result = project::build_project(made, {.output = work / "out" / "Relief_test", .jobs = 2, .version = "test"});
        check(result.ok(), "the project builds: " + result.error);
    }
    // The built route's description, as the game and the server read it.
    [[nodiscard]] formats::RouteDefinition route_file() const {
        core::Vfs game;
        game.mount_directory(work / "out" / "Relief_test", {.mount_point = *core::VirtualPath::parse("ROUTES/Relief_test")});
        game.build_index();
        return formats::load_route_definition(game, *core::VirtualPath::parse("ROUTES/Relief_test"));
    }
    [[nodiscard]] scene::Object* route_object() {
        auto* scene = world.scene(SceneKey::route_scene());
        if (!scene) return nullptr;
        for (auto* root : scene->roots())
            if (root->get<assets::Route>()) return root;
        return nullptr;
    }
    [[nodiscard]] std::optional<TerrainKey> start() {
        const auto* object = route_object();
        const auto* route = object ? object->get<assets::Route>() : nullptr;
        return route && route->has_start ? std::optional(TerrainKey{route->start_tile_x, route->start_tile_z}) : std::nullopt;
    }
    [[nodiscard]] bool has_place() {
        const auto* object = route_object();
        return object && object->get<assets::RouteAnchor>();
    }
    // The relief of these tiles loaded and shown.
    void show(const std::vector<TerrainKey>& tiles) {
        check(tools.geodata_load(tiles, std::nullopt, error), "loading: " + error);
        tools.geodata_wait();
        tools.update(terrain_frame);
        check(tools.previewing() && !tools.geodata_busy(), "shown when loaded: " + tools.geodata_status());
    }
    // How far the heights are at the worst from `ground` at points of a
    // tile, their places by `place`(x, z): metres on the route -> degrees.
    [[nodiscard]] double worst(const TerrainKey& tile, double (*ground)(double, double),
                               const std::function<formats::GeoPoint(double, double)>& place) {
        double most = 0.0;
        for (const auto& [x, z] : {std::pair{0.0, 0.0}, std::pair{-1000.0, 900.0}, std::pair{1000.0, -1000.0}, std::pair{512.0, 256.0}, std::pair{960.0, 960.0}}) {
            const double at_x = tile.first * formats::route_tile_size + x, at_z = tile.second * formats::route_tile_size + z;
            const auto h = tools.tiles().height({at_x, at_z});
            const auto g = place(at_x, at_z);
            most = (std::max)(most, h ? std::abs(*h - ground(g.latitude, g.longitude)) : 1e9);
        }
        return most;
    }
    std::string mcp(const std::string& arguments) {
        mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
        tools.add_tools(endpoint);
        mcp::HttpRequest request{.method = "POST", .target = "/mcp",
                                 .body = R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"terrain_geodata","arguments":)" + arguments + "}}"};
        request.headers.emplace_back("Content-Type", "application/json");
        request.headers.emplace_back("Authorization", "Bearer t");
        return endpoint.handle(request).body;
    }
};

[[nodiscard]] bool refused(const std::string& answer) {
    return answer.find("\"isError\": true") != std::string::npos || answer.find("\"isError\":true") != std::string::npos;
}

// Metres north and east of a place on WGS 84 as degrees, by the ellipsoid's
// radii there (within 0.1 m over 3 km): the projection not asked.
[[nodiscard]] std::function<formats::GeoPoint(double, double)> metres_from(const double latitude, const double longitude) {
    constexpr double degrees = std::numbers::pi / 180.0, a = 6378137.0, f = 1.0 / 298.257223563, e2 = f * (2.0 - f);
    const double s = std::sin(latitude * degrees), w = 1.0 - e2 * s * s;
    const double north = a * (1.0 - e2) / std::pow(w, 1.5) * degrees, east = a / std::sqrt(w) * std::cos(latitude * degrees) * degrees;
    return [=](const double x, const double z) { return formats::GeoPoint{latitude + z / north, longitude + x / east}; };
}

// A new project: the first click is its start tile's place.
void new_project() {
    Opened p("openrts-editor-dem-project");
    if (!p.world.active()) return;
    p.server.ground = steep;
    auto& tools = p.tools;
    check(tools.project_without_ground() && tools.place_open() && !p.has_place(), "a project with no ground and no place");
    check(!tools.route_geo().anchor(), "its geodata on MSTS's map till then");
    // Tiles by their numbers alone are nowhere.
    check(!tools.geodata_load({{0, 0}}, std::nullopt, p.error) && !p.error.empty() && !tools.geodata_busy(), "tile 0, 0 has no place yet: " + p.error);
    // A heightmap by degrees neither.
    HeightmapSettings by_degrees;
    by_degrees.file = p.work / "heights.raw";
    by_degrees.format = HeightmapFormat::raw16;
    by_degrees.width = by_degrees.height = 2;
    by_degrees.geographic = true;
    by_degrees.north = 53.205;
    by_degrees.south = 53.195;
    by_degrees.west = 87.12;
    by_degrees.east = 87.14;
    write(by_degrees.file, std::string("\x10\x27\x10\x27\x10\x27\x10\x27", 8)); // 10000, four times
    check(!tools.preview_heightmap(by_degrees, true, p.error) && !p.error.empty() && !tools.previewing(), "a heightmap by degrees has none either: " + p.error);
    // Its new ground set: a tile the relief makes is covered with it, as "Add ground" covers one.
    p.made.new_ground.material = "Ground.material.json5";
    // A click somewhere, then where it goes; Ctrl adds the tile east of it.
    const formats::GeoPoint at{53.2, 87.13};
    const auto near_it = metres_from(at.latitude, at.longitude);
    tools.geodata_choose({53.6, 86.2}, false);
    tools.geodata_choose(at, false);
    check(tools.geodata_chosen() == std::vector<TerrainKey>{{0, 0}}, "the start tile chosen, wherever the click is");
    const auto shown = tools.route_geo().anchor();
    check(shown && *shown == formats::GeoAnchor{.latitude = at.latitude, .longitude = at.longitude} && !p.has_place(), "its middle at the last click, nothing written yet");
    tools.geodata_choose(near_it(2048.0, 100.0), true);
    check(tools.geodata_chosen() == std::vector<TerrainKey>{{0, 0}, {1, 0}}, "Ctrl and a click: the tile there");
    tools.geodata_choose(near_it(2048.0, 100.0), true);
    // Loaded, applied: the relief and the place one step.
    p.show(tools.geodata_chosen());
    check(tools.has_ground(0, 0), "tile 0, 0 shown");
    const auto steps = p.world.undo().size();
    const auto result = tools.geodata_apply();
    check(result.changed && p.world.undo().size() == steps + 1 && p.world.undo().undo_name() == ui::tr("Relief from geodata"),
          "applied: one step of the undo: " + p.world.undo().undo_name());
    const auto anchor = assets::scene_geo_anchor(*p.world.scene(SceneKey::route_scene()));
    check(anchor == formats::GeoAnchor{.latitude = at.latitude, .longitude = at.longitude} && !tools.place_open(), "the place written with it");
    check(p.start() == TerrainKey{0, 0} && p.made.start_tile_x == 0 && p.made.start_tile_z == 0, "the route starts where it did");
    {
        const auto tile = tools.tiles().shared(0, 0);
        check(tile && tile->layers.size() == 1 && tile->layers[0].material == "Ground.material.json5", "the made tile covered with the project's new ground");
    }
    // Every metre of it a metre of the ground, north up.
    const auto off = p.worst({0, 0}, steep, near_it);
    check(off < 1.5, "the relief undistorted: off by " + std::to_string(off) + " m at most");
    std::ifstream credits(p.made.content() / "ELEVATION_CREDITS.txt", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(credits)), std::istreambuf_iterator<char>());
    check(text.find("Terrain Tiles") != std::string::npos && text.find("U.S. Geological Survey") != std::string::npos, "the credits written");
    // Undone with its place, and done again.
    p.world.undo().undo();
    tools.update(p.terrain_frame);
    check(!tools.tiles().loaded(0, 0) && !p.has_place() && tools.place_open() && !tools.route_geo().anchor(), "undone: no tile, no place");
    p.world.undo().redo();
    tools.update(p.terrain_frame);
    check(tools.tiles().loaded(0, 0) && p.has_place() && tools.route_geo().anchor() == anchor, "redone: both");
    // A second piece, chosen by its own place: beside the first, from the same point.
    tools.geodata_choose(near_it(2048.0, 2048.0), false);
    tools.geodata_choose(near_it(2048.0, 0.0), true);
    check(tools.geodata_chosen() == std::vector<TerrainKey>{{1, 1}, {1, 0}}, "the tiles beside it");
    p.show(tools.geodata_chosen());
    check(tools.geodata_apply().changed && tools.route_geo().anchor() == anchor, "applied, the place as it was");
    const auto second = p.worst({1, 1}, steep, near_it);
    check(second < 1.5, "undistorted too: off by " + std::to_string(second) + " m at most");
    for (const double z : {-700.0, 0.0, 650.0}) {
        const auto a = tools.tiles().height({1023.0, z}), b = tools.tiles().height({1025.0, z});
        check(a && b && near(*b - *a, 2.0 * 4500.0 / 66900.0, 0.4), "no step where they meet");
    }
    // The heightmap by degrees goes by the project's place too: round tile 0, 0's middle.
    by_degrees.multiplier = 0.1;
    by_degrees.offset = 0.0;
    check(tools.preview_heightmap(by_degrees, true, p.error), "a heightmap by degrees: " + p.error);
    const auto middle = tools.tiles().height({0.0, 0.0}), outside = tools.tiles().height({0.0, 700.0});
    check(middle && near(*middle, 1000.0, 0.5) && outside && *outside != 1000.0 && near(*outside, steep(53.2 + 700.0 / 111280.0, 87.13), 1.5),
          "on its metres: " + std::to_string(middle.value_or(-1)) + ", " + std::to_string(outside.value_or(-1)));
    tools.cancel_heightmap();
    // Saved, built: the game reads where it is.
    check(p.world.save(p.error), "saved: " + p.error);
    p.build();
    const auto route = p.route_file();
    check(route.ok() && route.geo_anchor == anchor, "the built route's .trk says the place");
    const auto latitude = formats::RouteGeo(route.geo_anchor).geo_point(0, 0, 0.0, 0.0);
    check(latitude && near(latitude->latitude, 53.2, 1e-9), "and the game reads the latitude");
    // MCP: the place read, set by a tile and a point, the ground kept; undone.
    auto answer = p.mcp(R"({"action":"anchor"})");
    check(answer.find("own") != std::string::npos && answer.find("53.2") != std::string::npos, "terrain_geodata anchor: " + answer);
    const auto before = p.world.undo().size();
    answer = p.mcp(R"({"action":"anchor","tile":[1,0],"point":"53.3, 87.2"})");
    check(!refused(answer) && p.world.undo().size() == before + 1
              && tools.route_geo().anchor() == formats::GeoAnchor{.tile_x = 1, .latitude = 53.3, .longitude = 87.2},
          "tied by a tile and a point: " + answer);
    check(tools.tiles().loaded(0, 0) && tools.tiles().loaded(1, 1), "the ground stays on its tiles");
    p.world.undo().undo();
    tools.update(p.terrain_frame);
    check(tools.route_geo().anchor() == anchor, "undone");
    answer = p.mcp(R"({"action":"anchor","map":"msts"})");
    check(!refused(answer) && !tools.route_geo().anchor() && !tools.place_open() && p.has_place(), "on MSTS's map on purpose: " + answer);
    check(refused(p.mcp(R"({"action":"anchor","point":"89, 10"})")), "past 85 degrees refused");
}

// The same by a box over the map, over MCP: its middle the start tile's.
void new_project_by_box() {
    Opened p("openrts-editor-dem-project-box");
    if (!p.world.active()) return;
    auto answer = p.mcp(R"({"action":"load","box":{"north":53.22,"south":53.18,"west":87.1,"east":87.16}})");
    check(!refused(answer), "a box: " + answer);
    p.tools.geodata_wait();
    p.tools.update(p.terrain_frame);
    check(p.tools.previewing() && p.tools.has_ground(0, 0) && p.tools.has_ground(1, 1) && p.tools.has_ground(-1, -1), "round tile 0, 0");
    const auto anchor = p.tools.route_geo().anchor();
    check(anchor && near(anchor->latitude, 53.2, 1e-9) && near(anchor->longitude, 87.13, 1e-9), "the box's middle");
    // Cancelled: nothing written, the next place starts anew.
    answer = p.mcp(R"({"action":"cancel"})");
    check(!p.tools.previewing() && !p.has_place() && p.tools.place_open(), "cancelled: no place: " + answer);
    answer = p.mcp(R"({"action":"map","point":"53.5, 86.5"})");
    check(p.tools.route_geo().anchor() && near(p.tools.route_geo().anchor()->latitude, 53.5, 1e-9), "another place: " + answer);
}

// A project on MSTS's map already (a start there, as v0.79.0 left it, no
// place written): its tiles as before; tied by hand and undone.
void project_on_msts() {
    const auto tile = *tile_at(on_msts, 53.76, 87.13);
    const auto first = *tile_at(on_msts, 53.2, 86.9);
    Opened p("openrts-editor-dem-project-msts", [&](project::Project& made) {
        made.start_tile_x = first.first;
        made.start_tile_z = first.second;
    });
    if (!p.world.active()) return;
    auto& tools = p.tools;
    check(tools.project_without_ground() && !tools.place_open() && p.start() == first, "a project that starts on MSTS's map");
    tools.geodata_choose({53.76, 87.13}, false);
    check(tools.geodata_chosen() == std::vector<TerrainKey>{tile}, "the tile there as before");
    p.show({tile});
    check(tools.has_ground(tile.first, tile.second), "the tile shown");
    const auto steps = p.world.undo().size();
    const auto result = tools.geodata_apply();
    check(result.changed && p.world.undo().size() == steps + 1, "applied: one step of the undo");
    check(p.made.start_tile_x == tile.first && p.made.start_tile_z == tile.second && p.start() == tile, "the start there");
    check(!p.has_place() && !tools.route_geo().anchor(), "no place of its own");
    const auto on_map = [](const double x, const double z) {
        const TerrainKey key{static_cast<std::int32_t>(std::floor(x / 2048.0 + 0.5)), static_cast<std::int32_t>(std::floor(z / 2048.0 + 0.5))};
        return *formats::msts_geo_point(key.first, key.second, x - key.first * 2048.0, z - key.second * 2048.0);
    };
    check(p.worst(tile, land, on_map) < 1.0, "the relief there");
    p.world.undo().undo();
    check(!tools.tiles().loaded(tile.first, tile.second) && p.start() == first, "undone: no tile, the start back");
    p.world.undo().redo();
    check(tools.tiles().loaded(tile.first, tile.second) && p.start() == tile, "redone");
    tools.update(p.terrain_frame);
    // Tied by its own point: where the tile lies now, the ground kept.
    const auto middle = formats::msts_geo_point(tile.first, tile.second, 0.0, 0.0);
    const auto before = p.world.undo().size();
    const auto answer = p.mcp("{\"action\":\"anchor\",\"map\":\"own\"}");
    const auto anchor = tools.route_geo().anchor();
    check(!refused(answer) && p.world.undo().size() == before + 1 && anchor && anchor->tile_x == tile.first && anchor->tile_z == tile.second
              && near(anchor->latitude, middle->latitude, 1e-9) && near(anchor->longitude, middle->longitude, 1e-9),
          "tied where its start tile lies: " + answer);
    check(tools.tiles().loaded(tile.first, tile.second), "the ground kept");
    p.world.undo().undo();
    tools.update(p.terrain_frame);
    check(!p.has_place() && !tools.route_geo().anchor() && !tools.place_open(), "undone: MSTS's map again");
    // The MCP tool: a load, its status, a cancel.
    auto said = p.mcp(R"({"action":"load","point":"53.76, 87.13"})");
    check(said.find("loading") != std::string::npos, "terrain_geodata load: " + said);
    tools.geodata_wait();
    tools.update(p.terrain_frame);
    said = p.mcp(R"({"action":"status"})");
    check(said.find("tiles_changed") != std::string::npos && said.find("msts") != std::string::npos, "terrain_geodata status: " + said);
    said = p.mcp(R"({"action":"cancel"})");
    check(!tools.previewing(), "terrain_geodata cancel: " + said);
    said = p.mcp(R"({"action":"load","point":"not a place"})");
    check(refused(said), "a bad place refused: " + said);
}

// A project of an RTS route with no ground there yet: MSTS's map too.
void converted_project() {
    Opened p("openrts-editor-dem-project-rts", [](project::Project& made) { made.converted_from = "Kuban"; });
    if (!p.world.active()) return;
    check(!p.tools.place_open() && !p.tools.route_geo().anchor(), "an RTS route's project is on MSTS's map");
    p.tools.geodata_choose({53.76, 87.13}, false);
    check(p.tools.geodata_chosen() == std::vector<TerrainKey>{*tile_at(on_msts, 53.76, 87.13)}, "its tiles by it");
}

void in_projects() {
    ImGui::CreateContext();
    new_project();
    new_project_by_box();
    project_on_msts();
    converted_project();
    ImGui::DestroyContext();
}

} // namespace

int main() {
    hgt();
    voids();
    utm();
    geotiffs();
    coordinates();
    sources();
    loading_and_cache();
    own_files();
    onto_tiles();
    in_projects();
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "editor dem: ok\n";
    return 0;
}
