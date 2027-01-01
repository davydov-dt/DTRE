// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/formats/rolling_stock.hpp>
#include <openrts/simulation/cargo.hpp>
#include <openrts/simulation/train.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <numeric>
#include <sstream>
#include <string_view>

namespace openrts::simulation {

namespace {

// A car "standing" for a SpeedRange of 0: what the physics leaves of a
// braked train.
constexpr float standing_speed = 0.05f;

[[nodiscard]] bool bulk_load(const CarLoad& load) noexcept {
    return load.object.empty();
}

constexpr std::uint32_t poured = formats::cargo_poured;

// Two ids of the cargo files, any case.
[[nodiscard]] bool same_id(const std::string_view a, const std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const char x, const char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

} // namespace

CarCargo::CarCargo(const formats::WagonCargoDescription* description, std::array<float, 3> size, const float pair_load, const float own_load)
    : description_(description), size_(size), pair_load_((std::max)(pair_load, 0.0f)), own_load_(description ? (std::max)(own_load, 0.0f) : 0.0f) {
    // Emptied, it is loaded as its empty one is: up to the pair's load.
    if (own_load_ > 0.0f) pair_load_ = own_load_;
    restore({});
}

const formats::WagonCargoDescription* CarCargo::wagon_type(const formats::CargoDescriptions& descriptions, const std::string_view file, const float own_load) {
    if (const auto* own = descriptions.find(file)) return own;
    const auto dot = file.rfind('.');
    if (own_load <= 0.0f || dot == std::string_view::npos) return nullptr;
    const auto empty = formats::empty_pair_name(file.substr(0, dot));
    return empty.empty() ? nullptr : descriptions.find(empty + std::string(file.substr(dot)));
}

CarCargo CarCargo::of(const formats::CargoDescriptions& descriptions, const std::string_view file, const formats::WagonDefinition& definition,
                      const std::optional<std::array<float, 3>> size) {
    return {wagon_type(descriptions, file, definition.own_load), size.value_or(std::array<float, 3>{definition.width, definition.height, definition.length}),
            definition.pair_load, definition.own_load};
}

bool CarCargo::poured_into() const noexcept {
    return (loading() & poured) != 0;
}

// What a loader pours, a trestle and a rack empty. The file's own cargo:
// that of a car poured into; a flat car's, a covered one's is a crane's.
bool CarCargo::bulk(const CarLoad& load) const noexcept {
    return bulk_load(load) && (!load.own() || poured_into());
}

const CarLoad* CarCargo::own_left() const noexcept {
    const auto it = std::find_if(loads_.begin(), loads_.end(), [](const CarLoad& l) { return l.own(); });
    return it == loads_.end() ? nullptr : &*it;
}

bool CarCargo::may_be_own(const formats::CargoKind& kind) const noexcept {
    return (loading() & kind.loading) != 0;
}

bool CarCargo::own_unloads_at(const std::uint32_t pickup_loading) const noexcept {
    return (loading() & pickup_loading) != 0;
}

bool CarCargo::name_own_load(const formats::CargoKind* kind) {
    const auto it = std::find_if(loads_.begin(), loads_.end(), [](const CarLoad& l) { return l.own(); });
    if (it == loads_.end() || (kind && !may_be_own(*kind))) return false;
    it->cargo = kind ? kind->code : std::uint16_t{};
    // Its volume by the kind's density, no more than the car has room for.
    const float space = room();
    float volume = kind && kind->density > 0.0f ? own_load_ / kind->density : own_volume();
    if (space > 0.0f) volume = (std::min)(volume, space);
    it->volume = volume * (it->mass / it->whole);
    return true;
}

std::vector<std::size_t> name_own_cargoes(const std::span<CarCargo* const> cars, const formats::CargoKinds& kinds, const OwnCargoChoice& choice,
                                          const std::uint32_t train) {
    std::vector<std::size_t> named;
    if (!choice.named()) return named;
    const auto* one = choice.mixed ? nullptr : kinds.find(choice.kind);
    if (!choice.mixed && !one) return named;
    std::vector<const formats::CargoKind*> takes;
    for (std::size_t i = 0; i < cars.size() && (choice.cars == 0 || named.size() < choice.cars); ++i) {
        if (!cars[i] || !cars[i]->own_left()) continue;
        const auto* kind = one;
        if (choice.mixed) {
            takes.clear();
            for (const auto& k : kinds.all())
                if (cars[i]->may_be_own(k)) takes.push_back(&k);
            if (takes.empty()) continue;
            // splitmix64's finisher over the train and the car's place.
            std::uint64_t x = (std::uint64_t{train} << 32 | static_cast<std::uint32_t>(i)) + 0x9E3779B97F4A7C15ull;
            x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
            x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
            x ^= x >> 31;
            kind = takes[static_cast<std::size_t>(x % takes.size())];
        }
        if (cars[i]->name_own_load(kind)) named.push_back(i);
    }
    return named;
}

std::optional<TestPlace> read_test_place(const std::string& text) {
    TestPlace out;
    std::istringstream in(text);
    std::string what, cargo;
    if (!(in >> out.node >> out.offset >> what >> cargo >> out.cargo.cars) || !std::getline(in >> std::ws, out.consist)) return std::nullopt;
    out.put = what == "put";
    out.cargo.mixed = cargo == "mix";
    if (!out.cargo.mixed) out.cargo.kind = static_cast<std::uint16_t>(std::strtoul(cargo.c_str(), nullptr, 10));
    return out;
}

// The whole of it, not said which cargo: the car full; a car whose
// WagonType gives no room, as water.
float CarCargo::own_volume() const {
    const float space = room();
    return space > 0.0f ? space : own_load_ / 1000.0f;
}

std::vector<CarLoad> CarCargo::kept() const {
    auto out = loads_;
    if (emptied()) out.push_back({.whole = own_load_});
    return out;
}

void CarCargo::restore(std::vector<CarLoad> loads) {
    std::optional<CarLoad> own;
    std::erase_if(loads, [&](const CarLoad& load) {
        if (!load.own()) return false;
        if (!own) own = load;
        return true;
    });
    loads_ = std::move(loads);
    if (own_load_ <= 0.0f) return;
    const float left = own ? std::clamp(own->mass / own->whole, 0.0f, 1.0f) : 1.0f;
    if (!(left > 0.0f)) return;
    CarLoad load{.cargo = own ? own->cargo : std::uint16_t{}, .mass = left >= 1.0f ? own_load_ : own_load_ * left, .whole = own_load_};
    load.volume = own && own->volume > 0.0f ? own->volume * (own_load_ / own->whole) : own_volume() * left;
    // The first: a pickup takes from the last, what was poured on top of it.
    loads_.insert(loads_.begin(), std::move(load));
}

std::uint32_t CarCargo::loading() const noexcept {
    if (!description_) return 0;
    std::uint32_t bits = description_->loading;
    for (const auto& area : description_->areas) bits |= area.loading;
    return bits;
}

formats::CargoBox CarCargo::area_box(int area) const {
    if (description_ && area >= 1 && static_cast<std::size_t>(area) <= description_->areas.size()) {
        return description_->areas[static_cast<std::size_t>(area - 1)].box;
    }
    // No area: the car's Size box above its floor (RTS's "Bounding box").
    formats::CargoBox box;
    box.low = {-size_[0] * 0.5f, 1.3f, -size_[2] * 0.5f};
    box.high = {size_[0] * 0.5f, (std::max)(size_[1], 1.4f), size_[2] * 0.5f};
    return box;
}

float CarCargo::room(int area) const {
    if (!description_) return 0.0f;
    if (area >= 1) return area_box(area).volume();
    if (!description_->areas.empty()) {
        float sum = 0.0f;
        for (const auto& a : description_->areas) sum += a.box.volume();
        return sum;
    }
    return description_->capacity * box_volume();
}

float CarCargo::bulk_volume(int area) const {
    float sum = 0.0f;
    for (const auto& load : loads_) {
        if ((area == 0 || load.area == area) && (!load.own() || bulk(load))) sum += load.volume;
    }
    return sum;
}

namespace {
[[nodiscard]] bool of_kinds(const CarLoad& load, const std::span<const std::uint16_t> kinds) noexcept {
    return kinds.empty() || (load.own() && load.cargo == 0) || std::find(kinds.begin(), kinds.end(), load.cargo) != kinds.end();
}
} // namespace

float CarCargo::bulk_volume_of(const std::span<const std::uint16_t> kinds) const {
    float sum = 0.0f;
    for (const auto& load : loads_)
        if ((!load.own() || bulk(load)) && of_kinds(load, kinds)) sum += load.volume;
    return sum;
}

float CarCargo::load_mass() const {
    float sum = 0.0f;
    for (const auto& load : loads_) sum += load.mass;
    return sum;
}

float mass_over_file(const std::vector<CarLoad>& loads, const float own_load) noexcept {
    float sum = 0.0f;
    for (const auto& load : loads) {
        if (!load.own()) sum += load.mass;
        else if (own_load > 0.0f && load.mass < load.whole) sum -= own_load * (1.0f - (std::max)(load.mass, 0.0f) / load.whole);
    }
    return sum;
}

float CarCargo::mass_over_file() const {
    return simulation::mass_over_file(kept(), own_load_);
}

float CarCargo::mass_limit() const {
    if (!description_) return 0.0f;
    // Its file's own cargo in it: that is what it carries full, whatever its
    // WagonType bears (the installation's ballast hoppers: 63 t of 40; its
    // others 47 t of 75, full all the same).
    if (own_left()) return own_load_;
    if (description_->maximum_weight > 0.0f) return description_->maximum_weight * box_volume();
    // openRTS's own (RTS: no limit): the volume alone is a part of the Size
    // box, frame and bogies in it, and a tank of 67 t took 112 t of water
    // (testers, 2026-12-26). Only a car poured into: a crane's pieces have
    // masses of their own, and a loaded pair of a flat or a covered car is
    // one cargo of many, not the most it bears.
    return poured_into() ? pair_load_ : 0.0f;
}

float CarCargo::fill_percent() const {
    // rts1.exe 0x501FFC: by volume, or by mass when that is more.
    if (!description_) return 100.0f;
    const float space = room();
    const float by_volume = space > 0.0f ? bulk_volume() / space * 100.0f : 0.0f;
    const float limit = mass_limit();
    const float by_mass = limit > 0.0f ? load_mass() / limit * 100.0f : 0.0f;
    return (std::max)(by_volume, by_mass);
}

std::optional<int> CarCargo::area_at(float z, float margin) const {
    if (!description_) return std::nullopt;
    if (description_->areas.empty()) return 0;
    for (std::size_t i = 0; i < description_->areas.size(); ++i) {
        const auto& area = description_->areas[i];
        if (area.loading && !(area.loading & poured)) continue;
        if (z >= area.box.low[2] - margin && z <= area.box.high[2] + margin) return static_cast<int>(i + 1);
    }
    return std::nullopt;
}

float CarCargo::space_for(const formats::CargoKind& kind, int area) const {
    if (!description_) return 0.0f;
    // rts1.exe 0x5020E0: the car's room and its mass limit.
    float space = (std::max)(0.0f, room() - bulk_volume());
    if (area >= 1) space = (std::min)(space, (std::max)(0.0f, room(area) - bulk_volume(area)));
    if (const float limit = mass_limit(); limit > 0.0f && kind.density > 0.0f) {
        space = (std::min)(space, (std::max)(0.0f, (limit - load_mass()) / kind.density));
    }
    return space;
}

float CarCargo::move_bulk(const formats::CargoKind& kind, float volume, int area, const std::span<const std::uint16_t> only) {
    if (!description_ || volume == 0.0f) return 0.0f;
    if (volume > 0.0f) {
        // rts1.exe 0x5020E0: capped by the car's room and its mass limit.
        volume = (std::min)(volume, space_for(kind, area));
        if (volume <= 0.0f) return 0.0f;
        auto it = std::find_if(loads_.begin(), loads_.end(),
                               [&](const CarLoad& l) { return bulk_load(l) && !l.own() && l.cargo == kind.code && l.area == area; });
        if (it == loads_.end()) {
            loads_.push_back({.cargo = kind.code, .area = area});
            it = std::prev(loads_.end());
        }
        it->volume += volume;
        it->mass += volume * kind.density;
        return volume;
    }
    // Taking: from the bulk loads of the area (of `only`'s kinds), the last first.
    float wanted = -volume;
    float taken = 0.0f;
    for (auto it = loads_.rbegin(); it != loads_.rend() && wanted > 0.0f;) {
        if (!bulk(*it) || (area >= 1 && it->area != area) || it->volume <= 0.0f || !of_kinds(*it, only)) {
            ++it;
            continue;
        }
        const float part = (std::min)(wanted, it->volume);
        const float density = it->volume > 0.0f ? it->mass / it->volume : 0.0f;
        it->volume -= part;
        it->mass -= part * density;
        wanted -= part;
        taken += part;
        if (it->volume <= 1e-6f) {
            it = std::make_reverse_iterator(loads_.erase(std::next(it).base()));
        } else {
            ++it;
        }
    }
    return -taken;
}

int CarCargo::place_objects(const formats::CargoObject& object, std::uint16_t cargo, float mass, int count, int area,
                            CargoPlacement placement, bool centred, std::string* why) {
    if (!description_) {
        if (why) *why = "Failed to place cargo in the selected area";
        return 0;
    }
    // Its file's own cargo lies there yet, drawn by the car's shape.
    if (own_left()) {
        if (why) *why = "The car is loaded: unload it first";
        return 0;
    }
    // Area 0 with areas: the first that takes this loading type.
    if (area == 0 && !description_->areas.empty()) {
        for (std::size_t i = 0; i < description_->areas.size(); ++i) {
            const auto bits = description_->areas[i].loading;
            if (!bits || (bits & object.loading)) {
                area = static_cast<int>(i + 1);
                break;
            }
        }
    }
    const auto box = area_box(area);
    const auto e = object.extent();
    const float width = box.high[0] - box.low[0];
    const float height = box.high[1] - box.low[1];
    const float centre_x = (box.low[0] + box.high[0]) * 0.5f;
    const float centre_z = (box.low[2] + box.high[2]) * 0.5f;
    int placed = 0;
    for (int n = 0; n < count; ++n) {
        if (const float limit = mass_limit(); limit > 0.0f && load_mass() + mass > limit) {
            if (why) *why = "Wagon maximum weight limit reached";
            break;
        }
        // On a stack of its own kind first (Stackable high, room above).
        bool stacked = false;
        if (object.stackable > 1) {
            for (auto& load : loads_) {
                if (load.object != object.id || load.area != area || load.count >= static_cast<int>(object.stackable)) continue;
                if (static_cast<float>(load.count + 1) * e[1] > height + 0.01f) continue;
                ++load.count;
                load.mass += mass;
                load.volume += e[0] * e[1] * e[2];
                stacked = true;
                break;
            }
        }
        if (!stacked) {
            if (e[0] > width + 0.01f || e[1] > height + 0.01f || e[2] > box.high[2] - box.low[2] + 0.01f) {
                if (why) *why = "Failed to place cargo in the selected area";
                break;
            }
            // Free where no object of the area lies (x and z overlap).
            const auto free = [&](float x, float z) {
                if (x - e[0] * 0.5f < box.low[0] - 0.01f || x + e[0] * 0.5f > box.high[0] + 0.01f) return false;
                if (z - e[2] * 0.5f < box.low[2] - 0.01f || z + e[2] * 0.5f > box.high[2] + 0.01f) return false;
                for (const auto& load : loads_) {
                    if (bulk_load(load) || load.area != area) continue;
                    const bool apart_x = std::abs(load.position[0] - x) >= (load.extent[0] + e[0]) * 0.5f - 0.01f;
                    const bool apart_z = std::abs(load.position[2] - z) >= (load.extent[2] + e[2]) * 0.5f - 0.01f;
                    if (!apart_x && !apart_z) return false;
                }
                return true;
            };
            std::vector<float> xs;
            if (centred || e[0] * 2.0f > width) {
                xs = {centre_x};
            } else {
                xs = {box.low[0] + e[0] * 0.5f, box.high[0] - e[0] * 0.5f, centre_x};
            }
            std::vector<float> zs{box.low[2] + e[2] * 0.5f, box.high[2] - e[2] * 0.5f, centre_z};
            for (const auto& load : loads_) {
                if (bulk_load(load) || load.area != area) continue;
                zs.push_back(load.position[2] + (load.extent[2] + e[2]) * 0.5f);
                zs.push_back(load.position[2] - (load.extent[2] + e[2]) * 0.5f);
            }
            // Front: the largest z (the car's front), Back: the smallest,
            // Center / Manual: the nearest the middle.
            const auto score = [&](float z) {
                switch (placement) {
                case CargoPlacement::front: return -z;
                case CargoPlacement::back: return z;
                default: return std::abs(z - centre_z);
                }
            };
            std::optional<std::array<float, 2>> best;
            float best_score = std::numeric_limits<float>::max();
            for (const float z : zs) {
                for (const float x : xs) {
                    if (!free(x, z)) continue;
                    const float s = score(z) + std::abs(x - centre_x) * 1e-3f;
                    if (s < best_score) {
                        best_score = s;
                        best = std::array<float, 2>{x, z};
                    }
                }
            }
            if (!best) {
                if (why) *why = "Failed to place cargo in the selected area";
                break;
            }
            loads_.push_back({.cargo = cargo,
                              .object = object.id,
                              .area = area,
                              .volume = e[0] * e[1] * e[2],
                              .mass = mass,
                              .count = 1,
                              .position = {(*best)[0], box.low[1], (*best)[1]},
                              .extent = e});
        }
        ++placed;
        if (placement == CargoPlacement::manual) break; // RTS: one item in manual mode
    }
    return placed;
}

std::optional<CarLoad> CarCargo::take_consist_load(const formats::ConsistFreight& freight, const formats::CargoKinds& kinds,
                                                   const std::span<const formats::CargoObject> objects, std::string* why) {
    const auto refuse = [&](const char* reason) {
        if (why) *why = reason;
        return std::nullopt;
    };
    constexpr const char* no_loading = "the car has no loading description (RTSCargo.dat)";
    constexpr const char* not_taken = "This car does not take this cargo";
    if (freight.remove) return refuse("");
    const auto* kind = freight.cargo_type.empty() ? nullptr : kinds.find(std::string_view(freight.cargo_type));
    const auto known_area = [&](const int area) {
        return description_ && area >= 1 && static_cast<std::size_t>(area) <= description_->areas.size();
    };

    if (!freight.cargo_object.empty()) {
        const auto object = std::find_if(objects.begin(), objects.end(),
                                         [&](const formats::CargoObject& o) { return same_id(o.id, freight.cargo_object); });
        if (object == objects.end()) return refuse("no such cargo object (RTSObjects.dat)");
        if (!description_) return refuse(no_loading);
        if (object->loading != 0 && !(loading() & object->loading)) return refuse(not_taken);
        if (!kind && !object->cargo.empty()) kind = kinds.find(std::string_view(object->cargo));
        const auto code = kind ? kind->code : std::uint16_t{};
        const float mass = freight.mass > 0.0f ? freight.mass : object->mass;
        const int area = known_area(freight.area) ? freight.area : 0;
        if (!freight.placed) {
            // No place given: where a crane would put it.
            if (place_objects(*object, code, mass, 1, area, CargoPlacement::center, true, why) == 0) return std::nullopt;
            return CarLoad{.cargo = code, .object = object->id, .area = area, .mass = mass};
        }
        // FreightAnimPosition is the shape's origin in the car; a load's
        // place the middle of its Size box's bottom.
        const auto e = object->extent();
        CarLoad load{.cargo = code,
                     .object = object->id,
                     .area = area,
                     .volume = freight.volume > 0.0f ? freight.volume : e[0] * e[1] * e[2],
                     .mass = mass,
                     .position = freight.position,
                     .extent = e};
        if (object->size) {
            load.position[0] += (object->size->low[0] + object->size->high[0]) * 0.5f;
            load.position[1] += object->size->low[1];
            load.position[2] += (object->size->low[2] + object->size->high[2]) * 0.5f;
        }
        // The area it stands in, so that a crane sees its place taken.
        for (std::size_t i = 0; i < description_->areas.size() && load.area == 0; ++i) {
            const auto& box = description_->areas[i].box;
            const bool across = load.position[0] >= box.low[0] && load.position[0] <= box.high[0];
            const bool along = load.position[2] >= box.low[2] && load.position[2] <= box.high[2];
            if (across && along) load.area = static_cast<int>(i + 1);
        }
        loads_.push_back(load);
        return load;
    }

    if (freight.cargo_type.empty()) return refuse("");
    if (!kind) return refuse("no such kind of cargo");
    // Mail, luggage, metal: no pickup pours them, they come as objects.
    if (!(kind->loading & poured)) return refuse("");
    if (!description_) return refuse(no_loading);
    if (!(loading() & kind->loading)) return refuse(not_taken); // the pickups' own test (Pickup::step)
    float mass = (std::max)(freight.mass, 0.0f);
    float volume = (std::max)(freight.volume, 0.0f);
    if (kind->density > 0.0f) {
        if (mass <= 0.0f) mass = volume * kind->density;
        if (volume <= 0.0f) volume = mass / kind->density;
    }
    if (mass <= 0.0f || volume <= 0.0f) return refuse("neither its mass nor its volume is given");

    // The areas a loader pours it in: each one that takes it, but for one
    // whose middle lies in another before it (a dump car's body, then the box
    // round the whole car): a pickup over it fills the first (area_at).
    std::vector<int> into;
    const auto& areas = description_->areas;
    const auto takes = [&](const int area) {
        const auto bits = areas[static_cast<std::size_t>(area - 1)].loading;
        return bits == 0 || (bits & kind->loading) != 0;
    };
    if (areas.empty()) {
        into.push_back(0); // a hopper, a tank: the car as a whole
    } else if (known_area(freight.area) && takes(freight.area)) {
        into.push_back(freight.area);
    } else {
        for (int area = 1; area <= static_cast<int>(areas.size()); ++area) {
            if (!takes(area)) continue;
            const auto& box = areas[static_cast<std::size_t>(area - 1)].box;
            const float middle = (box.low[2] + box.high[2]) * 0.5f;
            const bool covered = std::any_of(into.begin(), into.end(), [&](const int before) {
                const auto& other = areas[static_cast<std::size_t>(before - 1)].box;
                return middle >= other.low[2] && middle <= other.high[2];
            });
            if (!covered) into.push_back(area);
        }
        if (into.empty()) return refuse(not_taken);
    }
    float whole = 0.0f;
    if (into.size() > 1)
        for (const int area : into) whole += room(area);
    for (const int area : into) {
        const float share = into.size() == 1 ? 1.0f : whole > 0.0f ? room(area) / whole : 1.0f / static_cast<float>(into.size());
        auto it = std::find_if(loads_.begin(), loads_.end(),
                               [&](const CarLoad& l) { return bulk_load(l) && !l.own() && l.cargo == kind->code && l.area == area; });
        if (it == loads_.end()) it = loads_.insert(loads_.end(), CarLoad{.cargo = kind->code, .area = area});
        it->volume += volume * share;
        it->mass += mass * share;
    }
    return CarLoad{.cargo = kind->code, .area = into.size() == 1 ? into.front() : 0, .volume = volume, .mass = mass};
}

bool CarCargo::carries(const CarLoad& load) const {
    return std::any_of(loads_.begin(), loads_.end(), [&](const CarLoad& l) {
        if (l.own()) return false;
        return bulk_load(load) ? bulk_load(l) && l.cargo == load.cargo : l.object == load.object;
    });
}

bool CarCargo::unload(std::size_t index) {
    if (index >= loads_.size()) return false;
    loads_.erase(loads_.begin() + static_cast<std::ptrdiff_t>(index));
    return true;
}

void CarCargo::unload_all(int area) {
    std::erase_if(loads_, [&](const CarLoad& load) { return area == 0 || load.area == area; });
}

Pickup::Pickup(formats::PickupDescription description, const formats::CargoKinds& kinds) : description_(std::move(description)) {
    // A trestle loads nothing and keeps no stock: a cargo named in its file
    // is what it takes (a tester, 2026-12-29: one for sand only). RTS reads
    // none for it, and none of the installation's placed ones names any.
    if (unloads()) {
        const auto take = [&](const std::string& id) {
            if (id.empty()) return;
            const auto* kind = kinds.find(id);
            if (!kind || !(kind->loading & formats::cargo_pile)) {
                if (std::find(takes_unknown_.begin(), takes_unknown_.end(), id) == takes_unknown_.end()) takes_unknown_.push_back(id);
            } else if (std::find(takes_.begin(), takes_.end(), kind->code) == takes_.end()) {
                takes_.push_back(kind->code);
            }
        };
        take(description_.cargo);
        for (const auto& item : description_.table)
            if (item.object.empty()) take(item.cargo);
        file_takes_ = takes_;
        return;
    }
    cargo_ = description_.cargo.empty() ? nullptr : kinds.find(description_.cargo);
    if (!cargo_) {
        // MSTS's types name their cargo.
        switch (description_.type) {
        case 1: cargo_ = kinds.find("grain"); break;
        case 2:
        case 6: cargo_ = kinds.find("coal"); break;
        case 3: cargo_ = kinds.find("gravel"); break;
        case 4:
        case 10: cargo_ = kinds.find("sand"); break;
        case 5: cargo_ = kinds.find("water"); break;
        case 7: cargo_ = kinds.find("diesel"); break;
        case 16: cargo_ = kinds.find("oil"); break; // rts1.exe 0x4E4208
        default: break;
        }
    }
    // The stock: CargoTable's mass of its cargo, else none (unlimited).
    // Its id any case: CargoTable's is lower case, openRTS's own kinds keep
    // theirs as openRTSCargo.dat writes it (ASH). Until 2026-11-30 such a
    // pickup's stock went unread (unlimited).
    for (const auto& item : description_.table) {
        if (cargo_ && item.object.empty() && same_id(item.cargo, cargo_->id) && item.mass >= 0.0f) stock_ = item.mass;
    }
}

void Pickup::set_only(const std::optional<std::vector<std::uint16_t>>& kinds) {
    if (!kinds && !limited_) return;
    limited_ = kinds.has_value();
    constexpr std::uint16_t no_kind = 0xFFFF; // an empty list says any
    const auto of = [&](const std::vector<std::uint16_t>& said) {
        if (!kinds) return said;
        std::vector<std::uint16_t> out;
        for (const auto code : *kinds)
            if (said.empty() || std::find(said.begin(), said.end(), code) != said.end()) out.push_back(code);
        if (out.empty()) out.push_back(no_kind);
        return out;
    };
    takes_ = of(file_takes_);
    drains_ = of({});
    refused_ = kinds && cargo_ && std::find(kinds->begin(), kinds->end(), cargo_->code) == kinds->end();
}

bool Pickup::crane() const noexcept {
    return description_.type == 12 || description_.type == 14 || description_.type == 15;
}

bool Pickup::unloads() const noexcept {
    return description_.type == 13;
}

const char* Pickup::toggle(bool unload) {
    const auto type = description_.type;
    if (unload) {
        if (type == 12 || type == 14) {
            state_ = PickupState::off;
        } else if (type == 16 || type == 13 || type == 7 || type == 8 || type == 5) {
            state_ = PickupState::unloading;
            return "Unloading cargo";
        } else {
            return "This pickup does not unload";
        }
    } else {
        // off → ready → active → off (rts1.exe 0x4210FC: active only with a
        // car at it, else back to off).
        switch (state_) {
        case PickupState::off: state_ = PickupState::ready; break;
        case PickupState::ready: state_ = PickupState::active; break;
        default: state_ = PickupState::off; break;
        }
    }
    // Off: its points let their cars go.
    if (state_ == PickupState::off) served_.clear();
    switch (state_) {
    case PickupState::ready: return "Pickup ready";
    case PickupState::active: return "Pickup activated";
    default: return "Pickup off";
    }
}

void Pickup::take(float mass) {
    if (stock_ >= 0.0f) stock_ = (std::max)(0.0f, stock_ - mass);
}

namespace {

// No more room than this (m³; litres or seconds into a locomotive): full.
constexpr float tiny_amount = 1e-5f;
// A stock left under this (kg; a rack's litres): out.
constexpr float tiny_stock = 1e-3f;

// The key a point keeps its car by: the car's id, else its place.
[[nodiscard]] std::uint64_t car_key(const PickupCar& car, const std::size_t index) noexcept {
    return car.id != 0 ? car.id : (std::uint64_t{1} << 63) | static_cast<std::uint64_t>(index);
}

// Shares `budget` among `wants`, each at most its want: the smallest met in
// full, the rest split evenly (max-min fair), the same shares whatever order
// equal wants come in.
[[nodiscard]] std::vector<float> fair_shares(const std::vector<float>& wants, const float budget) {
    std::vector<float> out(wants.size(), 0.0f);
    std::vector<std::size_t> order(wants.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](const std::size_t a, const std::size_t b) { return wants[a] < wants[b]; });
    float left = (std::max)(budget, 0.0f);
    for (std::size_t k = 0; k < order.size(); ++k) {
        const float share = left / static_cast<float>(order.size() - k);
        const float given = (std::max)(0.0f, (std::min)(wants[order[k]], share));
        out[order[k]] = given;
        left = (std::max)(0.0f, left - given);
    }
    return out;
}

// How much a locomotive takes yet (Train::add_fuel, add_sand): fuel up to
// its .eng's MaxDieselLevel (5000 l when none, as RTS's DLL host), sand up to
// its MaxSandingTime.
[[nodiscard]] float engine_room(const PickupCar& car, const bool fuel) {
    if (!car.train || car.index >= car.train->cars().size()) return 0.0f;
    const auto& state = car.train->cars()[car.index];
    const auto* engine = state.definition && state.definition->engine ? &*state.definition->engine : nullptr;
    if (fuel) {
        if (state.fuel_left < 0.0f) return 0.0f;
        const float tank = engine && engine->max_diesel_level > 0.0f ? engine->max_diesel_level : 5000.0f;
        return (std::max)(0.0f, tank - state.fuel_left);
    }
    if (!engine || engine->max_sanding_time <= 0.0f || state.sand_left < 0.0f) return 0.0f;
    return (std::max)(0.0f, engine->max_sanding_time - state.sand_left);
}

// One point's reach of one car, as the matching sees it.
struct Edge {
    std::size_t point{};
    std::size_t car{}; // index into the cars given
    std::uint64_t key{};
    float distance{};
    int area{};
    bool inside = true;
    float room{}; // what the car takes (or gives) there yet
};

// Kuhn's augmenting path over the new edges: `point` takes one of its cars,
// the point that car had taking another of its own.
bool augment(const std::size_t point, const std::vector<Edge>& edges, const std::vector<std::vector<std::size_t>>& by_point,
             std::vector<int>& point_edge, std::vector<int>& car_point, std::vector<char>& visited) {
    for (const auto k : by_point[point]) {
        const auto car = edges[k].car;
        if (visited[car]) continue;
        visited[car] = 1;
        const int other = car_point[car];
        if (other < 0 || augment(static_cast<std::size_t>(other), edges, by_point, point_edge, car_point, visited)) {
            point_edge[point] = static_cast<int>(k);
            car_point[car] = static_cast<int>(point);
            return true;
        }
    }
    return false;
}

} // namespace

std::size_t Pickup::point_count() const noexcept {
    return (std::max)(description_.points.size(), std::size_t{1});
}

float Pickup::point_speed(const std::size_t point) const noexcept {
    if (point < description_.point_speeds.size() && description_.point_speeds[point] > 0.0f) return description_.point_speeds[point];
    return description_.speed > 0.0f ? description_.speed : 1.0f;
}

PickupStep Pickup::step(float dt, std::span<PickupCar> cars) {
    PickupStep result;
    if (state_ == PickupState::off) {
        served_.clear();
        return result;
    }
    const auto type = description_.type;
    const float top = (std::max)(description_.speed_max, standing_speed);
    const auto in_range = [&](const PickupCar& car) { return car.speed <= top && car.speed >= description_.speed_min - 1e-3f; };

    if (crane()) {
        for (std::size_t i = 0; i < cars.size(); ++i) {
            if (!cars[i].in_reach) continue;
            if (!in_range(cars[i])) {
                result.too_fast = true;
                continue;
            }
            if (state_ == PickupState::active) {
                result.dialog = true;
                result.car = static_cast<int>(i);
            }
            break;
        }
        return result;
    }

    // What each car gets here (rts1.exe 0x4E59A0): a diesel rack fills a
    // diesel's fuel and a sand box an engine's sand at the point's rate per
    // second, while switched on (a diesel rack fills a tank car, a sand box
    // pours into a car); a bulk loader pours the point's rate in m³/s, a
    // liquid rack a hundredth of it (Ctrl+Num3: drains a tank at that); a
    // trestle empties a loaded car at its DumpSpeed (else the point's rate),
    // below its DumpMaxVelocity, and ready becomes active by itself with one.
    const bool bulk = (type >= 1 && type <= 4) || type == 6 || type == 10;
    const bool liquid = type == 5 || type == 7 || type == 16;
    if (unloads() && state_ == PickupState::unloading) state_ = PickupState::ready;
    const bool draining = !unloads() && liquid && state_ == PickupState::unloading;
    enum class Service : std::uint8_t { none, engine, load, dump, drain };
    struct Look {
        Service service = Service::none;
        bool suitable = false; // this pickup works such a car
        bool other = false;    // loaded, but with nothing taken here; or what is poured here is not to be
        bool moving = false;   // outside SpeedRange (a trestle: over the car's DumpMaxVelocity too)
        float scale = 1.0f;    // its rate over the point's (a liquid rack's hundredth)
        float dump_rate{};     // a trestle: the car's DumpSpeed, m³/s (0: the point's rate)
        float cost{};          // the stock it takes per unit moved (kg per m³; a locomotive's litres 1), 0 none
    };
    std::vector<Look> looks(cars.size());
    bool any_service = false;
    for (std::size_t i = 0; i < cars.size(); ++i) {
        const auto& car = cars[i];
        auto& look = looks[i];
        const bool supplies = (type == 7 || type == 10) && car.engine && car.train && (type != 7 || car.diesel);
        if (unloads()) {
            look.service = Service::dump;
            look.suitable = car.cargo && car.cargo->loadable();
            // The file's own cargo nobody has named: what a trestle takes out
            // of such a car (not a tank car's).
            if (const auto* own = look.suitable ? car.cargo->own_left() : nullptr; own && own->cargo == 0)
                look.suitable = car.cargo->own_unloads_at(formats::cargo_pile | formats::cargo_dump);
            if (look.suitable) {
                const auto* d = car.cargo->description();
                const float limit = d->dump_max_velocity >= 0.0f ? (std::max)(d->dump_max_velocity, standing_speed) : top;
                look.moving = !in_range(car) || car.speed > limit;
                look.dump_rate = (std::max)(d->dump_speed, 0.0f);
                look.other = !takes_.empty() && car.cargo->bulk_volume() > tiny_amount && car.cargo->bulk_volume_of(takes_) <= tiny_amount;
            }
        } else if (supplies) {
            if (draining) continue; // Ctrl+Num3 drains tank cars, not a locomotive's tank
            look.service = Service::engine;
            look.suitable = true;
            look.moving = !in_range(car);
            look.cost = 1.0f;
        } else if (cargo_ && (bulk || liquid)) {
            look.service = draining ? Service::drain : Service::load;
            // Any rack drains any tank, whatever it pours itself.
            const auto takes = draining ? std::uint32_t{formats::cargo_tank} : cargo_->loading;
            look.suitable = car.cargo && car.cargo->loadable() && (car.cargo->loading() & takes) != 0;
            look.moving = !in_range(car);
            look.scale = liquid ? 0.01f : 1.0f;
            look.cost = look.service == Service::load && cargo_->density > 0.0f ? cargo_->density : 0.0f;
            look.other = !draining ? refused_ : look.suitable && !drains_.empty() && car.cargo->bulk_volume() > tiny_amount && car.cargo->bulk_volume_of(drains_) <= tiny_amount;
        }
        any_service = any_service || look.service != Service::none;
    }
    if (!any_service) {
        served_.clear();
        return result;
    }

    // Where each car stands to the points (the caller's reach; a car given
    // only `in_reach` stands at point 0), and what it takes there yet.
    const std::size_t points = point_count();
    const auto room_at = [&](const std::size_t i, const int area) -> float {
        const auto& car = cars[i];
        switch (looks[i].service) {
        case Service::engine: return engine_room(car, type == 7);
        case Service::load: return car.cargo->space_for(*cargo_, area);
        case Service::dump: return car.cargo->bulk_volume_of(takes_);
        case Service::drain: return car.cargo->bulk_volume_of(drains_);
        default: return 0.0f;
        }
    };
    std::vector<Edge> edges;
    for (std::size_t i = 0; i < cars.size(); ++i) {
        const auto& car = cars[i];
        const auto& look = looks[i];
        if (look.service == Service::none) continue;
        const auto key = car_key(car, i);
        const auto add = [&](const std::size_t point, const int area, const float distance, const bool inside) {
            Edge edge{.point = point, .car = i, .key = key, .distance = distance, .area = area, .inside = inside};
            if (look.suitable && !look.other) edge.room = room_at(i, area);
            edges.push_back(edge);
        };
        if (car.reach.empty()) {
            if (car.in_reach) add(0, car.area.value_or(0), 0.0f, true);
            continue;
        }
        for (const auto& reach : car.reach) {
            if (reach.point < points) add(reach.point, reach.area, (std::max)(reach.distance, 0.0f), reach.inside);
        }
    }

    // What it says: a car too fast at a point, one that takes none of its
    // cargo; and whether every car standing at it has nothing to take (or,
    // unloading, to give).
    bool any_seen = false, any_roomy = false;
    for (const auto& edge : edges) {
        if (!edge.inside) continue;
        const auto& look = looks[edge.car];
        if (!look.suitable) {
            if (look.service == Service::load || look.service == Service::drain) result.unsuitable = true;
            continue;
        }
        if (cars[edge.car].taken) continue;
        // Not emptied, for all it has nothing to give here: no "done" by it.
        if (look.other) {
            result.other_cargo = true;
            continue;
        }
        const bool roomy = edge.room > tiny_amount;
        if (look.moving) {
            if (roomy) result.too_fast = true;
            continue;
        }
        any_seen = true;
        any_roomy = any_roomy || roomy;
        if (look.service == Service::engine) result.engine = true;
        if (result.car < 0) result.car = static_cast<int>(edge.car);
    }

    // Each point serves one car and each car one point (RTS let a car under
    // two points fill twice as fast). A point keeps its car while the car
    // stays at it (within the margin past its reach) with something to take
    // or give, even moving too fast a moment (then it waits); a free point
    // takes the nearest free car standing in its reach (then by the point's
    // number and the car's id), and a point still left without one takes a
    // car another point took only for being nearer, that point taking
    // another car of its own (an augmenting path): as many served as can be,
    // the same whatever order the cars come in.
    const auto usable = [&](const Edge& edge, const bool fresh) {
        const auto& look = looks[edge.car];
        if (!look.suitable || cars[edge.car].taken || edge.room <= tiny_amount) return false;
        return !fresh || (edge.inside && !look.moving);
    };
    std::vector<int> point_edge(points, -1);
    std::vector<int> car_point(cars.size(), -1);
    for (const auto& held : served_) {
        if (held.point >= points || point_edge[held.point] >= 0) continue;
        for (std::size_t k = 0; k < edges.size(); ++k) {
            const auto& edge = edges[k];
            if (edge.point != held.point || edge.key != held.car || car_point[edge.car] >= 0 || !usable(edge, false)) continue;
            point_edge[edge.point] = static_cast<int>(k);
            car_point[edge.car] = static_cast<int>(edge.point);
            break;
        }
    }
    std::vector<std::size_t> fresh;
    for (std::size_t k = 0; k < edges.size(); ++k) {
        const auto& edge = edges[k];
        if (point_edge[edge.point] < 0 && car_point[edge.car] < 0 && usable(edge, true)) fresh.push_back(k);
    }
    std::sort(fresh.begin(), fresh.end(), [&](const std::size_t a, const std::size_t b) {
        const auto& x = edges[a];
        const auto& y = edges[b];
        if (x.distance != y.distance) return x.distance < y.distance;
        if (x.point != y.point) return x.point < y.point;
        return x.key < y.key;
    });
    for (const auto k : fresh) {
        const auto& edge = edges[k];
        if (point_edge[edge.point] >= 0 || car_point[edge.car] >= 0) continue;
        point_edge[edge.point] = static_cast<int>(k);
        car_point[edge.car] = static_cast<int>(edge.point);
    }
    std::vector<std::vector<std::size_t>> by_point(points);
    for (const auto k : fresh) by_point[edges[k].point].push_back(k); // each by distance, then the car's id
    for (std::size_t p = 0; p < points; ++p) {
        if (point_edge[p] >= 0 || by_point[p].empty()) continue;
        std::vector<char> visited(cars.size(), 0);
        augment(p, edges, by_point, point_edge, car_point, visited);
    }
    served_.clear();
    for (std::size_t p = 0; p < points; ++p) {
        if (point_edge[p] >= 0) served_.push_back({.point = p, .car = edges[static_cast<std::size_t>(point_edge[p])].key});
    }

    if (!served_.empty()) {
        if (unloads()) {
            if (state_ == PickupState::ready || state_ == PickupState::done) state_ = PickupState::active;
        } else if (!draining) {
            // A bulk loader: ready becomes active by itself over a car with
            // areas.
            if (bulk && state_ == PickupState::ready) {
                for (const auto& s : served_) {
                    const auto& edge = edges[static_cast<std::size_t>(point_edge[s.point])];
                    const auto* cargo = cars[edge.car].cargo;
                    if (looks[edge.car].service == Service::load && cargo && cargo->description() && !cargo->description()->areas.empty()) {
                        state_ = PickupState::active;
                        break;
                    }
                }
            }
            // Done (or out of cargo) and a car with room at it: active again
            // (still out of cargo, it says so again).
            if (state_ == PickupState::done || (state_ == PickupState::empty && stock_ != 0.0f)) state_ = PickupState::active;
        }
    }
    const bool working = draining || state_ == PickupState::active;

    // Each car served at its point's rate (a trestle: the car's DumpSpeed),
    // none while it moves too fast; then the pickup's whole rate
    // (TotalSpeed) and its stock, each shared fairly among them, so the
    // points never take more than either together.
    for (const auto& s : served_) {
        const auto& edge = edges[static_cast<std::size_t>(point_edge[s.point])];
        result.work.push_back({.car = static_cast<int>(edge.car), .point = s.point, .area = edge.area,
                               .engine = looks[edge.car].service == Service::engine});
    }
    bool wanted_stock = false;
    if (working && !result.work.empty()) {
        const std::size_t n = result.work.size();
        std::vector<float> amounts(n, 0.0f);
        for (std::size_t k = 0; k < n; ++k) {
            const auto& w = result.work[k];
            const auto& edge = edges[static_cast<std::size_t>(point_edge[w.point])];
            const auto& look = looks[edge.car];
            if (look.moving) continue;
            const float rate = look.service == Service::dump && look.dump_rate > 0.0f ? look.dump_rate : point_speed(w.point) * look.scale;
            amounts[k] = (std::min)(rate * dt, edge.room);
        }
        if (description_.total_speed > 0.0f) {
            std::vector<float> wants(n);
            for (std::size_t k = 0; k < n; ++k) wants[k] = amounts[k] / looks[static_cast<std::size_t>(result.work[k].car)].scale;
            const auto shares = fair_shares(wants, description_.total_speed * dt);
            for (std::size_t k = 0; k < n; ++k) amounts[k] = shares[k] * looks[static_cast<std::size_t>(result.work[k].car)].scale;
        }
        if (stock_ >= 0.0f) {
            std::vector<float> wants(n, 0.0f);
            bool costs = false;
            for (std::size_t k = 0; k < n; ++k) {
                const float cost = looks[static_cast<std::size_t>(result.work[k].car)].cost;
                if (cost <= 0.0f) continue;
                wants[k] = amounts[k] * cost;
                costs = true;
                wanted_stock = wanted_stock || amounts[k] > 0.0f;
            }
            if (costs) {
                const auto shares = fair_shares(wants, stock_);
                for (std::size_t k = 0; k < n; ++k) {
                    const float cost = looks[static_cast<std::size_t>(result.work[k].car)].cost;
                    if (cost > 0.0f) amounts[k] = shares[k] / cost;
                }
            }
        }
        for (std::size_t k = 0; k < n; ++k) {
            auto& w = result.work[k];
            auto& car = cars[static_cast<std::size_t>(w.car)];
            const auto& look = looks[static_cast<std::size_t>(w.car)];
            switch (look.service) {
            case Service::engine:
                w.volume = type == 7 ? car.train->add_fuel(car.index, amounts[k]) : car.train->add_sand(car.index, amounts[k]);
                break;
            case Service::load:
                w.volume = car.cargo->move_bulk(*cargo_, amounts[k], w.area);
                w.pouring = bulk && w.volume > 0.0f;
                break;
            case Service::dump:
                w.volume = car.cargo->move_bulk(formats::CargoKind{}, -amounts[k], 0, takes_);
                w.pouring = w.volume < 0.0f;
                break;
            case Service::drain: w.volume = car.cargo->move_bulk(*cargo_, -amounts[k], 0, drains_); break;
            default: break;
            }
            if (stock_ >= 0.0f && look.cost > 0.0f && w.volume > 0.0f) {
                stock_ = (std::max)(0.0f, stock_ - w.volume * look.cost);
                if (stock_ < tiny_stock) stock_ = 0.0f;
            }
            result.volume += w.volume;
            result.pouring = result.pouring || w.pouring;
        }
    }
    if (!result.work.empty()) result.car = result.work.front().car;

    // Out of its stock: empty. Nobody left to serve and every car standing
    // at it full (a trestle's: emptied): done; a rack's draining over, it is
    // ready (not filling the drained tank again by itself).
    if (working && !draining && !unloads() && wanted_stock && stock_ == 0.0f) state_ = PickupState::empty;
    if (served_.empty() && any_seen && !any_roomy) {
        if (draining) state_ = PickupState::ready;
        else if (state_ == PickupState::active) state_ = PickupState::done;
    }
    return result;
}

} // namespace openrts::simulation
