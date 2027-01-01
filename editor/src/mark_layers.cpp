// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "mark_layers.hpp"

#include <openrts/ui/look.hpp>

#include <glm/ext/matrix_clip_space.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iterator>
#include <limits>
#include <numeric>
#include <unordered_set>

namespace openrts::editor {

namespace fs = std::filesystem;
namespace look = ui::look;

namespace {

constexpr double tile_size = formats::route_tile_size;
constexpr int reach_tiles = 5;
constexpr float lift = 0.35f;       // a line above the ground, metres
constexpr double fine_step = 8.0;   // between a line's points on the ground, near the camera's tile
constexpr double coarse_step = 32.0; // and farther
constexpr double frame_seconds = 0.0015; // a frame's share of laying lines
constexpr std::size_t most_signs = 400;
constexpr std::size_t most_names = 40;
constexpr double names_within = 5000.0;

[[nodiscard]] TerrainKey tile_of(const double x, const double z) {
    return {static_cast<std::int32_t>(std::floor((x + tile_size * 0.5) / tile_size)), static_cast<std::int32_t>(std::floor((z + tile_size * 0.5) / tile_size))};
}

[[nodiscard]] glm::vec3 in_tile(const TerrainKey& tile, const RoutePoint& at, const float height) {
    return {static_cast<float>(at.x - tile.first * tile_size), height, static_cast<float>(at.z - tile.second * tile_size)};
}

[[nodiscard]] ImU32 paint(const std::uint32_t colour, const double alpha) {
    return IM_COL32((colour >> 16) & 0xFF, (colour >> 8) & 0xFF, colour & 0xFF, static_cast<int>(std::lround(std::clamp(alpha, 0.0, 1.0) * 255.0)));
}

// A name as the picture shows it: the first letters of a long one.
[[nodiscard]] std::string short_name(const std::string& name) {
    constexpr std::size_t most = 40; // characters
    std::size_t characters = 0;
    for (std::size_t i = 0; i < name.size(); ++i) {
        if ((static_cast<unsigned char>(name[i]) & 0xC0) == 0x80) continue;
        if (++characters > most) return name.substr(0, i) + "...";
    }
    return name;
}

// A name on a dark rounded ground.
void draw_name(ImDrawList* list, ImFont* font, const ImVec2 at, const ImVec2 size, const std::string& text, const double alpha) {
    const float pad = look::px(4.0f);
    list->AddRectFilled(at, {at.x + size.x, at.y + size.y}, look::u32(look::colour::base, static_cast<float>(0.80 * alpha)), look::px(3.0f));
    list->AddText(font, font->FontSize, {std::floor(at.x + pad), std::floor(at.y + (size.y - font->FontSize) * 0.5f)},
                  look::u32(look::colour::text, static_cast<float>(alpha)), text.c_str());
}

[[nodiscard]] ImVec2 name_size(ImFont* font, const std::string& text) {
    const auto size = font->CalcTextSizeA(font->FontSize, std::numeric_limits<float>::max(), 0.0f, text.c_str());
    return {std::ceil(size.x) + look::px(8.0f), font->FontSize + look::px(4.0f)};
}

// The signs that would lie on one another: the first in a cell has it.
class Cells {
public:
    explicit Cells(const float size) : size_(size) {}
    [[nodiscard]] bool take(const ImVec2 at) {
        const auto x = static_cast<std::int64_t>(std::floor(at.x / size_)), y = static_cast<std::int64_t>(std::floor(at.y / size_));
        return taken_.insert(x << 32 ^ (y & 0xFFFFFFFF)).second;
    }

private:
    float size_;
    std::unordered_set<std::int64_t> taken_;
};

} // namespace

MarkLayers::MarkLayers(const bool threaded) : threaded_(threaded) {
    if (threaded_) worker_ = std::thread([this] { run(); });
}

MarkLayers::~MarkLayers() {
    {
        const std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    if (worker_.joinable()) worker_.join();
}

// The files

MarkLayers::Entry& MarkLayers::entry_of(const fs::path& path, bool& made) {
    const auto [it, added] = files_.try_emplace(path);
    if (added) it->second.id = ++ids_;
    made = added;
    return it->second;
}

template <class F> void MarkLayers::each_piece(const Layer& layer, F&& f) const {
    constexpr auto least = (std::numeric_limits<std::int32_t>::min)();
    for (auto it = pieces_.lower_bound({layer.id, {least, least}}); it != pieces_.end() && it->first.first == layer.id; ++it) f(it->first.second, it->second);
}

void MarkLayers::set(std::vector<std::pair<Overlay, fs::path>> layers, const formats::RouteGeo& geo) {
    frame_.geo = geo;
    layers_.clear();
    for (auto& [overlay, path] : layers) {
        bool made = false;
        auto& entry = entry_of(path, made);
        if (made) ask(path, entry, true);
        layers_.push_back({std::move(overlay), std::move(path), entry.id});
    }
    std::erase_if(files_, [&](const auto& f) { return std::none_of(layers_.begin(), layers_.end(), [&](const Layer& l) { return l.path == f.first; }); });
    changed_ = true;
}

void MarkLayers::read_already(const fs::path& file, std::shared_ptr<const formats::GeoMarks> marks) {
    bool made = false;
    auto& entry = entry_of(file, made);
    entry.file.marks = std::move(marks);
    ask(file, entry, false);
}

void MarkLayers::look_again() {
    for (auto& [path, entry] : files_) {
        std::error_code ec;
        const auto time = fs::last_write_time(path, ec);
        const auto size = ec ? 0 : fs::file_size(path, ec);
        if (time != entry.time || size != entry.size) ask(path, entry, true);
    }
}

void MarkLayers::ask(const fs::path& path, Entry& entry, const bool read_anew) {
    std::error_code ec;
    entry.time = fs::last_write_time(path, ec);
    entry.size = ec ? 0 : fs::file_size(path, ec);
    entry.asked = ++requests_;
    entry.geo = frame_.geo;
    entry.file.waiting = true;
    Request request{.path = path, .number = entry.asked, .marks = read_anew ? nullptr : entry.file.marks, .geo = frame_.geo};
    if (!threaded_) {
        entry.file = work(request).file;
        return;
    }
    {
        const std::lock_guard lock(mutex_);
        std::erase_if(queue_, [&](const Request& r) { return r.path == path; });
        queue_.push_back(std::move(request));
    }
    wake_.notify_all();
}

MarkLayers::Answer MarkLayers::work(const Request& request) {
    Answer answer{.path = request.path, .number = request.number};
    answer.file.waiting = false;
    answer.file.marks = request.marks;
    if (!answer.file.marks) {
        auto read = formats::read_geo_marks_file(request.path);
        if (!read.ok()) {
            answer.file.failed = std::move(read);
            return answer;
        }
        answer.file.marks = std::make_shared<const formats::GeoMarks>(std::move(*read.marks));
    }
    answer.file.placed = std::make_shared<const PlacedMarks>(answer.file.marks, request.geo);
    return answer;
}

void MarkLayers::run() {
    for (;;) {
        Request request;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [&] { return stop_ || !queue_.empty(); });
            if (stop_) return;
            request = std::move(queue_.front());
            queue_.erase(queue_.begin());
        }
        auto answer = work(request);
        const std::lock_guard lock(mutex_);
        answers_.push_back(std::move(answer));
    }
}

void MarkLayers::take_answers() {
    std::vector<Answer> answers;
    {
        const std::lock_guard lock(mutex_);
        answers.swap(answers_);
    }
    for (auto& answer : answers)
        if (const auto found = files_.find(answer.path); found != files_.end() && found->second.asked == answer.number) found->second.file = std::move(answer.file);
}

const MarkLayers::File* MarkLayers::file(const std::string& layer) const {
    for (const auto& l : layers_)
        if (l.overlay.name == layer)
            if (const auto found = files_.find(l.path); found != files_.end()) return &found->second.file;
    return nullptr;
}

std::uint32_t MarkLayers::colour(const Overlay& layer, const std::optional<std::uint32_t>& own) const {
    return layer.own_colours && own ? *own : layer.colour;
}

void MarkLayers::update(const Frame& frame) {
    frame_ = frame;
    ++frames_;
    take_answers();
    // The project tied to another place: all of them placed anew.
    for (auto& [path, entry] : files_)
        if (!(entry.geo == frame_.geo)) ask(path, entry, !entry.file.marks);
    if (!frame.shown || !frame.frame || !frame.frame->edit_camera.valid || frame.frame->loading) return;
    const auto& camera = frame.frame->edit_camera;
    const glm::dvec3 origin{camera.origin.tile_x * tile_size + camera.origin.x, camera.origin.y, camera.origin.tile_z * tile_size + camera.origin.z};
    lay_lines(origin + glm::dvec3(glm::vec3(glm::inverse(camera.view)[3])));
}

// The lines on the ground

// The ground there, 0 where there is none.
double MarkLayers::ground_at(const TerrainKey& tile, const glm::vec3& at) const {
    if (!frame_.bridge || !frame_.bridge->ground_at) return 0.0;
    const auto hit = frame_.bridge->ground_at({.tile_x = tile.first, .tile_z = tile.second, .x = at.x, .y = 0.0f, .z = at.z});
    return hit ? hit->place.y : 0.0;
}

void MarkLayers::lay_lines(const glm::dvec3& eye) {
    const double now = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;
    const auto centre = tile_of(eye.x, eye.z);
    // What is wanted: the shown layers' tiles, the nearest first.
    struct Wanted {
        PieceKey key;
        std::shared_ptr<const PlacedMarks> of;
        int apart = 0;
    };
    std::vector<Wanted> wanted;
    for (const auto& layer : layers_) {
        if (!layer.overlay.shown) continue;
        const auto file = files_.find(layer.path);
        if (file == files_.end() || !file->second.file.placed || !(file->second.geo == frame_.geo)) continue;
        const auto& placed = file->second.file.placed;
        for (int dz = -reach_tiles; dz <= reach_tiles; ++dz)
            for (int dx = -reach_tiles; dx <= reach_tiles; ++dx) {
                const TerrainKey tile{centre.first + dx, centre.second + dz};
                if (placed->tiles().contains(tile)) wanted.push_back({{layer.id, tile}, placed, (std::max)(std::abs(dx), std::abs(dz))});
            }
    }
    // Those no longer wanted go; one placed anew stays till it is made again.
    const auto by_key = [](const Wanted& a, const Wanted& b) { return a.key < b.key; };
    std::sort(wanted.begin(), wanted.end(), by_key);
    const auto find = [&](const PieceKey& key) -> const Wanted* {
        const auto it = std::lower_bound(wanted.begin(), wanted.end(), key, [](const Wanted& w, const PieceKey& k) { return w.key < k; });
        return it != wanted.end() && it->key == key ? &*it : nullptr;
    };
    if (std::erase_if(pieces_, [&](const auto& piece) { return !find(piece.first); }) > 0) changed_ = true;
    if (job_)
        if (const auto* still = find(job_->key); !still || still->of != job_->piece.of) job_.reset();
    std::stable_sort(wanted.begin(), wanted.end(), [](const Wanted& a, const Wanted& b) { return a.apart < b.apart; });

    const auto version = [&](const TerrainKey& tile) { return frame_.ground_version ? frame_.ground_version(tile) : std::uint64_t{0}; };
    const auto stale = [&](const Wanted& w) {
        const auto found = pieces_.find(w.key);
        if (found == pieces_.end()) return true;
        auto& piece = found->second;
        if (piece.of != w.of || piece.ground != version(w.key.second) || (w.apart <= 1 && !piece.fine)) return true;
        // Ground that came later, or was built anew: a few of its heights
        // looked at every two seconds.
        if (now - piece.checked < 2.0 && now >= piece.checked) return false;
        piece.checked = now;
        const auto other = [&](const glm::vec3& p) { return std::abs(ground_at(w.key.second, p) - p.y) > 0.05; };
        for (std::size_t i = 0; i < 3 && !piece.runs.empty(); ++i) {
            const auto& run = piece.runs[piece.runs.size() * i / 3].points;
            if (other(run[run.size() / 2])) return true;
        }
        return !piece.marks.empty() && (other(piece.marks.front()) || other(piece.marks[piece.marks.size() / 2]));
    };
    const auto start = std::chrono::steady_clock::now();
    const auto out_of_time = [&] { return threaded_ && std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() > frame_seconds; };
    std::size_t next = 0;
    while (!out_of_time()) {
        if (!job_) {
            while (next < wanted.size() && !stale(wanted[next])) ++next;
            if (next >= wanted.size()) break;
            const auto& w = wanted[next];
            const auto tile = w.key.second;
            const auto& there = w.of->tiles().at(tile);
            job_ = Job{.key = w.key, .piece = {.of = w.of, .fine = w.apart <= 1, .ground = version(tile), .checked = now}};
            for (const auto& run : there.runs) {
                auto& made = job_->piece.runs.emplace_back();
                made.line = run.line;
                for (const auto& p : dense(run.points, job_->piece.fine ? fine_step : coarse_step)) made.points.push_back(in_tile(tile, p, 0.0f));
            }
            for (const auto mark : there.marks) job_->piece.marks.push_back(in_tile(tile, *w.of->mark(mark), 0.0f));
        }
        // Their heights, some at a time.
        auto& piece = job_->piece;
        for (int i = 0; i < 64; ++i) {
            auto* points = job_->run < piece.runs.size() ? &piece.runs[job_->run].points : job_->run == piece.runs.size() ? &piece.marks : nullptr;
            if (!points) {
                pieces_[job_->key] = std::move(piece);
                job_.reset();
                changed_ = true;
                break;
            }
            if (job_->point >= points->size()) {
                ++job_->run;
                job_->point = 0;
                continue;
            }
            auto& p = (*points)[job_->point++];
            p.y = static_cast<float>(ground_at(job_->key.second, p));
        }
    }
    // Given to the game: at once when all are there, meanwhile a few times a second.
    const bool all = !job_ && next >= wanted.size();
    if (changed_ && (all || merged_at_ < 0.0 || now - merged_at_ > 0.15 || now < merged_at_)) {
        changed_ = false;
        merged_at_ = now;
        merge(centre);
    }
}

void MarkLayers::merge(const TerrainKey& centre) {
    auto out = std::make_shared<MapLines>();
    out->tile_x = centre.first;
    out->tile_z = centre.second;
    out->reach = static_cast<float>(reach);
    for (const auto& layer : layers_) {
        if (!layer.overlay.shown) continue;
        const auto alpha = static_cast<std::uint8_t>(std::clamp(std::lround(layer.overlay.opacity * 255.0), 1l, 255l));
        each_piece(layer, [&](const TerrainKey& tile, const Piece& piece) {
            const auto dx = static_cast<float>((tile.first - centre.first) * tile_size), dz = static_cast<float>((tile.second - centre.second) * tile_size);
            const auto& lines = piece.of->file().lines;
            for (const auto& run : piece.runs) {
                if (run.points.size() < 2) continue;
                const auto c = colour(layer.overlay, lines[run.line].colour);
                const std::array<std::uint8_t, 4> on{static_cast<std::uint8_t>(c >> 16), static_cast<std::uint8_t>(c >> 8), static_cast<std::uint8_t>(c), alpha};
                const std::array<std::uint8_t, 4> off{on[0], on[1], on[2], 0};
                const auto put = [&](const glm::vec3& p, const bool goes_on) {
                    out->points.push_back({.x = p.x + dx, .y = p.y + lift, .z = p.z + dz, .colour = goes_on ? on : off});
                };
                // An end at the tile's edge is a cut, the line goes on in the
                // next tile's run: the point beside it lies straight ahead,
                // so the game puts no end there.
                const auto beside = [](const glm::vec3& end, const glm::vec3& before) {
                    const auto at_edge = [](const float v) { return std::abs(std::abs(v) - static_cast<float>(tile_size * 0.5)) < 0.01f; };
                    return at_edge(end.x) || at_edge(end.z) ? end + (end - before) : end;
                };
                put(beside(run.points.front(), run.points[1]), false);
                for (std::size_t i = 0; i < run.points.size(); ++i) put(run.points[i], i + 1 < run.points.size());
                put(beside(run.points.back(), run.points[run.points.size() - 2]), false);
            }
        });
    }
    lines_ = out->points.empty() ? nullptr : std::move(out);
}

// The signs over the picture

void MarkLayers::draw_in_picture(const ImVec2 pos, const ImVec2 size) {
    signs_drawn_ = names_drawn_ = 0;
    if (!frame_.shown || !frame_.frame || !frame_.frame->edit_camera.valid || frame_.frame->loading || size.x < 40.0f || size.y < 40.0f) return;
    const auto& camera = frame_.frame->edit_camera;
    const glm::dvec3 origin{camera.origin.tile_x * tile_size + camera.origin.x, camera.origin.y, camera.origin.tile_z * tile_size + camera.origin.z};
    const glm::mat4 to_clip = glm::perspective(camera.fov, camera.aspect, 0.05f, 20000.0f) * camera.view;
    const glm::vec3 eye(glm::inverse(camera.view)[3]);
    struct Sign {
        std::size_t layer = 0;
        std::uint32_t mark = 0;
        const formats::GeoMark* of = nullptr;
        ImVec2 at;                 // its place on the ground
        double distance = 0.0;
        std::uint64_t id = 0;
    };
    std::vector<Sign> signs;
    for (std::size_t l = 0; l < layers_.size(); ++l) {
        const auto& layer = layers_[l];
        if (!layer.overlay.shown) continue;
        each_piece(layer, [&](const TerrainKey& tile, const Piece& piece) {
            if (piece.marks.empty()) return;
            const glm::vec3 corner(glm::dvec3(tile.first * tile_size, 0.0, tile.second * tile_size) - origin);
            const auto& numbers = piece.of->tiles().at(tile).marks;
            for (std::size_t i = 0; i < piece.marks.size(); ++i) {
                const glm::vec3 p = corner + piece.marks[i];
                const auto clip = to_clip * glm::vec4(p, 1.0f);
                if (clip.w < 0.5f || std::abs(clip.x) > clip.w * 1.1f || std::abs(clip.y) > clip.w * 1.2f) continue;
                const double distance = glm::length(p - eye);
                if (distance > reach) continue;
                signs.push_back({.layer = l,
                                 .mark = numbers[i],
                                 .of = &piece.of->file().marks[numbers[i]],
                                 .at = {pos.x + (clip.x / clip.w + 1.0f) * 0.5f * size.x, pos.y + (1.0f - clip.y / clip.w) * 0.5f * size.y},
                                 .distance = distance,
                                 .id = static_cast<std::uint64_t>(layer.id) << 32 | numbers[i]});
            }
        });
    }
    const auto nearer = [](const Sign& a, const Sign& b) { return a.distance != b.distance ? a.distance < b.distance : a.id < b.id; };
    if (signs.size() > most_signs * 4) {
        std::nth_element(signs.begin(), signs.begin() + most_signs * 4, signs.end(), nearer);
        signs.resize(most_signs * 4);
    }
    std::sort(signs.begin(), signs.end(), nearer);
    Cells cells(look::px(9.0f));
    std::erase_if(signs, [&](const Sign& s) { return !cells.take(s.at); });
    if (signs.size() > most_signs) signs.resize(most_signs);
    signs_drawn_ = signs.size();

    // Whether the ground hides them: a few a frame, those not looked at for
    // the longest first.
    if (frame_.bridge && frame_.bridge->ground_under) {
        for (int i = 0; i < 4; ++i) {
            const Sign* oldest = nullptr;
            for (const auto& s : signs)
                if (s.distance < 5500.0 && (!oldest || seen_[s.id].looked < seen_[oldest->id].looked)) oldest = &s;
            if (!oldest || seen_[oldest->id].looked == frames_) break;
            auto& seen = seen_[oldest->id];
            seen.looked = frames_;
            const auto hit = frame_.bridge->ground_under((oldest->at.x - pos.x) / size.x, (oldest->at.y - pos.y) / size.y);
            seen.hidden = false;
            if (hit) {
                const glm::dvec3 ground{hit->place.tile_x * tile_size + hit->place.x - origin.x, hit->place.y - origin.y, hit->place.tile_z * tile_size + hit->place.z - origin.z};
                seen.hidden = glm::length(ground - glm::dvec3(eye)) < oldest->distance * 0.96 - 3.0;
            }
        }
    }
    auto* list = ImGui::GetWindowDrawList();
    list->PushClipRect(pos, {pos.x + size.x, pos.y + size.y}, true);
    // A near one stands on a short leg, a far one is a dot on the ground.
    const auto leg = [](const Sign& s) { return look::px(static_cast<float>(16.0 * std::clamp((1800.0 - s.distance) / 900.0, 0.0, 1.0))); };
    const auto strength = [&](const Sign& s) {
        const double far = 1.0 - std::clamp((s.distance / reach - 0.7) / 0.3, 0.0, 1.0);
        return far * layers_[s.layer].overlay.opacity * (seen_[s.id].hidden ? 0.35 : 1.0);
    };
    for (auto it = signs.rbegin(); it != signs.rend(); ++it) {
        const auto& s = *it;
        auto& seen = seen_[s.id];
        seen.frame = frames_;
        const double alpha = strength(s);
        const auto c = colour(layers_[s.layer].overlay, s.of->colour);
        const float up = leg(s);
        const float radius = look::px(static_cast<float>(std::clamp(6.0 - s.distance / 1200.0, 3.0, 6.0)));
        const ImVec2 head{s.at.x, s.at.y - up};
        if (up > 1.0f) {
            list->AddLine(s.at, head, IM_COL32(0, 0, 0, static_cast<int>(130 * alpha)), look::px(3.5f));
            list->AddLine(s.at, head, paint(0xFFFFFF, alpha * 0.9), look::px(1.5f));
        }
        list->AddCircleFilled(head, radius + look::px(2.0f), IM_COL32(0, 0, 0, static_cast<int>(110 * alpha)));
        list->AddCircleFilled(head, radius + look::px(1.0f), paint(0xFFFFFF, alpha));
        list->AddCircleFilled(head, radius - look::px(0.5f), paint(c, alpha));
    }
    // The names, the nearest first.
    ImFont* font = look::font(look::Font::caption);
    std::vector<NameAsk> asks;
    std::vector<std::pair<const Sign*, std::string>> named;
    for (const auto& s : signs) {
        if (s.of->name.empty() || s.distance > names_within || seen_[s.id].hidden || asks.size() >= 160) continue;
        auto text = short_name(s.of->name);
        const auto box = name_size(font, text);
        asks.push_back({.x = s.at.x, .y = s.at.y - leg(s), .width = box.x, .height = box.y, .distance = s.distance, .shown = seen_[s.id].named});
        named.emplace_back(&s, std::move(text));
    }
    for (const auto& s : signs) seen_[s.id].named = false;
    for (const auto& place : place_names(asks, {pos.x, pos.y}, {pos.x + size.x, pos.y + size.y}, look::px(10.0f), most_names)) {
        const auto& [sign, text] = named[place.index];
        seen_[sign->id].named = true;
        draw_name(list, font, {place.x, place.y}, {asks[place.index].width, asks[place.index].height}, text, strength(*sign));
        ++names_drawn_;
    }
    list->PopClipRect();
    if (frames_ % 512 == 0) std::erase_if(seen_, [&](const auto& s) { return s.second.frame + 512 < frames_; });
}

void MarkLayers::draw_on_map(ImDrawList* list, const MapPicture& map) const {
    if (!frame_.shown) return;
    const ImVec2 centre{map.pos.x + map.size.x * 0.5f, map.pos.y + map.size.y * 0.5f};
    const auto to_screen = [&](const std::array<double, 2>& p, const double turn) {
        return ImVec2{static_cast<float>(centre.x + (p[0] + turn - map.middle[0]) * map.scale), static_cast<float>(centre.y + (p[1] - map.middle[1]) * map.scale)};
    };
    // The nearer way round the world.
    const auto turn_of = [&](const double x) { return x - map.middle[0] > 0.5 ? -1.0 : x - map.middle[0] < -0.5 ? 1.0 : 0.0; };
    const float margin = look::px(8.0f);
    const auto outside = [&](const ImVec2 low, const ImVec2 high) {
        return high.x < map.pos.x - margin || high.y < map.pos.y - margin || low.x > map.pos.x + map.size.x + margin || low.y > map.pos.y + map.size.y + margin;
    };
    std::vector<ImVec2> points;
    ImFont* font = look::font(look::Font::caption);
    std::vector<NameAsk> asks;
    std::vector<std::string> names;
    for (const auto& layer : layers_) {
        if (!layer.overlay.shown) continue;
        const auto found = files_.find(layer.path);
        if (found == files_.end() || !found->second.file.placed) continue;
        const auto& placed = *found->second.file.placed;
        const double alpha = layer.overlay.opacity;
        for (const auto& run : placed.map_runs()) {
            const double turn = turn_of(run.low[0]);
            const auto low = to_screen(run.low, turn), high = to_screen(run.high, turn);
            if (outside(low, high)) continue;
            points.clear();
            points.push_back(to_screen(run.points.front(), turn));
            // Points nearer than a pixel to the last one add nothing.
            if (high.x - low.x > 1.5f || high.y - low.y > 1.5f)
                for (std::size_t i = 1; i + 1 < run.points.size(); ++i) {
                    const auto p = to_screen(run.points[i], turn);
                    if (std::abs(p.x - points.back().x) + std::abs(p.y - points.back().y) >= 1.2f) points.push_back(p);
                }
            points.push_back(to_screen(run.points.back(), turn));
            const auto count = static_cast<int>(points.size());
            list->AddPolyline(points.data(), count, IM_COL32(0, 0, 0, static_cast<int>(90 * alpha)), 0, look::px(4.0f));
            list->AddPolyline(points.data(), count, paint(colour(layer.overlay, placed.file().lines[run.line].colour), alpha), 0, look::px(2.2f));
        }
        Cells cells(look::px(8.0f));
        const auto& marks = placed.map_marks();
        std::size_t drawn = 0;
        for (std::size_t i = 0; i < marks.size() && drawn < 3000; ++i) {
            const auto at = to_screen(marks[i], turn_of(marks[i][0]));
            if (outside(at, at) || !cells.take(at)) continue;
            ++drawn;
            const auto& mark = placed.file().marks[i];
            list->AddCircleFilled(at, look::px(5.0f), IM_COL32(0, 0, 0, static_cast<int>(110 * alpha)));
            list->AddCircleFilled(at, look::px(4.2f), paint(0xFFFFFF, alpha));
            list->AddCircleFilled(at, look::px(3.0f), paint(colour(layer.overlay, mark.colour), alpha));
            if (mark.name.empty() || asks.size() >= 400) continue;
            auto text = short_name(mark.name);
            const auto box = name_size(font, text);
            asks.push_back({.x = at.x, .y = at.y, .width = box.x, .height = box.y, .distance = static_cast<double>(asks.size())});
            names.push_back(std::move(text));
        }
    }
    for (const auto& place : place_names(asks, {map.pos.x, map.pos.y}, {map.pos.x + map.size.x, map.pos.y + map.size.y}, look::px(7.0f), 60))
        draw_name(list, font, {place.x, place.y}, {asks[place.index].width, asks[place.index].height}, names[place.index], 0.95);
}

} // namespace openrts::editor
