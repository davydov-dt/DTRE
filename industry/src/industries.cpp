// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/industry/industries.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <limits>
#include <map>
#include <numeric>
#include <queue>
#include <set>
#include <tuple>
#include <utility>

#include <openrts/core/virtual_path.hpp>
#include <openrts/simulation/cargo.hpp>

namespace openrts::industry {

namespace {

using formats::cargo_container;

constexpr double group_reach = 500.0;     // m between spots: one industry's tracks of one purpose
constexpr double unlabelled_reach = 150.0; // the same for pickups by no label
constexpr double label_reach = 300.0;     // m along a node: a label's track goes on a little past its marks
constexpr double name_reach = 20000.0;    // m along the track: a nameless one takes the nearest station's name
constexpr double service_reach = 500.0;   // m along the track: one by no label but a depot's is the locomotives'

// What a pickup can do (simulation::Pickup): its loaders pour one kind, its
// racks pour and drain, a trestle takes bulk off, a crane both. The rest is
// no work with cars: a covered cars' platform of type 8 (the step leaves it
// idle), a locomotive's sand box (10), a socket (11).
struct Ability {
    bool loads = false;
    bool unloads = false;
    bool crane = false;
    std::uint32_t loading{}; // the loading types it handles
};
Ability ability(const std::uint16_t type) {
    switch (type) {
    case 1:
    case 2:
    case 3:
    case 4:
    case 6: return {.loads = true, .loading = formats::pickup_loading(type)};
    case 5:
    case 7:
    case 16: return {.loads = true, .unloads = true, .loading = formats::pickup_loading(type)};
    case 13: return {.unloads = true, .loading = formats::pickup_loading(type)};
    case 12:
    case 14:
    case 15: return {.loads = true, .unloads = true, .crane = true, .loading = formats::pickup_loading(type)};
    default: return {};
    }
}

std::string lower(const std::string_view text) { return core::fold_case(text); }

bool starts(const std::string_view s, const std::string_view with) { return s.substr(0, with.size()) == with; }

template <typename T>
void add_once(std::vector<T>& to, const T& value) {
    if (std::find(to.begin(), to.end(), value) == to.end()) to.push_back(value);
}

// ---- the cargo a label names -------------------------------------------

struct NamedCargo {
    std::vector<std::uint16_t> kinds;
    std::vector<std::uint16_t> as_loaded; // only by what this route's loaders pour under the word
    std::uint32_t loading{};
    std::vector<std::string> objects;
    [[nodiscard]] bool empty() const noexcept { return kinds.empty() && as_loaded.empty() && loading == 0 && objects.empty(); }
};

// The beginnings of the words that name RTS's own kinds, Russian and
// Ukrainian («ё» written «е»). openRTS's kinds are known by their
// RussianName, the cargo objects by their names. The grain kinds of openRTS
// are here too: by RussianName «горох» would be the «городской склад», and
// «зерно», «элеватор» mean all of them. RTS's own grain is any cereal: the
// loaders of the maps pour it whatever their labels say.
struct Word {
    std::string_view beginning;
    std::vector<std::string_view> kinds;
    std::uint32_t loading{};
};
const std::vector<Word>& words() {
    static const std::vector<Word> list = {
        {"угл", {"coal"}},
        {"угол", {"coal"}},
        {"вугл", {"coal"}},
        {"вугіл", {"coal"}},
        {"антрацит", {"coal"}},
        {"кокс", {"coal"}},
        {"песк", {"sand"}},
        {"песо", {"sand"}},
        {"піск", {"sand"}},
        {"пісо", {"sand"}},
        {"щеб", {"gravel"}},
        {"гравий", {"gravel"}},
        {"гравия", {"gravel"}},
        {"гравій", {"gravel"}},
        {"гальк", {"gravel"}},
        {"балласт", {"gravel"}},
        {"зерн", {"grain", "WHEAT", "RYE", "BARLEY", "CORN", "PEAS"}},
        {"элеватор", {"grain", "WHEAT", "RYE", "BARLEY", "CORN", "PEAS", "BRAN", "SUNFLOWER", "RAPESEED"}},
        {"елеватор", {"grain", "WHEAT", "RYE", "BARLEY", "CORN", "PEAS", "BRAN", "SUNFLOWER", "RAPESEED"}},
        {"комбикорм", {"grain", "WHEAT", "RYE", "BARLEY", "CORN", "PEAS", "OILMEAL", "BRAN"}},
        {"пшениц", {"grain", "WHEAT"}},
        {"рожь", {"grain", "RYE"}},
        {"ржи", {"grain", "RYE"}},
        {"ячмен", {"grain", "BARLEY"}},
        {"ячмін", {"grain", "BARLEY"}},
        {"кукуруз", {"grain", "CORN"}},
        {"кукурудз", {"grain", "CORN"}},
        {"горох", {"grain", "PEAS"}},
        {"шрот", {"OILMEAL"}},
        {"отруб", {"BRAN"}},
        {"висівк", {"BRAN"}},
        {"подсолнечник", {"SUNFLOWER"}},
        {"соняшник", {"SUNFLOWER"}},
        {"рапс", {"RAPESEED"}},
        {"ріпак", {"RAPESEED"}},
        {"цемент", {"cement"}},
        {"руд", {"ore", "iron_ore"}},
        {"удобрен", {"fertilizer"}},
        {"добрив", {"fertilizer"}},
        {"кали", {"fertilizer"}},
        {"сланц", {"slate"}},
        {"сланец", {"slate"}},
        {"металл", {"metal"}},
        {"метал", {"metal"}},
        {"нефтепродукт", {"gasoline", "diesel", "mazut"}},
        {"нефтебаз", {"gasoline", "diesel", "mazut"}},
        {"нефт", {"oil"}},
        {"нафт", {"oil"}},
        {"ннп", {"oil", "gasoline", "diesel", "mazut"}},
        {"гсм", {"oil", "gasoline", "diesel", "mazut"}},
        {"топлив", {"diesel", "mazut"}},
        {"бензин", {"gasoline"}},
        {"керосин", {"gasoline"}},
        {"дизел", {"diesel"}},
        {"дизтоплив", {"diesel"}},
        {"дт", {"diesel"}},
        {"мазут", {"mazut"}},
        {"спирт", {"alcohol"}},
        {"газ", {"gas"}},
        {"химик", {"chemical"}},
        {"кислот", {"chemical"}},
        {"почт", {"mail"}},
        {"багаж", {"luggage", "mail"}},
        {"продовольств", {"food"}},
        {"рефриж", {"food"}},
        {"контейнер", {"container"}, cargo_container},
        {"конт", {"container"}, cargo_container},
    };
    return list;
}

// Whether the table names the kind: then its RussianName is not looked at.
bool in_words(const formats::CargoKind& kind) {
    static const auto listed = [] {
        std::vector<std::string_view> ids;
        for (const auto& word : words())
            for (const auto id : word.kinds) add_once(ids, id);
        return ids;
    }();
    return std::find(listed.begin(), listed.end(), kind.id) != listed.end();
}

// What a word of a bulk loader's or a rack's label turned out to be on this
// route: «погр. торфа» pours ore, so «выгр. торфа» takes it.
using Learned = std::vector<std::pair<std::string, std::uint16_t>>;

// `cranes`: the cargo objects' names count too.
NamedCargo named_cargo(const std::vector<std::string>& said, const std::uint32_t loading, const bool cranes, const formats::CargoKinds& kinds,
                       const std::vector<formats::CargoObject>& objects, const Learned& learned) {
    NamedCargo out;
    const auto take = [&](const formats::CargoKind* kind, std::vector<std::uint16_t>& to) {
        if (kind && (kind->loading & loading)) add_once(to, kind->code);
    };
    for (const auto& w : said) {
        for (const auto& word : words()) {
            if (!starts(w, word.beginning)) continue;
            for (const auto id : word.kinds) take(kinds.find(id), out.kinds);
            out.loading |= word.loading & loading;
        }
        for (const auto& kind : kinds.all()) {
            if (kind.own && !kind.russian_name.empty() && !in_words(kind) && same_word(w, lower(kind.russian_name))) take(&kind, out.kinds);
        }
        for (const auto& [name, kind] : learned)
            if (same_word(w, name)) take(kinds.find(kind), out.as_loaded);
        if (!cranes) continue;
        for (const auto& object : objects) {
            if (!(object.loading & loading)) continue;
            const auto name = lower(object.name);
            for (std::size_t from = 0; from < name.size();) {
                const auto end = (std::min)(name.find_first_of(" -_,.()\"/", from), name.size());
                if (end > from && same_word(w, std::string_view(name).substr(from, end - from))) add_once(out.objects, lower(object.id));
                from = end + 1;
            }
        }
    }
    std::sort(out.kinds.begin(), out.kinds.end());
    std::erase_if(out.as_loaded, [&](const auto code) { return std::binary_search(out.kinds.begin(), out.kinds.end(), code); });
    std::sort(out.as_loaded.begin(), out.as_loaded.end());
    std::sort(out.objects.begin(), out.objects.end());
    return out;
}

// ---- the tracks' numbers ------------------------------------------------

// «1» «2» «3» «4» as «1–4», «10» «10А» «11А» as they are.
std::string track_list(std::vector<std::string> numbers) {
    const auto value = [](const std::string& s) { return std::strtol(s.c_str(), nullptr, 10); };
    const auto plain = [](const std::string& s) { return !s.empty() && s.find_first_not_of("0123456789") == std::string::npos; };
    std::sort(numbers.begin(), numbers.end(), [&](const auto& a, const auto& b) { return std::tuple(value(a), a) < std::tuple(value(b), b); });
    numbers.erase(std::unique(numbers.begin(), numbers.end()), numbers.end());
    std::string out;
    for (std::size_t i = 0; i < numbers.size();) {
        std::size_t last = i;
        while (last + 1 < numbers.size() && plain(numbers[last]) && plain(numbers[last + 1]) && value(numbers[last + 1]) == value(numbers[last]) + 1) ++last;
        if (last < i + 2) last = i;
        if (!out.empty()) out += ", ";
        out += numbers[i];
        if (last > i) out += "–" + numbers[last];
        i = last + 1;
    }
    return out;
}

// ---- grouping -------------------------------------------------------------

// A label's track, or a pickup by none, before the grouping.
struct Part {
    std::string text; // the label as written; empty: none
    SidingLabel label;
    std::vector<std::size_t> pickups;
    std::vector<PlacedPickup::Foot> feet;
};

double between(const Part& a, const Part& b) {
    double best = (std::numeric_limits<double>::max)();
    for (const auto& p : a.feet)
        for (const auto& q : b.feet) best = (std::min)(best, std::hypot(p.x - q.x, p.z - q.z));
    return best;
}

// A label as a key: a save's line takes no other spaces.
std::string one_line(const std::string_view text) {
    std::string out;
    for (const char c : text) {
        const bool space = static_cast<unsigned char>(c) <= ' ';
        if (space && (out.empty() || out.back() == ' ')) continue;
        out += space ? ' ' : c;
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

std::string pickup_key(const PlacedPickup& p) {
    return "@" + std::to_string(p.tile_x) + "," + std::to_string(p.tile_z) + "," + std::to_string(p.uid);
}

} // namespace

CarSpec car_spec(const simulation::CarCargo& cargo, const formats::CargoKinds& kinds, const std::vector<formats::CargoObject>& objects) {
    CarSpec out{.loading = cargo.loading()};
    for (const auto& load : cargo.loads()) {
        CarSpec::Load l{.kind = load.cargo};
        const auto* kind = kinds.find(load.cargo);
        if (kind) l.loading = kind->loading;
        if (load.own() && !kind) {
            l.unnamed = true;
            l.loading = cargo.loading();
        }
        if (!load.object.empty()) {
            l.object = lower(load.object);
            const auto object = std::find_if(objects.begin(), objects.end(), [&](const auto& o) { return lower(o.id) == l.object; });
            if (object != objects.end()) l.loading |= object->loading;
            if (l.loading == 0) l.loading = cargo_container | formats::cargo_stack | formats::cargo_box;
        }
        out.loads.push_back(std::move(l));
    }
    return out;
}

Industries::Industries(const simulation::TrackNetwork& network, std::vector<PlacedPickup> pickups, const std::vector<LabelledTrack>& tracks,
                       const formats::CargoKinds& kinds, const std::vector<formats::CargoObject>& objects)
    : pickups_(std::move(pickups)) {
    std::vector<SidingLabel> labels;
    labels.reserve(tracks.size());
    std::multimap<std::uint32_t, std::pair<std::size_t, LabelledTrack::Span>> on_node;
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        labels.push_back(read_label(tracks[i].text, tracks[i].platform));
        for (const auto& span : tracks[i].spans) on_node.emplace(span.node, std::pair{i, span});
    }
    std::vector<const formats::CargoKind*> poured(pickups_.size());
    std::vector<std::vector<std::uint16_t>> limited(pickups_.size()); // a trestle for given cargoes: theirs
    for (std::size_t i = 0; i < pickups_.size(); ++i) {
        const simulation::Pickup pickup(pickups_[i].description, kinds);
        // A rack for loading and unloading (16) that names no cargo pours oil, as RTS: that says nothing
        // of the place (Pavlovsk's stand at «слив керосина», «ГАЗ»).
        const auto& file = pickups_[i].description;
        poured[i] = file.type == 16 && file.cargo.empty() ? nullptr : pickup.cargo();
        limited[i] = pickup.takes();
        std::sort(limited[i].begin(), limited[i].end());
    }

    // Each pickup to the labels it serves: of the tracks it reaches, those
    // whose labels mark a place of work best.
    std::map<std::size_t, Part> by_label;
    std::vector<Part> parts;
    for (std::size_t i = 0; i < pickups_.size(); ++i) {
        const auto& pickup = pickups_[i];
        const auto type = pickup.description.type;
        const auto can = ability(type);
        if (!can.loads && !can.unloads) continue;
        struct Candidate {
            std::size_t track;
            LabelKind kind;
            PlacedPickup::Foot foot;
            double off; // m from the label's marks along the track
        };
        std::vector<Candidate> found;
        for (const auto& foot : pickup.feet) {
            const auto [from, to] = on_node.equal_range(foot.at.node);
            for (auto it = from; it != to; ++it) {
                const auto& [track, span] = it->second;
                const double off = foot.at.offset < span.from ? span.from - foot.at.offset : foot.at.offset > span.to ? foot.at.offset - span.to : 0.0;
                if (off > label_reach) continue;
                auto kind = labels[track].kind;
                // A direction it cannot work in names the place all the same.
                if (kind == LabelKind::work && !(labels[track].loads && can.loads) && !(labels[track].unloads && can.unloads)) kind = LabelKind::purpose;
                found.push_back({track, kind, foot, off});
            }
        }
        // A label whose marks do not reach the pickup counts when none does.
        const bool within = std::any_of(found.begin(), found.end(), [](const auto& c) { return c.off <= 1.0; });
        std::erase_if(found, [&](const auto& c) { return within ? c.off > 1.0 : c.kind < LabelKind::purpose; });
        LabelKind best = LabelKind::none;
        bool service = false;
        for (const auto& c : found) {
            best = (std::max)(best, c.kind);
            service = service || c.kind == LabelKind::service;
        }
        if (service && best < LabelKind::purpose) continue; // for locomotives
        // A water column, a fuel rack: a locomotive's unless a label says
        // otherwise.
        if (type == 5 && best < LabelKind::purpose) continue;
        if (type == 7) {
            const bool said = std::any_of(found.begin(), found.end(), [&](const auto& c) {
                return c.kind == best && (best == LabelKind::work || !named_cargo(labels[c.track].words, can.loading, false, kinds, objects, {}).empty());
            });
            if (best < LabelKind::purpose || !said) continue;
        }
        if (best < LabelKind::plain) {
            // By a platform, a main or an empty track: a warehouse built as
            // scenery. One by no label at all, or a loader, may be a place.
            if (pickup.feet.empty() || (can.crane && !found.empty())) continue;
            parts.push_back({.pickups = {i}, .feet = pickup.feet});
            continue;
        }
        std::erase_if(found, [&](const auto& c) { return c.kind != best; });
        if (best == LabelKind::plain) {
            const auto nearest = std::min_element(found.begin(), found.end(),
                                                  [](const auto& a, const auto& b) { return std::tie(a.foot.distance, a.track) < std::tie(b.foot.distance, b.track); });
            const auto track = nearest->track;
            std::erase_if(found, [&](const auto& c) { return c.track != track; });
        }
        for (const auto& c : found) {
            auto& part = by_label[c.track];
            part.text = tracks[c.track].text;
            part.label = labels[c.track];
            add_once(part.pickups, i);
            part.feet.push_back(c.foot);
        }
    }
    for (auto& [track, part] : by_label) parts.push_back(std::move(part));

    // One industry: one name and purpose, near each other; those by no label
    // of one type and cargo.
    std::vector<std::size_t> group(parts.size());
    std::iota(group.begin(), group.end(), std::size_t{0});
    const std::function<std::size_t(std::size_t)> root = [&](const std::size_t i) { return group[i] == i ? i : group[i] = root(group[i]); };
    const auto alike = [&](const Part& a, const Part& b) {
        const auto& p = pickups_[a.pickups.front()].description;
        const auto& q = pickups_[b.pickups.front()].description;
        if (a.text.empty() != b.text.empty()) return false;
        if (a.text.empty())
            return p.type == q.type && poured[a.pickups.front()] == poured[b.pickups.front()] && limited[a.pickups.front()] == limited[b.pickups.front()]
                   && between(a, b) <= unlabelled_reach;
        if (lower(a.label.name) != lower(b.label.name) || lower(a.label.purpose) != lower(b.label.purpose)) return false;
        // Tracks with a number only: of one work.
        if (a.label.kind == LabelKind::plain
            && (p.type != q.type || poured[a.pickups.front()] != poured[b.pickups.front()] || limited[a.pickups.front()] != limited[b.pickups.front()]))
            return false;
        return between(a, b) <= group_reach;
    };
    for (std::size_t i = 0; i < parts.size(); ++i)
        for (std::size_t j = i + 1; j < parts.size(); ++j)
            if (root(i) != root(j) && alike(parts[i], parts[j])) group[root(j)] = root(i);
    std::map<std::size_t, std::vector<const Part*>> groups;
    for (std::size_t i = 0; i < parts.size(); ++i) groups[root(i)].push_back(&parts[i]);

    // What the loaders' labels call the kinds they pour.
    Learned learned;
    for (const auto& part : parts) {
        if (!part.label.loads) continue;
        for (const auto i : part.pickups)
            if (poured[i] && !ability(pickups_[i].description.type).crane)
                for (const auto& w : part.label.words) add_once(learned, std::pair{w, poured[i]->code});
    }

    struct Made {
        Industry industry;
        bool nameless = false;
    };
    std::vector<Made> made;
    for (const auto& [first, members] : groups) {
        Industry it;
        std::vector<std::string> numbers, said;
        std::vector<std::size_t> own;
        LabelKind kind = LabelKind::none;
        bool label_loads = false, label_unloads = false;
        for (const auto* part : members) {
            if (const auto key = one_line(part->text); !key.empty() && (it.key.empty() || key < it.key)) it.key = key;
            if (!part->label.number.empty()) add_once(numbers, part->label.number);
            for (const auto& w : part->label.words) add_once(said, w);
            for (const auto i : part->pickups) add_once(own, i);
            for (const auto& foot : part->feet) it.spots.push_back(foot.at);
            kind = (std::max)(kind, part->label.kind);
            label_loads = label_loads || part->label.loads;
            label_unloads = label_unloads || part->label.unloads;
        }
        std::sort(own.begin(), own.end());
        it.name = members.front()->label.name;
        it.purpose = members.front()->label.purpose;
        it.tracks = track_list(std::move(numbers));
        it.sure = kind >= LabelKind::purpose;
        it.pickups = own;
        it.type = pickups_[own.front()].description.type;
        if (it.key.empty()) {
            it.key = pickup_key(pickups_[own.front()]);
            for (const auto i : own) it.key = (std::min)(it.key, pickup_key(pickups_[i]));
        }

        // A label that names a bulk or liquid cargo is no crane's: «выгр.
        // щебня» with a warehouse built beside its trestle.
        const bool directed = kind == LabelKind::work;
        bool cranes = false, others = false;
        for (const auto i : own) (ability(pickups_[i].description.type).crane ? cranes : others) = true;
        if (cranes) {
            const auto any = named_cargo(said, ~std::uint32_t{0}, directed, kinds, objects, {});
            const bool bulk = !any.kinds.empty() && any.loading == 0 && any.objects.empty() && std::all_of(any.kinds.begin(), any.kinds.end(), [&](const auto code) {
                                  const auto* k = kinds.find(code);
                                  return k && (k->loading & ~formats::cargo_poured) == 0;
                              });
            if (bulk && others) {
                std::erase_if(own, [&](const auto i) { return ability(pickups_[i].description.type).crane; });
                it.pickups = own;
                it.type = pickups_[own.front()].description.type;
                cranes = false;
            } else if (bulk) {
                it.sure = false;
            }
        }

        // Each pickup in the label's direction, where it can work in it.
        std::uint32_t crane_loading = 0;
        std::vector<std::uint16_t> racks;
        bool any_poured = false; // something here takes any poured cargo off
        for (const auto i : own) {
            const auto can = ability(pickups_[i].description.type);
            const bool agrees = (label_loads && can.loads) || (label_unloads && can.unloads);
            const bool loads = can.loads && (!agrees || label_loads);
            const bool unloads = can.unloads && (!agrees || label_unloads);
            if (loads && can.crane) crane_loading |= can.loading;
            if (loads && !can.crane && poured[i]) add_once(it.gives, poured[i]->code);
            if (unloads) it.takes_loading |= can.loading;
            if (unloads && (can.loading & formats::cargo_pile)) {
                any_poured = any_poured || limited[i].empty();
                for (const auto code : limited[i]) add_once(it.takes_only, code);
            }
            if (unloads && !can.crane && poured[i]) add_once(racks, poured[i]->code);
        }
        std::sort(it.gives.begin(), it.gives.end());
        const auto named = named_cargo(said, crane_loading | it.takes_loading, cranes && directed, kinds, objects, learned);
        // A crane named for a cargo puts on that: «погр. контейнеров».
        std::uint32_t only = named.loading;
        for (const auto& id : named.objects)
            for (const auto& object : objects)
                if (lower(object.id) == id) only |= object.loading;
        it.gives_loading = (crane_loading & only) ? crane_loading & only : crane_loading;
        it.gives_all_loading = it.gives_loading;
        for (const auto code : it.gives)
            if (const auto* k = kinds.find(code)) it.gives_all_loading |= k->loading;
        it.names_unknown = it.takes_loading != 0 && directed && !said.empty() && named.empty();
        if (it.takes_loading != 0 && !named.empty()) {
            it.takes_named = named.loading & it.takes_loading;
            it.takes_objects = named.objects;
            it.takes = named.kinds;
            it.takes_as_loaded = named.as_loaded;
            // A rack's own cargo, whatever its label calls it.
            for (const auto code : racks) add_once(it.takes, code);
            std::sort(it.takes.begin(), it.takes.end());
            std::erase_if(it.takes_as_loaded, [&](const auto code) { return std::binary_search(it.takes.begin(), it.takes.end(), code); });
        }
        if (any_poured) it.takes_only.clear();
        if (!it.takes_only.empty()) {
            std::sort(it.takes_only.begin(), it.takes_only.end());
            const auto other = [&](const std::uint16_t code) {
                const auto* kind = kinds.find(code);
                return kind && (kind->loading & formats::cargo_pile) && !std::binary_search(it.takes_only.begin(), it.takes_only.end(), code);
            };
            std::erase_if(it.takes, other);
            for (const auto code : it.takes_only) add_once(it.takes, code);
            std::sort(it.takes.begin(), it.takes.end());
            std::erase_if(it.takes_as_loaded, [&](const auto code) { return other(code) || std::binary_search(it.takes.begin(), it.takes.end(), code); });
            it.names_unknown = false;
        }
        it.loads = it.gives_all_loading != 0;
        it.unloads = it.takes_loading != 0;
        if (!it.loads && !it.unloads) continue;
        made.push_back({.industry = std::move(it), .nameless = members.front()->label.name.empty()});
    }
    std::sort(made.begin(), made.end(), [](const auto& a, const auto& b) {
        const auto& p = a.industry;
        const auto& q = b.industry;
        return std::tie(p.key, p.spots.front().node, p.spots.front().offset) < std::tie(q.key, q.spots.front().node, q.spots.front().offset);
    });
    // Two far apart under one label.
    for (std::size_t i = 0; i < made.size();) {
        std::size_t end = i + 1;
        while (end < made.size() && made[end].industry.key == made[i].industry.key) ++end;
        for (std::size_t k = i + 1; k < end; ++k) made[k].industry.key += " #" + std::to_string(k - i + 1);
        i = end;
    }
    std::sort(made.begin(), made.end(), [](const auto& a, const auto& b) { return a.industry.key < b.industry.key; });

    build_joints(network);
    for (auto& m : made) {
        from_joint_.push_back(distances(m.industry.spots));
        industries_.push_back(std::move(m.industry));
        if (!m.nameless) continue;
        // A nameless one: by the nearest platform's station or numbered
        // track; a depot's nearby leaves it to the locomotives.
        const auto i = industries_.size() - 1;
        double best = name_reach;
        bool service = false;
        for (std::size_t t = 0; t < tracks.size(); ++t) {
            const auto& name = tracks[t].platform && !tracks[t].station.empty() ? tracks[t].station : labels[t].name;
            const bool names = !name.empty() && name[0] != '%' && (tracks[t].platform || !labels[t].number.empty());
            const bool depot = labels[t].kind == LabelKind::service;
            if (!names && !depot) continue;
            for (const auto& span : tracks[t].spans) {
                const auto d = distance(i, {span.node, (span.from + span.to) / 2});
                if (!d) continue;
                service = service || (depot && *d <= service_reach);
                if (names && *d < best) {
                    best = *d;
                    industries_[i].name = one_line(name);
                }
            }
        }
        if (service && industries_[i].key.front() == '@') {
            industries_.pop_back();
            from_joint_.pop_back();
        }
    }
    for (std::size_t i = 0; i < industries_.size(); ++i) industries_[i].onward = taken_elsewhere(i, kinds);
}

std::uint32_t Industries::taken_elsewhere(const std::size_t industry, const formats::CargoKinds& kinds) const {
    const auto& it = industries_[industry];
    const auto taken = [&](const CarSpec::Load& load) {
        const CarSpec car{.loading = load.loading, .loads = {load}};
        for (std::size_t j = 0; j < industries_.size(); ++j) {
            if (j == industry) continue;
            const auto fit = suits(j, car, Action::unload);
            if (fit && *fit != Fit::other && !it.spots.empty() && distance(j, it.spots.front())) return true;
        }
        return false;
    };
    std::uint32_t out = 0;
    for (const auto code : it.gives)
        if (const auto* kind = kinds.find(code); kind && taken({.kind = code, .loading = kind->loading})) out |= kind->loading;
    // A crane's objects are the player's choice: any of the loading type.
    for (std::uint32_t bit = 1; bit != 0 && bit <= it.gives_loading; bit <<= 1)
        if ((it.gives_loading & bit) && taken({.object = "?", .loading = bit})) out |= bit;
    return out;
}

std::optional<std::size_t> Industries::find(const std::string_view key) const {
    const auto exits = industries_.end() - static_cast<std::ptrdiff_t>(exits_);
    auto at = std::lower_bound(industries_.begin(), exits, key, [](const Industry& i, const std::string_view k) { return i.key < k; });
    if (at == exits || at->key != key) at = std::find_if(exits, industries_.end(), [&](const Industry& i) { return i.key == key; });
    if (at == industries_.end()) return std::nullopt;
    return static_cast<std::size_t>(at - industries_.begin());
}

void Industries::set_exits(const simulation::TrackNetwork& network, const std::vector<Exit>& exits) {
    industries_.resize(industries_.size() - exits_);
    from_joint_.resize(industries_.size());
    exits_ = exits.size();
    if (edges_.empty() && !exits.empty()) build_joints(network);
    for (const auto& e : exits) {
        Industry it;
        it.key = e.key;
        it.name = e.name;
        it.sure = true;
        it.exit = true;
        it.spots = e.spots;
        from_joint_.push_back(distances(it.spots));
        industries_.push_back(std::move(it));
    }
}

void Industries::build_joints(const simulation::TrackNetwork& network) {
    const auto count = static_cast<std::uint32_t>(network.node_count());
    edges_.assign(count, {});
    joints_ = count * 2;
    for (std::uint32_t i = 1; i < count; ++i) {
        const auto* node = network.node(i);
        if (!node || node->kind != formats::TrackNodeKind::vector || node->pins.size() < 2) continue;
        // A junction or an end is the joint; two vector nodes pinned to each
        // other share one past them.
        const auto joint = [&](const std::size_t pin) {
            const auto other = node->pins[pin].node;
            const auto* beyond = network.node(other);
            if (beyond && beyond->kind == formats::TrackNodeKind::vector) return count + (std::min)(i, other);
            return other < count ? other : i;
        };
        edges_[i] = {.a = joint(0), .b = joint(1), .length = node->length};
    }
}

std::vector<float> Industries::distances(const std::vector<TrackPlace>& spots) const {
    // The nodes at each joint.
    std::vector<float> out(joints_, -1.0f);
    std::multimap<std::uint32_t, std::uint32_t> at;
    for (std::uint32_t i = 0; i < edges_.size(); ++i) {
        if (edges_[i].length < 0.0) continue;
        at.emplace(edges_[i].a, i);
        if (edges_[i].b != edges_[i].a) at.emplace(edges_[i].b, i);
    }
    using State = std::pair<double, std::uint32_t>;
    std::priority_queue<State, std::vector<State>, std::greater<>> queue;
    for (const auto& spot : spots) {
        if (spot.node >= edges_.size() || edges_[spot.node].length < 0.0) continue;
        queue.push({spot.offset, edges_[spot.node].a});
        queue.push({(std::max)(0.0, edges_[spot.node].length - spot.offset), edges_[spot.node].b});
    }
    while (!queue.empty()) {
        const auto [cost, joint] = queue.top();
        queue.pop();
        if (out[joint] >= 0.0f) continue;
        out[joint] = static_cast<float>(cost);
        const auto [from, to] = at.equal_range(joint);
        for (auto it = from; it != to; ++it) {
            const auto& edge = edges_[it->second];
            const auto other = edge.a == joint ? edge.b : edge.a;
            if (out[other] < 0.0f) queue.push({cost + edge.length, other});
        }
    }
    return out;
}

std::optional<double> Industries::distance(const std::size_t industry, const TrackPlace& from) const {
    if (industry >= industries_.size() || from.node >= edges_.size() || edges_[from.node].length < 0.0) return std::nullopt;
    const auto& edge = edges_[from.node];
    const auto& field = from_joint_[industry];
    std::optional<double> best;
    const auto take = [&](const double d) {
        if (!best || d < *best) best = d;
    };
    for (const auto& spot : industries_[industry].spots)
        if (spot.node == from.node) take(std::abs(spot.offset - from.offset));
    if (field[edge.a] >= 0.0f) take(field[edge.a] + from.offset);
    if (field[edge.b] >= 0.0f) take(field[edge.b] + (std::max)(0.0, edge.length - from.offset));
    return best;
}

std::optional<Fit> Industries::suits(const std::size_t industry, const CarSpec& car, const Action action) const {
    if (industry >= industries_.size()) return std::nullopt;
    const auto& it = industries_[industry];
    if (it.exit || action == Action::leave) return it.exit && action == Action::leave ? std::optional(Fit::sure) : std::nullopt;
    if (car.loading == 0) return std::nullopt;
    const auto known = it.sure ? Fit::sure : Fit::unsure;
    if (action == Action::load && it.at_works) {
        if (car.loading & it.at_works->products.loads) return known;
        return (car.loading & it.at_works->raw.loads) ? std::optional(Fit::other) : std::nullopt;
    }
    if (action == Action::load) {
        return it.loads && (car.loading & it.gives_all_loading) ? std::optional(known) : std::nullopt;
    }
    const auto takes_loading = it.takes_loading | (it.at_works ? it.at_works->cranes : 0u);
    if (action != Action::unload || takes_loading == 0) return std::nullopt;
    std::optional<Fit> best;
    for (const auto& load : car.loads) {
        if (!(load.loading & takes_loading)) continue;
        // Nobody said what it is: a place named for no cargo first, then any.
        if (load.unnamed) {
            const auto fit = it.names_bulk() || it.names_objects() || it.names_unknown ? Fit::unsure : known;
            if (!best || fit < *best) best = fit;
            continue;
        }
        // Kinds say nothing of cargo objects (they have none of their own),
        // objects nothing of bulk.
        const bool bulk = load.object.empty();
        if (it.at_works) {
            const auto of = [&](const Industry::AtWorks::Side& side) {
                return bulk ? std::binary_search(side.kinds.begin(), side.kinds.end(), load.kind) : std::binary_search(side.objects.begin(), side.objects.end(), load.object);
            };
            const bool raw = of(it.at_works->raw);
            if (!raw && !of(it.at_works->products)) continue;
            if (bulk && !it.takes_only.empty() && (load.loading & formats::cargo_pile) && !std::binary_search(it.takes_only.begin(), it.takes_only.end(), load.kind)) continue;
            const auto fit = raw ? known : Fit::other;
            if (!best || fit < *best) best = fit;
            continue;
        }
        if (bulk && !it.takes_only.empty() && (load.loading & formats::cargo_pile) && !std::binary_search(it.takes_only.begin(), it.takes_only.end(), load.kind)) continue;
        const bool named = bulk ? !it.names_bulk() || std::binary_search(it.takes.begin(), it.takes.end(), load.kind)
                                : !it.names_objects() || (load.loading & it.takes_named)
                                      || std::binary_search(it.takes_objects.begin(), it.takes_objects.end(), load.object);
        const bool as_loaded = bulk && std::binary_search(it.takes_as_loaded.begin(), it.takes_as_loaded.end(), load.kind);
        const auto fit = named ? (it.names_unknown ? Fit::unsure : known) : as_loaded ? Fit::unsure : Fit::other;
        if (!best || fit < *best) best = fit;
    }
    return best;
}

std::vector<Suitable> Industries::suitable(const CarSpec& car, const Action action, const std::optional<TrackPlace>& from) const {
    std::vector<Suitable> out;
    for (std::size_t i = 0; i < industries_.size(); ++i) {
        const auto fit = suits(i, car, action);
        if (!fit) continue;
        Suitable s{.industry = i, .action = action, .fit = *fit, .onward = action != Action::load || (car.loading & industries_[i].onward) != 0};
        if (from) {
            const auto d = distance(i, *from);
            if (!d) continue;
            s.distance = *d;
        }
        out.push_back(s);
    }
    std::sort(out.begin(), out.end(), [](const Suitable& a, const Suitable& b) { return std::tie(a.fit, a.distance, a.industry) < std::tie(b.fit, b.distance, b.industry); });
    return out;
}

} // namespace openrts::industry
