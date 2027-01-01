// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "scatter.hpp"

#include "slow_copy.hpp"

#include <openrts/assets/route_content.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/hash.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/files.hpp>
#include <openrts/track/attach.hpp>
#include <openrts/track/items.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <iterator>
#include <optional>
#include <system_error>
#include <unordered_set>

namespace openrts::editor {

namespace fs = std::filesystem;
using ui::tr;
using ui::trf;

namespace {

constexpr double tile_size = formats::route_tile_size;
// A tile's instances by squares of 16 m.
constexpr int bucket_count = 128;
constexpr double bucket_size = tile_size / bucket_count;
// A square's place for an instance: within this share of its side round
// its middle, so two neighbours' are never nearer than the gap below.
constexpr double square_jitter = 0.6;
// No instance nearer to one already there than this share of the square.
constexpr double square_gap = 0.4;
// A circle's rim thins from this share of the radius out.
constexpr double rim_from = 0.75;
// The thickets' and clearings' size (m) and octaves.
constexpr double clearing_size = 80.0;
constexpr int clearing_octaves = 3;
// The track's paths sampled this far apart, in squares of this side.
constexpr double mask_step = 8.0;
constexpr double mask_cell = 32.0;

[[nodiscard]] std::uint64_t mixed(std::uint64_t x) noexcept {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

// A square's own numbers, 0..1: by the seed, the square and which number.
[[nodiscard]] double square_number(const std::uint32_t seed, const std::int64_t i, const std::int64_t j, const std::uint32_t which) noexcept {
    const auto h = mixed(mixed(mixed(std::uint64_t{seed} << 32 | which) ^ static_cast<std::uint64_t>(i))
                         ^ (static_cast<std::uint64_t>(j) * 0x9E3779B97F4A7C15ull));
    return static_cast<double>(h >> 11) * (1.0 / 9007199254740992.0);
}

[[nodiscard]] std::uint64_t square_key(const std::int64_t i, const std::int64_t j) noexcept {
    return static_cast<std::uint64_t>(static_cast<std::uint32_t>(i)) << 32 | static_cast<std::uint32_t>(j);
}

[[nodiscard]] ScatterField::TileKey tile_of(const double x, const double z) {
    return {static_cast<std::int32_t>(std::floor((x + tile_size * 0.5) / tile_size)),
            static_cast<std::int32_t>(std::floor((z + tile_size * 0.5) / tile_size))};
}

[[nodiscard]] int bucket_of(const double local) noexcept {
    return std::clamp(static_cast<int>(std::floor((local + tile_size * 0.5) / bucket_size)), 0, bucket_count - 1);
}

// The squares' side for a density (instances on 100 square metres).
[[nodiscard]] double square_side(const double density) noexcept {
    return 10.0 / std::sqrt(std::clamp(density, scatter_least_density, scatter_most_density));
}

// How much of a place's squares are planted: 1 in a thicket, 0 in a clearing.
[[nodiscard]] double thicket(const ScatterBrush& brush, const double x, const double z) noexcept {
    const double c = std::clamp(brush.clearings, 0.0, 1.0);
    if (c <= 0.0) return 1.0;
    const double t = 0.5 + 0.5 * fbm_noise(brush.seed * 2654435761u + 17u, x, z, clearing_size, clearing_octaves);
    return std::clamp((t - 0.45 * c) / 0.3, 0.0, 1.0);
}

// The models' shares summed up to 1 in their order (none: no model has a share).
[[nodiscard]] std::vector<double> summed_shares(const ScatterBrush& brush) {
    double sum = 0.0;
    for (const auto& model : brush.models) sum += (std::max)(0.0, model.share);
    std::vector<double> out;
    if (!(sum > 0.0)) return out;
    double so_far = 0.0;
    for (const auto& model : brush.models) {
        so_far += (std::max)(0.0, model.share);
        out.push_back(so_far / sum);
    }
    return out;
}

// The model a square's number (0..1) picks.
[[nodiscard]] std::size_t picked(const std::vector<double>& shares, const double number) noexcept {
    std::size_t m = 0;
    while (m + 1 < shares.size() && number >= shares[m]) ++m;
    return m;
}

[[nodiscard]] std::vector<formats::WorldObjectPlacement> placements_of(const assets::ScatterTile& tile) {
    std::vector<formats::WorldObjectPlacement> out;
    assets::add_scatter_placements(tile, out);
    return out;
}

// A built tile's scattered placements as the route has them.
[[nodiscard]] std::vector<formats::WorldObjectPlacement> built_placements(const assets::RouteContent* content, const ScatterField::TileKey& key) {
    std::vector<formats::WorldObjectPlacement> out;
    if (!content) return out;
    if (const auto tile = content->world_tile(key.first, key.second))
        for (const auto& p : tile->objects)
            if (p.uid >= assets::scatter_uid_base) out.push_back(p);
    return out;
}

[[nodiscard]] std::optional<std::string> file_text(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

[[nodiscard]] std::uint64_t mask_key(const std::int64_t i, const std::int64_t j) noexcept {
    return square_key(i, j);
}

// From a point to a segment, in plan.
[[nodiscard]] double segment_distance(const double x, const double z, const RoutePoint& a, const RoutePoint& b) noexcept {
    const double dx = b.x - a.x, dz = b.z - a.z;
    const double length2 = dx * dx + dz * dz;
    const double t = length2 > 0.0 ? std::clamp(((x - a.x) * dx + (z - a.z) * dz) / length2, 0.0, 1.0) : 0.0;
    return std::hypot(x - (a.x + dx * t), z - (a.z + dz * t));
}

} // namespace

// The track's mask

void TrackMask::clear() {
    segments_.clear();
    cells_.clear();
    has_origin_ = false;
}

void TrackMask::add(const RoutePoint& a, const RoutePoint& b, const bool platform) {
    if (!has_origin_) {
        origin_x_ = a.x;
        origin_z_ = a.z;
        has_origin_ = true;
    }
    const auto id = static_cast<std::uint32_t>(segments_.size());
    segments_.push_back({static_cast<float>(a.x - origin_x_), static_cast<float>(a.z - origin_z_), static_cast<float>(b.x - origin_x_),
                         static_cast<float>(b.z - origin_z_), platform});
    const auto i0 = static_cast<std::int64_t>(std::floor((std::min)(a.x, b.x) / mask_cell)), i1 = static_cast<std::int64_t>(std::floor((std::max)(a.x, b.x) / mask_cell));
    const auto j0 = static_cast<std::int64_t>(std::floor((std::min)(a.z, b.z) / mask_cell)), j1 = static_cast<std::int64_t>(std::floor((std::max)(a.z, b.z) / mask_cell));
    for (auto j = j0; j <= j1; ++j)
        for (auto i = i0; i <= i1; ++i) cells_[mask_key(i, j)].push_back(id);
}

void TrackMask::build(const scene::Scene& track_scene, const track::PieceSource& pieces) {
    clear();
    // The platforms' spans along their tracks' paths.
    struct Span {
        double from = 0.0, to = 0.0;
    };
    std::map<std::pair<scene::ObjectId, std::uint32_t>, std::vector<Span>> spans;
    for (const auto* object : track_scene.ordered()) {
        const auto* platform = object->get<track::TrackPlatform>();
        const auto* attachment = object->get<track::TrackAttachment>();
        if (!platform || !attachment || !object->active_in_hierarchy()) continue;
        const double end = attachment->distance + (attachment->reversed ? -platform->length : platform->length);
        spans[{attachment->track.id, attachment->path}].push_back({(std::min)(attachment->distance, end), (std::max)(attachment->distance, end)});
    }
    const auto index = track::index_track_paths(track_scene, pieces);
    for (const auto& entry : index.entries) {
        const double length = entry.line.length;
        if (!(length > 0.0) || !entry.line.pose) continue;
        const auto found = spans.find({entry.track, entry.path});
        const auto pieces_count = (std::max)(1, static_cast<int>(std::ceil(length / mask_step)));
        auto last = entry.line.pose(0.0).position;
        for (int n = 1; n <= pieces_count; ++n) {
            const double s0 = length * (n - 1) / pieces_count, s1 = length * n / pieces_count;
            const auto next = entry.line.pose(s1).position;
            bool platform = false;
            if (found != spans.end())
                for (const auto& span : found->second) platform = platform || (span.from <= s1 && span.to >= s0);
            add({last.x, last.z}, {next.x, next.z}, platform);
            last = next;
        }
    }
}

bool TrackMask::covers(const RoutePoint& point, const double clearance) const {
    if (segments_.empty()) return false;
    const double reach = (std::max)(clearance, scatter_platform_clearance);
    const auto i0 = static_cast<std::int64_t>(std::floor((point.x - reach) / mask_cell)), i1 = static_cast<std::int64_t>(std::floor((point.x + reach) / mask_cell));
    const auto j0 = static_cast<std::int64_t>(std::floor((point.z - reach) / mask_cell)), j1 = static_cast<std::int64_t>(std::floor((point.z + reach) / mask_cell));
    const double px = point.x - origin_x_, pz = point.z - origin_z_;
    for (auto j = j0; j <= j1; ++j)
        for (auto i = i0; i <= i1; ++i) {
            const auto cell = cells_.find(mask_key(i, j));
            if (cell == cells_.end()) continue;
            for (const auto id : cell->second) {
                const auto& s = segments_[id];
                const double limit = s.platform ? reach : clearance;
                if (limit <= 0.0) continue;
                const double dx = static_cast<double>(s.bx) - s.ax, dz = static_cast<double>(s.bz) - s.az;
                const double length2 = dx * dx + dz * dz;
                const double t = length2 > 0.0 ? std::clamp(((px - s.ax) * dx + (pz - s.az) * dz) / length2, 0.0, 1.0) : 0.0;
                const double ox = px - (s.ax + dx * t), oz = pz - (s.az + dz * t);
                if (ox * ox + oz * oz < limit * limit) return true;
            }
        }
    return false;
}

// The field

struct ScatterField::Tile {
    assets::ScatterTile data;
    std::unordered_map<std::uint32_t, std::uint32_t> index;      // an instance's number -> its place in data.instances
    std::vector<std::vector<std::uint32_t>> buckets;             // the instances' numbers by 16 m squares
    std::unordered_map<std::string, std::uint16_t> models;       // a model's name (case folded) -> its index
    std::uint32_t next_id = 1;
    // What it holds, in whatever order: the instances' own numbers summed up.
    // A stroke undone gives the number there was, and nothing to save.
    std::uint64_t sum = 0;
    std::optional<std::uint64_t> saved = 0;  // its source's (none: not known, saved again)
    std::vector<std::uint64_t> model_numbers;
    [[nodiscard]] bool changed() const noexcept { return saved != sum; }
    std::uint64_t version = 0; // another whenever it holds something else
    bool file = false;    // the project has its source
    std::string error;    // its source does not read: left as it is

    [[nodiscard]] std::vector<std::uint32_t>& bucket(const float x, const float z) {
        if (buckets.empty()) buckets.resize(static_cast<std::size_t>(bucket_count) * bucket_count);
        return buckets[static_cast<std::size_t>(bucket_of(z)) * bucket_count + static_cast<std::size_t>(bucket_of(x))];
    }
    [[nodiscard]] std::uint64_t number(const assets::ScatterInstance& instance) {
        while (model_numbers.size() < data.models.size()) model_numbers.push_back(core::hash64(core::fold_case(data.models[model_numbers.size()])));
        std::uint64_t h = instance.model < model_numbers.size() ? model_numbers[instance.model] : 0;
        for (const std::uint32_t part : {instance.id, std::uint32_t{instance.turn}, std::bit_cast<std::uint32_t>(instance.x), std::bit_cast<std::uint32_t>(instance.y),
                                         std::bit_cast<std::uint32_t>(instance.z), std::bit_cast<std::uint32_t>(instance.size),
                                         std::bit_cast<std::uint32_t>(instance.lean_x), std::bit_cast<std::uint32_t>(instance.lean_z)}) {
            h = (h ^ part) * 0x9e3779b97f4a7c15ull;
            h ^= h >> 32;
        }
        return h;
    }
    // After its models' names changed.
    void count_again() {
        model_numbers.clear();
        sum = 0;
        for (const auto& instance : data.instances) sum += number(instance);
    }
    void insert(const assets::ScatterInstance& instance) {
        sum += number(instance);
        index[instance.id] = static_cast<std::uint32_t>(data.instances.size());
        data.instances.push_back(instance);
        bucket(instance.x, instance.z).push_back(instance.id);
        next_id = (std::max)(next_id, instance.id + 1);
    }
    // A source's instances in place of those it has.
    void take(assets::ScatterTile parsed, const TileKey& key) {
        parsed.tile_x = key.first;
        parsed.tile_z = key.second;
        const auto instances = std::exchange(parsed.instances, {});
        data = std::move(parsed);
        index.clear();
        buckets.clear();
        models.clear();
        model_numbers.clear();
        sum = 0;
        for (std::size_t m = 0; m < data.models.size(); ++m) models.emplace(core::fold_case(data.models[m]), static_cast<std::uint16_t>(m));
        data.instances.reserve(instances.size());
        index.reserve(instances.size());
        for (const auto& instance : instances) insert(instance);
    }
    bool erase(const std::uint32_t id, assets::ScatterInstance* was = nullptr) {
        const auto found = index.find(id);
        if (found == index.end()) return false;
        const auto at = found->second;
        const auto instance = data.instances[at];
        if (was) *was = instance;
        sum -= number(instance);
        auto& ids = bucket(instance.x, instance.z);
        if (const auto it = std::find(ids.begin(), ids.end(), id); it != ids.end()) {
            *it = ids.back();
            ids.pop_back();
        }
        index.erase(found);
        if (at + 1 != data.instances.size()) {
            data.instances[at] = data.instances.back();
            index[data.instances[at].id] = at;
        }
        data.instances.pop_back();
        return true;
    }
    // A model's index in the tile (added to its list); none: the list is full.
    [[nodiscard]] std::optional<std::uint16_t> model(const std::string& file_name) {
        const auto key = core::fold_case(file_name);
        if (const auto it = models.find(key); it != models.end()) return it->second;
        if (data.models.size() >= assets::scatter_most_models) return std::nullopt;
        const auto made = static_cast<std::uint16_t>(data.models.size());
        data.models.push_back(file_name);
        models.emplace(key, made);
        return made;
    }
    // An instance within `gap` metres of a place of the tile (in plan).
    [[nodiscard]] bool crowded(const double x, const double z, const double gap) const {
        if (buckets.empty()) return false;
        const int i0 = bucket_of(x - gap), i1 = bucket_of(x + gap), j0 = bucket_of(z - gap), j1 = bucket_of(z + gap);
        for (int j = j0; j <= j1; ++j)
            for (int i = i0; i <= i1; ++i)
                for (const auto id : buckets[static_cast<std::size_t>(j) * bucket_count + static_cast<std::size_t>(i)]) {
                    const auto& other = data.instances[index.at(id)];
                    const double dx = other.x - x, dz = other.z - z;
                    if (dx * dx + dz * dz < gap * gap) return true;
                }
        return false;
    }
};

// What a stroke did, by tile: its undo and redo.
struct ScatterField::Patch {
    struct Part {
        std::vector<assets::ScatterInstance> added, removed;
    };
    std::map<TileKey, Part> tiles;
    [[nodiscard]] std::size_t bytes() const {
        std::size_t n = 0;
        for (const auto& [_, part] : tiles) n += (part.added.size() + part.removed.size()) * sizeof(assets::ScatterInstance) + 64;
        return n;
    }
};

struct ScatterField::Stroke {
    ScatterBrush brush;
    Patch patch;
    std::optional<RoutePoint> last;
    // The squares decided: the weight each was tried with (2: for good).
    std::unordered_map<std::uint64_t, float> tried;
    std::vector<double> shares; // the models' shares summed up, 0..1
    std::unordered_set<std::string> names; // the brush's models (case folded): what an eraser takes
    std::map<TileKey, std::vector<char>> takes; // a tile's models an eraser takes
    // The tiles the game had nothing of when the stroke came to them: made
    // for it at every step (it reads them while the stroke goes on).
    std::set<TileKey> fresh;
    std::size_t planted = 0, removed = 0;
    bool full = false;
    std::string error;
};

ScatterField::ScatterField() = default;
ScatterField::~ScatterField() = default;

const ScatterBrush* ScatterField::stroke_brush() const noexcept {
    return stroke_ ? &stroke_->brush : nullptr;
}

void ScatterField::list_sources() {
    if (sources_listed_) return;
    sources_listed_ = true;
    sources_.clear();
    std::error_code ec;
    if (folder_.empty() || !fs::is_directory(folder_, ec)) return;
    for (const auto& entry : fs::directory_iterator(folder_, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const auto name = core::path_text(entry.path().filename());
        if (name.ends_with(".orc") || name.find(".tmp-") != std::string::npos) continue;
        const auto key = assets::parse_scatter_tile_name(name);
        if (!key || tiles_.contains(*key)) continue;
        // Its rows counted (an instance a line, as scatter_tile_text writes).
        std::size_t rows = 0;
        if (const auto text = file_text(entry.path()))
            for (std::size_t at = text->find("\n    ["); at != std::string::npos; at = text->find("\n    [", at + 1)) ++rows;
        sources_[*key] = rows;
    }
}

void ScatterField::attach(World* world, std::shared_ptr<assets::RouteContent> content) {
    const auto* project = world ? world->project() : nullptr;
    const auto folder = project ? project->scatter() : fs::path();
    if (!project) world = nullptr;
    if (world == world_ && content == content_ && folder == folder_) return;
    if (stroke_) cancel();
    const bool same = world && world == world_ && folder == folder_;
    if (!same) {
        // Another project (or none): what the game shows back as built.
        if (world_ && content_)
            for (const auto& [key, tile] : tiles_) retarget(key, placements_of(tile->data), built_placements(content_.get(), key));
        send();
        tiles_.clear();
        sources_.clear();
        sources_listed_ = false;
        unsettled_.clear();
    }
    world_ = world;
    content_ = std::move(content);
    folder_ = folder;
    mask_stale_ = true;
    // The same project, the route read again: the tiles in memory shown
    // (those not as built made again for the game).
    if (same && content_) {
        for (const auto& [key, tile] : tiles_) {
            const auto before = changes_.size();
            retarget(key, built_placements(content_.get(), key), placements_of(tile->data));
            if (changes_.size() != before) world_->touch_tile(key.first, key.second);
        }
        send();
    }
}

void ScatterField::retarget(const TileKey& key, const std::vector<formats::WorldObjectPlacement>& from,
                            const std::vector<formats::WorldObjectPlacement>& to) {
    std::unordered_map<std::uint32_t, const formats::WorldObjectPlacement*> had;
    had.reserve(from.size());
    for (const auto& p : from) had.emplace(p.uid, &p);
    std::unordered_set<std::uint32_t> stays;
    stays.reserve(to.size());
    for (const auto& p : to) stays.insert(p.uid);
    for (const auto& p : from)
        if (!stays.contains(p.uid)) changes_.push_back({key.first, key.second, p.uid, std::nullopt});
    for (const auto& p : to) {
        const auto it = had.find(p.uid);
        if (it != had.end() && assets::same_placement(*it->second, p)) continue;
        changes_.push_back({key.first, key.second, p.uid, p});
    }
}

void ScatterField::send() {
    if (changes_.empty()) return;
    if (world_) world_->push_changes(std::move(changes_));
    changes_.clear();
}

void ScatterField::load(const TileKey& key, Tile& tile) {
    const auto file = folder_ / core::utf8_path(assets::scatter_tile_name(key.first, key.second));
    const auto read = project::read_file_text(file);
    if (!read.there) return;
    tile.file = true;
    if (!read.text) {
        // Never an empty tile in its place: that would be saved over it.
        tile.error = trf("%s is there but cannot be read: does another program hold it? Nothing is written over it. Open the project again.",
                         ("Scatter/" + assets::scatter_tile_name(key.first, key.second)).c_str());
        std::fprintf(stderr, "%s\n", tile.error.c_str());
        return;
    }
    auto parsed = assets::parse_scatter_tile(*read.text, assets::scatter_tile_name(key.first, key.second));
    if (!parsed.ok()) {
        tile.error = parsed.error;
        return;
    }
    tile.take(std::move(parsed), key);
    tile.saved = tile.sum;
    // What the game shows of it (the built route's) made this.
    const auto before = changes_.size();
    retarget(key, built_placements(content_.get(), key), placements_of(tile.data));
    if (changes_.size() != before && world_) world_->touch_tile(key.first, key.second);
}

ScatterField::Tile* ScatterField::find(const TileKey& key, const bool make) {
    if (const auto it = tiles_.find(key); it != tiles_.end()) return it->second.get();
    if (!world_) return nullptr;
    list_sources();
    const bool source = sources_.contains(key);
    if (!source && !make) return nullptr;
    auto& tile = tiles_[key];
    tile = std::make_unique<Tile>();
    tile->data.tile_x = key.first;
    tile->data.tile_z = key.second;
    if (source) {
        sources_.erase(key);
        load(key, *tile);
    }
    return tile.get();
}

const assets::ScatterTile* ScatterField::tile(const std::int32_t tile_x, const std::int32_t tile_z) {
    const auto* found = find({tile_x, tile_z}, false);
    send();
    return found ? &found->data : nullptr;
}

std::size_t ScatterField::standing(const std::int32_t tile_x, const std::int32_t tile_z) {
    const auto* found = find({tile_x, tile_z}, false);
    send();
    return !found ? 0 : found->error.empty() ? found->data.instances.size() : std::size_t{1};
}

void ScatterField::placements(const std::int32_t tile_x, const std::int32_t tile_z, std::vector<formats::WorldObjectPlacement>& out) {
    if (const auto* found = find({tile_x, tile_z}, false)) assets::add_scatter_placements(found->data, out);
    send();
}

std::size_t ScatterField::count() {
    list_sources();
    std::size_t n = 0;
    for (const auto& [_, tile] : tiles_) n += tile->data.instances.size();
    for (const auto& [_, rows] : sources_) n += rows;
    return n;
}

std::vector<ScatterField::TileKey> ScatterField::tiles() {
    list_sources();
    std::vector<TileKey> out;
    for (const auto& [key, tile] : tiles_)
        if (!tile->data.instances.empty()) out.push_back(key);
    for (const auto& [key, rows] : sources_)
        if (rows > 0) out.push_back(key);
    std::sort(out.begin(), out.end());
    return out;
}

std::size_t ScatterField::unsaved() const { return unsaved_tiles().size(); }

std::vector<ScatterField::TileKey> ScatterField::unsaved_tiles() const {
    std::vector<TileKey> out;
    // (A tile emptied again that never had a source has nothing to save.)
    for (const auto& [key, tile] : tiles_)
        if (tile->changed() && tile->error.empty() && (tile->file || !tile->data.instances.empty())) out.push_back(key);
    return out;
}

const assets::ScatterTile* ScatterField::loaded(const TileKey& key) const {
    const auto it = tiles_.find(key);
    return it != tiles_.end() && it->second->error.empty() ? &it->second->data : nullptr;
}

void ScatterField::rename_files(
    const std::function<std::vector<std::optional<std::string>>(const TileKey&, const std::vector<project::Reference>&)>& names) {
    for (auto& [key, tile] : tiles_) {
        if (!tile->error.empty()) continue;
        auto& data = tile->data;
        const auto references = project::scatter_references({}, data).references;
        const auto were = data.models;
        if (project::rename_in_scatter(data, project::names_by_place(references, names(key, references))) == 0) continue;
        // The files were renamed in its source too.
        const bool changed = tile->changed();
        tile->count_again();
        tile->saved = changed ? std::nullopt : std::optional(tile->sum);
        tile->version = ++versions_;
        tile->models.clear();
        for (std::size_t m = 0; m < data.models.size(); ++m) tile->models.emplace(core::fold_case(data.models[m]), static_cast<std::uint16_t>(m));
        for (const auto& instance : data.instances)
            if (data.models[instance.model] != were[instance.model])
                changes_.push_back({key.first, key.second, assets::scatter_uid_base + instance.id, assets::scatter_placement(data, instance)});
        if (world_) world_->touch_tile(key.first, key.second);
    }
    send();
}

bool ScatterField::save(std::string& error) {
    if (folder_.empty()) return true;
    std::error_code ec;
    for (auto& [key, tile] : tiles_) {
        if (!tile->changed() || !tile->error.empty()) continue;
        const auto name = assets::scatter_tile_name(key.first, key.second);
        const auto file = folder_ / core::utf8_path(name);
        if (tile->data.instances.empty()) {
            // An emptied tile: no source (the build drops what it made of it).
            fs::remove(file, ec);
            if (fs::exists(file, ec)) {
                error = trf("Scatter/%s cannot be deleted", name.c_str());
                return false;
            }
            tile->file = false;
        } else {
            fs::create_directories(folder_, ec);
            if (!project::write_file_atomically(file, assets::scatter_tile_text(tile->data))) {
                error = trf("Scatter/%s cannot be written", name.c_str());
                return false;
            }
            tile->file = true;
        }
        tile->saved = tile->sum;
    }
    return true;
}

// The autosave (docs/editor.md, "Autosave")

namespace {

const std::string scatter_kind = "scatter";

} // namespace

void ScatterField::unsaved_parts(std::vector<UnsavedPart>& out) const {
    if (folder_.empty()) return;
    for (const auto& key : unsaved_tiles())
        out.push_back({.unit = {scatter_kind, assets::scatter_tile_name(key.first, key.second)}, .version = tiles_.at(key)->version});
}

project::AutosaveStore::Make ScatterField::unsaved_files(const UnsavedPart& part, const Until until) {
    const auto key = assets::parse_scatter_tile_name(part.unit.name);
    const auto it = key ? tiles_.find(*key) : tiles_.end();
    if (it == tiles_.end()) return {};
    const auto& tile = *it->second;
    const auto path = "Scatter/" + part.unit.name;
    if (tile.data.instances.empty()) return [path] { return std::vector<project::AutosaveFile>{{.path = path, .removed = true}}; };
    // (Another tile's with the same number there is none.)
    if (!slow_copy_ || slow_copy_->first != tile.version)
        slow_copy_.emplace(tile.version, assets::ScatterTile{.tile_x = tile.data.tile_x, .tile_z = tile.data.tile_z, .models = tile.data.models});
    if (!copy_more(slow_copy_->second.instances, tile.data.instances, until)) return {};
    return [path, whole = std::make_shared<const assets::ScatterTile>(std::exchange(slow_copy_, std::nullopt)->second)] {
        return std::vector<project::AutosaveFile>{{.path = path, .bytes = assets::scatter_tile_text(*whole)}};
    };
}

bool ScatterField::restore(const project::AutosaveCopy& copy, std::string& error) {
    std::vector<std::pair<TileKey, assets::ScatterTile>> all;
    for (const auto& part : copy.parts) {
        if (part.unit.kind != scatter_kind || part.files.empty()) continue;
        const auto key = assets::parse_scatter_tile_name(part.unit.name);
        if (!key) continue;
        assets::ScatterTile parsed;
        if (!part.files.front().removed) parsed = assets::parse_scatter_tile(part.files.front().bytes, part.unit.name);
        if (!parsed.ok()) {
            error = parsed.error;
            return false;
        }
        all.emplace_back(*key, std::move(parsed));
    }
    if (!all.empty() && !world_) {
        error = tr("no route is shown");
        return false;
    }
    for (auto& [key, parsed] : all) {
        auto* tile = find(key, true);
        if (!tile || !tile->error.empty()) continue; // its file is not to be written over
        const auto before = placements_of(tile->data);
        tile->take(std::move(parsed), key);
        tile->version = ++versions_;
        retarget(key, before, placements_of(tile->data));
    }
    // (World::restore made the game's tiles anew: those saved here too.)
    if (world_)
        for (const auto& [key, tile] : tiles_) world_->touch_tile(key.first, key.second);
    send();
    return true;
}

void ScatterField::refresh_mask() {
    if (!mask_stale_ || mask_kept_) return;
    mask_stale_ = false;
    mask_.clear();
    if (!world_ || !world_->active()) return;
    if (const auto* track_scene = world_->scene(SceneKey::track_scene())) mask_.build(*track_scene, world_->track_pieces());
}

void ScatterField::add(const TileKey& key, Tile& tile, const assets::ScatterInstance& instance) {
    tile.insert(instance);
    changes_.push_back({key.first, key.second, assets::scatter_uid_base + instance.id, assets::scatter_placement(tile.data, instance)});
}

bool ScatterField::remove(const TileKey& key, Tile& tile, const std::uint32_t id) {
    if (!tile.erase(id)) return false;
    changes_.push_back({key.first, key.second, assets::scatter_uid_base + id, std::nullopt});
    return true;
}

// The ground under a place and what stands there: its height, its lean
// with the slope; none where the brush leaves the ground bare.
std::optional<assets::ScatterInstance> ScatterField::seat(const ScatterBrush& brush, const RoutePoint& at) const {
    if (!ground_) return std::nullopt;
    const auto height = ground_(at);
    if (!height) return std::nullopt;
    const auto beside = [&](const double dx, const double dz) { return ground_({at.x + dx, at.z + dz}).value_or(*height); };
    const double gx = (beside(1.0, 0.0) - beside(-1.0, 0.0)) * 0.5, gz = (beside(0.0, 1.0) - beside(0.0, -1.0)) * 0.5;
    if (std::atan(std::hypot(gx, gz)) > glm::radians(std::clamp(brush.max_slope, 0.0, 90.0))) return std::nullopt;
    if (brush.limit_heights && (*height < brush.height_min || *height > brush.height_max)) return std::nullopt;
    // The track (a platform's span whatever the clearance).
    if (mask_.covers(at, (std::max)(0.0, brush.track_clearance))) return std::nullopt;
    assets::ScatterInstance instance;
    instance.y = static_cast<float>(*height);
    if (brush.lean) {
        const double length = std::sqrt(gx * gx + 1.0 + gz * gz);
        instance.lean_x = static_cast<float>(-gx / length);
        instance.lean_z = static_cast<float>(-gz / length);
    }
    return instance;
}

bool ScatterField::begin(const ScatterBrush& brush) {
    if (stroke_ || !world_ || !world_->active() || world_->stepping()) return false;
    stroke_ = std::make_unique<Stroke>();
    auto& s = *stroke_;
    s.brush = brush;
    s.brush.radius = std::clamp(brush.radius, scatter_least_radius, scatter_most_radius);
    s.brush.density = std::clamp(brush.density, scatter_least_density, scatter_most_density);
    if (s.brush.size_max < s.brush.size_min) std::swap(s.brush.size_min, s.brush.size_max);
    s.shares = summed_shares(s.brush);
    for (const auto& model : s.brush.models) s.names.insert(core::fold_case(model.file));
    if (!s.brush.erase && s.shares.empty()) s.error = tr("The brush has no models.");
    refresh_mask();
    // The step open: no undo and no other edit while the button is held.
    world_->add_to_step({}, {}, 0);
    return true;
}

void ScatterField::to(const RoutePoint& point) {
    if (!stroke_) return;
    auto& s = *stroke_;
    const auto from = s.last.value_or(point);
    s.last = point;
    if (s.error.empty()) {
        // In pieces a few radii long: a piece's rectangle holds little besides it.
        const double length = std::hypot(point.x - from.x, point.z - from.z);
        const int pieces = (std::max)(1, static_cast<int>(std::ceil(length / (s.brush.radius * 4.0))));
        for (int n = 0; n < pieces && s.error.empty(); ++n) {
            const RoutePoint a{from.x + (point.x - from.x) * n / pieces, from.z + (point.z - from.z) * n / pieces};
            const RoutePoint b{from.x + (point.x - from.x) * (n + 1) / pieces, from.z + (point.z - from.z) * (n + 1) / pieces};
            if (s.brush.erase) wipe(a, b);
            else plant(a, b);
        }
    }
    if (world_ && !changes_.empty())
        for (const auto& key : s.fresh) world_->touch_tile(key.first, key.second);
    send();
}

// The squares within the radius of the path's piece from `from` to `to`,
// each by how far it is from the piece: the same whatever the strokes
// that drew the path.
void ScatterField::plant(const RoutePoint& from, const RoutePoint& to) {
    auto& s = *stroke_;
    const auto& brush = s.brush;
    const double side = square_side(brush.density), radius = brush.radius;
    const double inner = radius * rim_from, gap = side * square_gap - 0.03;
    const auto i0 = static_cast<std::int64_t>(std::floor(((std::min)(from.x, to.x) - radius) / side)),
               i1 = static_cast<std::int64_t>(std::floor(((std::max)(from.x, to.x) + radius) / side));
    const auto j0 = static_cast<std::int64_t>(std::floor(((std::min)(from.z, to.z) - radius) / side)),
               j1 = static_cast<std::int64_t>(std::floor(((std::max)(from.z, to.z) + radius) / side));
    for (auto j = j0; j <= j1; ++j)
        for (auto i = i0; i <= i1; ++i) {
            const RoutePoint at{(static_cast<double>(i) + 0.5 + (square_number(brush.seed, i, j, 0) - 0.5) * square_jitter) * side,
                                (static_cast<double>(j) + 0.5 + (square_number(brush.seed, i, j, 1) - 0.5) * square_jitter) * side};
            const double distance = segment_distance(at.x, at.z, from, to);
            if (distance > radius) continue;
            const auto weight = static_cast<float>(distance <= inner ? 1.0 : (radius - distance) / (radius - inner));
            const auto [tried, fresh] = s.tried.try_emplace(square_key(i, j), weight);
            if (!fresh) {
                if (tried->second >= weight) continue;
                tried->second = weight;
            } else if (s.tried.size() > scatter_most_places) {
                s.error = tr("Too much ground for one stroke: the rest is as it was.");
                return;
            }
            if (square_number(brush.seed, i, j, 2) >= thicket(brush, at.x, at.z) * weight) continue;
            if (s.planted >= scatter_most_stroke) {
                s.full = true;
                return;
            }
            // Decided for good from here on.
            tried->second = 2.0f;
            auto seated = seat(brush, at);
            if (!seated) continue;
            const auto key = tile_of(at.x, at.z);
            auto* tile = find(key, true);
            if (!tile) continue;
            if (!tile->error.empty()) {
                if (s.error.empty()) s.error = tile->error;
                continue;
            }
            const double x = at.x - key.first * tile_size, z = at.z - key.second * tile_size;
            if (tile->crowded(x, z, gap)) continue;
            // Its model by the shares, its size and turn.
            const auto m = picked(s.shares, square_number(brush.seed, i, j, 3));
            const auto model = tile->model(brush.models[m].file);
            if (!model) continue;
            auto instance = *seated;
            instance.id = tile->next_id;
            instance.model = *model;
            instance.x = static_cast<float>(x);
            instance.z = static_cast<float>(z);
            instance.size = static_cast<float>((std::max)(0.01, brush.size_min + square_number(brush.seed, i, j, 4) * (brush.size_max - brush.size_min)));
            instance.turn = brush.random_turn ? static_cast<std::uint16_t>(square_number(brush.seed, i, j, 5) * 360.0) : std::uint16_t{0};
            assets::round_scatter(instance);
            add(key, *tile, instance);
            const auto [part, first] = s.patch.tiles.try_emplace(key);
            if (first && content_ && !content_->world_tile_file(key.first, key.second)) s.fresh.insert(key);
            part->second.added.push_back(instance);
            ++s.planted;
        }
}

void ScatterField::wipe(const RoutePoint& from, const RoutePoint& to) {
    auto& s = *stroke_;
    const double radius = s.brush.radius;
    const double west = (std::min)(from.x, to.x) - radius, east = (std::max)(from.x, to.x) + radius;
    const double south = (std::min)(from.z, to.z) - radius, north = (std::max)(from.z, to.z) + radius;
    const auto low = tile_of(west, south), high = tile_of(east, north);
    std::vector<std::uint32_t> gone;
    for (auto tz = low.second; tz <= high.second; ++tz)
        for (auto tx = low.first; tx <= high.first; ++tx) {
            const TileKey key{tx, tz};
            auto* tile = find(key, false);
            if (!tile || !tile->error.empty() || tile->buckets.empty()) continue;
            // The models it takes: the brush's (every one with none).
            auto& takes = s.takes[key];
            if (takes.size() != tile->data.models.size()) {
                takes.resize(tile->data.models.size());
                for (std::size_t m = 0; m < takes.size(); ++m) takes[m] = s.names.empty() || s.names.contains(core::fold_case(tile->data.models[m]));
            }
            const double ox = tx * tile_size, oz = tz * tile_size;
            const int i0 = bucket_of(west - ox), i1 = bucket_of(east - ox), j0 = bucket_of(south - oz), j1 = bucket_of(north - oz);
            gone.clear();
            for (int j = j0; j <= j1; ++j)
                for (int i = i0; i <= i1; ++i)
                    for (const auto id : tile->buckets[static_cast<std::size_t>(j) * bucket_count + static_cast<std::size_t>(i)]) {
                        const auto& instance = tile->data.instances[tile->index.at(id)];
                        if (instance.model < takes.size() && takes[instance.model] && segment_distance(ox + instance.x, oz + instance.z, from, to) <= radius)
                            gone.push_back(id);
                    }
            for (const auto id : gone) {
                assets::ScatterInstance was;
                if (!tile->erase(id, &was)) continue;
                changes_.push_back({key.first, key.second, assets::scatter_uid_base + id, std::nullopt});
                s.patch.tiles[key].removed.push_back(was);
                ++s.removed;
            }
        }
}

ScatterResult ScatterField::progress() const {
    ScatterResult result;
    if (!stroke_) return result;
    result.planted = stroke_->planted;
    result.removed = stroke_->removed;
    result.tiles = stroke_->patch.tiles.size();
    result.full = stroke_->full;
    result.error = stroke_->error;
    return result;
}

void ScatterField::apply(const Patch& patch, const bool undo) {
    for (const auto& [key, part] : patch.tiles) {
        auto* tile = find(key, true);
        if (!tile) continue;
        for (const auto& instance : undo ? part.added : part.removed) remove(key, *tile, instance.id);
        for (const auto& instance : undo ? part.removed : part.added) add(key, *tile, instance);
        tile->version = ++versions_;
        if (world_) world_->touch_tile(key.first, key.second);
    }
    send();
}

ScatterResult ScatterField::end(const std::string& name) {
    auto result = progress();
    if (!stroke_) return result;
    const auto stroke = std::move(stroke_);
    stroke_.reset();
    send();
    if (!result.changed()) {
        if (world_ && world_->stepping()) world_->cancel();
        return result;
    }
    const auto patch = std::make_shared<const Patch>(std::move(stroke->patch));
    for (const auto& [key, _] : patch->tiles) {
        if (auto* tile = find(key, false)) tile->version = ++versions_;
        // The tile the game reads when it comes near again.
        if (world_) world_->touch_tile(key.first, key.second);
    }
    if (world_) {
        world_->add_to_step([this, patch] { apply(*patch, true); }, [this, patch] { apply(*patch, false); }, patch->bytes());
        world_->commit(name);
    }
    return result;
}

void ScatterField::cancel() {
    if (!stroke_) return;
    const auto stroke = std::move(stroke_);
    stroke_.reset();
    apply(stroke->patch, true);
    if (world_ && world_->stepping()) world_->cancel();
}

ScatterResult ScatterField::stroke(const ScatterBrush& brush, const std::span<const RoutePoint> points, const std::string& name) {
    ScatterResult result;
    if (points.empty()) {
        result.error = "no points";
        return result;
    }
    double length = 0.0;
    for (std::size_t i = 1; i < points.size(); ++i) length += std::hypot(points[i].x - points[i - 1].x, points[i].z - points[i - 1].z);
    if (!(length <= scatter_most_path)) {
        result.error = "the path is too long: 1000 km at most";
        return result;
    }
    if (!begin(brush)) {
        result.error = stroke_ || (world_ && world_->stepping()) ? tr("a gesture is under way in the editor: try again")
                                                                  : tr("the live world is off: open the project whose built route the game shows");
        return result;
    }
    for (const auto& point : points) to(point);
    return end(name);
}

std::size_t ScatterField::clear_along(const std::span<const RoutePoint> line, const double radius) {
    if (stroke_ || !world_ || !world_->active() || line.size() < 2 || !(radius > 0.0)) return 0;
    stroke_ = std::make_unique<Stroke>();
    stroke_->brush.erase = true;
    stroke_->brush.radius = radius;
    for (std::size_t i = 1; i < line.size(); ++i) wipe(line[i - 1], line[i]);
    const auto stroke = std::move(stroke_);
    stroke_.reset();
    send();
    if (stroke->removed == 0) return 0;
    const auto patch = std::make_shared<const Patch>(std::move(stroke->patch));
    for (const auto& [key, _] : patch->tiles) {
        if (auto* tile = find(key, false)) tile->version = ++versions_;
        world_->touch_tile(key.first, key.second);
    }
    world_->add_to_step([this, patch] { apply(*patch, true); }, [this, patch] { apply(*patch, false); }, patch->bytes());
    return stroke->removed;
}

std::vector<ScatterSpot> ScatterField::preview(const ScatterBrush& given, const RoutePoint& centre, const std::size_t most) {
    std::vector<ScatterSpot> out;
    if (!world_ || given.erase || given.models.empty()) return out;
    auto brush = given;
    brush.radius = std::clamp(brush.radius, scatter_least_radius, scatter_most_radius);
    brush.density = std::clamp(brush.density, scatter_least_density, scatter_most_density);
    const auto shares = summed_shares(brush);
    if (shares.empty()) return out;
    refresh_mask();
    const double side = square_side(brush.density), radius = brush.radius;
    const double inner = radius * rim_from, gap = side * square_gap - 0.03;
    const auto i0 = static_cast<std::int64_t>(std::floor((centre.x - radius) / side)), i1 = static_cast<std::int64_t>(std::floor((centre.x + radius) / side));
    const auto j0 = static_cast<std::int64_t>(std::floor((centre.z - radius) / side)), j1 = static_cast<std::int64_t>(std::floor((centre.z + radius) / side));
    // A big circle: every n-th square each way (a share of what it plants).
    const double squares = static_cast<double>(i1 - i0 + 1) * static_cast<double>(j1 - j0 + 1);
    const auto every = (std::max)(std::int64_t{1}, static_cast<std::int64_t>(std::ceil(std::sqrt(squares / static_cast<double>((std::max)(most, std::size_t{1}))))));
    const auto phase = [every](const std::int64_t v) { return ((v % every) + every) % every; };
    for (auto j = j0; j <= j1; ++j) {
        if (phase(j) != 0) continue;
        for (auto i = i0; i <= i1; ++i) {
            if (phase(i) != 0) continue;
            const RoutePoint at{(static_cast<double>(i) + 0.5 + (square_number(brush.seed, i, j, 0) - 0.5) * square_jitter) * side,
                                (static_cast<double>(j) + 0.5 + (square_number(brush.seed, i, j, 1) - 0.5) * square_jitter) * side};
            const double distance = std::hypot(at.x - centre.x, at.z - centre.z);
            if (distance > radius) continue;
            const double weight = distance <= inner ? 1.0 : (radius - distance) / (radius - inner);
            if (square_number(brush.seed, i, j, 2) >= thicket(brush, at.x, at.z) * weight) continue;
            const auto seated = seat(brush, at);
            if (!seated) continue;
            const auto key = tile_of(at.x, at.z);
            if (const auto* tile = find(key, false))
                if (tile->crowded(at.x - key.first * tile_size, at.z - key.second * tile_size, gap)) continue;
            out.push_back({at, seated->y, picked(shares, square_number(brush.seed, i, j, 3))});
        }
    }
    send();
    return out;
}

void ScatterField::ground_changed(const RouteArea& area) {
    if (!world_ || !ground_) return;
    const auto low = tile_of(area.west, area.south), high = tile_of(area.east, area.north);
    for (auto tz = low.second; tz <= high.second; ++tz)
        for (auto tx = low.first; tx <= high.first; ++tx) {
            const TileKey key{tx, tz};
            auto* tile = find(key, false);
            if (!tile || !tile->error.empty() || tile->buckets.empty()) continue;
            const double ox = tx * tile_size, oz = tz * tile_size;
            const int i0 = bucket_of(area.west - ox), i1 = bucket_of(area.east - ox), j0 = bucket_of(area.south - oz), j1 = bucket_of(area.north - oz);
            bool moved = false;
            for (int j = j0; j <= j1; ++j)
                for (int i = i0; i <= i1; ++i)
                    for (const auto id : tile->buckets[static_cast<std::size_t>(j) * bucket_count + static_cast<std::size_t>(i)]) {
                        auto& instance = tile->data.instances[tile->index.at(id)];
                        const RoutePoint at{ox + instance.x, oz + instance.z};
                        if (at.x < area.west || at.x > area.east || at.z < area.south || at.z > area.north) continue;
                        const auto height = ground_(at);
                        if (!height) continue;
                        auto seated = instance;
                        seated.y = static_cast<float>(*height);
                        assets::round_scatter(seated);
                        if (seated.y == instance.y) continue;
                        tile->sum += tile->number(seated) - tile->number(instance);
                        instance = seated;
                        changes_.push_back({key.first, key.second, assets::scatter_uid_base + id, assets::scatter_placement(tile->data, instance)});
                        moved = true;
                    }
            if (moved) {
                tile->version = ++versions_;
                // Made again for the game when the ground is left alone (settle).
                unsettled_.insert(key);
                quiet_frames_ = 0;
            }
        }
    send();
}

void ScatterField::settle() {
    if (unsettled_.empty() || ++quiet_frames_ < 10) return;
    if (world_)
        for (const auto& key : unsettled_) world_->touch_tile(key.first, key.second);
    unsettled_.clear();
}

} // namespace openrts::editor
