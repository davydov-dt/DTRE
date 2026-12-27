// The occupancy from the trains' places (include/openrts/signalling/occupancy.hpp).

#include <openrts/signalling/occupancy.hpp>

#include <algorithm>
#include <cmath>

namespace openrts::signalling {

namespace {
// A train's end lying on a joint to the centimetre is not over it.
constexpr double touch_m = 0.01;
} // namespace

OccupancyBuilder::OccupancyBuilder(const Infrastructure& infra, const RouteBinding& binding) : infra_(infra), binding_(binding) {}

TrainExtent OccupancyBuilder::extent(const TrainPlace& place) const {
    TrainExtent out;
    out.train = place.train;
    out.number = place.number;
    out.kind = place.kind;
    out.standing = place.standing;
    out.certain = place.certain;
    // Rear to front; `up`: this edge runs the way the train's front looks.
    std::vector<std::pair<std::uint32_t, bool>> edges;
    std::vector<std::int64_t> middles; // of each: where the middle of its part under the train is along the line
    const auto add = [&](const std::uint32_t edge, const bool up, const RouteBinding::Span& p, const double low, const double high) {
        if (edge >= infra_.edges.size()) return;
        if (!edges.empty() && edges.back().first == edge) return;
        edges.emplace_back(edge, up);
        const double middle = 0.5 * (std::clamp(low, p.from, p.to) + std::clamp(high, p.from, p.to));
        const double share = p.to > p.from ? (middle - p.from) / (p.to - p.from) : 0.5;
        const auto a = infra_.nodes[infra_.edges[edge].a].at_mm, b = infra_.nodes[infra_.edges[edge].b].at_mm;
        middles.push_back(a + std::llround(static_cast<double>(b - a) * (p.forward ? share : 1.0 - share)));
    };
    for (const auto& span : place.spans) {
        const auto it = binding_.pieces.find(span.node);
        if (it == binding_.pieces.end()) continue;
        const auto& parts = it->second;
        const auto covers = [&](const RouteBinding::Span& p) { return p.to > span.low + touch_m && p.from < span.high - touch_m; };
        // A train shorter than the touch (a lone marker): the edge at its place.
        const bool point = span.high - span.low <= 2.0 * touch_m;
        if (point) {
            const auto edge = binding_.edge_at(span.node, 0.5 * (span.low + span.high));
            for (const auto& p : parts)
                if (p.edge == edge) add(edge, p.forward == span.forward, p, span.low, span.high);
            continue;
        }
        if (span.forward) {
            for (const auto& p : parts)
                if (covers(p)) add(p.edge, p.forward, p, span.low, span.high);
        } else {
            for (auto p = parts.rbegin(); p != parts.rend(); ++p)
                if (covers(*p)) add(p->edge, !p->forward, *p, span.low, span.high);
        }
    }
    if (edges.empty()) return out;
    // The head: the end it runs with.
    out.at_mm = place.rear_first ? middles.front() : middles.back();
    if (!place.rear_first) std::reverse(edges.begin(), edges.end());
    const bool front_up = edges.front().second;
    out.dir = static_cast<std::int8_t>(front_up != place.rear_first ? +1 : -1);
    out.edges.reserve(edges.size());
    for (const auto& [edge, _] : edges)
        if (std::find(out.edges.begin(), out.edges.end(), edge) == out.edges.end()) out.edges.push_back(edge);
    return out;
}

void OccupancyBuilder::build(const std::span<const TrainPlace> places, Field& field) const {
    field.extents.clear();
    field.extents.reserve(places.size());
    for (const auto& place : places) {
        auto e = extent(place);
        if (!e.edges.empty()) field.extents.push_back(std::move(e));
    }
}

std::uint8_t train_kind_of_number(const std::uint32_t number, const std::uint8_t otherwise) noexcept {
    if (number >= 1 && number <= 998) return 0;
    if ((number >= 6001 && number <= 6998) || (number >= 7001 && number <= 7998)) return 2;
    if (number >= 1001 && number <= 3998) return 1;
    return otherwise;
}

} // namespace openrts::signalling
