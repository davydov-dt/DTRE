// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/assets/mirror_faces.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <utility>

#include <openrts/core/virtual_path.hpp>

namespace openrts::assets {

namespace {

using Point = std::array<float, 3>;

Point operator-(const Point& a, const Point& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
Point cross(const Point& a, const Point& b) { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }
float dot(const Point& a, const Point& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
float length(const Point& a) { return std::sqrt(dot(a, a)); }

// What is a side mirror's glass, in the car's space (x right, y up, z its front).
constexpr float least_area = 0.015f, most_area = 0.3f; // m2
constexpr float least_aside = 1.2f;                    // off the car's middle
constexpr float least_height = 2.2f, most_height = 4.3f;
constexpr float least_along = 2.0f;                    // off its middle: at an end
constexpr float along = 0.8f;                          // it looks along the car, turned up to 37 degrees
// A mirror with its housing and arm, there: no part of it is farther across.
constexpr float most_part = 1.7f;
// Triangles of one flat piece: turned less than 8 degrees, off its plane
// less than a centimetre and a half.
constexpr float same_way = 0.99f, same_plane = 0.015f;

struct Triangle {
    std::array<Point, 3> local, at; // in its node's space, in the model's
    Point normal{};
    float area{};
    std::uint32_t first{}; // its first index in Model::indices
};

// A node's triangles of the nearest level, at rest. `held`: those of bones
// are left out, they are nowhere at rest.
std::vector<Triangle> node_triangles(const Model& model, const std::int32_t node) {
    std::vector<Triangle> found;
    std::vector<std::size_t> chain;
    for (auto at = node; at >= 0 && static_cast<std::size_t>(at) < model.nodes.size() && chain.size() <= model.nodes.size();
         at = static_cast<std::size_t>(at) < model.parents.size() ? model.parents[static_cast<std::size_t>(at)] : -1)
        chain.push_back(static_cast<std::size_t>(at));
    for (const auto& draw : model.draws) {
        if (draw.level != 0 || draw.node != node || held_by_bones(model, draw)) continue;
        for (std::uint32_t k = 0; k + 2 < draw.index_count && std::size_t{draw.first_index} + k + 2 < model.indices.size(); k += 3) {
            Triangle t;
            bool known = true;
            for (std::size_t c = 0; c < 3 && known; ++c) {
                const auto index = model.indices[draw.first_index + k + c];
                known = index < model.vertices.size();
                if (!known) break;
                const auto& from = model.vertices[index].position;
                Point p{from[0], from[1], from[2]};
                t.local[c] = p;
                for (const auto m : chain) {
                    const auto& v = model.nodes[m].values;
                    p = {p[0] * v[0] + p[1] * v[3] + p[2] * v[6] + v[9], p[0] * v[1] + p[1] * v[4] + p[2] * v[7] + v[10],
                         p[0] * v[2] + p[1] * v[5] + p[2] * v[8] + v[11]};
                }
                t.at[c] = p;
            }
            if (!known) continue;
            // A front face is wound clockwise in a left-handed space: its
            // edges' product points the way it looks.
            const auto product = cross(t.at[1] - t.at[0], t.at[2] - t.at[0]);
            const float size = length(product);
            if (!(size > 1e-7f) || !std::isfinite(size)) continue;
            t.normal = {product[0] / size, product[1] / size, product[2] / size};
            t.area = 0.5f * size;
            t.first = draw.first_index + k;
            found.push_back(t);
        }
    }
    return found;
}

// A flat piece: triangles of one plane, near each other.
struct Piece {
    std::vector<const Triangle*> of;
    Point sum{};    // of the normals by their areas
    Point middle{}; // of the triangles' middles, by their areas
    float area{};
    [[nodiscard]] Point normal() const {
        const float size = length(sum);
        return size > 0.0f ? Point{sum[0] / size, sum[1] / size, sum[2] / size} : Point{0.0f, 0.0f, 1.0f};
    }
    [[nodiscard]] Point centre() const { return {middle[0] / area, middle[1] / area, middle[2] / area}; }
    // How far from its middle its corners are at most.
    [[nodiscard]] float reach() const {
        const auto c = centre();
        float most = 0.0f;
        for (const auto* t : of)
            for (const auto& p : t->at) most = (std::max)(most, length(p - c));
        return most;
    }
    void add(const Triangle& t) {
        of.push_back(&t);
        for (std::size_t a = 0; a < 3; ++a) {
            sum[a] += t.normal[a] * t.area;
            middle[a] += (t.at[0][a] + t.at[1][a] + t.at[2][a]) / 3.0f * t.area;
        }
        area += t.area;
    }
};

bool touch(const Triangle& a, const Triangle& b) {
    constexpr float near = 0.004f; // m
    for (const auto& p : a.at)
        for (const auto& q : b.at)
            if (std::fabs(p[0] - q[0]) < near && std::fabs(p[1] - q[1]) < near && std::fabs(p[2] - q[2]) < near) return true;
    return false;
}

// The flat pieces of `triangles`, each held together by its triangles'
// corners. More than `most` triangles: none (a whole body).
std::vector<Piece> flat_pieces(const std::vector<Triangle>& triangles) {
    std::vector<Piece> pieces;
    std::vector<char> taken(triangles.size(), 0);
    for (std::size_t first = 0; first < triangles.size(); ++first) {
        if (taken[first]) continue;
        taken[first] = 1;
        Piece piece;
        piece.add(triangles[first]);
        const auto way = triangles[first].normal;
        const float plane = dot(way, triangles[first].at[0]);
        const auto lies = [&](const Triangle& t) {
            if (dot(t.normal, way) < same_way) return false;
            return std::all_of(t.at.begin(), t.at.end(), [&](const Point& p) { return std::fabs(dot(way, p) - plane) < same_plane; });
        };
        for (std::size_t done = 0; done < piece.of.size(); ++done) {
            const auto* from = piece.of[done];
            for (std::size_t k = first + 1; k < triangles.size(); ++k) {
                if (taken[k] || !lies(triangles[k]) || !touch(*from, triangles[k])) continue;
                taken[k] = 1;
                piece.add(triangles[k]);
            }
        }
        pieces.push_back(std::move(piece));
    }
    return pieces;
}

MirrorFace face_of(const Model& model, const std::int32_t node, const Piece& piece, const bool own_node) {
    MirrorFace out;
    out.node = node;
    if (node >= 0) out.name = model.nodes[static_cast<std::size_t>(node)].name;
    for (const auto* t : piece.of) out.points.insert(out.points.end(), t->local.begin(), t->local.end());
    out.centre = piece.centre();
    out.normal = piece.normal();
    out.area = piece.area;
    out.own_node = own_node;
    return out;
}

// It looks back along the car, from a side of an end of it.
bool looks_back(const Piece& piece) {
    const auto n = piece.normal(), c = piece.centre();
    return std::fabs(n[2]) >= along && n[2] * c[2] < 0.0f;
}

// How the node's part of a piece's end and side of the car lies: no bigger
// than a mirror with its arm is.
bool small_part(const std::vector<Triangle>& triangles, const Piece& piece) {
    const auto c = piece.centre();
    Point low = c, high = c;
    for (const auto& t : triangles)
        for (const auto& p : t.at) {
            if (p[0] * c[0] < 0.0f || p[2] * c[2] < 0.0f) continue;
            for (std::size_t a = 0; a < 3; ++a) low[a] = (std::min)(low[a], p[a]), high[a] = (std::max)(high[a], p[a]);
        }
    return high[0] - low[0] <= most_part && high[1] - low[1] <= most_part && high[2] - low[2] <= most_part;
}

// Of the pieces that lie one over another, the outer.
void keep_outer(std::vector<Piece>& pieces) {
    std::vector<char> under(pieces.size(), 0);
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        for (std::size_t k = 0; k < pieces.size(); ++k) {
            if (i == k || under[k]) continue;
            const auto n = pieces[k].normal();
            const auto off = pieces[i].centre() - pieces[k].centre();
            const float ahead = dot(off, n);
            const Point aside{off[0] - n[0] * ahead, off[1] - n[1] * ahead, off[2] - n[2] * ahead};
            // Its middle over the other's, up to 15 cm behind it. Of two in
            // one plane the larger, then the first.
            const bool behind = ahead < -0.0005f && ahead > -0.15f;
            const bool level = std::fabs(ahead) <= 0.0005f && (pieces[i].area < pieces[k].area || (pieces[i].area == pieces[k].area && k < i));
            if ((behind || level) && length(aside) < 0.5f * pieces[k].reach()) under[i] = 1;
        }
    }
    std::size_t at = 0;
    std::erase_if(pieces, [&](const Piece&) { return under[at++] != 0; });
}

// The node or one it hangs on is called a mirror.
bool called_mirror(const Model& model, std::int32_t node) {
    for (std::size_t guard = 0; node >= 0 && static_cast<std::size_t>(node) < model.nodes.size() && guard <= model.nodes.size(); ++guard) {
        if (mirror_name(model.nodes[static_cast<std::size_t>(node)].name)) return true;
        node = static_cast<std::size_t>(node) < model.parents.size() ? model.parents[static_cast<std::size_t>(node)] : -1;
    }
    return false;
}

// A part of a mirror touches it or stands this near to it (m), and no corner of
// it is farther from the glass's middle than an arm reaches.
constexpr float part_gap = 0.15f, part_reach = 1.0f;

struct Box {
    Point low{}, high{};
    void add(const Point& p) {
        for (std::size_t a = 0; a < 3; ++a) low[a] = (std::min)(low[a], p[a]), high[a] = (std::max)(high[a], p[a]);
    }
    [[nodiscard]] bool by(const Box& other, const float gap) const {
        for (std::size_t a = 0; a < 3; ++a)
            if (low[a] - other.high[a] > gap || other.low[a] - high[a] > gap) return false;
        return true;
    }
    [[nodiscard]] float reach(const Point& from) const {
        Point far_corner{};
        for (std::size_t a = 0; a < 3; ++a) far_corner[a] = (std::max)(std::fabs(low[a] - from[a]), std::fabs(high[a] - from[a]));
        return length(far_corner);
    }
};

// The triangles by what they hang together in, corner to corner: each one's
// group, and the groups' boxes in the model at rest.
std::vector<std::size_t> hang_together(const std::vector<Triangle>& triangles, std::vector<Box>& boxes) {
    std::vector<std::size_t> up(triangles.size());
    for (std::size_t i = 0; i < up.size(); ++i) up[i] = i;
    const auto top = [&](std::size_t i) {
        while (up[i] != i) i = up[i] = up[up[i]];
        return i;
    };
    std::map<std::array<std::int32_t, 3>, std::size_t> corners; // by the millimetre
    for (std::size_t i = 0; i < triangles.size(); ++i)
        for (const auto& p : triangles[i].at) {
            const auto mm = [](const float v) { return static_cast<std::int32_t>(std::lround(v * 1000.0f)); };
            const auto [at, fresh] = corners.try_emplace({mm(p[0]), mm(p[1]), mm(p[2])}, i);
            if (!fresh) up[top(i)] = top(at->second);
        }
    std::vector<std::size_t> group(triangles.size()), number(triangles.size(), triangles.size());
    for (std::size_t i = 0; i < triangles.size(); ++i) {
        auto& n = number[top(i)];
        if (n == triangles.size()) {
            n = boxes.size();
            boxes.push_back({triangles[i].at[0], triangles[i].at[0]});
        }
        group[i] = n;
        for (const auto& p : triangles[i].at) boxes[n].add(p);
    }
    return group;
}

constexpr float at_point = 0.5f;            // m: a mark's point off a face
constexpr std::size_t most_faces = 16;      // of a car: more is no car's mirrors
constexpr std::size_t most_triangles = 4096; // of a mirror's node

} // namespace

bool mirror_name(const std::string_view node) {
    std::string name;
    for (const char c : node) name += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (const std::string_view word : {"mirr", "zerk", "rearview", "\xD0\xB7\xD0\xB5\xD1\x80\xD0\xBA", "\xE7\xE5\xF0\xEA"})
        if (name.find(word) != std::string::npos) return true;
    // Capitals of the Cyrillic word: UTF-8, then CP1251.
    return node.find("\xD0\x97\xD0\x95\xD0\xA0\xD0\x9A") != std::string_view::npos || node.find("\xC7\xC5\xD0\xCA") != std::string_view::npos
           || node.find("\xD0\x97\xD0\xB5\xD1\x80\xD0\xBA") != std::string_view::npos || node.find("\xC7\xE5\xF0\xEA") != std::string_view::npos;
}

MirrorFace flat_face(const Model& model, const std::int32_t node, const std::array<float, 3>& at) {
    const auto triangles = node_triangles(model, node);
    const auto pieces = flat_pieces(triangles);
    const Piece* best = nullptr;
    float nearest = at_point;
    for (const auto& piece : pieces) {
        // To its middle, or to the triangle the point is on.
        float away = length(at - piece.centre());
        for (const auto* t : piece.of) {
            const float off = dot(at - t->at[0], t->normal);
            if (std::fabs(off) > 0.02f) continue;
            bool in = true;
            for (std::size_t c = 0; c < 3 && in; ++c) in = dot(cross(t->at[(c + 1) % 3] - t->at[c], at - t->at[c]), t->normal) >= -1e-5f;
            if (in) away = (std::min)(away, std::fabs(off));
        }
        if (away >= nearest) continue;
        nearest = away;
        best = &piece;
    }
    return best ? face_of(model, node, *best, small_part(triangles, *best)) : MirrorFace{};
}

std::vector<MirrorFace> mirror_faces(const Model& model, const std::span<const formats::CarMirror> marks) {
    std::vector<MirrorFace> out;
    std::vector<char> drawn(model.nodes.size(), 0);
    for (const auto& draw : model.draws)
        if (draw.level == 0 && draw.node >= 0 && static_cast<std::size_t>(draw.node) < drawn.size()) drawn[static_cast<std::size_t>(draw.node)] = 1;
    const auto same_node = [&](const formats::CarMirror& mark, const std::size_t node) {
        return core::fold_case(mark.node) == core::fold_case(model.nodes[node].name);
    };
    for (std::size_t node = 0; node < model.nodes.size(); ++node) {
        if (!drawn[node]) continue;
        const auto whole = std::find_if(marks.begin(), marks.end(), [&](const auto& mark) { return !mark.at && same_node(mark, node); });
        if (whole != marks.end() ? !whole->mirror : !called_mirror(model, static_cast<std::int32_t>(node))) continue;
        const bool by_hand = whole != marks.end();
        const auto triangles = node_triangles(model, static_cast<std::int32_t>(node));
        if (triangles.empty() || triangles.size() > most_triangles) continue;
        auto pieces = flat_pieces(triangles);
        std::erase_if(pieces, [&](const Piece& piece) {
            if (piece.area < (by_hand ? 0.003f : least_area) || piece.area > (by_hand ? 1.0f : most_area) || !looks_back(piece)) return true;
            if (by_hand) return false;
            const auto c = piece.centre();
            return std::fabs(c[0]) < least_aside || c[1] < least_height || c[1] > most_height || std::fabs(c[2]) < least_along
                   || !small_part(triangles, piece);
        });
        keep_outer(pieces);
        for (const auto& piece : pieces) out.push_back(face_of(model, static_cast<std::int32_t>(node), piece, small_part(triangles, piece)));
    }
    if (out.size() > most_faces) out.clear(); // called so for some other reason
    // The faces marked one by one.
    for (const auto& mark : marks) {
        if (!mark.at) continue;
        for (std::size_t node = 0; node < model.nodes.size(); ++node) {
            if (!drawn[node] || !same_node(mark, node)) continue;
            auto face = flat_face(model, static_cast<std::int32_t>(node), *mark.at);
            if (face.points.empty()) continue;
            std::erase_if(out, [&](const MirrorFace& other) { return other.node == face.node && length(other.centre - face.centre) < 0.01f; });
            if (mark.mirror && out.size() < most_faces) out.push_back(std::move(face));
            break;
        }
    }
    return out;
}

std::size_t part_mirrors(Model& model, const std::span<const MirrorFace> faces) {
    std::size_t made = 0;
    const auto nodes = model.nodes.size();
    for (std::size_t node = 0; node < nodes; ++node) {
        std::vector<Point> glasses;
        for (const auto& face : faces)
            if (face.own_node && face.node == static_cast<std::int32_t>(node)) glasses.push_back(face.centre);
        if (glasses.empty()) continue;
        const auto triangles = node_triangles(model, static_cast<std::int32_t>(node));
        std::vector<Box> boxes;
        const auto group = hang_together(triangles, boxes);
        // What holds a glass, then what is by that, and so on along its arm.
        std::vector<char> of_mirror(boxes.size(), 0);
        for (const auto& glass : glasses) {
            std::vector<std::size_t> found;
            for (std::size_t b = 0; b < boxes.size(); ++b)
                if (boxes[b].by({glass, glass}, part_gap) && boxes[b].reach(glass) <= part_reach) found.push_back(b);
            std::vector<char> seen(boxes.size(), 0);
            for (const auto b : found) seen[b] = 1;
            for (std::size_t done = 0; done < found.size(); ++done) {
                of_mirror[found[done]] = 1;
                for (std::size_t b = 0; b < boxes.size(); ++b) {
                    if (seen[b] || !boxes[b].by(boxes[found[done]], part_gap) || boxes[b].reach(glass) > part_reach) continue;
                    seen[b] = 1;
                    found.push_back(b);
                }
            }
        }
        std::set<std::uint32_t> rest; // the other triangles' first indices
        for (std::size_t i = 0; i < triangles.size(); ++i)
            if (!of_mirror[group[i]]) rest.insert(triangles[i].first);
        if (rest.empty()) continue;

        const auto own = static_cast<std::int32_t>(model.nodes.size());
        NodeMatrix still{};
        still.name = model.nodes[node].name + std::string(mirror_rest);
        still.values[0] = still.values[4] = still.values[8] = 1.0f;
        model.parents.resize(model.nodes.size(), -1);
        model.nodes.push_back(std::move(still));
        model.parents.push_back(static_cast<std::int32_t>(node));
        ++made;
        // Each of its draws in two, the mirror's first, both in their own order.
        for (std::size_t d = 0; d < model.draws.size(); ++d) {
            const auto draw = model.draws[d];
            if (draw.level != 0 || draw.node != static_cast<std::int32_t>(node) || held_by_bones(model, draw)) continue;
            const auto end = (std::min)(std::size_t{draw.first_index} + draw.index_count, model.indices.size());
            std::vector<std::uint32_t> kept, moved;
            for (std::size_t k = draw.first_index; k < end; k += 3) {
                auto& to = rest.contains(static_cast<std::uint32_t>(k)) ? moved : kept;
                for (std::size_t c = k; c < (std::min)(k + 3, end); ++c) to.push_back(model.indices[c]);
            }
            if (moved.empty()) continue;
            std::copy(moved.begin(), moved.end(), std::copy(kept.begin(), kept.end(), model.indices.begin() + draw.first_index));
            if (kept.empty()) {
                model.draws[d].node = own;
                continue;
            }
            model.draws[d].index_count = static_cast<std::uint32_t>(kept.size());
            auto other = draw;
            other.first_index = draw.first_index + static_cast<std::uint32_t>(kept.size());
            other.index_count = static_cast<std::uint32_t>(moved.size());
            other.node = own;
            model.draws.insert(model.draws.begin() + static_cast<std::ptrdiff_t>(d) + 1, other);
            ++d;
        }
    }
    return made;
}

std::int32_t mirror_rest_of(const Model& model, const std::int32_t node) {
    if (node < 0 || static_cast<std::size_t>(node) >= model.nodes.size() || static_cast<std::size_t>(node) >= model.parents.size()) return -1;
    return model.nodes[static_cast<std::size_t>(node)].name.ends_with(mirror_rest) ? model.parents[static_cast<std::size_t>(node)] : -1;
}

} // namespace openrts::assets
