// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/industry/stores.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <sstream>
#include <utility>

#include <openrts/assets/model_loader.hpp>
#include <openrts/assets/store_heap.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/formats/shape_description.hpp>
#include <openrts/simulation/track_geometry.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::industry {
namespace {

using ui::trf;

constexpr float gap = 0.15f;                  // m between goods
constexpr std::uint32_t most_goods = 1000;    // of one store: more stand farther apart instead
constexpr float least_box = 0.2f;             // m: a model without a size of its own (RTS's gruz0.s) is none
constexpr double heap_part = 0.45;            // a heap model's volume in its box
constexpr std::uint32_t most_tiers = 10;

[[nodiscard]] std::string stem(const std::string& file) {
    auto name = core::fold_case(file);
    if (const auto slash = name.find_last_of("/\\"); slash != std::string::npos) name.erase(0, slash + 1);
    if (const auto dot = name.rfind('.'); dot != std::string::npos) name.erase(dot);
    return name;
}

[[nodiscard]] float across(const formats::CargoBox& box, const std::size_t axis) { return box.high[axis] - box.low[axis]; }

[[nodiscard]] bool sized(const formats::CargoBox& box) {
    for (std::size_t axis = 0; axis < 3; ++axis)
        if (!(across(box, axis) >= least_box) || across(box, axis) > 1.0e4f) return false;
    return true;
}

// The box of the model's points, each where its node puts it.
[[nodiscard]] std::optional<formats::CargoBox> points_box(const assets::Model& model) {
    if (!model.ok()) return std::nullopt;
    formats::CargoBox box{.low = {1.0e9f, 1.0e9f, 1.0e9f}, .high = {-1.0e9f, -1.0e9f, -1.0e9f}};
    for (const auto& draw : model.draws) {
        if (draw.level != 0) continue;
        for (std::uint32_t i = draw.first_index; i < draw.first_index + draw.index_count && i < model.indices.size(); ++i) {
            if (model.indices[i] >= model.vertices.size()) continue;
            const auto& v = model.vertices[model.indices[i]];
            std::array<float, 3> p{v.position[0], v.position[1], v.position[2]};
            int steps = 0;
            for (auto node = draw.node; node >= 0 && static_cast<std::size_t>(node) < model.nodes.size() && steps < 64; ++steps) {
                const auto& m = model.nodes[static_cast<std::size_t>(node)].values;
                p = {p[0] * m[0] + p[1] * m[3] + p[2] * m[6] + m[9], p[0] * m[1] + p[1] * m[4] + p[2] * m[7] + m[10],
                     p[0] * m[2] + p[1] * m[5] + p[2] * m[8] + m[11]};
                node = static_cast<std::size_t>(node) < model.parents.size() ? model.parents[static_cast<std::size_t>(node)] : -1;
            }
            for (std::size_t axis = 0; axis < 3; ++axis) {
                box.low[axis] = (std::min)(box.low[axis], p[axis]);
                box.high[axis] = (std::max)(box.high[axis], p[axis]);
            }
        }
    }
    return box;
}

// The model's bounding box: its .sd's, else its points' (the build's cargo
// has none in its .sd).
[[nodiscard]] std::optional<formats::CargoBox> model_box(const core::Vfs& vfs, const core::VirtualPath& shape) {
    if (const auto description = formats::load_shape_description(vfs, shape.with_extension(".sd")); description.ok()) {
        std::optional<formats::CargoBox> all;
        for (const auto& b : description.value->boxes) {
            // ESD_Complex's boxes may be turned: the points say better then.
            if (b.rotation != std::array<float, 3>{} || b.translation != std::array<float, 3>{}) {
                all.reset();
                break;
            }
            if (!all) all = formats::CargoBox{.low = b.low, .high = b.high};
            for (std::size_t axis = 0; axis < 3; ++axis) {
                all->low[axis] = (std::min)(all->low[axis], b.low[axis]);
                all->high[axis] = (std::max)(all->high[axis], b.high[axis]);
            }
        }
        if (all && sized(*all)) return all;
    }
    const auto box = points_box(assets::load_msts_shape(vfs, shape).model);
    return box && sized(*box) ? box : std::nullopt;
}

// "pallet_x3": three high of "pallet"; 0: says nothing of it.
[[nodiscard]] std::uint32_t take_tiers(std::string& name) {
    const auto at = name.rfind("_x");
    if (at == std::string::npos || at == 0 || at + 2 >= name.size() || name.size() - at > 4) return 0;
    std::uint32_t tiers = 0;
    for (std::size_t i = at + 2; i < name.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(name[i]))) return 0;
        tiers = tiers * 10 + static_cast<std::uint32_t>(name[i] - '0');
    }
    name.erase(at);
    return tiers;
}

// The bulk kind a model's name speaks of: «coal_pile2» is coal.
[[nodiscard]] const formats::CargoKind* kind_in(const std::string& name, const formats::CargoKinds& kinds) {
    std::string word;
    for (std::size_t i = 0; i <= name.size(); ++i) {
        const char c = i < name.size() ? name[i] : '_';
        if (std::isalpha(static_cast<unsigned char>(c)) || static_cast<unsigned char>(c) >= 0x80) {
            word += c;
            continue;
        }
        if (const auto* kind = word.empty() ? nullptr : kinds.find(word); kind && (kind->loading & formats::cargo_pile) && kind->density > 0.0f) return kind;
        word.clear();
    }
    return nullptr;
}

void set_out(Store& store) {
    const float w = across(store.box, 0), l = across(store.box, 2);
    const auto fit = [](const float ground, const float one) {
        return static_cast<std::uint32_t>(std::clamp(std::floor((ground + gap) / (one + gap)), 1.0f, 100000.0f));
    };
    store.columns = fit(store.place.width, w);
    store.rows = fit(store.place.length, l);
    store.step_x = w + gap;
    store.step_z = l + gap;
    // Too many to draw: fewer of them over the same ground.
    const double all = static_cast<double>(store.columns) * store.rows * store.tiers;
    if (all <= most_goods) return;
    const double thin = std::sqrt(all / most_goods);
    const auto fewer = [&](std::uint32_t& count, float& step) {
        const auto kept = (std::max)(1u, static_cast<std::uint32_t>(count / thin));
        step *= static_cast<float>(count) / static_cast<float>(kept);
        count = kept;
    };
    fewer(store.columns, store.step_x);
    fewer(store.rows, store.step_z);
}

} // namespace

std::uint32_t Store::seen(const double share) const noexcept {
    if (!(share > 0.0)) return 0;
    return static_cast<std::uint32_t>(std::clamp(std::ceil((std::min)(share, 1.0) * most() - 1.0e-6), 1.0, static_cast<double>(most())));
}

Store::Spot Store::spot(const std::uint32_t k) const noexcept {
    const auto stack = k / tiers;
    return {.x = (static_cast<float>(stack % columns) - static_cast<float>(columns - 1) * 0.5f) * step_x,
            .z = (static_cast<float>(stack / columns) - static_cast<float>(rows - 1) * 0.5f) * step_z,
            .tier = k % tiers};
}

float Store::height_seen(const double share) noexcept {
    // Between a ridge (the square root) and a cone (the cube root).
    return share > 0.0 ? static_cast<float>(std::pow((std::min)(share, 1.0), 0.4)) : 0.0f;
}

std::vector<Store> load_stores(const core::Vfs& vfs, const core::VirtualPath& route, const std::span<const assets::RouteStore> places,
                               const formats::CargoKinds& kinds, const std::vector<formats::CargoObject>& objects, std::vector<std::string>* problems) {
    std::vector<Store> out;
    // A name's store but for its ground: read once for all of it.
    struct Named {
        Store store;
        std::string problem;
    };
    std::map<std::string, Named> names;
    const auto find_shape = [&](const std::string& file) -> std::optional<core::VirtualPath> {
        for (const auto& folder : {route.str() + "/SHAPES/", std::string("GLOBAL/SHAPES/"), std::string("TRAINS/OBJECTS/CARGO/"), std::string("TRAINS/OBJECTS/")})
            if (const auto path = core::VirtualPath::parse(folder + file); path && vfs.exists(*path)) return path;
        return std::nullopt;
    };
    const auto read_name = [&](const std::string& name) {
        Named n;
        auto& s = n.store;
        if (const auto* kind = kinds.find(name); kind && kind->density > 0.0f) {
            if (!(kind->loading & formats::cargo_pile)) {
                n.problem = ui::tr("this cargo does not lie in a heap");
                return n;
            }
            s.look = Store::Look::heap;
            s.kind = kind->code;
            s.cargo = kind->id;
            return n;
        }
        const formats::CargoObject* object = nullptr;
        for (const auto& o : objects)
            if (core::fold_case(o.id) == name) object = &o;
        for (const auto& o : objects) {
            if (!object && stem(o.shape) == name) object = &o;
            if (object && !object->shape.empty() && stem(o.shape) == stem(object->shape)) s.objects.push_back(core::fold_case(o.id));
        }
        const auto shape = find_shape(object && !object->shape.empty() ? object->shape : name + ".s");
        if (!shape) {
            n.problem = ui::tr("no such cargo and no such model");
            return n;
        }
        s.shape = *shape;
        auto box = model_box(vfs, *shape);
        if (!box && object && object->size && sized(*object->size)) box = object->size;
        if (!box) {
            n.problem = trf("%s: the model has no size", shape->str().c_str());
            return n;
        }
        s.box = *box;
        if (object) {
            s.look = Store::Look::goods;
            s.cargo = object->id;
            s.name = object->name;
            s.tiers = std::clamp(object->stackable, 1u, most_tiers);
            s.capacity = object->mass; // of one, by their number below
        } else if (const auto* kind = kind_in(name, kinds)) {
            s.look = Store::Look::heap_shape;
            s.kind = kind->code;
            s.cargo = kind->id;
        } else {
            s.look = Store::Look::goods; // or one heap, by its ground below
        }
        return n;
    };
    // The whole name first: a model's may end in "_x2" itself.
    const auto read = [&](std::string name) {
        auto n = read_name(name);
        if (n.problem.empty()) return n;
        if (const auto tiers = take_tiers(name); tiers != 0) {
            n = read_name(name);
            n.store.tiers = std::clamp(tiers, 1u, most_tiers);
        }
        return n;
    };
    for (const auto& place : places) {
        const auto [at, fresh] = names.try_emplace(place.cargo);
        if (fresh) {
            at->second = read(place.cargo);
            if (problems && !at->second.problem.empty()) problems->push_back("orts_store_" + place.cargo + ": " + at->second.problem);
        }
        if (!at->second.problem.empty()) continue;
        Store store = at->second.store;
        store.place = place;
        const auto density = [&] {
            const auto* kind = kinds.find(store.kind);
            return kind ? static_cast<double>(kind->density) : 0.0;
        };
        if (store.look == Store::Look::heap) {
            const assets::StoreHeap heap(place.width, place.length);
            store.tall = heap.top();
            store.capacity = heap.volume() * density();
        } else {
            store.tall = across(store.box, 1);
            set_out(store);
            // One of a model nobody knows as a cargo: a heap by all likelihood.
            if (store.look == Store::Look::goods && store.objects.empty() && store.most() == 1) store.look = Store::Look::heap_shape;
            if (store.look == Store::Look::goods) store.capacity *= store.most();
            else store.capacity = static_cast<double>(across(store.box, 0)) * across(store.box, 1) * across(store.box, 2) * heap_part * density() * store.most();
        }
        out.push_back(std::move(store));
    }
    return out;
}

StoreStocks::StoreStocks(std::shared_ptr<const std::vector<Store>> stores) : stores_(std::move(stores)) {
    if (stores_) shares_.assign(stores_->size(), usual);
}

const std::vector<Store>& StoreStocks::stores() const noexcept {
    static const std::vector<Store> none;
    return stores_ ? *stores_ : none;
}

void StoreStocks::set(const std::size_t store, const double share) {
    if (store < shares_.size() && std::isfinite(share)) shares_[store] = std::clamp(share, 0.0, 1.0);
}

std::optional<std::size_t> StoreStocks::find(const std::int32_t tile_x, const std::int32_t tile_z, const std::uint32_t uid) const {
    const auto& all = stores();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].place.uid == uid && all[i].place.tile_x == tile_x && all[i].place.tile_z == tile_z) return i;
    return std::nullopt;
}

bool StoreStocks::worked(const std::span<const StoreLoad> before, const std::span<const StoreLoad> now, const double x, const double z) {
    if (empty()) return false;
    std::map<std::string, double> taken; // onto the car, kg by cargo; less than 0: off it
    for (const auto& load : now) taken[core::fold_case(load.cargo)] += load.mass;
    for (const auto& load : before) taken[core::fold_case(load.cargo)] -= load.mass;
    bool moved = false;
    const auto& all = stores();
    for (const auto& [cargo, mass] : taken) {
        if (cargo.empty() || std::abs(mass) < 0.5) continue;
        std::size_t nearest = all.size();
        double distance = reach;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto& store = all[i];
            if (store.capacity <= 0.0) continue;
            const bool his = store.objects.empty() ? core::fold_case(store.cargo) == cargo
                                                   : std::find(store.objects.begin(), store.objects.end(), cargo) != store.objects.end();
            if (!his) continue;
            const double dx = store.place.position.tile_x * simulation::tile_size + store.place.position.x - x;
            const double dz = store.place.position.tile_z * simulation::tile_size + store.place.position.z - z;
            if (const double d = std::hypot(dx, dz); d < distance) distance = d, nearest = i;
        }
        if (nearest == all.size()) continue;
        set(nearest, shares_[nearest] - mass / all[nearest].capacity);
        moved = true;
    }
    return moved;
}

void StoreStocks::run(const double seconds) {
    if (!(seconds > 0.0)) return;
    const double step = seconds / whole_in;
    for (auto& share : shares_) share = share < usual ? (std::min)(usual, share + step) : (std::max)(usual, share - step);
}

std::string StoreStocks::text() const {
    core::json5::Value root, list;
    root.kind = list.kind = core::json5::Kind::object;
    const auto& all = stores();
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (std::abs(shares_[i] - usual) < 0.0005) continue;
        core::json5::Value share;
        share.kind = core::json5::Kind::number;
        share.number = std::round(shares_[i] * 1000.0) / 1000.0;
        const auto& p = all[i].place;
        list.members.emplace_back(std::to_string(p.tile_x) + "," + std::to_string(p.tile_z) + "," + std::to_string(p.uid), std::move(share));
    }
    root.members.emplace_back("stores", std::move(list));
    return core::json5::write(root);
}

bool StoreStocks::read(const std::string_view text, std::string& error) {
    std::fill(shares_.begin(), shares_.end(), usual);
    const auto parsed = core::json5::parse(text);
    if (!parsed.ok() || !parsed.value->is_object()) {
        error = parsed.ok() ? "not an object" : parsed.error;
        return false;
    }
    const auto* list = parsed.value->find("stores");
    if (!list || !list->is_object()) return true;
    for (const auto& [key, share] : list->members) {
        std::istringstream fields(key);
        std::int32_t tile_x = 0, tile_z = 0;
        std::uint32_t uid = 0;
        char comma = 0;
        if (!share.is_number() || !(fields >> tile_x >> comma >> tile_z >> comma >> uid)) continue;
        if (const auto at = find(tile_x, tile_z, uid)) set(*at, share.number);
    }
    return true;
}

} // namespace openrts::industry
