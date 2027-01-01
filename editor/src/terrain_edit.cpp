// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/editor/terrain_edit.hpp>

#include <openrts/assets/container.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/formats/terrain.hpp>
#include <openrts/project/build.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>
#include <limits>
#include <set>
#include <sstream>

namespace openrts::editor {

namespace fs = std::filesystem;

namespace {

constexpr std::int64_t cells = assets::terrain_cells;     // 1024
constexpr std::int64_t samples = assets::terrain_samples; // 1025
constexpr std::int64_t half = cells / 2;                  // 512
constexpr double spacing = assets::terrain_spacing;       // 2 m
constexpr double tile_size = formats::route_tile_size;    // 2048 m
// An import touching more tiles is refused (each kept as it was).
constexpr std::size_t most_import_tiles = 256;

[[nodiscard]] std::int64_t floor_div(const std::int64_t a, const std::int64_t b) {
    const auto q = a / b;
    return (a % b != 0 && (a < 0) != (b < 0)) ? q - 1 : q;
}

// The tile holding a sample's column with it in 0..1023, and the column there.
[[nodiscard]] std::pair<std::int32_t, std::int64_t> owner_column(const std::int64_t column) {
    const auto tx = floor_div(column + half, cells);
    return {static_cast<std::int32_t>(tx), column + half - tx * cells};
}
// The same for a row (rows grow north; a tile's rows from its north edge).
[[nodiscard]] std::pair<std::int32_t, std::int64_t> owner_row(const std::int64_t row) {
    const auto tz = floor_div(row + half - 1, cells);
    return {static_cast<std::int32_t>(tz), tz * cells + half - row};
}

// Every tile holding sample (column, row) and its index there.
struct Holder {
    std::int32_t tile_x = 0, tile_z = 0;
    std::int64_t r = 0, c = 0;
};
[[nodiscard]] int holders(const std::int64_t column, const std::int64_t row, Holder (&out)[4]) {
    const auto [tx, c] = owner_column(column);
    const auto [tz, r] = owner_row(row);
    int n = 0;
    out[n++] = {tx, tz, r, c};
    if (c == 0) out[n++] = {tx - 1, tz, r, cells};
    if (r == 0) out[n++] = {tx, tz + 1, cells, c};
    if (c == 0 && r == 0) out[n++] = {tx - 1, tz + 1, cells, cells};
    return n;
}

// A tile's first sample column and its north row on the route's grid.
[[nodiscard]] std::int64_t first_column(const std::int32_t tile_x) {
    return static_cast<std::int64_t>(tile_x) * cells - half;
}
[[nodiscard]] std::int64_t north_row(const std::int32_t tile_z) {
    return static_cast<std::int64_t>(tile_z) * cells + half;
}

struct Rect {
    std::int64_t r0 = std::numeric_limits<std::int64_t>::max(), c0 = std::numeric_limits<std::int64_t>::max();
    std::int64_t r1 = -1, c1 = -1;
    [[nodiscard]] bool empty() const noexcept { return r1 < r0 || c1 < c0; }
    void add(const std::int64_t r, const std::int64_t c) {
        r0 = (std::min)(r0, r);
        c0 = (std::min)(c0, c);
        r1 = (std::max)(r1, r);
        c1 = (std::max)(c1, c);
    }
    void add(const Rect& other) {
        if (other.empty()) return;
        add(other.r0, other.c0);
        add(other.r1, other.c1);
    }
    void clear() { *this = Rect{}; }
};

[[nodiscard]] double smooth_curve(const double s) {
    return s * s * (3.0 - 2.0 * s);
}

// The weight of a falloff `t` of the way from its full strength's edge to its rim.
[[nodiscard]] double falloff_curve(const BrushFalloff falloff, const double t) {
    const double s = std::clamp(1.0 - t, 0.0, 1.0);
    switch (falloff) {
    case BrushFalloff::smooth: return smooth_curve(s);
    case BrushFalloff::linear: return s;
    case BrushFalloff::round: return std::sqrt(std::max(0.0, 1.0 - (1.0 - s) * (1.0 - s)));
    case BrushFalloff::sharp: return s * s;
    }
    return s;
}

// splitmix64's finaliser.
[[nodiscard]] std::uint64_t mix(std::uint64_t h) {
    h ^= h >> 30;
    h *= 0xBF58476D1CE4E5B9ull;
    h ^= h >> 27;
    h *= 0x94D049BB133111EBull;
    h ^= h >> 31;
    return h;
}

// A lattice point's value, -1..1.
[[nodiscard]] double lattice(const std::uint32_t seed, const std::int64_t x, const std::int64_t z) {
    const auto h = mix(static_cast<std::uint64_t>(seed) * 0x9E3779B97F4A7C15ull ^ mix(static_cast<std::uint64_t>(x)) ^
                       mix(static_cast<std::uint64_t>(z) * 0xD6E8FEB86659FD93ull));
    return static_cast<double>(h >> 11) * (2.0 / 9007199254740992.0) - 1.0;
}

[[nodiscard]] double value_noise(const std::uint32_t seed, const double x, const double z) {
    const double fx = std::floor(x), fz = std::floor(z);
    const auto ix = static_cast<std::int64_t>(fx), iz = static_cast<std::int64_t>(fz);
    const auto fade = [](const double t) { return t * t * t * (t * (t * 6.0 - 15.0) + 10.0); };
    const double u = fade(x - fx), v = fade(z - fz);
    const double a = lattice(seed, ix, iz), b = lattice(seed, ix + 1, iz);
    const double c = lattice(seed, ix, iz + 1), d = lattice(seed, ix + 1, iz + 1);
    return (a + (b - a) * u) + ((c + (d - c) * u) - (a + (b - a) * u)) * v;
}

[[nodiscard]] std::uint16_t quantised(const double metres, const double floor, const double step, bool& fits) {
    const double q = std::round((metres - floor) / step);
    fits = q >= 0.0 && q <= 65535.0;
    return static_cast<std::uint16_t>(std::clamp(q, 0.0, 65535.0));
}

[[nodiscard]] std::string key_name(const TerrainKey& key) {
    return std::to_string(key.first) + "_" + std::to_string(key.second);
}

// The patches' binary pieces.
template <class T>
void put_value(std::string& out, const T& value) {
    out.append(reinterpret_cast<const char*>(&value), sizeof value);
}
template <class T>
[[nodiscard]] bool get_value(std::string_view& in, T& value) {
    if (in.size() < sizeof value) return false;
    std::memcpy(&value, in.data(), sizeof value);
    in.remove_prefix(sizeof value);
    return true;
}

[[nodiscard]] std::string layers_text(const std::vector<assets::TerrainLayer>& layers) {
    std::ostringstream out;
    out.precision(9);
    for (const auto& layer : layers) out << layer.material << '\t' << layer.tiling << '\t' << layer.height_blend << '\n';
    return out.str();
}

[[nodiscard]] std::vector<assets::TerrainLayer> layers_of(const std::string& text) {
    std::vector<assets::TerrainLayer> out;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        const auto a = line.find('\t');
        const auto b = a == std::string::npos ? std::string::npos : line.find('\t', a + 1);
        if (b == std::string::npos) continue;
        assets::TerrainLayer layer;
        layer.material = line.substr(0, a);
        try {
            layer.tiling = std::stof(line.substr(a + 1, b - a - 1));
            layer.height_blend = std::stof(line.substr(b + 1));
        } catch (const std::exception&) {
        }
        out.push_back(std::move(layer));
    }
    return out;
}

constexpr std::uint32_t patch_version = 1;

// A tile's images beside its .terrain.json5.
constexpr const char* image_suffixes[] = {".height.png", ".splat0.png", ".splat1.png", ".holes.png", ".water.png"};

} // namespace

// The basics

RoutePoint route_point(const formats::RoutePosition& place) {
    return {place.tile_x * tile_size + place.x, place.tile_z * tile_size + place.z};
}

formats::RoutePosition route_position(const RoutePoint& point, const double y) {
    const auto tx = static_cast<std::int32_t>(std::floor((point.x + tile_size * 0.5) / tile_size));
    const auto tz = static_cast<std::int32_t>(std::floor((point.z + tile_size * 0.5) / tile_size));
    return {tx, tz, point.x - tx * tile_size, y, point.z - tz * tile_size};
}

namespace {
constexpr const char* brush_keys[] = {"raise", "lower", "smooth", "flatten", "set_height", "noise", "ramp", "paint", "holes"};
constexpr const char* brush_names[] = {"Raise", "Lower", "Smooth", "Flatten to the first point", "Set a height", "Noise", "Ramp", "Paint a layer", "Holes"};
constexpr const char* falloff_keys[] = {"smooth", "linear", "round", "sharp"};
constexpr const char* falloff_names[] = {"Smooth (an S)", "Linear", "Round (a dome)", "Sharp (a peak)"};
constexpr const char* blend_keys[] = {"replace", "add", "max", "min", "mask"};
constexpr const char* blend_names[] = {"Replace", "Add", "The higher", "The lower", "By the mask"};
} // namespace

const char* brush_key(const BrushKind kind) noexcept {
    return brush_keys[static_cast<std::size_t>(kind) % brush_kind_count];
}
const char* brush_name(const BrushKind kind) noexcept {
    return brush_names[static_cast<std::size_t>(kind) % brush_kind_count];
}
std::optional<BrushKind> brush_of(const std::string_view key) noexcept {
    for (std::size_t i = 0; i < brush_kind_count; ++i)
        if (key == brush_keys[i]) return static_cast<BrushKind>(i);
    return std::nullopt;
}
const char* falloff_key(const BrushFalloff falloff) noexcept {
    return falloff_keys[static_cast<std::size_t>(falloff) % brush_falloff_count];
}
const char* falloff_name(const BrushFalloff falloff) noexcept {
    return falloff_names[static_cast<std::size_t>(falloff) % brush_falloff_count];
}
std::optional<BrushFalloff> falloff_of(const std::string_view key) noexcept {
    for (std::size_t i = 0; i < brush_falloff_count; ++i)
        if (key == falloff_keys[i]) return static_cast<BrushFalloff>(i);
    return std::nullopt;
}
const char* heightmap_blend_key(const HeightmapBlend blend) noexcept {
    return blend_keys[static_cast<std::size_t>(blend) % heightmap_blend_count];
}
const char* heightmap_blend_name(const HeightmapBlend blend) noexcept {
    return blend_names[static_cast<std::size_t>(blend) % heightmap_blend_count];
}
std::optional<HeightmapBlend> heightmap_blend_of(const std::string_view key) noexcept {
    for (std::size_t i = 0; i < heightmap_blend_count; ++i)
        if (key == blend_keys[i]) return static_cast<HeightmapBlend>(i);
    return std::nullopt;
}

double brush_weight(const BrushSettings& brush, const double distance) noexcept {
    const double radius = (std::max)(brush.radius, 0.01);
    if (!(distance < radius)) return 0.0;
    const double inner = radius * std::clamp(brush.hardness, 0.0, 1.0);
    if (distance <= inner) return 1.0;
    return falloff_curve(brush.falloff, (distance - inner) / (radius - inner));
}

double raise_per_dab(const BrushSettings& brush) noexcept {
    return 0.025 * (std::max)(brush.radius, 0.01);
}

bool brush_repeats(const BrushKind kind) noexcept {
    switch (kind) {
    case BrushKind::raise:
    case BrushKind::lower:
    case BrushKind::smooth:
    case BrushKind::flatten:
    case BrushKind::set_height: return true;
    default: return false;
    }
}

double fbm_noise(const std::uint32_t seed, const double x, const double z, const double size, const int octaves) noexcept {
    const double base = (std::max)(size, 0.5);
    double sum = 0.0, amplitude = 1.0, total = 0.0, frequency = 1.0 / base;
    const int count = std::clamp(octaves, 1, 10);
    for (int o = 0; o < count; ++o) {
        sum += amplitude * value_noise(seed + static_cast<std::uint32_t>(o) * 1013u, x * frequency, z * frequency);
        total += amplitude;
        amplitude *= 0.5;
        frequency *= 2.0;
    }
    return total > 0.0 ? sum / total : 0.0;
}

int smooth_reach(const BrushSettings& brush) noexcept {
    return static_cast<int>(std::clamp(std::lround(brush.radius / 8.0), 1l, 12l));
}

std::optional<double> grid_height(const SampleReader& read, const RoutePoint& point) {
    const double gx = point.x / spacing, gz = point.z / spacing;
    const auto west = static_cast<std::int64_t>(std::floor(gx));
    const auto north = static_cast<std::int64_t>(std::ceil(gz));
    const double fc = gx - static_cast<double>(west);
    const double fr = static_cast<double>(north) - gz;
    const auto a = read(west, north), b = read(west + 1, north);
    const auto c = read(west, north - 1), d = read(west + 1, north - 1);
    if (!a || !b || !c || !d) return std::nullopt;
    // A tile's rows count from its north edge: the parity of the north
    // sample's row there is its row's on the route (1024 and 512 even).
    if ((north & 1) == (west & 1)) { // diagonal a-d
        if (fc >= fr) return *a + (*b - *a) * fc + (*d - *b) * fr;
        return *a + (*c - *a) * fr + (*d - *c) * fc;
    }
    if (fc + fr <= 1.0) return *a + (*b - *a) * fc + (*c - *a) * fr;
    return *d + (*c - *d) * (1.0 - fc) + (*b - *d) * (1.0 - fr);
}

// TerrainTiles

TerrainTiles::TerrainTiles(Source source) : source_(std::move(source)) {}

void TerrainTiles::set_source(Source source) {
    source_ = std::move(source);
}

assets::TerrainTile* TerrainTiles::get(const std::int32_t tile_x, const std::int32_t tile_z) {
    return shared(tile_x, tile_z).get();
}

std::shared_ptr<assets::TerrainTile> TerrainTiles::shared(const std::int32_t tile_x, const std::int32_t tile_z) {
    const TerrainKey key{tile_x, tile_z};
    if (const auto it = tiles_.find(key); it != tiles_.end()) return it->second.tile;
    auto tile = source_ ? source_(tile_x, tile_z) : nullptr;
    if (tile && tile->heights.size() != static_cast<std::size_t>(samples * samples)) tile.reset();
    if (tile) {
        tile->tile_x = tile_x;
        tile->tile_z = tile_z;
        if (tile->min_max.levels.empty()) assets::update_terrain_min_max(*tile);
    }
    auto& made = entry(key);
    made.tile = std::move(tile);
    return made.tile;
}

TerrainTiles::Entry& TerrainTiles::entry(const TerrainKey& key) {
    const auto [it, made] = tiles_.try_emplace(key);
    if (made) it->second.state = it->second.saved = ++states_;
    return it->second;
}

std::uint64_t TerrainTiles::state(const std::int32_t tile_x, const std::int32_t tile_z) const {
    const auto it = tiles_.find({tile_x, tile_z});
    return it == tiles_.end() ? 0 : it->second.state;
}

std::uint64_t TerrainTiles::new_state(const std::int32_t tile_x, const std::int32_t tile_z) {
    auto& e = entry({tile_x, tile_z});
    e.version = ++versions_;
    return e.state = ++states_;
}

void TerrainTiles::set_state(const std::int32_t tile_x, const std::int32_t tile_z, const std::uint64_t state) {
    auto& e = entry({tile_x, tile_z});
    ++edits_;
    e.version = ++versions_;
    e.state = state;
    e.changed = state != e.saved;
}

assets::TerrainTile* TerrainTiles::loaded(const std::int32_t tile_x, const std::int32_t tile_z) const {
    const auto it = tiles_.find({tile_x, tile_z});
    return it == tiles_.end() ? nullptr : it->second.tile.get();
}

void TerrainTiles::put(std::shared_ptr<assets::TerrainTile> tile, const bool over_removed) {
    if (!tile) return;
    auto& entry = this->entry({tile->tile_x, tile->tile_z});
    entry.tile = std::move(tile);
    entry.changed = true;
    entry.version = ++versions_;
    ++edits_;
    entry.cleared = over_removed;
    entry.put_back = false;
}

void TerrainTiles::put_back(std::shared_ptr<assets::TerrainTile> tile) {
    if (!tile) return;
    auto& entry = this->entry({tile->tile_x, tile->tile_z});
    entry.tile = std::move(tile);
    entry.changed = true;
    entry.version = ++versions_;
    ++edits_;
    entry.cleared = false;
    entry.put_back = true;
}

void TerrainTiles::remove(const std::int32_t tile_x, const std::int32_t tile_z, const bool cleared) {
    auto& entry = this->entry({tile_x, tile_z});
    entry.tile.reset();
    entry.changed = true;
    entry.version = ++versions_;
    ++edits_;
    entry.cleared = cleared;
    entry.put_back = false;
}

bool TerrainTiles::files_removed(const std::int32_t tile_x, const std::int32_t tile_z) const {
    const auto it = tiles_.find({tile_x, tile_z});
    return it != tiles_.end() && it->second.cleared;
}

bool TerrainTiles::cleared(const std::int32_t tile_x, const std::int32_t tile_z) const {
    const auto it = tiles_.find({tile_x, tile_z});
    return it != tiles_.end() && !it->second.tile && it->second.cleared;
}

std::optional<bool> TerrainTiles::held(const std::int32_t tile_x, const std::int32_t tile_z) const {
    const auto it = tiles_.find({tile_x, tile_z});
    if (it == tiles_.end()) return std::nullopt;
    return static_cast<bool>(it->second.tile);
}

void TerrainTiles::mark_changed(const std::int32_t tile_x, const std::int32_t tile_z, const bool changed) {
    ++edits_;
    if (const auto it = tiles_.find({tile_x, tile_z}); it != tiles_.end()) it->second.changed = changed, it->second.version = ++versions_;
}

std::uint64_t TerrainTiles::version(const TerrainKey& key) const {
    const auto it = tiles_.find(key);
    return it == tiles_.end() ? 0 : it->second.version;
}

void TerrainTiles::renamed(const TerrainKey& key) {
    if (const auto it = tiles_.find(key); it != tiles_.end()) it->second.version = ++versions_;
}

fs::path TerrainTiles::trashed(const TerrainKey& key) const {
    const auto it = trashed_.find(key);
    return it == trashed_.end() ? fs::path() : it->second;
}

bool TerrainTiles::to_come_back(const TerrainKey& key) const {
    const auto it = tiles_.find(key);
    return it != tiles_.end() && it->second.put_back;
}

std::vector<fs::path> TerrainTiles::files_going(const TerrainKey& key, const fs::path& folder, const fs::path& msts_tiles) const {
    const auto name = key_name(key);
    std::vector<fs::path> out;
    std::error_code ec;
    for (const auto& file : {name + ".terrain.json5", name + image_suffixes[0], name + image_suffixes[1], name + image_suffixes[2],
                             name + image_suffixes[3], name + image_suffixes[4]}) {
        const auto path = folder / core::utf8_path(file);
        if (fs::is_regular_file(path, ec)) out.push_back(path);
    }
    const auto it = tiles_.find(key);
    if (msts_tiles.empty() || it == tiles_.end() || !it->second.cleared) return out;
    const auto stem = core::fold_case(formats::terrain_tile_name(key.first, key.second));
    for (const auto& file : fs::directory_iterator(msts_tiles, ec)) {
        if (!file.is_regular_file(ec)) continue;
        const auto lower = core::fold_case(core::path_text(file.path().filename()));
        if (lower == stem + ".t" || (lower.starts_with(stem + "_") && lower.ends_with(".raw"))) out.push_back(file.path());
    }
    return out;
}

bool TerrainTiles::is_changed(const std::int32_t tile_x, const std::int32_t tile_z) const {
    const auto it = tiles_.find({tile_x, tile_z});
    return it != tiles_.end() && it->second.changed;
}

std::vector<TerrainKey> TerrainTiles::keys() const {
    std::vector<TerrainKey> out;
    for (const auto& [key, entry] : tiles_)
        if (entry.tile) out.push_back(key);
    return out;
}

std::vector<TerrainKey> TerrainTiles::unsaved() const {
    std::vector<TerrainKey> out;
    for (const auto& [key, entry] : tiles_)
        if (entry.changed) out.push_back(key);
    return out;
}

bool TerrainTiles::save(const fs::path& folder, std::string& error, const fs::path& msts_tiles, const fs::path& project) {
    bool ok = true;
    for (auto& [key, entry] : tiles_) {
        if (!entry.changed) continue;
        const auto name = key_name(key);
        if (kept_.contains(key)) {
            error = "Terrain/" + name + ".terrain.json5: there and not read, not written over";
            ok = false;
            continue;
        }
        std::error_code ec;
        if (entry.cleared) {
            // A tile the Remove tool took away: its files (its sources, its
            // MSTS ones in the project, else the build would carry them into
            // the route and the ground would come back) moved to the trash.
            const auto files = files_going(key, folder, msts_tiles);
            if (!files.empty() && !project.empty()) {
                std::vector<std::string> relative;
                for (const auto& file : files) {
                    auto text = core::path_text(file.lexically_relative(project));
                    std::replace(text.begin(), text.end(), '\\', '/');
                    relative.push_back(std::move(text));
                }
                const auto item = move_to_trash(project, key, relative, error);
                if (!item) {
                    ok = false;
                    continue;
                }
                trashed_[key] = item->folder;
            } else {
                for (const auto& file : files) fs::remove(file, ec);
            }
            entry.cleared = false;
        }
        if (!entry.tile) {
            // An undone made tile: its sources deleted.
            for (const auto& file : files_going(key, folder, {})) fs::remove(file, ec);
            entry.changed = false;
            entry.saved = entry.state;
            continue;
        }
        if (entry.put_back) {
            // Put back after a save took it away: its files back from the
            // trash (its sources are written over theirs next).
            if (const auto it = trashed_.find(key); it != trashed_.end()) {
                if (!project.empty())
                    for (const auto& item : trashed_tiles(project))
                        if (item.folder == it->second) {
                            std::string ignored;
                            (void)restore_from_trash(project, item, ignored);
                            break;
                        }
                trashed_.erase(it);
            }
            entry.put_back = false;
        }
        fs::create_directories(folder, ec);
        const auto sources = assets::terrain_tile_sources(*entry.tile);
        bool written = project::write_file_atomically(folder / fs::path(core::utf8_path(name + ".terrain.json5")), sources.description);
        for (const auto& [file, bytes] : sources.files) written = written && project::write_file_atomically(folder / fs::path(core::utf8_path(file)), bytes);
        // An image the tile no longer has (its holes filled, no layers): gone.
        for (const char* suffix : image_suffixes) {
            const auto file = name + suffix;
            if (!sources.files.contains(file)) fs::remove(folder / fs::path(core::utf8_path(file)), ec);
        }
        if (!written) {
            error = "Terrain/" + name + ".terrain.json5: cannot be written";
            ok = false;
            continue;
        }
        entry.changed = false;
        entry.saved = entry.state;
    }
    return ok;
}

void TerrainTiles::clear() {
    ++edits_;
    tiles_.clear();
    trashed_.clear();
    kept_.clear();
}

void TerrainTiles::forget(const std::int32_t tile_x, const std::int32_t tile_z) {
    const auto it = tiles_.find({tile_x, tile_z});
    if (it != tiles_.end() && it->second.changed) return;
    ++edits_;
    if (it != tiles_.end()) tiles_.erase(it);
    kept_.erase({tile_x, tile_z});
}

std::optional<double> TerrainTiles::sample(const std::int64_t column, const std::int64_t row) {
    Holder h[4];
    const int n = holders(column, row, h);
    for (int i = 0; i < n; ++i)
        if (const auto* tile = get(h[i].tile_x, h[i].tile_z))
            return tile->height(static_cast<std::uint32_t>(h[i].r), static_cast<std::uint32_t>(h[i].c));
    return std::nullopt;
}

bool TerrainTiles::hole(const RoutePoint& point) {
    const auto west = static_cast<std::int64_t>(std::floor(point.x / spacing));
    const auto north = static_cast<std::int64_t>(std::ceil(point.z / spacing));
    const auto [tx, c] = owner_column(west);
    const auto [tz, r] = owner_row(north);
    const auto* tile = get(tx, tz);
    return tile && tile->hole(static_cast<std::uint32_t>(r), static_cast<std::uint32_t>(c));
}

std::optional<double> TerrainTiles::height(const RoutePoint& point) {
    if (hole(point)) return std::nullopt;
    return grid_height([this](const std::int64_t column, const std::int64_t row) { return sample(column, row); }, point);
}

// TerrainEdit: what it keeps of a tile it touched.

struct TerrainEdit::Work {
    TerrainKey key;
    std::shared_ptr<assets::TerrainTile> tile;
    bool made = false; // none was there before the edit
    // As it was.
    bool have_heights = false;
    std::vector<std::uint16_t> heights;
    double floor = 0.0, step = 0.01;
    bool have_cells = false;
    std::array<std::vector<std::uint8_t>, 2> weights;
    std::vector<std::uint8_t> holes;
    std::vector<assets::TerrainLayer> layers;
    // The edit's heights in metres (not rounded to the step: dab after dab
    // adds less than a step at the falloff's edge); the brush's cover (a
    // sample's for the noise, a cell's for painting).
    std::vector<float> metres;
    std::vector<float> cover;
    // Changed: in all (samples, cells), and since asked last.
    Rect samples_all, cells_all, samples_new, cells_new;
    bool floor_changed = false, layers_changed = false, holes_changed = false, weights_made = false;
    bool whole_new = false; // the game takes the whole tile next
    bool was_unsaved = false; // made, removed: the tiles' unsaved mark before (an undone tile's files to delete)
    bool was_cleared = false; // the files there were a removed tile's (to the trash at the next save)
    bool removed = false;     // the Remove tool took it away (`tile` the tile it was)
    int layer = -1;         // painting: the material's index here (-2: no room)

    [[nodiscard]] float before_metres(const std::size_t i) const { return static_cast<float>(floor + step * heights[i]); }
};

TerrainEdit::TerrainEdit(TerrainTiles& tiles, BrushSettings brush) : tiles_(tiles), brush_(std::move(brush)) {
    brush_.radius = std::clamp(brush_.radius, 0.5, 5000.0);
    brush_.strength = std::clamp(brush_.strength, 0.0, 1.0);
    brush_.hardness = std::clamp(brush_.hardness, 0.0, 1.0);
    brush_.spacing = std::clamp(brush_.spacing, 0.02, 4.0);
}

TerrainEdit::~TerrainEdit() = default;

TerrainEdit::Work* TerrainEdit::work(const std::int32_t tile_x, const std::int32_t tile_z, const bool heights, const bool cells_too) {
    const TerrainKey key{tile_x, tile_z};
    auto it = work_.find(key);
    if (it == work_.end()) {
        auto tile = tiles_.shared(tile_x, tile_z);
        if (!tile) return nullptr;
        auto made = std::make_unique<Work>();
        made->key = key;
        made->tile = std::move(tile);
        made->layers = made->tile->layers;
        it = work_.emplace(key, std::move(made)).first;
    }
    auto& w = *it->second;
    if (heights && !w.have_heights) {
        w.have_heights = true;
        w.heights = w.tile->heights;
        w.floor = w.tile->floor;
        w.step = w.tile->step;
    }
    if (cells_too && !w.have_cells) {
        w.have_cells = true;
        w.weights = w.tile->weights;
        w.holes = w.tile->holes;
    }
    return &w;
}

std::optional<double> TerrainEdit::now(const std::int64_t column, const std::int64_t row) {
    Holder h[4];
    const int n = holders(column, row, h);
    for (int i = 0; i < n; ++i) {
        const auto it = work_.find({h[i].tile_x, h[i].tile_z});
        if (it != work_.end() && !it->second->metres.empty()) return it->second->metres[static_cast<std::size_t>(h[i].r * samples + h[i].c)];
    }
    for (int i = 0; i < n; ++i)
        if (const auto* tile = tiles_.loaded(h[i].tile_x, h[i].tile_z))
            return tile->height(static_cast<std::uint32_t>(h[i].r), static_cast<std::uint32_t>(h[i].c));
    return tiles_.sample(column, row);
}

std::optional<double> TerrainEdit::was(const std::int64_t column, const std::int64_t row) {
    Holder h[4];
    const int n = holders(column, row, h);
    for (int i = 0; i < n; ++i) {
        const auto it = work_.find({h[i].tile_x, h[i].tile_z});
        if (it == work_.end()) continue;
        if (it->second->have_heights) return it->second->before_metres(static_cast<std::size_t>(h[i].r * samples + h[i].c));
    }
    for (int i = 0; i < n; ++i) {
        if (work_.contains({h[i].tile_x, h[i].tile_z})) continue;
        if (const auto* tile = tiles_.get(h[i].tile_x, h[i].tile_z))
            return tile->height(static_cast<std::uint32_t>(h[i].r), static_cast<std::uint32_t>(h[i].c));
    }
    // A tile touched for its cells only: as it is (its heights unchanged).
    for (int i = 0; i < n; ++i)
        if (const auto* tile = tiles_.loaded(h[i].tile_x, h[i].tile_z))
            return tile->height(static_cast<std::uint32_t>(h[i].r), static_cast<std::uint32_t>(h[i].c));
    return std::nullopt;
}

void TerrainEdit::put(const std::int64_t column, const std::int64_t row, const double metres) {
    Holder h[4];
    const int n = holders(column, row, h);
    for (int i = 0; i < n; ++i) {
        const auto it = work_.find({h[i].tile_x, h[i].tile_z});
        if (it == work_.end() || it->second->metres.empty()) continue;
        auto& w = *it->second;
        w.metres[static_cast<std::size_t>(h[i].r * samples + h[i].c)] = static_cast<float>(metres);
        w.samples_new.add(h[i].r, h[i].c);
        w.samples_all.add(h[i].r, h[i].c);
    }
}

void TerrainEdit::to(const RoutePoint& point) {
    if (brush_.kind == BrushKind::ramp) {
        if (!first_) first_ = point;
        last_ = point;
        ramp_to(point);
        return;
    }
    if (!first_) {
        first_ = last_ = point;
        travelled_ = 0.0;
        if (brush_.kind == BrushKind::flatten) target_ = ground_at(point);
        dab_at(point);
        return;
    }
    const double step = (std::max)(brush_.spacing * brush_.radius, 0.25);
    RoutePoint from = *last_;
    double dx = point.x - from.x, dz = point.z - from.z;
    double length = std::sqrt(dx * dx + dz * dz);
    if (length <= 0.0) return;
    dx /= length;
    dz /= length;
    // The next dab `step - travelled_` on from the last point, then each step.
    double along = step - travelled_;
    while (along <= length) {
        dab_at({from.x + dx * along, from.z + dz * along});
        along += step;
    }
    travelled_ = length - (along - step);
    last_ = point;
}

std::optional<double> TerrainEdit::ground_at(const RoutePoint& point) {
    return grid_height([this](const std::int64_t c, const std::int64_t r) { return now(c, r); }, point);
}

void TerrainEdit::dab() {
    if (brush_.kind == BrushKind::ramp || !last_) return;
    dab_at(*last_);
}

void TerrainEdit::step(const RoutePoint& point, const double seconds) {
    const bool started = first_.has_value();
    if (!started || brush_.kind == BrushKind::ramp || !brush_repeats(brush_.kind)) {
        to(point);
        held_ = 0.0;
        return;
    }
    // The frame: the path from the last point on to `point` at an even
    // speed over its time. A dab where the path has gone a step since the
    // last dab, or where a tenth of a second has gone by since it, whichever
    // comes first; either starts both counts again. The dabs land where and
    // when they would at any frame rate (between frames as well).
    const double each = (std::max)(brush_.spacing * brush_.radius, 0.25);
    const RoutePoint from = *last_;
    const double dx = point.x - from.x, dz = point.z - from.z;
    const double length = std::sqrt(dx * dx + dz * dz);
    const double time = std::clamp(seconds, 0.0, held_dab_most);
    constexpr double never = std::numeric_limits<double>::infinity();
    // The path's share gone by `t` seconds into the frame (all of it at once
    // in a frame of no time).
    const auto share = [&](const double t) { return time > 0.0 ? (std::min)(t / time, 1.0) : 1.0; };
    double t = 0.0;
    double gone = 0.0; // metres along the path at t
    for (int guard = 0; guard < 100000; ++guard) {
        // Seconds into the frame of the next dab by the path, by the time.
        const double to_go = each - travelled_;
        double by_path = never;
        if (length > 0.0 && gone + to_go <= length + 1e-9) by_path = time > 0.0 ? (gone + to_go) / length * time : t;
        // (A hair's slack: 3 frames of 1/30 s make a tenth, not 0.09999.)
        const double by_time = t + (std::max)(held_dab_seconds - held_, 0.0) - 1e-9;
        const double next = (std::min)(by_path, by_time);
        if (next > time) break;
        const double along = by_path <= by_time ? (std::min)(gone + to_go, length) : length * share(next);
        held_ = 0.0;
        travelled_ = 0.0;
        gone = along;
        t = (std::max)(next, t);
        dab_at(length > 0.0 ? RoutePoint{from.x + dx / length * along, from.z + dz / length * along} : from);
    }
    travelled_ += length - gone;
    held_ += time - t;
    last_ = point;
}

TerrainEdit::ImportCount TerrainEdit::import_count() const {
    ImportCount count;
    for (const auto& [key, w] : work_) {
        if (w->made) ++count.made;
        else if (!w->samples_all.empty()) ++count.changed;
        else continue;
        const auto& tile = *w->tile;
        std::size_t bytes = tile.heights.size() * sizeof(std::uint16_t) + tile.weights[0].size() + tile.weights[1].size() + tile.holes.size();
        for (const auto& level : tile.min_max.levels) bytes += level.size() * sizeof(level[0]);
        count.tile_bytes += bytes;
        count.work_bytes += w->heights.size() * sizeof(std::uint16_t) + w->metres.size() * sizeof(float) + w->cover.size() * sizeof(float)
                            + w->weights[0].size() + w->weights[1].size() + w->holes.size();
        count.video_bytes += tile.heights.size() * sizeof(std::uint16_t) + tile.weights[0].size() + tile.weights[1].size();
    }
    return count;
}

void TerrainEdit::dab_at(const RoutePoint& centre) {
    ++dabs_;
    switch (brush_.kind) {
    case BrushKind::raise:
    case BrushKind::lower:
    case BrushKind::flatten:
    case BrushKind::set_height: heights_dab(centre); break;
    case BrushKind::smooth: smooth_dab(centre); break;
    case BrushKind::noise: noise_dab(centre); break;
    case BrushKind::paint:
    case BrushKind::holes: cells_dab(centre); break;
    case BrushKind::ramp: break;
    }
}

namespace {

// The samples a dab's circle covers: columns and rows.
struct SampleBox {
    std::int64_t c0, c1, r0, r1;
};
[[nodiscard]] SampleBox sample_box(const RoutePoint& centre, const double radius) {
    return {static_cast<std::int64_t>(std::ceil((centre.x - radius) / spacing)), static_cast<std::int64_t>(std::floor((centre.x + radius) / spacing)),
            static_cast<std::int64_t>(std::ceil((centre.z - radius) / spacing)), static_cast<std::int64_t>(std::floor((centre.z + radius) / spacing))};
}

// The tiles whose samples meet a box.
template <class F>
void each_tile(const SampleBox& box, F&& f) {
    const auto tx0 = static_cast<std::int32_t>(floor_div(box.c0 + half - 1, cells)), tx1 = static_cast<std::int32_t>(floor_div(box.c1 + half, cells));
    const auto tz0 = static_cast<std::int32_t>(floor_div(box.r0 + half - 1, cells)), tz1 = static_cast<std::int32_t>(floor_div(box.r1 + half, cells));
    for (auto tz = tz0; tz <= tz1; ++tz)
        for (auto tx = tx0; tx <= tx1; ++tx) {
            const auto lo_c = first_column(tx), lo_r = north_row(tz) - cells;
            if (lo_c + cells < box.c0 || lo_c > box.c1 || lo_r + cells < box.r0 || lo_r > box.r1) continue;
            f(tx, tz);
        }
}

} // namespace

// Raise, lower, flatten, set a height: each sample once (an edge's in each
// tile holding it), from its height as the edit has it.
void TerrainEdit::heights_dab(const RoutePoint& centre) {
    const auto box = sample_box(centre, brush_.radius);
    each_tile(box, [&](const std::int32_t tx, const std::int32_t tz) {
        if (auto* w = work(tx, tz, true, false); w && w->metres.empty()) {
            w->metres.resize(w->heights.size());
            for (std::size_t i = 0; i < w->heights.size(); ++i) w->metres[i] = w->before_metres(i);
        }
    });
    double sign = brush_.kind == BrushKind::lower ? -1.0 : 1.0;
    if (brush_.invert) sign = -sign;
    std::optional<double> target;
    if (brush_.kind == BrushKind::flatten) target = target_;
    if (brush_.kind == BrushKind::set_height) target = brush_.height;
    if ((brush_.kind == BrushKind::flatten || brush_.kind == BrushKind::set_height) && !target) return;
    const double rise = raise_per_dab(brush_) * brush_.strength * sign;
    for (auto row = box.r0; row <= box.r1; ++row) {
        const double dz = row * spacing - centre.z;
        for (auto column = box.c0; column <= box.c1; ++column) {
            const double dx = column * spacing - centre.x;
            const double w = brush_weight(brush_, std::sqrt(dx * dx + dz * dz));
            if (w <= 0.0) continue;
            const auto v = now(column, row);
            if (!v) continue;
            const double next = target ? *v + (*target - *v) * brush_.strength * w : *v + rise * w;
            put(column, row, next);
        }
    }
}

// Smooth: each sample towards the mean round it (smooth_reach samples each
// way), the means from the heights before the dab.
void TerrainEdit::smooth_dab(const RoutePoint& centre) {
    const auto box = sample_box(centre, brush_.radius);
    const int k = smooth_reach(brush_);
    const SampleBox wide{box.c0 - k, box.c1 + k, box.r0 - k, box.r1 + k};
    each_tile(box, [&](const std::int32_t tx, const std::int32_t tz) {
        if (auto* w = work(tx, tz, true, false); w && w->metres.empty()) {
            w->metres.resize(w->heights.size());
            for (std::size_t i = 0; i < w->heights.size(); ++i) w->metres[i] = w->before_metres(i);
        }
    });
    const auto width = static_cast<std::size_t>(wide.c1 - wide.c0 + 1), height = static_cast<std::size_t>(wide.r1 - wide.r0 + 1);
    if (width == 0 || height == 0 || width * height > 64u * 1024u * 1024u) return;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    std::vector<double> values(width * height, nan);
    for (std::size_t y = 0; y < height; ++y)
        for (std::size_t x = 0; x < width; ++x)
            if (const auto v = now(wide.c0 + static_cast<std::int64_t>(x), wide.r0 + static_cast<std::int64_t>(y))) values[y * width + x] = *v;
    // The box's sums, rows then columns (the missing left out).
    std::vector<double> sum_x(width * height, 0.0), count_x(width * height, 0.0);
    for (std::size_t y = 0; y < height; ++y)
        for (std::size_t x = 0; x < width; ++x) {
            double s = 0.0, n = 0.0;
            for (int d = -k; d <= k; ++d) {
                const auto xx = static_cast<std::int64_t>(x) + d;
                if (xx < 0 || xx >= static_cast<std::int64_t>(width)) continue;
                const double v = values[y * width + static_cast<std::size_t>(xx)];
                if (std::isnan(v)) continue;
                s += v;
                n += 1.0;
            }
            sum_x[y * width + x] = s;
            count_x[y * width + x] = n;
        }
    for (auto row = box.r0; row <= box.r1; ++row) {
        const double dz = row * spacing - centre.z;
        const auto y = static_cast<std::size_t>(row - wide.r0);
        for (auto column = box.c0; column <= box.c1; ++column) {
            const double dx = column * spacing - centre.x;
            const double w = brush_weight(brush_, std::sqrt(dx * dx + dz * dz));
            if (w <= 0.0) continue;
            const auto x = static_cast<std::size_t>(column - wide.c0);
            const double v = values[y * width + x];
            if (std::isnan(v)) continue;
            double s = 0.0, n = 0.0;
            for (int d = -k; d <= k; ++d) {
                const auto yy = static_cast<std::int64_t>(y) + d;
                if (yy < 0 || yy >= static_cast<std::int64_t>(height)) continue;
                s += sum_x[static_cast<std::size_t>(yy) * width + x];
                n += count_x[static_cast<std::size_t>(yy) * width + x];
            }
            if (n <= 0.0) continue;
            put(column, row, v + (s / n - v) * brush_.strength * w);
        }
    }
}

// Noise: the heights before the edit and the noise over them by the most
// the brush has covered a sample in this stroke (dabs over the same place
// do not pile it up).
void TerrainEdit::noise_dab(const RoutePoint& centre) {
    const auto box = sample_box(centre, brush_.radius);
    const double sign = brush_.invert ? -1.0 : 1.0;
    each_tile(box, [&](const std::int32_t tx, const std::int32_t tz) {
        auto* w = work(tx, tz, true, false);
        if (!w) return;
        if (w->metres.empty()) {
            w->metres.resize(w->heights.size());
            for (std::size_t i = 0; i < w->heights.size(); ++i) w->metres[i] = w->before_metres(i);
        }
        if (w->cover.empty()) w->cover.assign(w->heights.size(), 0.0f);
        const auto lo_c = first_column(tx), top = north_row(tz);
        const auto c0 = (std::max)(box.c0 - lo_c, std::int64_t{0}), c1 = (std::min)(box.c1 - lo_c, cells);
        const auto r0 = (std::max)(top - box.r1, std::int64_t{0}), r1 = (std::min)(top - box.r0, cells);
        for (auto r = r0; r <= r1; ++r) {
            const auto row = top - r;
            const double z = row * spacing, dz = z - centre.z;
            for (auto c = c0; c <= c1; ++c) {
                const auto column = lo_c + c;
                const double x = column * spacing, dx = x - centre.x;
                const double cover = brush_.strength * brush_weight(brush_, std::sqrt(dx * dx + dz * dz));
                const auto i = static_cast<std::size_t>(r * samples + c);
                if (cover <= w->cover[i]) continue;
                w->cover[i] = static_cast<float>(cover);
                const double noise = fbm_noise(brush_.seed, x, z, brush_.noise_size, brush_.octaves);
                w->metres[i] = static_cast<float>(w->before_metres(i) + sign * noise * brush_.noise_height * cover);
                w->samples_new.add(r, c);
                w->samples_all.add(r, c);
            }
        }
    });
}

// Paint a layer, holes: the cells whose centres the circle covers.
void TerrainEdit::cells_dab(const RoutePoint& centre) {
    const auto box = sample_box(centre, brush_.radius + spacing);
    const bool paint = brush_.kind == BrushKind::paint;
    if (paint && brush_.layer.material.empty()) return;
    each_tile(box, [&](const std::int32_t tx, const std::int32_t tz) {
        auto* w = work(tx, tz, false, true);
        if (!w || w->layer == -2) return;
        auto& tile = *w->tile;
        if (paint && w->layer < 0) {
            // The material's layer here, added when the tile has room.
            const auto folded = core::fold_case(brush_.layer.material);
            for (std::size_t i = 0; i < tile.layers.size(); ++i)
                if (core::fold_case(tile.layers[i].material) == folded) w->layer = static_cast<int>(i);
            if (w->layer < 0) {
                if (tile.layers.size() >= assets::terrain_max_layers) {
                    w->layer = -2;
                    full_tiles_.push_back(w->key);
                    return;
                }
                tile.layers.push_back(brush_.layer);
                w->layer = static_cast<int>(tile.layers.size() - 1);
                w->layers_changed = true;
                w->whole_new = true;
            }
            const auto full = static_cast<std::size_t>(cells * cells * 4);
            if (tile.weights[0].size() != full) {
                // Layer 0 all over while there were layers (and no maps);
                // none (the patches, or grey) when there were none.
                tile.weights[0].assign(full, 0);
                if (!w->layers.empty())
                    for (std::size_t i = 0; i < full; i += 4) tile.weights[0][i] = 255;
                w->weights_made = true;
                w->whole_new = true;
            }
            if (w->layer >= 4 && tile.weights[1].size() != full) {
                tile.weights[1].assign(full, 0);
                w->weights_made = true;
                w->whole_new = true;
            }
            if (w->cover.empty()) w->cover.assign(static_cast<std::size_t>(cells * cells), 0.0f);
        }
        const auto lo_c = first_column(tx), top = north_row(tz);
        // Cells: column c between samples c and c + 1, row r between r and r + 1.
        const auto c0 = (std::max)(box.c0 - lo_c - 1, std::int64_t{0}), c1 = (std::min)(box.c1 - lo_c, cells - 1);
        const auto r0 = (std::max)(top - box.r1 - 1, std::int64_t{0}), r1 = (std::min)(top - box.r0, cells - 1);
        const std::array<std::vector<std::uint8_t>, 2>& was_weights = w->weights;
        // A cell's weights before the edit: its maps', layer 0 all over
        // where there were layers and no maps, none where no layers.
        const auto before_weights = [&](const std::size_t cell) {
            std::array<double, 8> b{};
            if (was_weights[0].empty() && !w->layers.empty()) b[0] = 255.0;
            for (std::size_t k = 0; k < 2; ++k)
                if (!was_weights[k].empty())
                    for (std::size_t ch = 0; ch < 4; ++ch) b[k * 4 + ch] = was_weights[k][cell * 4 + ch];
            return b;
        };
        for (auto r = r0; r <= r1; ++r) {
            const double z = (top - r) * spacing - spacing * 0.5, dz = z - centre.z;
            for (auto c = c0; c <= c1; ++c) {
                const double x = (lo_c + c) * spacing + spacing * 0.5, dx = x - centre.x;
                const double distance = std::sqrt(dx * dx + dz * dz);
                const auto cell = static_cast<std::size_t>(r * cells + c);
                if (!paint) {
                    if (distance >= brush_.radius) continue;
                    if (tile.holes.empty()) {
                        if (brush_.invert) continue;
                        tile.holes.assign(static_cast<std::size_t>(cells * cells / 8), 0);
                    }
                    const bool cut = !brush_.invert;
                    if (assets::cell_bit(tile.holes, static_cast<std::uint32_t>(r), static_cast<std::uint32_t>(c)) == cut) continue;
                    assets::set_cell_bit(tile.holes, static_cast<std::uint32_t>(r), static_cast<std::uint32_t>(c), cut);
                    w->holes_changed = true;
                    w->cells_new.add(r, c);
                    w->cells_all.add(r, c);
                    continue;
                }
                const double cover = brush_.strength * brush_weight(brush_, distance);
                if (cover <= w->cover[cell]) continue;
                w->cover[cell] = static_cast<float>(cover);
                // From the weights before the edit by the most the brush
                // has covered the cell (dabs over it do not pile up).
                const auto b = before_weights(cell);
                const auto li = static_cast<std::size_t>(w->layer);
                std::array<double, 8> out = b;
                if (brush_.invert) {
                    out[li] = b[li] * (1.0 - cover);
                } else {
                    out[li] = b[li] + (255.0 - b[li]) * cover;
                    for (std::size_t i = 0; i < 8; ++i)
                        if (i != li) out[i] = b[i] * (1.0 - cover);
                }
                for (std::size_t k = 0; k < 2; ++k) {
                    auto& map = tile.weights[k];
                    if (map.empty()) continue;
                    for (std::size_t ch = 0; ch < 4; ++ch) map[cell * 4 + ch] = static_cast<std::uint8_t>(std::clamp(std::lround(out[k * 4 + ch]), 0l, 255l));
                }
                w->cells_new.add(r, c);
                w->cells_all.add(r, c);
            }
        }
    });
}

// The ramp from the first point to `end`: worked out again from the heights
// before the edit (the last one's area put back first).
void TerrainEdit::ramp_to(const RoutePoint& end) {
    const RoutePoint start = *first_;
    if (!ramp_start_) ramp_start_ = ground_at(start);
    if (!ramp_start_) return;
    if (ramp_area_) restore_heights(*ramp_area_);
    ramp_area_.reset();
    const double dx = end.x - start.x, dz = end.z - start.z;
    const double length = std::sqrt(dx * dx + dz * dz);
    if (length < 0.5) return;
    const auto end_height = grid_height([this](const std::int64_t c, const std::int64_t r) { return was(c, r); }, end);
    if (!end_height) return;
    ramp_end_height_ = end_height;
    ++dabs_;
    const double half_top = (std::max)(brush_.ramp_width, 0.0) * 0.5;
    const double reach = half_top + brush_.radius;
    BrushSettings sides = brush_;
    sides.hardness = 0.0;
    const RouteArea area{(std::min)(start.x, end.x) - reach, (std::min)(start.z, end.z) - reach, (std::max)(start.x, end.x) + reach,
                         (std::max)(start.z, end.z) + reach};
    ramp_area_ = area;
    const SampleBox box{static_cast<std::int64_t>(std::ceil(area.west / spacing)), static_cast<std::int64_t>(std::floor(area.east / spacing)),
                        static_cast<std::int64_t>(std::ceil(area.south / spacing)), static_cast<std::int64_t>(std::floor(area.north / spacing))};
    each_tile(box, [&](const std::int32_t tx, const std::int32_t tz) {
        auto* w = work(tx, tz, true, false);
        if (!w) return;
        if (w->metres.empty()) {
            w->metres.resize(w->heights.size());
            for (std::size_t i = 0; i < w->heights.size(); ++i) w->metres[i] = w->before_metres(i);
        }
        const auto lo_c = first_column(tx), top = north_row(tz);
        const auto c0 = (std::max)(box.c0 - lo_c, std::int64_t{0}), c1 = (std::min)(box.c1 - lo_c, cells);
        const auto r0 = (std::max)(top - box.r1, std::int64_t{0}), r1 = (std::min)(top - box.r0, cells);
        for (auto r = r0; r <= r1; ++r) {
            const double z = (top - r) * spacing;
            for (auto c = c0; c <= c1; ++c) {
                const double x = (lo_c + c) * spacing;
                // Along the line (0 at the start, 1 at the end) and off it.
                const double t = std::clamp(((x - start.x) * dx + (z - start.z) * dz) / (length * length), 0.0, 1.0);
                const double px = start.x + dx * t - x, pz = start.z + dz * t - z;
                const double off = std::sqrt(px * px + pz * pz);
                const double weight = off <= half_top ? 1.0 : brush_weight(sides, off - half_top);
                if (weight <= 0.0) continue;
                const auto i = static_cast<std::size_t>(r * samples + c);
                const double before = w->before_metres(i);
                const double line = *ramp_start_ + (*end_height - *ramp_start_) * t;
                w->metres[i] = static_cast<float>(before + (line - before) * brush_.strength * weight);
                w->samples_new.add(r, c);
                w->samples_all.add(r, c);
            }
        }
    });
}

std::size_t TerrainEdit::put_samples(const std::span<const GroundSample> given) {
    // The tiles first: a sample of an edge goes into each that holds it.
    std::set<TerrainKey> tiles;
    for (const auto& sample : given) {
        Holder h[4];
        const int n = holders(sample.column, sample.row, h);
        for (int i = 0; i < n; ++i) tiles.emplace(h[i].tile_x, h[i].tile_z);
    }
    for (const auto& key : tiles) {
        auto* w = work(key.first, key.second, true, false);
        if (!w || !w->metres.empty()) continue;
        w->metres.resize(w->heights.size());
        for (std::size_t i = 0; i < w->heights.size(); ++i) w->metres[i] = w->before_metres(i);
    }
    std::size_t written = 0;
    for (const auto& sample : given) {
        Holder h[4];
        const int n = holders(sample.column, sample.row, h);
        if (std::none_of(h, h + n, [&](const Holder& holder) { return work_.contains({holder.tile_x, holder.tile_z}); })) continue;
        put(sample.column, sample.row, sample.height);
        ++written;
    }
    return written;
}

void TerrainEdit::restore_heights(const RouteArea& area) {
    const SampleBox box{static_cast<std::int64_t>(std::ceil(area.west / spacing)), static_cast<std::int64_t>(std::floor(area.east / spacing)),
                        static_cast<std::int64_t>(std::ceil(area.south / spacing)), static_cast<std::int64_t>(std::floor(area.north / spacing))};
    each_tile(box, [&](const std::int32_t tx, const std::int32_t tz) {
        const auto it = work_.find({tx, tz});
        if (it == work_.end() || it->second->metres.empty()) return;
        auto& w = *it->second;
        const auto lo_c = first_column(tx), top = north_row(tz);
        const auto c0 = (std::max)(box.c0 - lo_c, std::int64_t{0}), c1 = (std::min)(box.c1 - lo_c, cells);
        const auto r0 = (std::max)(top - box.r1, std::int64_t{0}), r1 = (std::min)(top - box.r0, cells);
        for (auto r = r0; r <= r1; ++r)
            for (auto c = c0; c <= c1; ++c) {
                const auto i = static_cast<std::size_t>(r * samples + c);
                w.metres[i] = w.before_metres(i);
                w.samples_new.add(r, c);
            }
    });
}

// The edited metres into each tile's samples (those changed since the last
// time); a tile whose heights leave its floor and step's range gets new ones.
void TerrainEdit::quantize() {
    for (auto& [key, wp] : work_) {
        auto& w = *wp;
        if (w.metres.empty() || w.samples_new.empty()) continue;
        auto& tile = *w.tile;
        bool fits = true;
        const auto& rect = w.samples_new;
        for (auto r = rect.r0; r <= rect.r1 && fits; ++r)
            for (auto c = rect.c0; c <= rect.c1 && fits; ++c) {
                const auto i = static_cast<std::size_t>(r * samples + c);
                tile.heights[i] = quantised(w.metres[i], tile.floor, tile.step, fits);
            }
        if (!fits) {
            // Another floor and step: every sample numbered again.
            assets::set_terrain_heights(tile, w.metres);
            w.floor_changed = true;
            w.samples_all.add(0, 0);
            w.samples_all.add(cells, cells);
            w.samples_new.add(0, 0);
            w.samples_new.add(cells, cells);
            continue;
        }
        // The cells round the samples (a sample's cells on both sides).
        const auto r0 = (std::max)(rect.r0 - 1, std::int64_t{0}), c0 = (std::max)(rect.c0 - 1, std::int64_t{0});
        const auto r1 = (std::min)(rect.r1, cells - 1), c1 = (std::min)(rect.c1, cells - 1);
        assets::update_terrain_min_max(tile, static_cast<std::uint32_t>(r0), static_cast<std::uint32_t>(c0), static_cast<std::uint32_t>(r1 - r0 + 1),
                                       static_cast<std::uint32_t>(c1 - c0 + 1));
    }
}

std::vector<TerrainChange> TerrainEdit::take_changes() {
    quantize();
    std::vector<TerrainChange> out = std::move(finished_);
    finished_.clear();
    for (auto& [key, wp] : work_) {
        auto& w = *wp;
        if (w.samples_new.empty() && w.cells_new.empty() && !w.whole_new) continue;
        tiles_.mark_changed(key.first, key.second);
        TerrainChange change{.tile = key};
        if (w.whole_new) {
            change.whole = true;
        } else {
            Rect cellsrect;
            if (!w.samples_new.empty()) {
                change.heights = true;
                // The samples' cells, both sides of each: the renderer sends
                // a cell's samples, far edges in.
                cellsrect.add((std::max)(w.samples_new.r0 - 1, std::int64_t{0}), (std::max)(w.samples_new.c0 - 1, std::int64_t{0}));
                cellsrect.add((std::min)(w.samples_new.r1, cells - 1), (std::min)(w.samples_new.c1, cells - 1));
            }
            if (!w.cells_new.empty()) {
                change.cells = true;
                cellsrect.add(w.cells_new);
            }
            change.row0 = static_cast<std::uint32_t>(cellsrect.r0);
            change.column0 = static_cast<std::uint32_t>(cellsrect.c0);
            change.rows = static_cast<std::uint32_t>(cellsrect.r1 - cellsrect.r0 + 1);
            change.columns = static_cast<std::uint32_t>(cellsrect.c1 - cellsrect.c0 + 1);
        }
        w.samples_new.clear();
        w.cells_new.clear();
        w.whole_new = false;
        out.push_back(change);
    }
    return out;
}

bool TerrainEdit::changed() const noexcept {
    for (const auto& [key, w] : work_)
        if (!w->samples_all.empty() || !w->cells_all.empty() || w->layers_changed || w->made || w->removed) return true;
    return false;
}

std::optional<RouteArea> TerrainEdit::area() const {
    std::optional<RouteArea> out;
    for (const auto& [key, wp] : work_) {
        const auto& w = *wp;
        Rect rect = w.samples_all;
        if (!w.cells_all.empty()) {
            rect.add(w.cells_all.r0, w.cells_all.c0);
            rect.add(w.cells_all.r1 + 1, w.cells_all.c1 + 1);
        }
        if (w.made) {
            rect.add(0, 0);
            rect.add(cells, cells);
        }
        if (rect.empty()) continue;
        const double west = static_cast<double>(first_column(key.first) + rect.c0) * spacing;
        const double east = static_cast<double>(first_column(key.first) + rect.c1) * spacing;
        const double north = static_cast<double>(north_row(key.second) - rect.r0) * spacing;
        const double south = static_cast<double>(north_row(key.second) - rect.r1) * spacing;
        if (!out) out = RouteArea{west, south, east, north};
        else {
            out->west = (std::min)(out->west, west);
            out->east = (std::max)(out->east, east);
            out->south = (std::min)(out->south, south);
            out->north = (std::max)(out->north, north);
        }
    }
    return out;
}

std::optional<double> TerrainEdit::height_before(const RoutePoint& point) {
    // A hole made by the edit did not hold anything before it either: holes
    // as they were are not looked at (the objects follow the heights).
    return grid_height([this](const std::int64_t c, const std::int64_t r) { return was(c, r); }, point);
}

// The undo's patches

namespace {

// A tile's part as a patch: kind 0 none there, 1 the whole tile, 2 parts,
// 3 none there and the files there a removed tile's (to the trash at the
// next save), 4 the whole tile over such files (made where one was
// removed), 5 the whole tile, a removed one put back (its files back from
// the trash at the next save).
struct PatchParts {
    bool heights = false; // the samples' rectangle (whole when the floor changed)
    std::int64_t r0 = 0, c0 = 0, r1 = -1, c1 = -1;
    bool weights = false; // the cells' rectangle of each map (a map made: whole)
    std::int64_t cr0 = 0, cc0 = 0, cr1 = -1, cc1 = -1;
    bool holes = false;
    bool layers = false;
};

[[nodiscard]] std::string make_patch(const TerrainKey& key, const std::uint64_t state, const int kind, const assets::TerrainTile* tile, const PatchParts& parts,
                                     const std::vector<std::uint16_t>* heights, double floor, double step,
                                     const std::array<std::vector<std::uint8_t>, 2>* weights, const std::vector<std::uint8_t>* holes,
                                     const std::vector<assets::TerrainLayer>* layers, const bool whole_weights) {
    assets::Container container;
    container.type = assets::AssetType::blob;
    container.importer = "terrain-undo";
    container.importer_version = patch_version;
    std::string head;
    put_value(head, key.first);
    put_value(head, key.second);
    put_value(head, static_cast<std::uint8_t>(kind));
    put_value(head, state);
    if ((kind == 1 || kind == 4 || kind == 5) && tile) {
        container.sections.push_back({assets::fourcc("HEAD"), head});
        container.sections.push_back({assets::fourcc("TILE"), assets::write_container(assets::terrain_tile_container(*tile), 1), false});
        return assets::write_container(container, 1);
    }
    if (kind != 2) {
        container.sections.push_back({assets::fourcc("HEAD"), head});
        return assets::write_container(container, 1);
    }
    put_value(head, floor);
    put_value(head, step);
    const auto u32 = [&](const std::int64_t v) { put_value(head, static_cast<std::uint32_t>(v)); };
    put_value(head, static_cast<std::uint8_t>(parts.heights));
    u32(parts.r0), u32(parts.c0), u32(parts.r1), u32(parts.c1);
    // The weights: each map's state (0 none, 1 its rectangle, 2 whole).
    std::uint8_t map_state[2]{0, 0};
    if (parts.weights && weights)
        for (int k = 0; k < 2; ++k) map_state[k] = (*weights)[k].empty() ? 0 : whole_weights ? 2 : 1;
    put_value(head, static_cast<std::uint8_t>(parts.weights));
    put_value(head, map_state[0]);
    put_value(head, map_state[1]);
    u32(parts.cr0), u32(parts.cc0), u32(parts.cr1), u32(parts.cc1);
    // Holes: 0 left as they are, 1 none, 2 these.
    const std::uint8_t hole_state = !parts.holes || !holes ? 0 : holes->empty() ? 1 : 2;
    put_value(head, hole_state);
    put_value(head, static_cast<std::uint8_t>(parts.layers && layers));
    container.sections.push_back({assets::fourcc("HEAD"), head});
    if (parts.heights && heights) {
        std::string bytes;
        for (auto r = parts.r0; r <= parts.r1; ++r)
            bytes.append(reinterpret_cast<const char*>(heights->data() + r * samples + parts.c0), static_cast<std::size_t>(parts.c1 - parts.c0 + 1) * 2);
        container.sections.push_back({assets::fourcc("HGHT"), std::move(bytes)});
    }
    for (int k = 0; k < 2; ++k) {
        if (map_state[k] == 0) continue;
        const auto& map = (*weights)[k];
        std::string bytes;
        if (map_state[k] == 2) {
            bytes.assign(map.begin(), map.end());
        } else {
            for (auto r = parts.cr0; r <= parts.cr1; ++r)
                bytes.append(reinterpret_cast<const char*>(map.data() + (r * cells + parts.cc0) * 4), static_cast<std::size_t>(parts.cc1 - parts.cc0 + 1) * 4);
        }
        container.sections.push_back({k == 0 ? assets::fourcc("WGT0") : assets::fourcc("WGT1"), std::move(bytes)});
    }
    if (hole_state == 2) container.sections.push_back({assets::fourcc("HOLE"), std::string(holes->begin(), holes->end())});
    if (parts.layers && layers) container.sections.push_back({assets::fourcc("LAYR"), layers_text(*layers)});
    return assets::write_container(container, 1);
}

} // namespace

std::size_t TerrainEdit::Step::bytes() const noexcept {
    std::size_t n = 0;
    for (const auto& p : before) n += p.size() + 64;
    for (const auto& p : after) n += p.size() + 64;
    return n;
}

TerrainEdit::Step TerrainEdit::finish() {
    quantize();
    // What the game has not taken yet, then each tile whole.
    auto pending = take_changes();
    Step step;
    for (auto& [key, wp] : work_) {
        auto& w = *wp;
        const bool heights = !w.samples_all.empty();
        const bool cells_changed = !w.cells_all.empty() || w.weights_made;
        if (!w.made && !w.removed && !heights && !cells_changed && !w.holes_changed && !w.layers_changed) continue;
        const auto was = tiles_.state(key.first, key.second), now = tiles_.new_state(key.first, key.second);
        tiles_.mark_changed(key.first, key.second);
        if (w.removed) {
            // Undone: the tile as it was (its files back); redone: gone, its files to the trash.
            step.before.push_back(make_patch(key, was, w.was_cleared ? 4 : 5, w.tile.get(), {}, nullptr, 0, 0, nullptr, nullptr, nullptr, false));
            step.after.push_back(make_patch(key, now, 3, nullptr, {}, nullptr, 0, 0, nullptr, nullptr, nullptr, false));
            continue;
        }
        finished_.push_back({.tile = key, .whole = true});
        if (w.made) {
            // Undone: none there (a removed tile's place stays cleared).
            step.before.push_back(make_patch(key, was, w.was_cleared ? 3 : 0, nullptr, {}, nullptr, 0, 0, nullptr, nullptr, nullptr, false));
            step.after.push_back(make_patch(key, now, w.was_cleared ? 4 : 1, w.tile.get(), {}, nullptr, 0, 0, nullptr, nullptr, nullptr, false));
            continue;
        }
        PatchParts parts;
        if (heights) {
            parts.heights = true;
            if (w.floor_changed) {
                parts.r0 = parts.c0 = 0;
                parts.r1 = parts.c1 = cells;
            } else {
                parts.r0 = w.samples_all.r0, parts.c0 = w.samples_all.c0, parts.r1 = w.samples_all.r1, parts.c1 = w.samples_all.c1;
            }
        }
        if (brush_.kind == BrushKind::paint && cells_changed && !w.cells_all.empty()) {
            parts.weights = true;
            parts.cr0 = w.cells_all.r0, parts.cc0 = w.cells_all.c0, parts.cr1 = w.cells_all.r1, parts.cc1 = w.cells_all.c1;
        } else if (w.weights_made) {
            parts.weights = true;
            parts.cr0 = parts.cc0 = 0;
            parts.cr1 = parts.cc1 = cells - 1;
        }
        parts.holes = w.holes_changed;
        parts.layers = w.layers_changed;
        const auto& tile = *w.tile;
        step.before.push_back(make_patch(key, was, 2, nullptr, parts, &w.heights, w.floor, w.step, &w.weights, &w.holes, &w.layers, false));
        step.after.push_back(make_patch(key, now, 2, nullptr, parts, &tile.heights, tile.floor, tile.step, &tile.weights, &tile.holes, &tile.layers,
                                        w.weights_made));
    }
    // The changes not taken (the last frame's rectangles) go before the wholes.
    finished_.insert(finished_.begin(), pending.begin(), pending.end());
    work_.clear();
    return step;
}

void TerrainEdit::cancel() {
    for (auto& [key, wp] : work_) {
        auto& w = *wp;
        if (w.removed) {
            tiles_.put(w.tile, w.was_cleared);
            tiles_.mark_changed(key.first, key.second, w.was_unsaved);
            finished_.push_back({.tile = key, .whole = true});
            continue;
        }
        if (w.made) {
            tiles_.remove(key.first, key.second, w.was_cleared);
            tiles_.mark_changed(key.first, key.second, w.was_unsaved);
            finished_.push_back({.tile = key, .removed = true});
            continue;
        }
        auto& tile = *w.tile;
        if (w.have_heights) {
            tile.heights = w.heights;
            tile.floor = w.floor;
            tile.step = w.step;
        }
        if (w.have_cells) {
            tile.weights = w.weights;
            tile.holes = w.holes;
        }
        tile.layers = w.layers;
        assets::update_terrain_min_max(tile);
        tiles_.set_state(key.first, key.second, tiles_.state(key.first, key.second));
        if (!w.samples_all.empty() || !w.cells_all.empty() || w.layers_changed || w.weights_made || w.holes_changed)
            finished_.push_back({.tile = key, .whole = true});
    }
    work_.clear();
    ramp_area_.reset();
    import_area_.reset();
}

std::vector<TerrainChange> apply_terrain_patches(TerrainTiles& tiles, const std::vector<std::string>& patches) {
    std::vector<TerrainChange> out;
    for (const auto& bytes : patches) {
        std::string error;
        const auto container = assets::read_container(bytes, error);
        if (!container) continue;
        const auto* head_section = container->find(assets::fourcc("HEAD"));
        if (!head_section) continue;
        std::string_view head = head_section->bytes;
        TerrainKey key;
        std::uint8_t kind = 0;
        std::uint64_t state = 0;
        if (!get_value(head, key.first) || !get_value(head, key.second) || !get_value(head, kind) || !get_value(head, state)) continue;
        if (kind == 0 || kind == 3) {
            // None there (3: removed, its MSTS files deleted at the next save).
            tiles.remove(key.first, key.second, kind == 3);
            tiles.set_state(key.first, key.second, state);
            out.push_back({.tile = key, .removed = true});
            continue;
        }
        if (kind == 1 || kind == 4 || kind == 5) {
            const auto* section = container->find(assets::fourcc("TILE"));
            if (!section) continue;
            const auto inner = assets::read_container(section->bytes, error);
            auto tile = inner ? assets::terrain_tile_from_container(*inner, error) : std::nullopt;
            if (!tile) continue;
            auto shared = std::make_shared<assets::TerrainTile>(std::move(*tile));
            shared->tile_x = key.first;
            shared->tile_z = key.second;
            if (kind == 5) tiles.put_back(std::move(shared));
            else tiles.put(std::move(shared), kind == 4);
            tiles.set_state(key.first, key.second, state);
            out.push_back({.tile = key, .whole = true});
            continue;
        }
        auto* tile = tiles.get(key.first, key.second);
        if (!tile) continue;
        double floor = 0.0, step = 0.0;
        std::uint8_t has_heights = 0, has_weights = 0, map_state[2]{}, hole_state = 0, has_layers = 0;
        std::uint32_t r0 = 0, c0 = 0, r1 = 0, c1 = 0, cr0 = 0, cc0 = 0, cr1 = 0, cc1 = 0;
        if (!get_value(head, floor) || !get_value(head, step) || !get_value(head, has_heights) || !get_value(head, r0) || !get_value(head, c0) ||
            !get_value(head, r1) || !get_value(head, c1) || !get_value(head, has_weights) || !get_value(head, map_state[0]) ||
            !get_value(head, map_state[1]) || !get_value(head, cr0) || !get_value(head, cc0) || !get_value(head, cr1) || !get_value(head, cc1) ||
            !get_value(head, hole_state) || !get_value(head, has_layers))
            continue;
        bool whole = false;
        if (has_heights) {
            const auto* section = container->find(assets::fourcc("HGHT"));
            const std::size_t width = c1 - c0 + 1, height = r1 - r0 + 1;
            if (section && section->bytes.size() == width * height * 2 && r1 < samples && c1 < samples) {
                whole = whole || tile->floor != floor || tile->step != step;
                tile->floor = floor;
                tile->step = step;
                for (std::size_t r = 0; r < height; ++r)
                    std::memcpy(tile->heights.data() + (r0 + r) * samples + c0, section->bytes.data() + r * width * 2, width * 2);
            }
        }
        if (has_weights) {
            const auto full = static_cast<std::size_t>(cells * cells * 4);
            for (int k = 0; k < 2; ++k) {
                auto& map = tile->weights[k];
                if (map_state[k] == 0) {
                    whole = whole || !map.empty();
                    map.clear();
                    continue;
                }
                const auto* section = container->find(k == 0 ? assets::fourcc("WGT0") : assets::fourcc("WGT1"));
                if (!section) continue;
                if (map.size() != full) {
                    map.assign(full, 0);
                    whole = true;
                }
                if (map_state[k] == 2) {
                    if (section->bytes.size() == full) std::memcpy(map.data(), section->bytes.data(), full);
                    continue;
                }
                const std::size_t width = cc1 - cc0 + 1, height = cr1 - cr0 + 1;
                if (section->bytes.size() != width * height * 4 || cr1 >= cells || cc1 >= cells) continue;
                for (std::size_t r = 0; r < height; ++r)
                    std::memcpy(map.data() + ((cr0 + r) * cells + cc0) * 4, section->bytes.data() + r * width * 4, width * 4);
            }
        }
        if (hole_state == 1) {
            tile->holes.clear();
            whole = true;
        } else if (hole_state == 2) {
            if (const auto* section = container->find(assets::fourcc("HOLE")))
                tile->holes.assign(section->bytes.begin(), section->bytes.end());
            whole = true;
        }
        if (has_layers) {
            const auto* section = container->find(assets::fourcc("LAYR"));
            auto layers = section ? layers_of(section->bytes) : std::vector<assets::TerrainLayer>{};
            whole = whole || layers != tile->layers;
            tile->layers = std::move(layers);
        }
        if (whole || !has_heights) {
            assets::update_terrain_min_max(*tile);
            tiles.set_state(key.first, key.second, state);
            out.push_back({.tile = key, .whole = true});
            continue;
        }
        const auto mr0 = r0 > 0 ? r0 - 1 : 0, mc0 = c0 > 0 ? c0 - 1 : 0;
        const auto mr1 = (std::min)(r1, static_cast<std::uint32_t>(cells - 1)), mc1 = (std::min)(c1, static_cast<std::uint32_t>(cells - 1));
        assets::update_terrain_min_max(*tile, mr0, mc0, mr1 - mr0 + 1, mc1 - mc0 + 1);
        tiles.set_state(key.first, key.second, state);
        TerrainChange change{.tile = key, .heights = true, .cells = has_weights != 0};
        Rect rect;
        rect.add(mr0, mc0);
        rect.add(mr1, mc1);
        if (has_weights) {
            rect.add(cr0, cc0);
            rect.add(cr1, cc1);
        }
        change.row0 = static_cast<std::uint32_t>(rect.r0);
        change.column0 = static_cast<std::uint32_t>(rect.c0);
        change.rows = static_cast<std::uint32_t>(rect.r1 - rect.r0 + 1);
        change.columns = static_cast<std::uint32_t>(rect.c1 - rect.c0 + 1);
        out.push_back(change);
    }
    return out;
}

// Heightmaps

std::optional<HeightmapImage> read_heightmap(const HeightmapSettings& settings, std::string& error) {
    constexpr std::uint64_t most_pixels = 16385ull * 16385ull;
    HeightmapImage image;
    if (settings.format == HeightmapFormat::png16) {
        auto decoded = formats::decode_png_path(settings.file);
        if (!decoded.ok()) {
            error = core::path_text(settings.file.filename()) + ": " + decoded.error;
            return std::nullopt;
        }
        if (decoded.image->grey16.empty()) {
            error = core::path_text(settings.file.filename()) + ": not a grey PNG";
            return std::nullopt;
        }
        image.width = decoded.image->width;
        image.height = decoded.image->height;
        image.values.assign(decoded.image->grey16.begin(), decoded.image->grey16.end());
        return image;
    }
    std::ifstream in(settings.file, std::ios::binary);
    if (!in) {
        error = core::path_text(settings.file.filename()) + ": cannot be read";
        return std::nullopt;
    }
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::uint64_t count = bytes.size() / 2;
    std::uint64_t width = settings.width, height = settings.height;
    if (width == 0 || height == 0) {
        const auto side = static_cast<std::uint64_t>(std::llround(std::sqrt(static_cast<double>(count))));
        if (side * side != count || bytes.size() % 2 != 0) {
            error = core::path_text(settings.file.filename()) + ": not square, its width and height needed";
            return std::nullopt;
        }
        width = height = side;
    }
    if (width * height * 2 != bytes.size()) {
        error = core::path_text(settings.file.filename()) + ": " + std::to_string(bytes.size()) + " bytes, not " + std::to_string(width) + " x " +
                std::to_string(height) + " x 2";
        return std::nullopt;
    }
    if (width < 2 || height < 2 || width * height > most_pixels) {
        error = core::path_text(settings.file.filename()) + ": too small or too large";
        return std::nullopt;
    }
    image.width = static_cast<std::uint32_t>(width);
    image.height = static_cast<std::uint32_t>(height);
    image.values.resize(static_cast<std::size_t>(count));
    const auto* data = reinterpret_cast<const unsigned char*>(bytes.data());
    for (std::size_t i = 0; i < image.values.size(); ++i) {
        const unsigned a = data[i * 2], b = data[i * 2 + 1];
        image.values[i] = static_cast<float>(settings.big_endian ? (a << 8 | b) : (b << 8 | a));
    }
    return image;
}

std::optional<HeightmapImage> read_mask(const fs::path& file, std::string& error) {
    auto decoded = formats::decode_png_path(file);
    if (!decoded.ok()) {
        error = core::path_text(file.filename()) + ": " + decoded.error;
        return std::nullopt;
    }
    HeightmapImage image;
    image.width = decoded.image->width;
    image.height = decoded.image->height;
    image.values.resize(static_cast<std::size_t>(image.width) * image.height);
    for (std::size_t i = 0; i < image.values.size(); ++i)
        image.values[i] = decoded.image->grey16.empty() ? decoded.image->pixels[i * 4] / 255.0f : decoded.image->grey16[i] / 65535.0f;
    return image;
}

double sample_bicubic(const HeightmapImage& image, const double px, const double py) noexcept {
    if (image.width == 0 || image.height == 0) return 0.0;
    const auto at = [&](const std::int64_t x, const std::int64_t y) {
        const auto cx = std::clamp<std::int64_t>(x, 0, image.width - 1), cy = std::clamp<std::int64_t>(y, 0, image.height - 1);
        return static_cast<double>(image.values[static_cast<std::size_t>(cy) * image.width + static_cast<std::size_t>(cx)]);
    };
    // Catmull-Rom weights for the four pixels round t.
    const auto weights = [](const double t, double (&w)[4]) {
        const double t2 = t * t, t3 = t2 * t;
        w[0] = 0.5 * (-t3 + 2.0 * t2 - t);
        w[1] = 0.5 * (3.0 * t3 - 5.0 * t2 + 2.0);
        w[2] = 0.5 * (-3.0 * t3 + 4.0 * t2 + t);
        w[3] = 0.5 * (t3 - t2);
    };
    const double fx = std::floor(px), fy = std::floor(py);
    const auto ix = static_cast<std::int64_t>(fx), iy = static_cast<std::int64_t>(fy);
    double wx[4], wy[4];
    weights(px - fx, wx);
    weights(py - fy, wy);
    double sum = 0.0;
    for (int j = 0; j < 4; ++j) {
        double row = 0.0;
        for (int i = 0; i < 4; ++i) row += wx[i] * at(ix - 1 + i, iy - 1 + j);
        sum += wy[j] * row;
    }
    return sum;
}

std::optional<std::pair<double, double>> heightmap_pixel(const HeightmapSettings& settings, const HeightmapImage& image, const RoutePoint& point) {
    if (!settings.geographic) {
        const double step = (std::max)(settings.spacing, 0.01);
        return std::pair{(point.x - settings.corner.x) / step, (settings.corner.z - point.z) / step};
    }
    const auto place = route_position(point);
    const auto geo = settings.geo.geo_point(place.tile_x, place.tile_z, place.x, place.z);
    if (!geo || settings.east == settings.west || settings.north == settings.south) return std::nullopt;
    return std::pair{(geo->longitude - settings.west) / (settings.east - settings.west) * (image.width - 1.0),
                     (settings.north - geo->latitude) / (settings.north - settings.south) * (image.height - 1.0)};
}

std::optional<RouteArea> heightmap_area(const HeightmapSettings& settings, const HeightmapImage& image) {
    if (image.width < 2 || image.height < 2) return std::nullopt;
    if (!settings.geographic) {
        const double step = (std::max)(settings.spacing, 0.01);
        return RouteArea{settings.corner.x, settings.corner.z - (image.height - 1.0) * step, settings.corner.x + (image.width - 1.0) * step,
                         settings.corner.z};
    }
    // Its edges' points on the route's map (curved there): the box round them.
    std::optional<RouteArea> area;
    constexpr int steps = 32;
    for (int side = 0; side < 4; ++side)
        for (int i = 0; i <= steps; ++i) {
            const double t = static_cast<double>(i) / steps;
            double latitude = 0.0, longitude = 0.0;
            switch (side) {
            case 0: latitude = settings.north, longitude = settings.west + (settings.east - settings.west) * t; break;
            case 1: latitude = settings.south, longitude = settings.west + (settings.east - settings.west) * t; break;
            case 2: latitude = settings.south + (settings.north - settings.south) * t, longitude = settings.west; break;
            default: latitude = settings.south + (settings.north - settings.south) * t, longitude = settings.east; break;
            }
            const auto place = settings.geo.route_position(latitude, longitude);
            if (!place) return std::nullopt;
            const auto point = route_point(*place);
            if (!area) area = RouteArea{point.x, point.z, point.x, point.z};
            area->west = (std::min)(area->west, point.x);
            area->east = (std::max)(area->east, point.x);
            area->south = (std::min)(area->south, point.z);
            area->north = (std::max)(area->north, point.z);
        }
    return area;
}

bool TerrainEdit::heightmap(const HeightmapSettings& settings, const HeightmapImage& image, const HeightmapImage* mask, const MakeTile& make,
                            std::string& error) {
    const auto area = heightmap_area(settings, image);
    if (!area) {
        error = "The heightmap's corners are off the project's map";
        return false;
    }
    if (image.values.size() != static_cast<std::size_t>(image.width) * image.height) {
        error = "The heightmap's size does not match its pixels";
        return false;
    }
    const SampleBox box{static_cast<std::int64_t>(std::ceil(area->west / spacing)), static_cast<std::int64_t>(std::floor(area->east / spacing)),
                        static_cast<std::int64_t>(std::ceil(area->south / spacing)), static_cast<std::int64_t>(std::floor(area->north / spacing))};
    if (box.c1 < box.c0 || box.r1 < box.r0) {
        error = "The heightmap covers no sample of the ground";
        return false;
    }
    std::vector<TerrainKey> keys;
    const std::set<TerrainKey> chosen(settings.tiles.begin(), settings.tiles.end());
    each_tile(box, [&](const std::int32_t tx, const std::int32_t tz) {
        if (chosen.empty() || chosen.contains({tx, tz})) keys.emplace_back(tx, tz);
    });
    if (keys.empty()) {
        error = "The heightmap covers none of the tiles chosen";
        return false;
    }
    if (keys.size() > most_import_tiles) {
        error = "The heightmap covers " + std::to_string(keys.size()) + " tiles, more than " + std::to_string(most_import_tiles);
        return false;
    }
    // The last settings' result undone: its area as it was, the tiles it made gone.
    if (import_area_) restore_heights(*import_area_);
    import_area_.reset();
    for (auto it = work_.begin(); it != work_.end();) {
        if (!it->second->made) {
            ++it;
            continue;
        }
        tiles_.remove(it->first.first, it->first.second, it->second->was_cleared);
        tiles_.mark_changed(it->first.first, it->first.second, it->second->was_unsaved);
        finished_.push_back({.tile = it->first, .removed = true});
        it = work_.erase(it);
    }
    // A tile with no ground that the heightmap only touches along an edge or
    // at a corner is left alone (a heightmap laid exactly on the tiles'
    // edges: its last row and column are the next tiles' first samples).
    // Made, it would be a tile of the heightmap's edge repeated: a ring of
    // such tiles round the heightmap (the acceptance, 2026-12-25).
    std::erase_if(keys, [&](const TerrainKey& key) {
        if (tiles_.shared(key.first, key.second)) return false;
        const auto lo_c = first_column(key.first), lo_r = north_row(key.second) - cells;
        return (std::min)(box.c1, lo_c + cells) <= (std::max)(box.c0, lo_c) || (std::min)(box.r1, lo_r + cells) <= (std::max)(box.r0, lo_r);
    });
    if (keys.empty()) {
        error = "The heightmap covers no tile's inside (only an edge)";
        return false;
    }
    for (const auto& key : keys) {
        if (tiles_.shared(key.first, key.second) || !make || tiles_.files_kept(key.first, key.second)) continue;
        auto tile = make(key.first, key.second);
        if (!tile || tile->heights.size() != static_cast<std::size_t>(samples * samples)) continue;
        tile->tile_x = key.first;
        tile->tile_z = key.second;
        if (tile->min_max.levels.empty()) assets::update_terrain_min_max(*tile);
        const bool was_unsaved = tiles_.is_changed(key.first, key.second);
        const bool was_cleared = tiles_.cleared(key.first, key.second);
        tiles_.put(std::move(tile));
        if (auto* w = work(key.first, key.second, true, false)) {
            w->made = true;
            w->was_unsaved = was_unsaved;
            w->was_cleared = was_cleared;
            w->whole_new = true;
        }
    }
    for (const auto& key : keys)
        if (auto* w = work(key.first, key.second, true, false); w && w->metres.empty()) {
            w->metres.resize(w->heights.size());
            for (std::size_t i = 0; i < w->heights.size(); ++i) w->metres[i] = w->before_metres(i);
        }
    import_area_ = *area;
    ++dabs_;
    const double feather = (std::max)(settings.feather, 0.0);
    // Metres a pixel (east-west, north-south): the feather's distance from the edges.
    const double metres_x = (area->east - area->west) / (image.width - 1.0), metres_y = (area->north - area->south) / (image.height - 1.0);
    // By tiles (geodata, 2026-12-21): the ground left as it is beside them,
    // the squares of the tiles round each that had ground and are not
    // chosen; the feather is the distance to the nearest.
    std::map<TerrainKey, std::vector<std::pair<TerrainKey, RouteArea>>> kept_beside;
    if (!chosen.empty() && feather > 0.0)
        for (const auto& key : keys) {
            auto& list = kept_beside[key];
            for (int dz = -1; dz <= 1; ++dz)
                for (int dx = -1; dx <= 1; ++dx) {
                    const TerrainKey other{key.first + dx, key.second + dz};
                    if ((dx == 0 && dz == 0) || chosen.contains(other)) continue;
                    const auto it = work_.find(other);
                    const bool ground = it != work_.end() ? !it->second->made : tiles_.get(other.first, other.second) != nullptr;
                    if (ground)
                        list.emplace_back(other, RouteArea{other.first * tile_size - tile_size * 0.5, other.second * tile_size - tile_size * 0.5,
                                                           other.first * tile_size + tile_size * 0.5, other.second * tile_size + tile_size * 0.5});
                }
        }
    // A sample's place on the globe (by latitude and longitude): from a
    // lattice of each tile's places every 16 samples (the route's map is
    // smooth over 32 m, and the projection per sample took seconds for many tiles),
    // exactly where the lattice has none.
    constexpr std::int64_t lattice_step = 16, lattice_side = cells / lattice_step + 1;
    std::vector<std::optional<formats::GeoPoint>> lattice;
    const auto geo_exact = [&settings](const RoutePoint& point) {
        const auto place = route_position(point);
        return settings.geo.geo_point(place.tile_x, place.tile_z, place.x, place.z);
    };
    const auto make_lattice = [&](const TerrainKey& key) {
        lattice.assign(static_cast<std::size_t>(lattice_side * lattice_side), std::nullopt);
        if (!settings.geographic) return;
        const auto lo_c = first_column(key.first), top = north_row(key.second);
        for (std::int64_t i = 0; i < lattice_side; ++i)
            for (std::int64_t j = 0; j < lattice_side; ++j)
                lattice[static_cast<std::size_t>(i * lattice_side + j)] =
                    geo_exact({(lo_c + j * lattice_step) * spacing, (top - i * lattice_step) * spacing});
    };
    const auto geo_at = [&](const std::int64_t r, const std::int64_t c, const RoutePoint& point) -> std::optional<formats::GeoPoint> {
        const auto i = (std::min)(r / lattice_step, lattice_side - 2), j = (std::min)(c / lattice_step, lattice_side - 2);
        const auto& a = lattice[static_cast<std::size_t>(i * lattice_side + j)];
        const auto& b = lattice[static_cast<std::size_t>(i * lattice_side + j + 1)];
        const auto& d = lattice[static_cast<std::size_t>((i + 1) * lattice_side + j)];
        const auto& e = lattice[static_cast<std::size_t>((i + 1) * lattice_side + j + 1)];
        if (!a || !b || !d || !e || std::abs(a->longitude - e->longitude) > 1.0 || std::abs(b->longitude - d->longitude) > 1.0) return geo_exact(point);
        const double ty = static_cast<double>(r - i * lattice_step) / lattice_step, tx = static_cast<double>(c - j * lattice_step) / lattice_step;
        const auto mix = [&](const double pa, const double pb, const double pd, const double pe) {
            return (pa * (1.0 - tx) + pb * tx) * (1.0 - ty) + (pd * (1.0 - tx) + pe * tx) * ty;
        };
        return formats::GeoPoint{mix(a->latitude, b->latitude, d->latitude, e->latitude), mix(a->longitude, b->longitude, d->longitude, e->longitude)};
    };
    // The image's pixel of a sample (and its place on the globe).
    struct Place {
        double px = 0.0, py = 0.0;
        std::optional<formats::GeoPoint> geo;
    };
    const auto place_of = [&](const std::int64_t r, const std::int64_t c, const RoutePoint& point) -> std::optional<Place> {
        if (!settings.geographic) {
            const auto pixel = heightmap_pixel(settings, image, point);
            if (!pixel) return std::nullopt;
            return Place{pixel->first, pixel->second, std::nullopt};
        }
        const auto geo = geo_at(r, c, point);
        if (!geo || settings.east == settings.west || settings.north == settings.south) return std::nullopt;
        return Place{(geo->longitude - settings.west) / (settings.east - settings.west) * (image.width - 1.0),
                     (settings.north - geo->latitude) / (settings.north - settings.south) * (image.height - 1.0), geo};
    };
    const auto value_at = [&](const Place& place, const RoutePoint& point, const TerrainKey& key, const double before) -> std::optional<double> {
        const double px = place.px, py = place.py;
        constexpr double slack = 1e-6;
        if (px < -slack || py < -slack || px > image.width - 1.0 + slack || py > image.height - 1.0 + slack) return std::nullopt;
        // Only inside the box: the ground round it kept.
        if (settings.clip && (!place.geo || place.geo->latitude > settings.clip_north || place.geo->latitude < settings.clip_south
                              || place.geo->longitude < settings.clip_west || place.geo->longitude > settings.clip_east))
            return std::nullopt;
        const double v = settings.multiplier * sample_bicubic(image, px, py) + settings.offset;
        double weight = 1.0;
        if (feather > 0.0) {
            double edge = 0.0;
            if (settings.clip && place.geo) {
                constexpr double metres_a_degree = 111320.0;
                const double across = metres_a_degree * (std::max)(std::cos(place.geo->latitude * 3.14159265358979323846 / 180.0), 0.01);
                edge = (std::min)((std::min)(place.geo->latitude - settings.clip_south, settings.clip_north - place.geo->latitude) * metres_a_degree,
                                  (std::min)(place.geo->longitude - settings.clip_west, settings.clip_east - place.geo->longitude) * across);
            } else if (!chosen.empty()) {
                edge = std::numeric_limits<double>::max();
                if (const auto it = kept_beside.find(key); it != kept_beside.end())
                    for (const auto& [_, kept] : it->second) {
                        const double ex = (std::max)((std::max)(kept.west - point.x, point.x - kept.east), 0.0);
                        const double ez = (std::max)((std::max)(kept.south - point.z, point.z - kept.north), 0.0);
                        edge = (std::min)(edge, std::sqrt(ex * ex + ez * ez));
                    }
            } else {
                edge = (std::min)((std::min)(px, image.width - 1.0 - px) * metres_x, (std::min)(py, image.height - 1.0 - py) * metres_y);
            }
            weight = smooth_curve(std::clamp(edge / feather, 0.0, 1.0));
        }
        double target = v;
        switch (settings.blend) {
        case HeightmapBlend::replace: break;
        case HeightmapBlend::add: target = before + v; break;
        case HeightmapBlend::max: target = (std::max)(before, v); break;
        case HeightmapBlend::min: target = (std::min)(before, v); break;
        case HeightmapBlend::mask:
            if (!mask || mask->width < 1 || mask->height < 1) return std::nullopt;
            weight *= std::clamp(sample_bicubic(*mask, px * (mask->width - 1.0) / (image.width - 1.0), py * (mask->height - 1.0) / (image.height - 1.0)),
                                 0.0, 1.0);
            break;
        }
        return before + (target - before) * weight;
    };
    // Where there was no ground (a tile it made): the heightmap's heights as
    // they are, whatever the blending (nothing to add to, to take the higher
    // or lower of, or to mask), over the whole tile (past the image's edges
    // its edge pixels go on: no cliff down to a made tile's flat floor).
    // By tiles beside ground left as it is: within the feather of it, eased
    // from that ground's height at its nearest point (no cliff at the seam).
    const auto made_value = [&](const Place& place, const RoutePoint& point, const TerrainKey& key) -> std::optional<double> {
        const double px = std::clamp(place.px, 0.0, image.width - 1.0), py = std::clamp(place.py, 0.0, image.height - 1.0);
        const double v = settings.multiplier * sample_bicubic(image, px, py) + settings.offset;
        const auto it = kept_beside.find(key);
        if (it == kept_beside.end() || it->second.empty()) return v;
        double nearest = std::numeric_limits<double>::max();
        std::optional<double> ground;
        for (const auto& [other, kept] : it->second) {
            const RoutePoint p{std::clamp(point.x, kept.west, kept.east), std::clamp(point.z, kept.south, kept.north)};
            const double d = std::hypot(p.x - point.x, p.z - point.z);
            if (d >= nearest) continue;
            // That tile's own sample there (the shared edge's held by it too).
            const auto* tile = tiles_.loaded(other.first, other.second);
            if (!tile) continue;
            nearest = d;
            const auto column = std::clamp<std::int64_t>(std::llround((p.x - kept.west) / spacing), 0, cells);
            const auto row = std::clamp<std::int64_t>(std::llround((kept.north - p.z) / spacing), 0, cells);
            ground = tile->height(static_cast<std::uint32_t>(row), static_cast<std::uint32_t>(column));
        }
        if (!ground || nearest >= feather) return v;
        return *ground + (v - *ground) * smooth_curve(std::clamp(nearest / feather, 0.0, 1.0));
    };
    // An edge sample's height before from a holder that had ground (not a
    // made one); none: every holder made.
    const auto ground_before = [&](const std::int64_t column, const std::int64_t row) -> std::optional<double> {
        Holder h[4];
        const int n = holders(column, row, h);
        for (int i = 0; i < n; ++i) {
            const auto it = work_.find({h[i].tile_x, h[i].tile_z});
            if (it != work_.end()) {
                if (!it->second->made && it->second->have_heights)
                    return it->second->before_metres(static_cast<std::size_t>(h[i].r * samples + h[i].c));
                continue;
            }
            if (const auto* tile = tiles_.get(h[i].tile_x, h[i].tile_z))
                return tile->height(static_cast<std::uint32_t>(h[i].r), static_cast<std::uint32_t>(h[i].c));
        }
        return std::nullopt;
    };
    for (const auto& key : keys) {
        const auto it = work_.find(key);
        if (it == work_.end() || it->second->metres.empty()) continue;
        auto& w = *it->second;
        const auto lo_c = first_column(key.first), top = north_row(key.second);
        const bool made = w.made;
        make_lattice(key);
        const auto c0 = made ? std::int64_t{0} : (std::max)(box.c0 - lo_c, std::int64_t{0});
        const auto c1 = made ? cells : (std::min)(box.c1 - lo_c, cells);
        const auto r0 = made ? std::int64_t{0} : (std::max)(top - box.r1, std::int64_t{0});
        const auto r1 = made ? cells : (std::min)(top - box.r0, cells);
        for (auto r = r0; r <= r1; ++r) {
            const auto row = top - r;
            for (auto c = c0; c <= c1; ++c) {
                const auto column = lo_c + c;
                const RoutePoint point{column * spacing, row * spacing};
                const bool inside = column >= box.c0 && column <= box.c1 && row >= box.r0 && row <= box.r1;
                const bool edge = r == 0 || c == 0 || r == cells || c == cells;
                const auto place = place_of(r, c, point);
                if (edge) {
                    // Shared with a neighbour: from the ground there before
                    // (a holder that had it), into each (the edges stay equal).
                    if (const auto before = ground_before(column, row)) {
                        // Past the image: a made tile's edge meets the
                        // ground beside it as that ground is.
                        if (!inside) {
                            if (made) put(column, row, *before);
                            continue;
                        }
                        if (const auto v = place ? value_at(*place, point, key, *before) : std::nullopt) put(column, row, *v);
                        else if (made) put(column, row, *before);
                    } else if (made) {
                        if (const auto v = place ? made_value(*place, point, key) : std::nullopt) put(column, row, *v);
                    }
                    continue;
                }
                const auto i = static_cast<std::size_t>(r * samples + c);
                const auto v = !place ? std::nullopt : made ? made_value(*place, point, key) : value_at(*place, point, key, w.before_metres(i));
                if (v) {
                    w.metres[i] = static_cast<float>(*v);
                    w.samples_new.add(r, c);
                    w.samples_all.add(r, c);
                }
            }
        }
    }
    return true;
}

// The trash

namespace {

// Local time by a strftime format.
[[nodiscard]] std::string local_time(const char* format) {
    const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char text[64]{};
    std::strftime(text, sizeof text, format, &local);
    return text;
}

// A file's place in the project: relative, nothing going up out of it.
[[nodiscard]] bool inside_project(const std::string_view file) {
    if (file.empty() || file.front() == '/' || file.front() == '\\' || file.find(':') != std::string_view::npos) return false;
    std::size_t start = 0;
    while (true) {
        const auto end = file.find_first_of("/\\", start);
        const auto part = file.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
        if (part.empty() || part == "." || part == "..") return false;
        if (end == std::string_view::npos) return true;
        start = end + 1;
    }
}

// A file moved (renamed; across drives copied and deleted).
bool move_file(const fs::path& from, const fs::path& to, std::error_code& ec) {
    fs::create_directories(to.parent_path(), ec);
    ec.clear();
    fs::rename(from, to, ec);
    if (!ec) return true;
    std::error_code other;
    if (!fs::copy_file(from, to, fs::copy_options::none, other)) return false;
    fs::remove(from, other);
    if (other) {
        fs::remove(to, other);
        return false;
    }
    ec.clear();
    return true;
}

// The folders under `folder` left empty, and it, removed (the deepest first).
void remove_empty_folders(const fs::path& folder) {
    std::error_code ec;
    std::vector<fs::path> folders;
    for (auto it = fs::recursive_directory_iterator(folder, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        if (it->is_directory(ec)) folders.push_back(it->path());
    std::sort(folders.begin(), folders.end(), [](const fs::path& a, const fs::path& b) { return a.native().size() > b.native().size(); });
    for (const auto& f : folders) fs::remove(f, ec); // a folder with files in stays
    fs::remove(folder, ec);
}

// An item's folder is one of the project's trash.
[[nodiscard]] bool trash_item(const fs::path& project, const TrashedTile& item) {
    std::error_code ec;
    return !item.folder.empty() && fs::equivalent(item.folder.parent_path(), project / "Trash", ec);
}

} // namespace

std::optional<TrashedTile> move_to_trash(const fs::path& project, const TerrainKey& tile, const std::span<const std::string> files, std::string& error) {
    TrashedTile item{.tile = tile, .removed = local_time("%Y-%m-%d %H:%M:%S")};
    const auto base = local_time("%Y-%m-%d %H-%M-%S") + " " + key_name(tile);
    const auto trash = project / "Trash";
    std::error_code ec;
    auto folder = trash / core::utf8_path(base);
    for (int n = 2; fs::exists(folder, ec); ++n) folder = trash / core::utf8_path(base + " (" + std::to_string(n) + ")");
    fs::create_directories(folder, ec);
    if (ec) {
        error = "Trash/" + core::path_text(folder.filename()) + ": " + ec.message();
        return std::nullopt;
    }
    std::vector<std::string> moved;
    const auto undo = [&] {
        for (const auto& file : moved) {
            std::error_code back;
            (void)move_file(folder / core::utf8_path(file), project / core::utf8_path(file), back);
        }
        remove_empty_folders(folder);
    };
    for (const auto& file : files) {
        if (!inside_project(file)) {
            undo();
            error = file + ": not a file in the project";
            return std::nullopt;
        }
        if (!move_file(project / core::utf8_path(file), folder / core::utf8_path(file), ec)) {
            undo();
            error = file + ": cannot be moved to the trash (" + ec.message() + ")";
            return std::nullopt;
        }
        moved.push_back(file);
    }
    std::ostringstream text;
    text << "// openRTS: a tile the editor's \"Remove a tile\" took away (docs/editor.md, \"The trash\");\n"
         << "// the Ground window's trash puts its files back where they were.\n{\n"
         << "  format: \"openrts-trash/1\",\n"
         << "  tile: [" << tile.first << ", " << tile.second << "],\n"
         << "  removed: " << core::json5::quote(item.removed) << ",\n"
         << "  files: [\n";
    for (const auto& file : moved) text << "    " << core::json5::quote(file) << ",\n";
    text << "  ],\n}\n";
    if (!project::write_file_atomically(folder / trash_list_name, text.str())) {
        undo();
        error = "Trash/" + core::path_text(folder.filename()) + "/" + trash_list_name + ": cannot be written";
        return std::nullopt;
    }
    item.folder = folder;
    item.files = std::move(moved);
    return item;
}

std::vector<TrashedTile> trashed_tiles(const fs::path& project) {
    std::vector<TrashedTile> out;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(project / "Trash", ec)) {
        if (!entry.is_directory(ec)) continue;
        std::ifstream in(entry.path() / trash_list_name, std::ios::binary);
        if (!in) continue;
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const auto parsed = core::json5::parse(text);
        if (!parsed.ok() || !parsed.value->is_object()) continue;
        const auto& v = *parsed.value;
        const auto* format = v.find("format");
        const auto* tile = v.find("tile");
        const auto* files = v.find("files");
        if (!format || !format->is_string() || format->string != "openrts-trash/1" || !tile || !tile->is_array() || tile->items.size() != 2 ||
            !tile->items[0].is_number() || !tile->items[1].is_number() || !files || !files->is_array())
            continue;
        TrashedTile item{.folder = entry.path(),
                         .tile = {static_cast<std::int32_t>(tile->items[0].number), static_cast<std::int32_t>(tile->items[1].number)}};
        if (const auto* removed = v.find("removed"); removed && removed->is_string()) item.removed = removed->string;
        bool fine = true;
        for (const auto& file : files->items) {
            if (file.is_string() && inside_project(file.string)) item.files.push_back(file.string);
            else fine = false;
        }
        if (fine && !item.files.empty()) out.push_back(std::move(item));
    }
    std::sort(out.begin(), out.end(), [](const TrashedTile& a, const TrashedTile& b) {
        if (a.removed != b.removed) return a.removed > b.removed;
        return core::path_text(a.folder.filename()) > core::path_text(b.folder.filename());
    });
    return out;
}

bool restore_from_trash(const fs::path& project, const TrashedTile& item, std::string& error) {
    if (!trash_item(project, item)) {
        error = "not in the project's trash";
        return false;
    }
    std::error_code ec;
    for (const auto& file : item.files) {
        if (!inside_project(file)) {
            error = file + ": not a file in the project";
            return false;
        }
        if (fs::exists(project / core::utf8_path(file), ec)) {
            error = file + ": there is such a file in the project again";
            return false;
        }
        if (!fs::is_regular_file(item.folder / core::utf8_path(file), ec)) {
            error = file + ": missing from the trash";
            return false;
        }
    }
    std::vector<std::string> moved;
    for (const auto& file : item.files) {
        if (!move_file(item.folder / core::utf8_path(file), project / core::utf8_path(file), ec)) {
            error = file + ": cannot be put back (" + ec.message() + ")";
            for (const auto& back : moved) {
                std::error_code again;
                (void)move_file(project / core::utf8_path(back), item.folder / core::utf8_path(back), again);
            }
            return false;
        }
        moved.push_back(file);
    }
    fs::remove(item.folder / trash_list_name, ec);
    remove_empty_folders(item.folder);
    return true;
}

bool delete_from_trash(const fs::path& project, const TrashedTile& item, std::string& error) {
    if (!trash_item(project, item)) {
        error = "not in the project's trash";
        return false;
    }
    std::error_code ec;
    fs::remove_all(item.folder, ec);
    if (ec) {
        error = core::path_text(item.folder.filename()) + ": " + ec.message();
        return false;
    }
    return true;
}

// A new tile's cover

std::string GroundCover::key() const {
    if (layer) return "layer|" + core::fold_case(layer->material) + "|" + core::json5::number(layer->tiling);
    if (!shader) return {};
    std::string out = "msts|" + core::fold_case(shader->name);
    for (const auto& texture : shader->textures) out += "|" + core::fold_case(texture);
    return out;
}

std::string GroundCover::name() const {
    if (layer) return layer->material;
    if (shader && !shader->textures.empty()) return shader->textures.front();
    return {};
}

GroundCover texture_cover(const std::string& texture, const std::string& microtexture) {
    GroundCover cover;
    if (texture.empty()) return cover;
    cover.shader = formats::TerrainShader{.name = "DetailTerrain", .textures = {texture, microtexture.empty() ? "microtex.ace" : microtexture}};
    // MSTS's own: a repeat a patch (16 of its 8 m samples).
    cover.patch.factor_y = 99.481255f;
    cover.patch.u0 = cover.patch.v0 = 0.0001f;
    cover.patch.du_dx = cover.patch.dv_dz = 0.0625f;
    cover.patch.error_bias = 1.0f;
    return cover;
}

namespace {

// The grounds along a tile's side and how much of it each covers (cells, every 4th counted).
std::map<std::string, std::pair<double, GroundCover>> edge_grounds(const assets::TerrainTile& tile, const int dx, const int dz) {
    constexpr std::int64_t band = 64; // 128 m: a patch
    const std::int64_t r0 = dz < 0 ? cells - band : 0, r1 = dz > 0 ? band : cells;
    const std::int64_t c0 = dx > 0 ? cells - band : 0, c1 = dx < 0 ? band : cells;
    const auto pps = static_cast<std::int64_t>(tile.patches_per_side);
    const bool patches = pps > 0 && tile.patches.size() == static_cast<std::size_t>(pps * pps);
    const auto layers = (std::min)(tile.layers.size(), assets::terrain_max_layers);
    const bool unweighted = tile.weights[0].empty() && tile.weights[1].empty();
    constexpr auto map_size = static_cast<std::size_t>(cells * cells * 4);
    std::map<std::string, std::pair<double, GroundCover>> out;
    const auto add = [&](GroundCover cover, const double share) {
        auto key = cover.key();
        auto [it, fresh] = out.try_emplace(std::move(key), 0.0, std::move(cover));
        it->second.first += share;
    };
    for (std::int64_t r = r0; r < r1; r += 4)
        for (std::int64_t c = c0; c < c1; c += 4) {
            double painted = 0.0;
            for (std::size_t i = 0; i < layers; ++i) {
                double weight = 0.0;
                if (unweighted) weight = i == 0 ? 1.0 : 0.0;
                else if (const auto& map = tile.weights[i / 4]; map.size() == map_size)
                    weight = map[static_cast<std::size_t>((r * cells + c) * 4) + i % 4] / 255.0;
                if (weight <= 0.0) continue;
                painted += weight;
                add(GroundCover{.layer = tile.layers[i]}, weight);
            }
            const double rest = 1.0 - (std::min)(painted, 1.0);
            if (!patches || rest <= 0.0) continue;
            const auto& patch = tile.patches[static_cast<std::size_t>((r * pps / cells) * pps + c * pps / cells)];
            if (patch.shader_index >= tile.patch_shaders.size()) continue;
            add(GroundCover{.shader = tile.patch_shaders[patch.shader_index], .patch = patch}, rest);
        }
    return out;
}

} // namespace

GroundCover edge_cover(const assets::TerrainTile& tile, const int dx, const int dz) {
    const auto grounds = edge_grounds(tile, dx, dz);
    const std::pair<double, GroundCover>* best = nullptr;
    for (const auto& [key, ground] : grounds)
        if (!best || ground.first > best->first) best = &ground;
    return best ? best->second : GroundCover{};
}

void cover_tile(assets::TerrainTile& tile, const GroundCover& cover) {
    tile.layers.clear();
    tile.weights = {};
    tile.patch_shaders.clear();
    tile.patches.clear();
    tile.patches_per_side = 0;
    if (cover.layer) {
        tile.layers.push_back(*cover.layer);
        return;
    }
    if (!cover.shader) return;
    constexpr std::uint32_t per_side = 16;
    constexpr double patch_size = tile_size / per_side; // 128 m
    constexpr std::uint32_t patch_cells = assets::terrain_cells / per_side;
    tile.patch_shaders.push_back(*cover.shader);
    tile.patches_per_side = per_side;
    tile.patches.reserve(per_side * per_side);
    for (std::uint32_t row = 0; row < per_side; ++row)
        for (std::uint32_t column = 0; column < per_side; ++column) {
            auto patch = cover.patch;
            patch.flags = 0; // no water
            patch.shader_index = 0;
            patch.centre[0] = static_cast<float>((column + 0.5) * patch_size);
            patch.centre[2] = static_cast<float>(-(row + 0.5) * patch_size);
            patch.centre[1] = tile.heights.empty() ? 0.0f : tile.height(row * patch_cells + patch_cells / 2, column * patch_cells + patch_cells / 2);
            tile.patches.push_back(patch);
        }
}

// Adding and removing tiles

namespace {

// A free edge (no ground across it) eased from a corner held by ground to
// the height given, over this many samples (a quarter of the tile).
constexpr double ease_samples = static_cast<double>(cells) / 4.0;
// The tiles made together are worked out as one grid up to this many
// samples (2049 x 2049: four tiles at 2 m, 32 x 32 at 64 m), then each
// tile on its own, the edges they share from that grid.
constexpr std::int64_t most_fill_samples = 2049 * 2049;

[[nodiscard]] std::int64_t floor_mod(const std::int64_t a, const std::int64_t b) {
    return a - floor_div(a, b) * b;
}

// A grid of the route's samples every `stride`, its north-west one at
// (column0, row0): each held (its height given), relaxed (worked out) or
// outside (no tile being made holds it).
struct FillGrid {
    enum : std::uint8_t { outside = 0, held = 1, relaxed = 2 };
    std::int64_t column0 = 0, row0 = 0, stride = 1;
    std::int64_t width = 0, height = 0;
    std::vector<float> values;
    std::vector<std::uint8_t> kinds;
    [[nodiscard]] std::size_t index(const std::int64_t i, const std::int64_t j) const { return static_cast<std::size_t>(j * width + i); }
    [[nodiscard]] std::int64_t column(const std::int64_t i) const { return column0 + i * stride; }
    [[nodiscard]] std::int64_t row(const std::int64_t j) const { return row0 - j * stride; }
};

// Laplace's equation over the relaxed samples (each the mean of its four
// neighbours): red-black over-relaxation till no sample moves `tolerance`
// metres in a sweep. A relaxed sample is never on the grid's border (the
// tiles' outer edges are held).
void relax(FillGrid& g, const double tolerance) {
    std::vector<std::size_t> red, black;
    for (std::int64_t j = 1; j + 1 < g.height; ++j)
        for (std::int64_t i = 1; i + 1 < g.width; ++i) {
            const auto k = g.index(i, j);
            if (g.kinds[k] == FillGrid::relaxed) ((i + j) & 1 ? black : red).push_back(k);
        }
    if (red.empty() && black.empty()) return;
    const double side = static_cast<double>((std::max)(g.width, g.height) - 1);
    const double omega = (std::min)(2.0 / (1.0 + std::sin(3.141592653589793 / (std::max)(side, 2.0))), 1.9);
    const int most = side <= 128.0 ? static_cast<int>(4.0 * side) + 40 : 300;
    auto& v = g.values;
    const auto w = static_cast<std::size_t>(g.width);
    for (int sweep = 0; sweep < most; ++sweep) {
        double moved = 0.0;
        for (const auto* list : {&red, &black})
            for (const auto k : *list) {
                const double d = 0.25 * (static_cast<double>(v[k - 1]) + v[k + 1] + v[k - w] + v[k + w]) - v[k];
                v[k] = static_cast<float>(v[k] + omega * d);
                moved = (std::max)(moved, std::abs(d));
            }
        if (moved < tolerance) break;
    }
}

// The coarser grid (the same corner, twice the stride) brought to the
// finer one's relaxed samples, bilinearly.
void prolong(const FillGrid& coarse, FillGrid& fine) {
    const auto at = [&](const std::int64_t i, const std::int64_t j) { return static_cast<double>(coarse.values[coarse.index(i, j)]); };
    for (std::int64_t j = 0; j < fine.height; ++j)
        for (std::int64_t i = 0; i < fine.width; ++i) {
            const auto k = fine.index(i, j);
            if (fine.kinds[k] != FillGrid::relaxed) continue;
            const auto i0 = i / 2, j0 = j / 2;
            double value = at(i0, j0);
            if ((i & 1) && (j & 1)) value = 0.25 * (at(i0, j0) + at(i0 + 1, j0) + at(i0, j0 + 1) + at(i0 + 1, j0 + 1));
            else if (i & 1) value = 0.5 * (at(i0, j0) + at(i0 + 1, j0));
            else if (j & 1) value = 0.5 * (at(i0, j0) + at(i0, j0 + 1));
            fine.values[k] = static_cast<float>(value);
        }
}

// Catmull-Rom between p1 (t 0) and p2 (t 1).
[[nodiscard]] double catmull_rom(const double p0, const double p1, const double p2, const double p3, const double t) {
    return p1 + 0.5 * t * (p2 - p0 + t * (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3 + t * (3.0 * (p1 - p2) + p3 - p0)));
}

} // namespace

bool TerrainEdit::add_tiles(const std::span<const TerrainKey> keys, const double height, std::string& error, const GroundCover& fallback) {
    // The places to make: no ground there, not touched by this edit.
    std::vector<TerrainKey> make;
    for (const auto& key : keys) {
        if (std::find(make.begin(), make.end(), key) != make.end() || work_.contains(key)) continue;
        if (tiles_.shared(key.first, key.second) || tiles_.files_kept(key.first, key.second)) continue;
        make.push_back(key);
    }
    if (make.empty()) {
        error = "every tile asked for has ground already";
        return false;
    }
    if (make.size() > most_added_tiles) {
        error = std::to_string(make.size()) + " tiles at once, more than " + std::to_string(most_added_tiles);
        return false;
    }
    std::int32_t tx0 = make.front().first, tx1 = tx0, tz0 = make.front().second, tz1 = tz0;
    for (const auto& [x, z] : make) {
        tx0 = (std::min)(tx0, x), tx1 = (std::max)(tx1, x);
        tz0 = (std::min)(tz0, z), tz1 = (std::max)(tz1, z);
    }
    const std::int64_t across = static_cast<std::int64_t>(tx1) - tx0 + 1, down = static_cast<std::int64_t>(tz1) - tz0 + 1;
    if (across > widest_added || down > widest_added) {
        error = "the tiles spread over more than " + std::to_string(widest_added) + " tiles a side";
        return false;
    }

    // The tiles round them (a tile's margin): new, with ground (read when
    // first asked; those read only for this forgotten after), or none.
    const std::int64_t margin_x = tx0 - 1, margin_z = tz0 - 1, margin_w = across + 2;
    struct Around {
        bool made = false;
        bool asked = false;
        bool was_held = false; // in memory before this
        std::shared_ptr<assets::TerrainTile> ground;
        std::shared_ptr<assets::TerrainTile> new_tile; // made by this call (its edges exact for the next)
    };
    std::vector<Around> around(static_cast<std::size_t>(margin_w * (down + 2)));
    Around beyond{.asked = true}; // (never asked for: every sample's tiles are within the margin)
    const auto slot = [&](const std::int32_t x, const std::int32_t z) -> Around& {
        if (x < margin_x || x >= margin_x + margin_w || z < margin_z || z >= margin_z + down + 2) return beyond;
        return around[static_cast<std::size_t>((z - margin_z) * margin_w + (x - margin_x))];
    };
    for (const auto& [x, z] : make) slot(x, z).made = true;
    const auto ground_of = [&](const std::int32_t x, const std::int32_t z) -> const assets::TerrainTile* {
        auto& a = slot(x, z);
        if (a.made) return nullptr;
        if (!a.asked) {
            a.asked = true;
            a.was_held = tiles_.held(x, z).has_value();
            a.ground = tiles_.shared(x, z);
        }
        return a.ground.get();
    };
    // A sample's height from a tile with ground holding it.
    const auto ground_sample = [&](const std::int64_t column, const std::int64_t row) -> std::optional<double> {
        Holder h[4];
        const int n = holders(column, row, h);
        for (int k = 0; k < n; ++k)
            if (const auto* tile = ground_of(h[k].tile_x, h[k].tile_z))
                return tile->height(static_cast<std::uint32_t>(h[k].r), static_cast<std::uint32_t>(h[k].c));
        return std::nullopt;
    };
    std::map<std::pair<std::int64_t, std::int64_t>, std::optional<double>> corners;
    const auto corner_ground = [&](const std::int64_t column, const std::int64_t row) {
        const auto [it, fresh] = corners.try_emplace({column, row});
        if (fresh) it->second = ground_sample(column, row);
        return it->second;
    };
    // A sample on an edge with no ground across it: the height given, eased
    // from its edge's corners held by ground.
    const auto free_value = [&](const std::int64_t column, const std::int64_t row) {
        const bool vertical = floor_mod(column + half, cells) == 0, horizontal = floor_mod(row + half, cells) == 0;
        if (vertical == horizontal) return height; // a corner
        double value = height;
        const auto ease = [&](const std::optional<double> end, const std::int64_t distance) {
            if (end) value += (*end - height) * smooth_curve(std::clamp(1.0 - static_cast<double>(distance) / ease_samples, 0.0, 1.0));
        };
        if (vertical) {
            const auto tz = floor_div(row + half, cells);
            for (const auto end : {tz * cells - half, tz * cells + half}) ease(corner_ground(column, end), std::abs(row - end));
        } else {
            const auto tx = floor_div(column + half, cells);
            for (const auto end : {tx * cells - half, tx * cells + half}) ease(corner_ground(end, row), std::abs(column - end));
        }
        return value;
    };
    // A sample: outside (no new tile holds it), held (by ground, or on a
    // free edge), or relaxed (only new tiles hold it).
    const auto classify = [&](const std::int64_t column, const std::int64_t row, std::uint8_t& kind, float& value) {
        Holder h[4];
        const int n = holders(column, row, h);
        int fresh = 0;
        for (int k = 0; k < n; ++k)
            if (slot(h[k].tile_x, h[k].tile_z).made) ++fresh;
        if (fresh == 0) {
            kind = FillGrid::outside;
            return;
        }
        for (int k = 0; k < n; ++k)
            if (const auto* tile = ground_of(h[k].tile_x, h[k].tile_z)) {
                kind = FillGrid::held;
                value = tile->height(static_cast<std::uint32_t>(h[k].r), static_cast<std::uint32_t>(h[k].c));
                return;
            }
        if (fresh == n) {
            kind = FillGrid::relaxed;
            return;
        }
        kind = FillGrid::held;
        value = static_cast<float>(free_value(column, row));
    };
    constexpr double tolerance = 0.0005; // m a sweep
    const auto fill = [&](FillGrid& g, const FillGrid* coarser, const std::function<std::optional<float>(std::int64_t, std::int64_t)>& edge) {
        const auto count = static_cast<std::size_t>(g.width * g.height);
        g.values.assign(count, static_cast<float>(height));
        g.kinds.assign(count, FillGrid::outside);
        for (std::int64_t j = 0; j < g.height; ++j)
            for (std::int64_t i = 0; i < g.width; ++i) {
                const auto k = g.index(i, j);
                const bool border = i == 0 || j == 0 || i + 1 == g.width || j + 1 == g.height;
                classify(g.column(i), g.row(j), g.kinds[k], g.values[k]);
                // A tile's own grid: its edges shared with other new tiles held
                // as the tiles' grid together had them.
                if (edge && border && g.kinds[k] == FillGrid::relaxed)
                    if (const auto v = edge(g.column(i), g.row(j))) {
                        g.kinds[k] = FillGrid::held;
                        g.values[k] = *v;
                    }
            }
        if (coarser) prolong(*coarser, g);
        relax(g, tolerance);
    };

    // All of them as one grid, coarse to fine, as fine as fits.
    std::int64_t top = cells;
    while (top > 1 && (across * top + 1) * (down * top + 1) > most_fill_samples) top /= 2;
    FillGrid together;
    for (std::int64_t n = 1; n <= top; n *= 2) {
        FillGrid g;
        g.column0 = first_column(tx0);
        g.row0 = north_row(tz1);
        g.stride = cells / n;
        g.width = across * n + 1;
        g.height = down * n + 1;
        fill(g, n > 1 ? &together : nullptr, {});
        together = std::move(g);
    }
    // An edge two new tiles share, from that grid (along it, Catmull-Rom
    // within the edge: the same for both tiles).
    const auto shared_edge = [&](const std::int64_t column, const std::int64_t row) -> std::optional<float> {
        const auto& u = together;
        const bool vertical = floor_mod(column + half, cells) == 0, horizontal = floor_mod(row + half, cells) == 0;
        const auto value = [&](const std::int64_t i, const std::int64_t j) { return static_cast<double>(u.values[u.index(i, j)]); };
        if (vertical && horizontal) return static_cast<float>(value((column - u.column0) / u.stride, (u.row0 - row) / u.stride));
        const auto per_tile = cells / u.stride;
        if (vertical) {
            const auto i = (column - u.column0) / u.stride;
            const auto tz = floor_div(row + half, cells);
            const auto ja = (u.row0 - (tz * cells + half)) / u.stride; // its north end
            const double fj = static_cast<double>(u.row0 - row) / static_cast<double>(u.stride);
            const auto j1 = static_cast<std::int64_t>(std::floor(fj));
            const auto at = [&](const std::int64_t j) { return value(i, std::clamp(j, ja, ja + per_tile)); };
            return static_cast<float>(catmull_rom(at(j1 - 1), at(j1), at(j1 + 1), at(j1 + 2), fj - static_cast<double>(j1)));
        }
        if (!horizontal) return std::nullopt;
        const auto j = (u.row0 - row) / u.stride;
        const auto tx = floor_div(column + half, cells);
        const auto ia = (tx * cells - half - u.column0) / u.stride; // its west end
        const double fi = static_cast<double>(column - u.column0) / static_cast<double>(u.stride);
        const auto i1 = static_cast<std::int64_t>(std::floor(fi));
        const auto at = [&](const std::int64_t i) { return value(std::clamp(i, ia, ia + per_tile), j); };
        return static_cast<float>(catmull_rom(at(i1 - 1), at(i1), at(i1 + 1), at(i1 + 2), fi - static_cast<double>(i1)));
    };

    // Along an edge shared with ground the surface leaves at the ground's
    // slope (over 4 samples, 8 m: a converted tile's cell, as its light is
    // worked out), bent back to Laplace's over `bend` samples: no crease at
    // the edge. The slopes' gap smoothed along the edge (the ground's
    // centimetres would ripple far into the tile); not at the edge's ends
    // (held by other edges): faded in over `end_fade` samples from them.
    constexpr std::int64_t bend = 256, slope_span = 4, end_fade = 128, gap_reach = 16;
    static constexpr int sides[4][2] = {{-1, 0}, {1, 0}, {0, 1}, {0, -1}};
    static constexpr int corner_sides[4][2] = {{-1, 1}, {1, 1}, {1, -1}, {-1, -1}};
    const auto carry_slopes = [&](FillGrid& g, const std::int32_t x, const std::int32_t z) {
        for (const auto& side : sides) {
            const int ox = side[0], oz = side[1];
            const auto* ground = ground_of(x + ox, z + oz);
            if (!ground) continue;
            // (t along the edge, d in from it): the new tile's sample; the
            // ground's k out from the edge.
            const auto at = [&](const std::int64_t t, const std::int64_t d) -> float& {
                const auto c = ox < 0 ? d : ox > 0 ? cells - d : t;
                const auto r = oz > 0 ? d : oz < 0 ? cells - d : t;
                return g.values[g.index(c, r)];
            };
            const auto beyond = [&](const std::int64_t t, const std::int64_t k) {
                const auto c = ox < 0 ? cells - k : ox > 0 ? k : t;
                const auto r = oz > 0 ? cells - k : oz < 0 ? k : t;
                return static_cast<double>(ground->height(static_cast<std::uint32_t>(r), static_cast<std::uint32_t>(c)));
            };
            std::vector<double> gaps(static_cast<std::size_t>(samples), 0.0), smoothed(gaps.size(), 0.0);
            for (std::int64_t t = 0; t <= cells; ++t) {
                const double edge = at(t, 0);
                const double ground_slope = (edge - beyond(t, slope_span)) / slope_span; // a sample, inwards
                const double surface_slope = (at(t, slope_span) - edge) / slope_span;
                gaps[static_cast<std::size_t>(t)] = ground_slope - surface_slope;
            }
            // A box twice over (a tent) along the edge, its ends held.
            for (int pass = 0; pass < 2; ++pass) {
                for (std::int64_t t = 0; t <= cells; ++t) {
                    double sum = 0.0;
                    for (std::int64_t k = -gap_reach; k <= gap_reach; ++k) sum += gaps[static_cast<std::size_t>(std::clamp(t + k, std::int64_t{0}, cells))];
                    smoothed[static_cast<std::size_t>(t)] = sum / static_cast<double>(2 * gap_reach + 1);
                }
                gaps.swap(smoothed);
            }
            for (std::int64_t t = 1; t < cells; ++t) {
                const double fade_in = smooth_curve(std::clamp(static_cast<double>((std::min)(t, cells - t)) / end_fade, 0.0, 1.0));
                const double gap = gaps[static_cast<std::size_t>(t)] * fade_in;
                if (gap == 0.0) continue;
                for (std::int64_t d = 1; d < bend; ++d) {
                    const double back = 1.0 - static_cast<double>(d) / bend;
                    at(t, d) += static_cast<float>(gap * static_cast<double>(d) * back * back);
                }
            }
        }
    };

    std::vector<std::shared_ptr<assets::TerrainTile>> made_tiles;
    for (const auto& [x, z] : make) {
        // Its grid: from the one of them all, on to 2 m alone.
        FillGrid g;
        g.column0 = first_column(x);
        g.row0 = north_row(z);
        g.stride = cells / top;
        g.width = g.height = top + 1;
        const auto count = static_cast<std::size_t>(g.width * g.height);
        g.values.resize(count);
        g.kinds.resize(count);
        const auto i0 = (g.column0 - together.column0) / together.stride, j0 = (together.row0 - g.row0) / together.stride;
        for (std::int64_t j = 0; j < g.height; ++j)
            for (std::int64_t i = 0; i < g.width; ++i) {
                g.values[g.index(i, j)] = together.values[together.index(i0 + i, j0 + j)];
                g.kinds[g.index(i, j)] = together.kinds[together.index(i0 + i, j0 + j)];
            }
        for (std::int64_t n = top * 2; n <= cells; n *= 2) {
            FillGrid finer;
            finer.column0 = g.column0;
            finer.row0 = g.row0;
            finer.stride = cells / n;
            finer.width = finer.height = n + 1;
            fill(finer, &g, shared_edge);
            g = std::move(finer);
        }
        carry_slopes(g, x, z);
        // Its edges with the tiles made before it as those have them (the
        // same metres, the same steps: exactly equal).
        for (std::int64_t r = 0; r <= cells; ++r)
            for (std::int64_t c = 0; c <= cells; ++c) {
                if (r != 0 && c != 0 && r != cells && c != cells) {
                    c = cells - 1;
                    continue;
                }
                Holder h[4];
                const int n = holders(g.column0 + c, g.row0 - r, h);
                for (int k = 0; k < n; ++k) {
                    const auto& other = slot(h[k].tile_x, h[k].tile_z).new_tile;
                    if (!other) continue;
                    g.values[g.index(c, r)] = other->height(static_cast<std::uint32_t>(h[k].r), static_cast<std::uint32_t>(h[k].c));
                    break;
                }
            }
        auto tile = std::make_shared<assets::TerrainTile>(assets::flat_terrain_tile(x, z, height));
        // The floor and the step from its heights, the neighbours' edges
        // among them: whole centimetres stay whole (1 cm steps while they
        // span 655 m or less).
        assets::set_terrain_heights(*tile, g.values);
        tile->tile_x = x;
        tile->tile_z = z;
        slot(x, z).new_tile = tile;
        made_tiles.push_back(std::move(tile));
    }

    // Their cover: the ground most of the edges they share with ground
    // have (by how much of each edge's band it covers; the corners' only
    // with no edge shared), else the nearest new tile's that has one, else
    // the fallback.
    std::map<TerrainKey, GroundCover> chosen;
    const auto vote = [&](const std::int32_t x, const std::int32_t z, const int (&offsets)[4][2], const bool new_ones) -> std::optional<GroundCover> {
        std::map<std::string, std::pair<double, GroundCover>> votes;
        for (const auto& [ox, oz] : offsets) {
            const auto nx = x + ox, nz = z + oz;
            if (new_ones) {
                if (!slot(nx, nz).made) continue;
                const auto it = chosen.find({nx, nz});
                if (it == chosen.end() || it->second.empty()) continue;
                auto [v, fresh] = votes.try_emplace(it->second.key(), 0.0, it->second);
                v->second.first += 1.0;
                continue;
            }
            const auto* tile = ground_of(nx, nz);
            if (!tile) continue;
            const auto grounds = edge_grounds(*tile, -ox, -oz);
            double total = 0.0;
            for (const auto& [key, ground] : grounds) total += ground.first;
            for (const auto& [key, ground] : grounds) {
                auto [v, fresh] = votes.try_emplace(key, 0.0, ground.second);
                v->second.first += ground.first / total;
            }
        }
        const std::pair<double, GroundCover>* best = nullptr;
        for (const auto& [key, v] : votes)
            if (!best || v.first > best->first) best = &v;
        if (!best) return std::nullopt;
        return best->second;
    };
    for (const auto& [x, z] : make) {
        auto cover = vote(x, z, sides, false);
        if (!cover) cover = vote(x, z, corner_sides, false);
        if (cover) chosen[{x, z}] = std::move(*cover);
    }
    for (bool more = true; more;) {
        more = false;
        std::vector<std::pair<TerrainKey, GroundCover>> next;
        for (const auto& [x, z] : make) {
            if (chosen.contains({x, z})) continue;
            auto cover = vote(x, z, sides, true);
            if (!cover) cover = vote(x, z, corner_sides, true);
            if (cover) next.emplace_back(TerrainKey{x, z}, std::move(*cover));
        }
        for (auto& [key, cover] : next) chosen[key] = std::move(cover);
        more = !next.empty();
    }

    for (auto& tile : made_tiles) {
        const auto x = tile->tile_x, z = tile->tile_z;
        const auto found = chosen.find({x, z});
        const bool beside = found != chosen.end();
        const auto& cover = beside ? found->second : fallback;
        cover_tile(*tile, cover);
        made_covers_[{x, z}] = MadeCover{.name = cover.name(), .from_beside = beside};
        const bool was_unsaved = tiles_.is_changed(x, z);
        const bool was_cleared = tiles_.cleared(x, z);
        tiles_.put(std::move(tile), was_cleared);
        if (auto* w = work(x, z, false, false)) {
            w->made = true;
            w->was_unsaved = was_unsaved;
            w->was_cleared = was_cleared;
            w->whole_new = true;
        }
    }
    // The ground read only to stitch to: not kept (a brush reads it again).
    for (std::int64_t z = margin_z; z < margin_z + down + 2; ++z)
        for (std::int64_t x = margin_x; x < margin_x + margin_w; ++x) {
            const auto& a = slot(static_cast<std::int32_t>(x), static_cast<std::int32_t>(z));
            if (a.asked && !a.made && !a.was_held) tiles_.forget(static_cast<std::int32_t>(x), static_cast<std::int32_t>(z));
        }
    ++dabs_;
    return true;
}

bool TerrainEdit::remove_tile(const std::int32_t tile_x, const std::int32_t tile_z, std::string& error) {
    const TerrainKey key{tile_x, tile_z};
    if (work_.contains(key)) {
        error = "the tile is being changed by this edit";
        return false;
    }
    if (!tiles_.shared(tile_x, tile_z)) {
        error = "no ground there";
        return false;
    }
    const bool was_unsaved = tiles_.is_changed(tile_x, tile_z);
    const bool was_cleared = tiles_.files_removed(tile_x, tile_z);
    auto* w = work(tile_x, tile_z, false, false);
    if (!w) {
        error = "no ground there";
        return false;
    }
    w->removed = true;
    w->was_unsaved = was_unsaved;
    w->was_cleared = was_cleared;
    tiles_.remove(tile_x, tile_z, true);
    finished_.push_back({.tile = key, .removed = true});
    ++dabs_;
    return true;
}

bool TerrainEdit::fill_tile(const std::int32_t tile_x, const std::int32_t tile_z, const assets::TerrainLayer& layer, std::string& error) {
    auto* w = work(tile_x, tile_z, false, true);
    if (!w) {
        error = "no ground there";
        return false;
    }
    auto& tile = *w->tile;
    if (tile.layers.size() != 1 || !(tile.layers.front() == layer)) {
        tile.layers.assign(1, layer);
        w->layers_changed = true;
    }
    // No maps: the one layer all over already.
    bool weighed = false;
    for (std::size_t k = 0; k < 2; ++k)
        for (std::size_t i = 0; i < tile.weights[k].size(); ++i) {
            const std::uint8_t full = k == 0 && i % 4 == 0 ? 255 : 0;
            weighed = weighed || tile.weights[k][i] != full;
            tile.weights[k][i] = full;
        }
    if (weighed)
        for (const auto corner : {std::int64_t{0}, cells - 1}) {
            w->cells_all.add(corner, corner);
            w->cells_new.add(corner, corner);
        }
    w->whole_new = weighed || w->layers_changed;
    ++dabs_;
    return true;
}

std::size_t TerrainEdit::made_tiles() const {
    return static_cast<std::size_t>(std::count_if(work_.begin(), work_.end(), [](const auto& entry) { return entry.second->made; }));
}

std::size_t TerrainEdit::removed_tiles() const {
    return static_cast<std::size_t>(std::count_if(work_.begin(), work_.end(), [](const auto& entry) { return entry.second->removed; }));
}

} // namespace openrts::editor
