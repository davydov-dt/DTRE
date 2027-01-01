// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "layout.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>

#include <glm/geometric.hpp>

namespace openrts::zds {
namespace {

// A change of a side track's offset takes about 100 m of the main track
// (ZDS draws the turnout and its curves over one 100 m element; RRS's
// converter takes the same length).
constexpr double transition = 100.0;
// The side tracks' points, every so many metres.
constexpr double step = 10.0;
// ZDS's offset of the other main track (-7.47: the wrong line).
constexpr double other_main = -7.47;

// From 0 to 1 with no kink at either end (6x^5 - 15x^4 + 10x^3).
[[nodiscard]] double smooth(const double x) {
    const double t = std::clamp(x, 0.0, 1.0);
    return t * t * t * (t * (6.0 * t - 15.0) + 10.0);
}

[[nodiscard]] glm::dvec3 vec(const formats::ZdsPoint& p) { return {p.x, p.y, p.z}; }

// One main track as a line with distances along it.
struct Track {
    int t{};
    std::vector<glm::dvec3> points; // element starts, then the last end
    std::vector<double> along;      // the distance at each point

    explicit Track(const std::vector<formats::ZdsTrackElement>& elements, const int which) : t(which) {
        for (std::size_t i = 0; i < elements.size(); ++i) points.push_back(vec(elements[i].begin));
        if (!elements.empty()) points.push_back(vec(elements.back().end));
        double s = 0.0;
        for (std::size_t i = 0; i < points.size(); ++i) {
            if (i > 0) s += glm::length(points[i] - points[i - 1]);
            along.push_back(s);
        }
    }
    [[nodiscard]] double length() const { return along.empty() ? 0.0 : along.back(); }
    // The segment holding distance c.
    [[nodiscard]] std::size_t segment(const double c) const {
        if (points.size() < 2) return 0;
        const auto it = std::upper_bound(along.begin(), along.end(), c);
        const auto i = static_cast<std::size_t>(std::max<std::ptrdiff_t>(it - along.begin() - 1, 0));
        return (std::min)(i, points.size() - 2);
    }
    [[nodiscard]] glm::dvec3 point(const double c) const {
        if (points.size() < 2) return points.empty() ? glm::dvec3{} : points.front();
        const auto i = segment(c);
        const double l = along[i + 1] - along[i];
        const double f = l > 1e-9 ? (c - along[i]) / l : 0.0;
        return points[i] + (points[i + 1] - points[i]) * f;
    }
    // The way this track's trains run (track 2's: towards the start).
    [[nodiscard]] glm::dvec3 forward(const double c) const {
        if (points.size() < 2) return {0.0, 1.0, 0.0};
        const auto i = segment(c);
        glm::dvec3 d = points[i + 1] - points[i];
        d.z = 0.0;
        const double l = glm::length(d);
        d = l > 1e-9 ? d / l : glm::dvec3{0.0, 1.0, 0.0};
        return t == 0 ? d : -d;
    }
    // To the right of the way its trains run.
    [[nodiscard]] glm::dvec3 right(const double c) const {
        const auto f = forward(c);
        return {f.y, -f.x, 0.0};
    }
    // Where a point of this track's numbering stands: an element's start on
    // track 1, its end on track 2 (its trains come in at the end).
    [[nodiscard]] double at_element(const std::int32_t element) const {
        const auto i = static_cast<std::size_t>(std::clamp<std::int64_t>(element + (t == 1 ? 1 : 0), 0, static_cast<std::int64_t>(along.size()) - 1));
        return along.empty() ? 0.0 : along[i];
    }
    [[nodiscard]] double sign() const { return t == 0 ? 1.0 : -1.0; }
};

[[nodiscard]] LaidBranch lay_branch(const Track& track, const formats::ZdsBranch& branch, const std::size_t index, std::vector<PlacedSignal>& signals) {
    LaidBranch out{.track = track.t, .index = index, .comment = branch.comment};
    const double sign = track.sign();
    double previous = 0.0;
    const auto add = [&](const double c, const double offset) {
        const auto p = track.point(c) + track.right(c) * offset;
        if (out.points.empty() || glm::length(out.points.back() - p) > 0.05) out.points.push_back(p);
    };
    for (std::size_t k = 0; k < branch.points.size(); ++k) {
        const auto& point = branch.points[k];
        const double start = track.at_element(point.element);
        if (!point.signal.empty()) {
            // A side track's signal stands where its next change begins, on
            // the offset it has there.
            const double c = start;
            signals.push_back({.at = track.point(c) + track.right(c) * (previous + 2.5),
                               .facing = track.forward(c),
                               .liter = point.signal,
                               .type = "branch",
                               .track = track.t,
                               .on_branch = true});
        }
        if (std::abs(point.offset - other_main) < 0.2 || std::abs(previous - other_main) < 0.2) out.over_other_main = true;
        for (double u = 0.0; u <= transition + 1e-6; u += step) add(start + sign * u, previous + (point.offset - previous) * smooth(u / transition));
        if (k + 1 < branch.points.size()) {
            const double next = track.at_element(branch.points[k + 1].element);
            for (double u = transition + step; sign * (next - (start + sign * u)) > 0.0; u += step) add(start + sign * u, point.offset);
        }
        previous = point.offset;
    }
    // Its shunting signals: by their element, on the side track's offset
    // there (the nearest of its points across from the main track's point).
    for (const auto& s : branch.shunting) {
        const double c = track.at_element(s.element);
        const auto main_point = track.point(c);
        glm::dvec3 best = main_point;
        double best_distance = std::numeric_limits<double>::max();
        for (const auto& p : out.points) {
            const double d = glm::length(glm::dvec3{p.x - main_point.x, p.y - main_point.y, 0.0});
            if (std::abs(glm::dot(p - main_point, track.forward(c))) < step && d < best_distance) {
                best_distance = d;
                best = p;
            }
        }
        signals.push_back({.at = best + track.right(c) * 2.0, .facing = track.forward(c), .liter = s.liter, .type = "sh_sig", .track = track.t, .on_branch = true});
    }
    return out;
}

} // namespace

Layout lay_out(const formats::ZdsRoute& route) {
    Layout layout;
    const std::array<Track, 2> tracks{Track(route.tracks[0], 0), Track(route.tracks[1], 1)};
    for (int t = 0; t < 2; ++t) {
        const auto& track = tracks[static_cast<std::size_t>(t)];
        layout.mains[static_cast<std::size_t>(t)] = track.points;
        layout.along[static_cast<std::size_t>(t)] = track.along;
        layout.length[static_cast<std::size_t>(t)] = track.length();
        const auto& branches = route.branches[static_cast<std::size_t>(t)];
        for (std::size_t i = 0; i < branches.size(); ++i) layout.branches.push_back(lay_branch(track, branches[i], i, layout.signals));
        for (const auto& s : route.signals[static_cast<std::size_t>(t)]) {
            const double c = track.at_element(s.element);
            layout.signals.push_back({.at = track.point(c) + track.right(c) * 2.5, .facing = track.forward(c), .liter = s.liter, .type = s.type, .track = t});
        }
    }
    for (const auto& station : route.stations) {
        layout.stations.push_back({.at = tracks[0].point(tracks[0].at_element(station.forward)), .name = station.name});
    }
    return layout;
}

namespace {

[[nodiscard]] std::string escape(const std::string& text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default: out.push_back(c);
        }
    }
    return out;
}

void polyline(std::ofstream& out, const std::vector<glm::dvec3>& points, const char* colour, const double width, const char* dash = nullptr) {
    if (points.size() < 2) return;
    out << "<polyline fill=\"none\" stroke=\"" << colour << "\" stroke-width=\"" << width << "\" vector-effect=\"non-scaling-stroke\"";
    if (dash) out << " stroke-dasharray=\"" << dash << "\"";
    out << " points=\"";
    char buffer[64];
    for (const auto& p : points) {
        std::snprintf(buffer, sizeof buffer, "%.2f,%.2f ", p.x, -p.y);
        out << buffer;
    }
    out << "\"/>\n";
}

} // namespace

bool write_scheme(const Layout& layout, const std::filesystem::path& file, const std::string& title) {
    double lo_x = std::numeric_limits<double>::max(), lo_y = lo_x, hi_x = -lo_x, hi_y = -lo_x;
    for (const auto& main : layout.mains) {
        for (const auto& p : main) {
            lo_x = (std::min)(lo_x, p.x);
            hi_x = (std::max)(hi_x, p.x);
            lo_y = (std::min)(lo_y, p.y);
            hi_y = (std::max)(hi_y, p.y);
        }
    }
    if (lo_x > hi_x) return false;
    const double margin = 300.0;
    lo_x -= margin;
    lo_y -= margin;
    hi_x += margin;
    hi_y += margin;
    const double w = hi_x - lo_x, h = hi_y - lo_y;
    const double scale = 3000.0 / (std::max)(w, h);
    std::ofstream out(file, std::ios::binary);
    if (!out) return false;
    char buffer[256];
    std::snprintf(buffer, sizeof buffer,
                  "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%.0f\" height=\"%.0f\" viewBox=\"%.2f %.2f %.2f %.2f\">\n",
                  w * scale, h * scale, lo_x, -hi_y, w, h);
    out << buffer;
    out << "<rect x=\"" << lo_x << "\" y=\"" << -hi_y << "\" width=\"" << w << "\" height=\"" << h << "\" fill=\"#f7f7f2\"/>\n";
    for (const auto& main : layout.mains) polyline(out, main, "#303030", 1.6);
    for (const auto& branch : layout.branches) {
        polyline(out, branch.points, branch.over_other_main ? "#d07000" : "#1d8f3c", 1.3, branch.over_other_main ? "6 3" : nullptr);
    }
    const double text = (std::max)(w, h) / 600.0;
    for (const auto& s : layout.signals) {
        const char* colour = s.on_branch ? "#b00060" : s.type.ends_with("entr") ? "#d00000" : s.type.ends_with("exit") ? "#0040d0" : "#202020";
        std::snprintf(buffer, sizeof buffer, "<circle cx=\"%.2f\" cy=\"%.2f\" r=\"%.2f\" fill=\"%s\"/>\n", s.at.x, -s.at.y, text * 0.35, colour);
        out << buffer;
        std::snprintf(buffer, sizeof buffer, "<text x=\"%.2f\" y=\"%.2f\" font-size=\"%.2f\" font-family=\"sans-serif\" fill=\"%s\">", s.at.x + text * 0.5,
                      -s.at.y, text, colour);
        out << buffer << escape(s.liter) << "</text>\n";
    }
    for (const auto& st : layout.stations) {
        std::snprintf(buffer, sizeof buffer, "<text x=\"%.2f\" y=\"%.2f\" font-size=\"%.2f\" font-family=\"sans-serif\" font-weight=\"bold\" fill=\"#000\">",
                      st.at.x + text * 2.0, -st.at.y - text * 2.0, text * 2.5);
        out << buffer << escape(st.name) << "</text>\n";
    }
    std::snprintf(buffer, sizeof buffer, "<text x=\"%.2f\" y=\"%.2f\" font-size=\"%.2f\" font-family=\"sans-serif\" fill=\"#000\">", lo_x + text * 2.0,
                  -hi_y + text * 4.0, text * 3.0);
    out << buffer << escape(title) << "</text>\n</svg>\n";
    return static_cast<bool>(out);
}

bool write_dump(const Layout& layout, const std::filesystem::path& file) {
    std::ofstream out(file, std::ios::binary);
    if (!out) return false;
    char buffer[256];
    for (int t = 0; t < 2; ++t) {
        for (const auto& p : layout.mains[static_cast<std::size_t>(t)]) {
            std::snprintf(buffer, sizeof buffer, "main %d %.3f %.3f %.3f\n", t + 1, p.x, p.y, p.z);
            out << buffer;
        }
    }
    for (const auto& b : layout.branches) {
        for (const auto& p : b.points) {
            std::snprintf(buffer, sizeof buffer, "branch %d %zu %.3f %.3f %.3f\n", b.track + 1, b.index, p.x, p.y, p.z);
            out << buffer;
        }
    }
    for (const auto& s : layout.signals) {
        std::snprintf(buffer, sizeof buffer, "signal %d %s %.3f %.3f ", s.track + 1, s.on_branch ? "branch" : s.type.c_str(), s.at.x, s.at.y);
        out << buffer << s.liter << "\n";
    }
    for (const auto& st : layout.stations) {
        std::snprintf(buffer, sizeof buffer, "station %.3f %.3f ", st.at.x, st.at.y);
        out << buffer << st.name << "\n";
    }
    return static_cast<bool>(out);
}

} // namespace openrts::zds
