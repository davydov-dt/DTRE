// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/project/block_models.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>
#include <tuple>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>

#include <openrts/assets/block_model.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/project/materials.hpp>
#include <openrts/scene/block.hpp>
#include <openrts/scene/components.hpp>

namespace openrts::project {

namespace {

constexpr double tile_size = 2048.0;
constexpr double touching = 0.0005; // m: nearer than this is on it
constexpr scene::ObjectId merged_id_base = 0x6000000000ull;

struct Plane {
    glm::dvec3 normal{0.0};
    double distance = 0.0;
};
struct Placed {
    const scene::BlockShape* block = nullptr;
    scene::Object* object = nullptr;
    scene::BlockGeometry geometry;
    glm::dmat4 at{1.0};
    std::vector<glm::dvec3> points; // on the tile
    std::vector<Plane> planes;      // of geometry.faces, on the tile
    glm::dvec3 low{0.0}, high{0.0};
    bool solid = false;             // through none of them
    std::vector<char> hidden;
};
using Polygon = std::vector<glm::dvec3>;

[[nodiscard]] double area_of(const Polygon& p) {
    glm::dvec3 sum{0.0};
    for (std::size_t k = 1; k + 1 < p.size(); ++k) sum += glm::cross(p[k] - p[0], p[k + 1] - p[0]);
    return glm::length(sum) * 0.5;
}

// The polygon in two: what is within the plane, what is past it.
void split(const Polygon& from, const Plane& plane, Polygon& in, Polygon& out) {
    in.clear();
    out.clear();
    for (std::size_t k = 0; k < from.size(); ++k) {
        const auto &a = from[k], &b = from[(k + 1) % from.size()];
        const double da = glm::dot(plane.normal, a) - plane.distance, db = glm::dot(plane.normal, b) - plane.distance;
        if (da <= touching) in.push_back(a);
        if (da >= -touching) out.push_back(a);
        if ((da < -touching && db > touching) || (da > touching && db < -touching)) {
            const auto p = a + (b - a) * (da / (da - db));
            in.push_back(p);
            out.push_back(p);
        }
    }
}

// Whether nothing of the face is seen: the others' insides are over all of
// it. A face over a part of another is not cut: only whole ones go.
[[nodiscard]] bool covered(const Placed& of, const std::size_t face, const std::size_t own, const std::vector<Placed>& all, const std::vector<std::size_t>& near_by) {
    const auto& part = of.geometry.faces[face];
    const auto& plane = of.planes[face];
    Polygon whole;
    for (const auto c : part.corners) whole.push_back(of.points[c]);
    const double least = (std::max)(1e-7, area_of(whole) * 1e-5);
    std::vector<Polygon> left{whole};
    Polygon in, out;
    for (const auto i : near_by) {
        const auto& other = all[i];
        if (!other.solid) continue;
        // Just over the face, is it inside the other one? A face of the other
        // in the same plane and the same way does not hide this one, unless
        // it is the same place twice: the first one's is drawn.
        bool apart = false;
        std::vector<Plane> cuts;
        for (const auto& p : other.planes) {
            const double along = glm::dot(p.normal, plane.normal);
            if (along > 1.0 - 1e-9 || along < -1.0 + 1e-9) {
                const double over = along * plane.distance - p.distance; // of the face's plane past this one
                if (over > touching || (along > 0.0 && over > -touching && i > own)) {
                    apart = true;
                    break;
                }
                continue;
            }
            cuts.push_back(p);
        }
        if (apart) continue;
        std::vector<Polygon> rest;
        for (auto& piece : left) {
            // What is outside of any of its planes stays.
            Polygon inside = piece;
            std::vector<Polygon> outside;
            for (const auto& cut : cuts) {
                split(inside, cut, in, out);
                if (out.size() >= 3 && area_of(out) > least) outside.push_back(out);
                inside = in;
                if (inside.size() < 3) break;
            }
            // Nothing of it under this one: as it was, not in pieces.
            if (inside.size() < 3 || area_of(inside) <= least) rest.push_back(std::move(piece));
            else
                for (auto& o : outside) rest.push_back(std::move(o));
        }
        left = std::move(rest);
        if (left.empty()) return true;
        if (left.size() > 64) return false; // under crumbs: drawn
    }
    return false;
}

void hide_faces(std::vector<Placed>& all) {
    std::vector<std::size_t> order(all.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](const auto a, const auto b) { return std::tuple(all[a].low.x, a) < std::tuple(all[b].low.x, b); });
    double widest = 0.0;
    for (const auto& p : all) widest = (std::max)(widest, p.high.x - p.low.x);
    const auto meet = [&](const Placed& a, const Placed& b) {
        for (int k = 0; k < 3; ++k)
            if (a.low[k] > b.high[k] + touching || b.low[k] > a.high[k] + touching) return false;
        return true;
    };
    for (std::size_t at = 0; at < order.size(); ++at) {
        auto& one = all[order[at]];
        std::vector<std::size_t> near_by;
        for (std::size_t k = at; k-- > 0 && all[order[k]].low.x + widest >= one.low.x - touching;)
            if (meet(one, all[order[k]])) near_by.push_back(order[k]);
        for (std::size_t k = at + 1; k < order.size() && all[order[k]].low.x <= one.high.x + touching; ++k)
            if (meet(one, all[order[k]])) near_by.push_back(order[k]);
        if (near_by.empty()) continue;
        std::sort(near_by.begin(), near_by.end());
        for (std::size_t f = 0; f < one.geometry.faces.size(); ++f)
            if (covered(one, f, order[at], all, near_by)) one.hidden[f] = 1;
    }
}

// Its corners and its faces' planes at its place (block, geometry, at).
// `through`: whether one sees through a material. False: it has no size there.
[[nodiscard]] bool stand(Placed& p, const std::function<bool(const std::string& material)>& through) {
    const glm::dmat3 turn(p.at);
    if (!(std::abs(glm::determinant(turn)) > 1e-18)) return false;
    const auto normals = glm::transpose(glm::inverse(turn));
    for (const auto& point : p.geometry.points) p.points.push_back(glm::dvec3(p.at * glm::dvec4(point, 1.0)));
    p.low = p.high = p.points.front();
    for (const auto& point : p.points) {
        p.low = glm::min(p.low, point);
        p.high = glm::max(p.high, point);
    }
    p.solid = true;
    for (const auto& face : p.geometry.faces) {
        const auto normal = glm::normalize(normals * face.normal);
        p.planes.push_back({normal, glm::dot(normal, p.points[face.corners.front()])});
        if (through(scene::face_look(*p.block, face.face)->material.path)) p.solid = false;
    }
    p.hidden.assign(p.geometry.faces.size(), 0);
    return true;
}

} // namespace

std::vector<assets::BlockPart> joined_blocks(const std::span<const StandingBlock> blocks, const std::function<bool(const std::string& material)>& through) {
    std::vector<Placed> all;
    for (const auto& each : blocks) {
        Placed p{.block = each.block, .geometry = scene::block_geometry(*each.block), .at = each.at};
        if (p.geometry.ok() && stand(p, through)) all.push_back(std::move(p));
    }
    hide_faces(all);
    std::vector<assets::BlockPart> parts;
    for (const auto& p : all) assets::add_block(parts, *p.block, p.geometry, p.at, p.hidden);
    std::erase_if(parts, [](const auto& part) { return part.indices.empty(); });
    std::sort(parts.begin(), parts.end(), [](const auto& a, const auto& b) { return a.material < b.material; });
    return parts;
}

BlockModels merge_blocks(scene::Scene& scene, const std::int32_t tile_x, const std::int32_t tile_z,
                         const std::function<std::optional<std::string>(std::string_view file)>& read) {
    BlockModels out;
    // The materials the faces name, each read once.
    struct Look {
        std::optional<formats::MaterialPatch> patch;
        bool through = false; // one sees through it
    };
    std::map<std::string, Look> looks;
    const auto look_of = [&](const std::string& name) -> const Look& {
        const auto [it, added] = looks.try_emplace(name);
        if (!added || name.empty()) return it->second;
        BlockModels::Look told{.name = name, .found = false, .error = {}};
        if (const auto bytes = read ? read(name) : std::nullopt) {
            told.found = true;
            auto parsed = formats::parse_material(*bytes, name, true);
            if (parsed.ok()) {
                auto patch = placed_material(std::move(parsed.patch), name, {}, block_models_folder);
                it->second.through = patch.alpha_mode && *patch.alpha_mode != formats::AlphaMode::opaque;
                it->second.patch = std::move(patch);
            } else {
                told.error = parsed.error;
            }
        }
        out.materials.push_back(std::move(told));
        return it->second;
    };

    std::vector<Placed> all;
    std::vector<scene::Object*> objects;
    for (auto* object : scene.ordered()) {
        const auto* block = object->get<scene::Block>();
        if (!block) continue;
        objects.push_back(object);
        const auto* msts = object->get<assets::MstsObject>();
        if (!msts || !object->active_in_hierarchy()) continue;
        Placed p{.block = block, .object = object, .geometry = scene::block_geometry(*block)};
        if (!p.geometry.ok()) {
            out.empty.push_back(object->name);
            continue;
        }
        const auto pose = scene::world_pose(*object);
        glm::dvec3 place = pose.position;
        if (const auto* link = object->get<scene::MstsLink>()) {
            place.x += (link->tile_x - tile_x) * tile_size;
            place.z += (link->tile_z - tile_z) * tile_size;
        }
        p.at = glm::dmat4(glm::mat3_cast(glm::normalize(glm::dquat(pose.rotation))));
        for (int k = 0; k < 3; ++k) p.at[k] *= static_cast<double>(pose.scale[k]);
        p.at[3] = glm::dvec4(place, 1.0);
        if (!stand(p, [&](const std::string& material) { return look_of(material).through; })) {
            out.empty.push_back(object->name);
            continue;
        }
        ++out.blocks;
        out.faces += p.geometry.faces.size();
        all.push_back(std::move(p));
    }
    hide_faces(all);

    // By the square its middle is in, and by what the .w says of it.
    struct Group {
        const assets::MstsObject* msts = nullptr;
        std::vector<const Placed*> blocks;
    };
    std::map<std::tuple<std::int64_t, std::int64_t, std::string>, Group> groups;
    for (const auto& p : all) {
        out.hidden += static_cast<std::size_t>(std::count(p.hidden.begin(), p.hidden.end(), char{1}));
        const auto* msts = p.object->get<assets::MstsObject>();
        const auto middle = (p.low + p.high) * 0.5;
        // (One right on a square's side: the same one whatever the last digit.)
        const auto cell = [](const double v) { return static_cast<std::int64_t>(std::floor((v + 0.001) / block_cell)); };
        auto says = core::json5::write(reflect::to_json5(*msts), {});
        // (What a derailed car hits is a model's ball: such a block is one of its own.)
        if (msts->collide_flags != 0) says += " " + std::to_string(p.object->id());
        auto& group = groups[{cell(middle.z), cell(middle.x), std::move(says)}];
        if (!group.msts) group.msts = msts;
        group.blocks.push_back(&p);
    }
    struct Made {
        std::string name;
        glm::dvec3 place{0.0};
        std::uint32_t uid = 0, static_flags = 0, collide_flags = 0;
        std::vector<std::string> other;
    };
    std::vector<Made> placed;
    std::uint32_t number = 0;
    for (const auto& [_, group] : groups) {
        // Its place: the middle of its blocks, on the lowest one's bottom.
        auto low = group.blocks.front()->low, high = group.blocks.front()->high;
        for (const auto* p : group.blocks) {
            low = glm::min(low, p->low);
            high = glm::max(high, p->high);
        }
        const auto rounded = [](const double v) { return std::round(v * 100.0) / 100.0; };
        const glm::dvec3 place{rounded((low.x + high.x) * 0.5), rounded(low.y), rounded((low.z + high.z) * 0.5)};
        std::vector<assets::BlockPart> parts;
        for (const auto* p : group.blocks) {
            auto at = p->at;
            at[3] -= glm::dvec4(place, 0.0);
            assets::add_block(parts, *p->block, p->geometry, at, p->hidden);
        }
        std::erase_if(parts, [](const auto& part) { return part.indices.empty(); });
        if (parts.empty()) continue;
        std::sort(parts.begin(), parts.end(), [](const auto& a, const auto& b) { return a.material < b.material; });
        BlockModels::File file;
        file.name = std::string(block_models_folder) + std::to_string(tile_x) + "_" + std::to_string(tile_z) + "_" + std::to_string(number) + ".s";
        file.uid = assets::block_uid_base + number;
        ++number;
        file.model = assets::block_model(std::move(parts), std::string(plain_block_image), [&](const std::string& material) { return look_of(material).patch; });
        placed.push_back({file.name, place, file.uid, group.msts->static_flags, group.msts->collide_flags, group.msts->other});
        out.files.push_back(std::move(file));
    }

    // The blocks' objects: what else they are, or nothing.
    for (auto it = objects.rbegin(); it != objects.rend(); ++it) { // children first
        auto* object = *it;
        const bool lamp = object->get<scene::Light>() != nullptr;
        std::vector<const scene::Component*> gone;
        for (const auto& component : object->components()) {
            const auto name = component->type_name();
            if (name == "Block" || (!lamp && !object->get<scene::Model>() && (name == "MstsObject" || name == "MstsLink"))) gone.push_back(component.get());
        }
        for (const auto* component : gone) object->remove(*component);
        if (object->components().size() <= 1 && object->children().empty()) scene.destroy(*object);
    }
    scene::ObjectId id = merged_id_base;
    for (auto& made : placed) {
        while (scene.find(id)) ++id;
        auto& object = scene.create("Blocks", nullptr, id++);
        object.transform().position = made.place;
        object.add<scene::Model>().file.path = std::move(made.name);
        auto& msts = object.add<assets::MstsObject>();
        msts.static_flags = made.static_flags;
        msts.collide_flags = made.collide_flags;
        msts.other = std::move(made.other);
        auto& link = object.add<scene::MstsLink>();
        link.tile_x = tile_x;
        link.tile_z = tile_z;
        link.uid = made.uid;
    }
    return out;
}

} // namespace openrts::project
