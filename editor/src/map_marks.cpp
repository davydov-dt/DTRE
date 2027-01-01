// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/editor/map_marks.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numeric>

#include <openrts/editor/overlays.hpp>

namespace openrts::editor {
namespace {

constexpr double tile_size = formats::route_tile_size;
// A piece longer than this between two of a line's points is parted by the
// latitude and the longitude, at most so many points in a file.
constexpr double longest_piece = 2000.0;
constexpr std::size_t most_parted = 2'000'000;
// A piece over more tiles than this (a file with points thrown over the
// world) is not drawn.
constexpr double most_tiles = 256.0;

[[nodiscard]] TerrainKey tile_of(const RoutePoint& at) {
    return {static_cast<std::int32_t>(std::floor((at.x + tile_size * 0.5) / tile_size)),
            static_cast<std::int32_t>(std::floor((at.z + tile_size * 0.5) / tile_size))};
}

[[nodiscard]] double length(const RoutePoint& a, const RoutePoint& b) {
    return std::hypot(b.x - a.x, b.z - a.z);
}

[[nodiscard]] std::optional<RoutePoint> placed(const formats::RouteGeo& geo, const formats::GeoPoint& at) {
    const auto place = geo.route_position(at.latitude, at.longitude);
    if (!place) return std::nullopt;
    return route_point(*place);
}

// Metres between two places, roughly (to part a piece by).
[[nodiscard]] double about(const formats::GeoPoint& a, const formats::GeoPoint& b) {
    constexpr double metres = 111320.0;
    const double middle = (a.latitude + b.latitude) * 0.5 * 3.14159265358979323846 / 180.0;
    return std::hypot((b.latitude - a.latitude) * metres, (b.longitude - a.longitude) * metres * std::cos(middle));
}

} // namespace

PlacedMarks::PlacedMarks(std::shared_ptr<const formats::GeoMarks> file, const formats::RouteGeo& geo) : file_(std::move(file)), geo_(geo) {
    // The file's middle.
    constexpr double far = std::numeric_limits<double>::max();
    double south = far, west = far, north = -far, east = -far;
    const auto each = [&](auto&& f) {
        for (const auto& m : file_->marks) f(m.at);
        for (const auto& line : file_->lines)
            for (const auto& part : line.parts)
                for (const auto& p : part) f(p);
    };
    each([&](const formats::GeoPoint& p) {
        south = (std::min)(south, p.latitude);
        north = (std::max)(north, p.latitude);
        west = (std::min)(west, p.longitude);
        east = (std::max)(east, p.longitude);
    });
    if (south <= north) {
        const formats::GeoPoint centre{.latitude = (south + north) * 0.5, .longitude = (west + east) * 0.5};
        double nearest = far;
        each([&](const formats::GeoPoint& p) {
            const double d = about(p, centre);
            if (d >= nearest) return;
            nearest = d;
            middle_ = p;
        });
    }
    marks_.reserve(file_->marks.size());
    map_marks_.reserve(file_->marks.size());
    for (std::uint32_t i = 0; i < file_->marks.size(); ++i) {
        marks_.push_back(placed(geo_, file_->marks[i].at));
        if (marks_.back()) tiles_[tile_of(*marks_.back())].marks.push_back(i);
        const auto p = mercator_pixel(file_->marks[i].at.latitude, file_->marks[i].at.longitude, 0);
        map_marks_.push_back({p[0] / 256.0, p[1] / 256.0});
    }
    line_middles_.resize(file_->lines.size());
    line_sizes_.resize(file_->lines.size(), 0.0);
    for (std::uint32_t i = 0; i < file_->lines.size(); ++i) put_line(i);
}

void PlacedMarks::put_line(const std::uint32_t index) {
    const auto& line = file_->lines[index];
    constexpr double far = std::numeric_limits<double>::max();
    RouteArea box{.west = far, .south = far, .east = -far, .north = -far};
    std::size_t longest = 0;
    for (const auto& part : line.parts) {
        // On the world's map, in pieces that share their ends.
        for (std::size_t from = 0; from + 1 < part.size(); from += map_run - 1) {
            MapRun run{.line = index};
            const auto to = (std::min)(from + map_run, part.size());
            run.low = {far, far};
            run.high = {-far, -far};
            for (auto i = from; i < to; ++i) {
                const auto p = mercator_pixel(part[i].latitude, part[i].longitude, 0);
                run.points.push_back({p[0] / 256.0, p[1] / 256.0});
                for (std::size_t k = 0; k < 2; ++k) {
                    run.low[k] = (std::min)(run.low[k], run.points.back()[k]);
                    run.high[k] = (std::max)(run.high[k], run.points.back()[k]);
                }
            }
            map_runs_.push_back(std::move(run));
        }
        // On the route: a run a tile, from the last one's end.
        Run* run = nullptr;
        TerrainKey run_tile{};
        std::optional<RoutePoint> last;
        const auto put = [&](const std::optional<RoutePoint>& next) {
            if (!next) {
                last.reset();
                run = nullptr;
                return;
            }
            box.west = (std::min)(box.west, next->x);
            box.east = (std::max)(box.east, next->x);
            box.south = (std::min)(box.south, next->z);
            box.north = (std::max)(box.north, next->z);
            if (!last) {
                last = next;
                return;
            }
            const auto a = *last, b = *next;
            last = next;
            const double dx = b.x - a.x, dz = b.z - a.z;
            if (dx == 0.0 && dz == 0.0) return;
            if (std::abs(dx) + std::abs(dz) > most_tiles * tile_size) {
                run = nullptr;
                return;
            }
            // Where it crosses the tiles' edges (a share of the way, in order).
            cuts_.clear();
            const auto crossings = [&](const double from, const double by) {
                if (by == 0.0) return;
                const double first = (from + tile_size * 0.5) / tile_size, end = first + by / tile_size;
                const double low = (std::min)(first, end), high = (std::max)(first, end);
                for (double edge = std::ceil(low); edge <= high; edge += 1.0) {
                    const double t = (edge - first) / (end - first);
                    if (t > 0.0 && t < 1.0) cuts_.push_back(t);
                }
            };
            crossings(a.x, dx);
            crossings(a.z, dz);
            std::sort(cuts_.begin(), cuts_.end());
            cuts_.push_back(1.0);
            double t0 = 0.0;
            for (const double t1 : cuts_) {
                if (t1 - t0 < 1e-12) continue;
                const double middle = (t0 + t1) * 0.5;
                const auto key = tile_of({a.x + dx * middle, a.z + dz * middle});
                const auto at = [&](const double t) { return t >= 1.0 ? b : RoutePoint{a.x + dx * t, a.z + dz * t}; };
                if (!run || run_tile != key) {
                    auto& runs = tiles_[key].runs;
                    runs.push_back({.line = index, .points = {at(t0)}});
                    run = &runs.back();
                    run_tile = key;
                }
                run->points.push_back(at(t1));
                t0 = t1;
            }
        };
        for (std::size_t i = 0; i < part.size(); ++i) {
            if (i > 0) {
                const auto& a = part[i - 1];
                const auto& b = part[i];
                const auto pieces = static_cast<std::size_t>((std::min)(std::ceil(about(a, b) / longest_piece), 1e5));
                if (pieces > 1 && parted_ + pieces <= most_parted) {
                    parted_ += pieces;
                    for (std::size_t k = 1; k < pieces; ++k) {
                        const double t = static_cast<double>(k) / static_cast<double>(pieces);
                        put(placed(geo_, {.latitude = a.latitude + (b.latitude - a.latitude) * t, .longitude = a.longitude + (b.longitude - a.longitude) * t}));
                    }
                }
            }
            const auto here = placed(geo_, part[i]);
            put(here);
            if (here && part.size() > longest && i >= part.size() / 2) {
                longest = part.size();
                line_middles_[index] = here;
            }
        }
    }
    if (box.west <= box.east) line_sizes_[index] = (std::max)(box.east - box.west, box.north - box.south);
}

std::optional<RoutePoint> PlacedMarks::mark(const std::size_t index) const {
    return index < marks_.size() ? marks_[index] : std::nullopt;
}

std::optional<RoutePoint> PlacedMarks::line_middle(const std::size_t index) const {
    return index < line_middles_.size() ? line_middles_[index] : std::nullopt;
}

double PlacedMarks::line_size(const std::size_t index) const {
    return index < line_sizes_.size() ? line_sizes_[index] : 0.0;
}

std::optional<RoutePoint> PlacedMarks::middle_place() const {
    return placed(geo_, middle_);
}

std::optional<double> PlacedMarks::distance(const std::span<const TerrainKey> route) const {
    if (route.empty() || tiles_.empty()) return std::nullopt;
    double nearest = std::numeric_limits<double>::max();
    for (const auto& [tile, _] : tiles_)
        for (const auto& [x, z] : route) {
            // Between the tiles' nearest edges.
            const double dx = (std::max)(std::abs(static_cast<double>(tile.first) - x) - 1.0, 0.0), dz = (std::max)(std::abs(static_cast<double>(tile.second) - z) - 1.0, 0.0);
            nearest = (std::min)(nearest, dx * dx + dz * dz);
            if (nearest == 0.0) return 0.0;
        }
    return std::sqrt(nearest) * tile_size;
}

std::vector<RoutePoint> dense(const std::span<const RoutePoint> points, const double step) {
    std::vector<RoutePoint> out;
    out.reserve(points.size());
    for (std::size_t i = 0; i < points.size(); ++i) {
        if (i > 0) {
            const auto &a = points[i - 1], &b = points[i];
            const auto pieces = static_cast<int>(std::ceil(length(a, b) / (std::max)(step, 0.1)));
            for (int k = 1; k < pieces; ++k) {
                const double t = static_cast<double>(k) / pieces;
                out.push_back({a.x + (b.x - a.x) * t, a.z + (b.z - a.z) * t});
            }
        }
        out.push_back(points[i]);
    }
    return out;
}

std::vector<NamePlace> place_names(const std::span<const NameAsk> asks, const std::array<float, 2> low, const std::array<float, 2> high, const float gap,
                                   const std::size_t most) {
    std::vector<std::size_t> order(asks.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    const auto weight = [&](const std::size_t i) { return asks[i].distance * (asks[i].shown ? 0.7 : 1.0); };
    std::stable_sort(order.begin(), order.end(), [&](const std::size_t a, const std::size_t b) { return weight(a) < weight(b); });
    struct Box {
        float x0, y0, x1, y1;
    };
    std::vector<Box> taken;
    std::vector<NamePlace> out;
    const auto free = [&](const Box& box) {
        if (box.x0 < low[0] || box.y0 < low[1] || box.x1 > high[0] || box.y1 > high[1]) return false;
        return std::none_of(taken.begin(), taken.end(), [&](const Box& t) { return box.x0 < t.x1 && t.x0 < box.x1 && box.y0 < t.y1 && t.y0 < box.y1; });
    };
    for (const auto i : order) {
        if (out.size() >= most) break;
        const auto& ask = asks[i];
        const float y = ask.y - ask.height * 0.5f;
        for (const float x : {ask.x + gap, ask.x - gap - ask.width}) {
            const Box box{x, y, x + ask.width, y + ask.height};
            if (!free(box)) continue;
            out.push_back({.index = i, .x = x, .y = y});
            taken.push_back(box);
            // Its sign: no other name over it.
            taken.push_back({ask.x - gap * 0.7f, ask.y - gap * 0.7f, ask.x + gap * 0.7f, ask.y + gap * 0.7f});
            break;
        }
    }
    return out;
}

std::string plain_text(const std::string_view text, const std::size_t most) {
    std::string out;
    bool tag = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (tag) {
            tag = c != '>';
            continue;
        }
        // A tag starts with a letter, '/' or '!': "a < b" is text.
        if (c == '<' && i + 1 < text.size() && (std::isalpha(static_cast<unsigned char>(text[i + 1])) || text[i + 1] == '/' || text[i + 1] == '!')) {
            tag = true;
            if (!out.empty() && out.back() != ' ') out += ' ';
            continue;
        }
        // HTML's own entities, left in a CDATA.
        char is = c;
        if (c == '&')
            for (const auto& [entity, letter] : {std::pair<std::string_view, char>{"&nbsp;", ' '}, {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&#39;", '\''}})
                if (text.substr(i, entity.size()) == entity) {
                    is = letter;
                    i += entity.size() - 1;
                    break;
                }
        if (static_cast<unsigned char>(is) <= 0x20) {
            if (!out.empty() && out.back() != ' ') out += ' ';
            continue;
        }
        // Never cut inside a character.
        if (out.size() >= most && (static_cast<unsigned char>(is) & 0xC0) != 0x80) {
            out += "...";
            return out;
        }
        out += is;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

std::string colour_text(const std::uint32_t colour) {
    char out[8];
    std::snprintf(out, sizeof out, "#%06x", static_cast<unsigned>(colour & 0xFFFFFF));
    return out;
}

std::optional<std::uint32_t> colour_of(const std::string_view text) {
    if (text.size() != 7 || text[0] != '#') return std::nullopt;
    std::uint32_t value = 0;
    const auto [end, failed] = std::from_chars(text.data() + 1, text.data() + text.size(), value, 16);
    if (failed != std::errc{} || end != text.data() + text.size()) return std::nullopt;
    return value;
}

} // namespace openrts::editor
