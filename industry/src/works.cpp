// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/industry/works.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <utility>

#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/industry/industries.hpp>
#include <openrts/industry/load.hpp>
#include <openrts/simulation/track_geometry.hpp>
#include <openrts/ui/cargo_text.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::industry {
namespace {

using core::json5::Kind;
using core::json5::Value;
using ui::trf;

constexpr double least_mass = 1.0e-3; // kg: less is nothing (a frame's pouring is counted too)

[[nodiscard]] Value object() {
    Value v;
    v.kind = Kind::object;
    return v;
}
[[nodiscard]] Value array() {
    Value v;
    v.kind = Kind::array;
    return v;
}
[[nodiscard]] Value text_value(std::string text) {
    Value v;
    v.kind = Kind::string;
    v.string = std::move(text);
    return v;
}
[[nodiscard]] Value number_value(const double number) {
    Value v;
    v.kind = Kind::number;
    v.number = number;
    return v;
}
// kg as t, to a kilogram.
[[nodiscard]] Value tonnes(const double mass) { return number_value(std::round(mass) / 1000.0); }

[[nodiscard]] bool measure(const Value& v) { return v.is_number() && std::isfinite(v.number) && v.number >= 0.0 && v.number <= 1.0e7; }

// {logs: 300, ...}, t.
[[nodiscard]] bool read_parts(const Value& v, std::vector<WorksPlan::Part>& into, std::string& error, const bool may_be_nothing) {
    if (!v.is_object()) {
        error = v.where() + ": cargoes with their tonnes expected, {coal: 60}";
        return false;
    }
    for (const auto& [cargo, mass] : v.members) {
        if (cargo.empty() || !measure(mass) || (!may_be_nothing && mass.number < 0.001)) {
            error = mass.where() + ": \"" + cargo + "\": its tonnes expected";
            return false;
        }
        const auto same = std::find_if(into.begin(), into.end(), [&](const auto& p) { return core::fold_case(p.cargo) == core::fold_case(cargo); });
        if (same != into.end()) same->mass += mass.number * 1000.0;
        else into.push_back({.cargo = cargo, .mass = mass.number * 1000.0});
    }
    return true;
}

[[nodiscard]] Value parts_value(const std::vector<WorksPlan::Part>& parts) {
    auto v = object();
    for (const auto& p : parts) v.members.emplace_back(p.cargo, tonnes(p.mass));
    return v;
}

[[nodiscard]] bool read_names(const Value& v, std::vector<std::string>& into) {
    if (!v.is_array()) return false;
    for (const auto& item : v.items) {
        if (!item.is_string() || item.string.empty()) return false;
        into.push_back(item.string);
    }
    return true;
}

[[nodiscard]] double sum(const std::vector<WorksPlan::Part>& parts) {
    double out = 0.0;
    for (const auto& p : parts) out += p.mass;
    return out;
}

[[nodiscard]] std::optional<WorksPlan> read_file(const core::Vfs& vfs, const std::optional<core::VirtualPath>& path, std::vector<std::string>* problems) {
    if (!path || !vfs.exists(*path)) return std::nullopt;
    std::string error;
    if (const auto text = vfs.read(*path, &error))
        if (auto plan = parse_works(*text, &error)) return plan;
    if (problems) problems->push_back(path->str() + ": " + error);
    return std::nullopt;
}

} // namespace

double usual_seconds(const WorksPlan::Recipe& recipe) noexcept {
    const double mass = recipe.takes.empty() ? sum(recipe.gives) : sum(recipe.takes);
    return (std::max)(mass / 60000.0 * 900.0, 1.0);
}

std::optional<WorksPlan> parse_works(const std::string_view text, std::string* error) {
    std::string why;
    const auto fail = [&](std::string what) {
        if (error) *error = std::move(what);
        return std::optional<WorksPlan>();
    };
    const auto parsed = core::json5::parse(text);
    if (!parsed.ok()) return fail(parsed.error);
    if (!parsed.value->is_object()) return fail("not an object");
    WorksPlan plan;
    for (const auto& [part, list] : parsed.value->members) {
        if (part != "cargoes" && part != "works") return fail(list.where() + ": \"" + part + "\" is not known (cargoes, works)");
        if (!list.is_object()) return fail(list.where() + ": " + part + ": not an object");
        for (const auto& [name, v] : list.members) {
            const auto what = v.where() + ": \"" + name + "\": ";
            if (name.empty() || !v.is_object()) return fail(what + "not an object");
            if (part == "cargoes") {
                CargoGroup group{.id = name};
                for (const auto& [key, value] : v.members) {
                    if (key == "name" && value.is_string()) group.name = value.string;
                    else if (key != "cargoes" || !read_names(value, group.cargoes)) return fail(value.where() + ": \"" + name + "\": name: \"...\" and cargoes: [\"...\"] expected");
                }
                if (group.cargoes.empty()) return fail(what + "no cargoes");
                plan.groups.push_back(std::move(group));
                continue;
            }
            WorksPlan::Works works{.name = name};
            for (const auto& [key, value] : v.members) {
                if (key == "places") {
                    if (!read_names(value, works.places)) return fail(value.where() + ": \"" + name + "\": places: a list of names expected");
                } else if (key == "stock") {
                    if (!read_parts(value, works.stock, why, true)) return fail(why);
                } else if (key == "recipes") {
                    if (!value.is_array()) return fail(value.where() + ": \"" + name + "\": recipes: a list expected");
                    for (const auto& item : value.items) {
                        if (!item.is_object()) return fail(item.where() + ": \"" + name + "\": a recipe {takes, gives, minutes} expected");
                        WorksPlan::Recipe recipe;
                        double minutes = 0.0;
                        for (const auto& [field, field_value] : item.members) {
                            if (field == "takes" || field == "gives") {
                                if (!read_parts(field_value, field == "takes" ? recipe.takes : recipe.gives, why, false)) return fail(why);
                            } else if (field == "minutes" && measure(field_value) && field_value.number > 0.0) {
                                minutes = field_value.number;
                            } else {
                                return fail(field_value.where() + ": \"" + name + "\": takes, gives and minutes expected in a recipe");
                            }
                        }
                        if (recipe.takes.empty() && recipe.gives.empty()) return fail(item.where() + ": \"" + name + "\": a recipe of nothing");
                        recipe.seconds = minutes > 0.0 ? minutes * 60.0 : usual_seconds(recipe);
                        works.recipes.push_back(std::move(recipe));
                    }
                } else {
                    return fail(value.where() + ": \"" + name + "\": \"" + key + "\" is not known (places, recipes, stock)");
                }
            }
            if (works.places.empty() || works.recipes.empty()) return fail(what + "its places and recipes expected");
            plan.works.push_back(std::move(works));
        }
    }
    return plan;
}

std::string write_works(const WorksPlan& plan) {
    using core::json5::key;
    using core::json5::write;
    std::string out = "{\n";
    if (!plan.groups.empty()) {
        out += "  cargoes: {\n";
        for (const auto& group : plan.groups) {
            auto v = object();
            if (!group.name.empty()) v.members.emplace_back("name", text_value(group.name));
            auto list = array();
            for (const auto& cargo : group.cargoes) list.items.push_back(text_value(cargo));
            v.members.emplace_back("cargoes", std::move(list));
            out += "    " + key(group.id) + ": " + write(v) + ",\n";
        }
        out += "  },\n";
    }
    out += "  works: {\n";
    for (const auto& works : plan.works) {
        auto places = array();
        for (const auto& place : works.places) places.items.push_back(text_value(place));
        out += "    " + key(works.name) + ": {\n      places: " + write(places) + ",\n      recipes: [\n";
        for (const auto& recipe : works.recipes) {
            auto v = object();
            if (!recipe.takes.empty()) v.members.emplace_back("takes", parts_value(recipe.takes));
            if (!recipe.gives.empty()) v.members.emplace_back("gives", parts_value(recipe.gives));
            v.members.emplace_back("minutes", number_value(std::round(recipe.seconds / 60.0 * 1000.0) / 1000.0));
            out += "        " + write(v) + ",\n";
        }
        out += "      ],\n";
        if (!works.stock.empty()) out += "      stock: " + write(parts_value(works.stock)) + ",\n";
        out += "    },\n";
    }
    return out + "  },\n}\n";
}

WorksPlan load_works(const core::Vfs& vfs, const core::VirtualPath& route, std::vector<std::string>* problems) {
    WorksPlan plan;
    if (auto own = read_file(vfs, core::VirtualPath::parse("GLOBAL/OPENRTS/INDUSTRY/cargoes.json5"), problems)) plan.groups = std::move(own->groups);
    if (auto routes = read_file(vfs, route.resolve(std::string_view("openrts_works.json5")), problems)) {
        // A group of the route's own by the same id goes before openRTS's.
        plan.groups.insert(plan.groups.begin(), std::make_move_iterator(routes->groups.begin()), std::make_move_iterator(routes->groups.end()));
        plan.works = std::move(routes->works);
    }
    return plan;
}

std::vector<Works> set_up_works(const WorksPlan& plan, const RouteIndustries& route, std::vector<std::string>* problems) {
    const auto& industries = route.industries;
    const auto shown = [](const Industry& i) { return ui::work_place_text(i.name, i.tracks) + (i.purpose.empty() ? "" : " (" + i.purpose + ")"); };
    std::vector<Works> out;
    std::set<std::pair<std::int64_t, std::uint32_t>> used; // a pickup is of one works
    std::set<std::string> names;
    for (const auto& planned : plan.works) {
        Works works{.name = planned.name};
        std::string why;
        if (!names.insert(core::fold_case(planned.name)).second) why = trf("there is another of that name");
        for (const auto& wanted : planned.places) {
            if (!why.empty()) break;
            const auto name = core::fold_case(wanted);
            const auto found = std::find_if(industries.all().begin(), industries.all().end(), [&](const Industry& i) {
                return core::fold_case(i.key) == name || core::fold_case(shown(i)) == name;
            });
            if (found == industries.all().end()) {
                why = trf("the route has no place \"%s\"", wanted.c_str());
                break;
            }
            for (const auto p : found->pickups) {
                const auto& pickup = industries.pickups()[p];
                const auto tile = (static_cast<std::int64_t>(pickup.tile_x) << 32) ^ static_cast<std::int64_t>(static_cast<std::uint32_t>(pickup.tile_z));
                if (!used.insert({tile, pickup.uid}).second) continue;
                Works::Pickup place{.tile_x = pickup.tile_x, .tile_z = pickup.tile_z, .uid = pickup.uid,
                                    .x = pickup.tile_x * simulation::tile_size, .z = pickup.tile_z * simulation::tile_size};
                if (!pickup.feet.empty()) place.x = pickup.feet.front().x, place.z = pickup.feet.front().z;
                works.pickups.push_back(place);
            }
        }
        // Its cargoes, by the plan's words.
        const auto cargo_of = [&](const std::string& id) -> std::optional<std::size_t> {
            const auto folded = core::fold_case(id);
            for (std::size_t c = 0; c < works.cargoes.size(); ++c)
                if (works.cargoes[c].id == folded) return c;
            Works::Cargo cargo{.id = folded};
            const auto known = [&](const std::string& load) {
                if (const auto* kind = route.kinds.find(std::string_view(load))) return cargo.loads.push_back(core::fold_case(kind->id)), true;
                const auto object = std::find_if(route.objects.begin(), route.objects.end(), [&](const auto& o) { return core::fold_case(o.id) == load; });
                if (object == route.objects.end()) return false;
                cargo.loads.push_back(load);
                if (cargo.name.empty()) cargo.name = object->name;
                return true;
            };
            const auto group = std::find_if(plan.groups.begin(), plan.groups.end(), [&](const CargoGroup& g) { return core::fold_case(g.id) == folded; });
            if (group != plan.groups.end()) {
                // Those of its cargoes the installation has.
                for (const auto& one : group->cargoes) (void)known(core::fold_case(one));
                cargo.name = group->name.empty() ? group->id : group->name;
            } else {
                (void)known(folded);
            }
            // One cargo in two of a works' lines would be counted in either.
            for (const auto& other : works.cargoes)
                std::erase_if(cargo.loads, [&](const std::string& load) { return std::find(other.loads.begin(), other.loads.end(), load) != other.loads.end(); });
            if (cargo.loads.empty()) {
                if (why.empty()) why = trf("the game has no cargo \"%s\"", id.c_str());
                return std::nullopt;
            }
            works.cargoes.push_back(std::move(cargo));
            return works.cargoes.size() - 1;
        };
        for (const auto& recipe : planned.recipes) {
            Works::Recipe set{.seconds = recipe.seconds > 0.0 ? recipe.seconds : usual_seconds(recipe)};
            for (const bool takes : {true, false})
                for (const auto& part : takes ? recipe.takes : recipe.gives) {
                    const auto c = cargo_of(part.cargo);
                    if (!c) continue;
                    (takes ? works.cargoes[*c].taken : works.cargoes[*c].made) = true;
                    (takes ? set.takes : set.gives).push_back({.cargo = *c, .mass = part.mass});
                }
            works.recipes.push_back(std::move(set));
        }
        for (const auto& part : planned.stock)
            if (const auto c = cargo_of(part.cargo)) works.cargoes[*c].mass = part.mass;
        if (why.empty() && works.pickups.empty()) why = trf("its places are another works' already");
        if (why.empty()) out.push_back(std::move(works));
        else if (problems) problems->push_back(planned.name + ": " + why);
    }
    return out;
}

std::optional<std::size_t> WorksStocks::at(const std::int32_t tile_x, const std::int32_t tile_z, const std::uint32_t uid) const noexcept {
    for (std::size_t i = 0; i < works_.size(); ++i)
        for (const auto& p : works_[i].pickups)
            if (p.is(tile_x, tile_z, uid)) return i;
    return std::nullopt;
}

std::optional<std::size_t> WorksStocks::cargo(const std::size_t works, const std::string_view load) const {
    if (works >= works_.size()) return std::nullopt;
    const auto& all = works_[works].cargoes;
    if (load == unnamed_load) {
        std::optional<std::size_t> only;
        for (std::size_t c = 0; c < all.size(); ++c) {
            if (!all[c].taken) continue;
            if (only) return std::nullopt;
            only = c;
        }
        return only;
    }
    const auto id = core::fold_case(load);
    for (std::size_t c = 0; c < all.size(); ++c)
        if (std::find(all[c].loads.begin(), all[c].loads.end(), id) != all[c].loads.end()) return c;
    return std::nullopt;
}

bool WorksStocks::refuses(const std::size_t works, const std::string_view load) const {
    return works < works_.size() && load != unnamed_load && !cargo(works, load);
}

std::shared_ptr<const RouteIndustries> with_works(const std::shared_ptr<const RouteIndustries>& route, const std::vector<Works>& works) {
    if (!route) return route;
    const auto& all = route->industries.all();
    if (works.empty() && std::none_of(all.begin(), all.end(), [](const Industry& i) { return i.at_works.has_value(); })) return route;
    auto out = std::make_shared<RouteIndustries>(*route);
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Works* its = nullptr;
        for (const auto p : all[i].pickups) {
            const auto& pickup = route->industries.pickups()[p];
            for (const auto& w : works)
                if (!its && std::any_of(w.pickups.begin(), w.pickups.end(), [&](const auto& at) { return at.is(pickup.tile_x, pickup.tile_z, pickup.uid); })) its = &w;
        }
        if (!its) {
            out->industries.set_at_works(i, std::nullopt);
            continue;
        }
        Industry::AtWorks at;
        for (const auto p : all[i].pickups)
            if (const auto type = route->industries.pickups()[p].description.type; type == 12 || type == 14 || type == 15) at.cranes |= formats::pickup_loading(type);
        for (const auto& cargo : its->cargoes) {
            for (const bool raw : {true, false}) {
                // What is only in its stock from the start is there to be loaded.
                if (raw ? !cargo.taken : !cargo.made && cargo.taken) continue;
                auto& side = raw ? at.raw : at.products;
                for (const auto& load : cargo.loads) {
                    if (const auto* kind = route->kinds.find(std::string_view(load))) {
                        side.kinds.push_back(kind->code);
                        const auto& gives = all[i].gives;
                        side.loads |= std::find(gives.begin(), gives.end(), kind->code) != gives.end() ? kind->loading : kind->loading & at.cranes;
                        continue;
                    }
                    side.objects.push_back(load);
                    const auto object = std::find_if(route->objects.begin(), route->objects.end(), [&](const auto& o) { return core::fold_case(o.id) == load; });
                    if (object != route->objects.end()) side.loads |= object->loading & at.cranes;
                }
            }
        }
        for (auto* side : {&at.raw, &at.products}) {
            std::sort(side->kinds.begin(), side->kinds.end());
            std::sort(side->objects.begin(), side->objects.end());
        }
        out->industries.set_at_works(i, std::move(at));
    }
    return out;
}

bool WorksStocks::move(const std::size_t works, const std::string_view load, const double mass) {
    const auto c = cargo(works, load);
    if (!c || !std::isfinite(mass)) return false;
    auto& there = works_[works].cargoes[*c].mass;
    there = (std::max)(0.0, there + mass);
    return true;
}

namespace {

// Off the car, kg by cargo; less than 0: onto it.
[[nodiscard]] std::map<std::string, double> off(const std::span<const StoreLoad> before, const std::span<const StoreLoad> now) {
    std::map<std::string, double> out;
    for (const auto& load : before) out[core::fold_case(load.cargo)] += load.mass;
    for (const auto& load : now) out[core::fold_case(load.cargo)] -= load.mass;
    std::erase_if(out, [](const auto& one) { return one.first.empty() || std::abs(one.second) < least_mass; });
    return out;
}

} // namespace

bool WorksStocks::worked(const std::size_t works, const std::span<const StoreLoad> before, const std::span<const StoreLoad> now) {
    bool moved = false;
    for (const auto& [load, mass] : off(before, now)) moved = move(works, load, mass) || moved;
    return moved;
}

bool WorksStocks::worked_near(const double x, const double z, const std::span<const StoreLoad> before, const std::span<const StoreLoad> now) {
    bool moved = false;
    for (const auto& [load, mass] : off(before, now)) {
        std::optional<std::size_t> nearest;
        double distance = reach;
        for (std::size_t i = 0; i < works_.size(); ++i) {
            if (!cargo(i, load)) continue;
            for (const auto& p : works_[i].pickups)
                if (const double d = std::hypot(p.x - x, p.z - z); d < distance) distance = d, nearest = i;
        }
        if (nearest) moved = move(*nearest, load, mass) || moved;
    }
    return moved;
}

void WorksStocks::set(const std::size_t works, const std::size_t cargo, const double mass) {
    if (works < works_.size() && cargo < works_[works].cargoes.size() && std::isfinite(mass)) works_[works].cargoes[cargo].mass = (std::max)(0.0, mass);
}

void WorksStocks::run(const double seconds) {
    if (!(seconds > 0.0)) return;
    for (auto& works : works_)
        for (auto& recipe : works.recipes) {
            const double wanted = seconds / recipe.seconds;
            double done = wanted;
            for (const auto& part : recipe.takes) done = (std::min)(done, works.cargoes[part.cargo].mass / part.mass);
            recipe.pace = done / wanted;
            for (const auto& part : recipe.takes) {
                auto& there = works.cargoes[part.cargo].mass;
                there -= part.mass * done;
                if (there < 1.0e-3) there = 0.0;
            }
            for (const auto& part : recipe.gives) works.cargoes[part.cargo].mass += part.mass * done;
        }
}

std::vector<bool> WorksStocks::fill(StoreStocks& stores) const {
    const auto& all = stores.stores();
    std::vector<bool> out(all.size(), false);
    if (empty() || all.empty()) return out;
    std::vector<std::pair<std::size_t, std::size_t>> whose(all.size());
    std::map<std::pair<std::size_t, std::size_t>, double> room; // of all the stores of a works' cargo
    for (std::size_t s = 0; s < all.size(); ++s) {
        const auto& store = all[s];
        if (!(store.capacity > 0.0)) continue;
        const double x = store.place.position.tile_x * simulation::tile_size + store.place.position.x;
        const double z = store.place.position.tile_z * simulation::tile_size + store.place.position.z;
        double distance = StoreStocks::reach;
        for (std::size_t i = 0; i < works_.size(); ++i) {
            auto c = cargo(i, store.cargo);
            for (const auto& load : store.objects)
                if (!c) c = cargo(i, load);
            if (!c) continue;
            for (const auto& p : works_[i].pickups)
                if (const double d = std::hypot(p.x - x, p.z - z); d < distance) distance = d, whose[s] = {i, *c}, out[s] = true;
        }
        if (out[s]) room[whose[s]] += store.capacity;
    }
    for (std::size_t s = 0; s < all.size(); ++s)
        if (out[s]) stores.set(s, works_[whose[s].first].cargoes[whose[s].second].mass / room[whose[s]]);
    return out;
}

std::string WorksStocks::text() const {
    auto list = object();
    for (const auto& works : works_) {
        auto one = object();
        for (const auto& cargo : works.cargoes) one.members.emplace_back(cargo.id, tonnes(cargo.mass));
        list.members.emplace_back(works.name, std::move(one));
    }
    auto root = object();
    root.members.emplace_back("works", std::move(list));
    return core::json5::write(root);
}

bool WorksStocks::read(const std::string_view text, std::string& error) {
    const auto parsed = core::json5::parse(text);
    if (!parsed.ok() || !parsed.value->is_object()) {
        error = parsed.ok() ? "not an object" : parsed.error;
        return false;
    }
    const auto* list = parsed.value->find("works");
    if (!list || !list->is_object()) return true;
    for (auto& works : works_) {
        const auto* one = list->find(works.name);
        if (!one || !one->is_object()) continue;
        for (auto& cargo : works.cargoes)
            if (const auto* mass = one->find(cargo.id); mass && measure(*mass)) cargo.mass = mass->number * 1000.0;
    }
    return true;
}

std::string WorksStocks::whole() const {
    auto list = array();
    for (const auto& works : works_) {
        auto one = object();
        one.members.emplace_back("name", text_value(works.name));
        auto pickups = array();
        for (const auto& p : works.pickups) {
            auto place = array();
            for (const double n : {static_cast<double>(p.tile_x), static_cast<double>(p.tile_z), static_cast<double>(p.uid)}) place.items.push_back(number_value(n));
            pickups.items.push_back(std::move(place));
        }
        one.members.emplace_back("pickups", std::move(pickups));
        auto cargoes = array();
        for (const auto& cargo : works.cargoes) {
            auto c = object();
            c.members.emplace_back("id", text_value(cargo.id));
            if (!cargo.name.empty()) c.members.emplace_back("name", text_value(cargo.name));
            auto loads = array();
            for (const auto& load : cargo.loads) loads.items.push_back(text_value(load));
            c.members.emplace_back("loads", std::move(loads));
            c.members.emplace_back("t", tonnes(cargo.mass));
            cargoes.items.push_back(std::move(c));
        }
        one.members.emplace_back("cargoes", std::move(cargoes));
        auto recipes = array();
        for (const auto& recipe : works.recipes) {
            auto r = object();
            for (const bool takes : {true, false}) {
                auto parts = object();
                for (const auto& part : takes ? recipe.takes : recipe.gives) parts.members.emplace_back(works.cargoes[part.cargo].id, tonnes(part.mass));
                r.members.emplace_back(takes ? "takes" : "gives", std::move(parts));
            }
            r.members.emplace_back("seconds", number_value(recipe.seconds));
            recipes.items.push_back(std::move(r));
        }
        one.members.emplace_back("recipes", std::move(recipes));
        list.items.push_back(std::move(one));
    }
    return core::json5::write(list, {.strict = true});
}

std::optional<WorksStocks> WorksStocks::from_whole(const std::string_view text) {
    const auto parsed = core::json5::parse(text);
    if (!parsed.ok() || !parsed.value->is_array()) return std::nullopt;
    std::vector<Works> all;
    const auto list = [](const Value& v, const char* key, const Kind kind) -> const Value* {
        const auto* found = v.find(key);
        return found && found->kind == kind ? found : nullptr;
    };
    for (const auto& one : parsed.value->items) {
        const auto* name = list(one, "name", Kind::string);
        const auto* pickups = list(one, "pickups", Kind::array);
        const auto* cargoes = list(one, "cargoes", Kind::array);
        const auto* recipes = list(one, "recipes", Kind::array);
        if (!name || !pickups || !cargoes || !recipes) return std::nullopt;
        Works works{.name = name->string};
        for (const auto& place : pickups->items) {
            if (!place.is_array() || place.items.size() != 3) return std::nullopt;
            for (const auto& n : place.items)
                if (!n.is_number() || !(std::abs(n.number) < 4.0e9)) return std::nullopt;
            if (place.items[2].number < 0.0 || std::abs(place.items[0].number) > 2.0e9 || std::abs(place.items[1].number) > 2.0e9) return std::nullopt;
            works.pickups.push_back({.tile_x = static_cast<std::int32_t>(place.items[0].number), .tile_z = static_cast<std::int32_t>(place.items[1].number),
                                     .uid = static_cast<std::uint32_t>(place.items[2].number)});
        }
        for (const auto& c : cargoes->items) {
            const auto* id = list(c, "id", Kind::string);
            const auto* loads = list(c, "loads", Kind::array);
            const auto* mass = list(c, "t", Kind::number);
            if (!id || !loads || !mass || !measure(*mass)) return std::nullopt;
            Works::Cargo cargo{.id = id->string, .mass = mass->number * 1000.0};
            if (const auto* shown = list(c, "name", Kind::string)) cargo.name = shown->string;
            if (!read_names(*loads, cargo.loads)) return std::nullopt;
            works.cargoes.push_back(std::move(cargo));
        }
        for (const auto& r : recipes->items) {
            const auto* seconds = list(r, "seconds", Kind::number);
            if (!seconds || !(seconds->number > 0.0) || !std::isfinite(seconds->number)) return std::nullopt;
            Works::Recipe recipe{.seconds = seconds->number};
            for (const bool takes : {true, false}) {
                const auto* parts = list(r, takes ? "takes" : "gives", Kind::object);
                if (!parts) return std::nullopt;
                for (const auto& [id, mass] : parts->members) {
                    const auto c = std::find_if(works.cargoes.begin(), works.cargoes.end(), [&](const auto& cargo) { return cargo.id == id; });
                    if (c == works.cargoes.end() || !measure(mass) || !(mass.number > 0.0)) return std::nullopt;
                    (takes ? c->taken : c->made) = true;
                    (takes ? recipe.takes : recipe.gives).push_back({.cargo = static_cast<std::size_t>(c - works.cargoes.begin()), .mass = mass.number * 1000.0});
                }
            }
            works.recipes.push_back(std::move(recipe));
        }
        all.push_back(std::move(works));
    }
    return WorksStocks(std::move(all));
}

} // namespace openrts::industry
