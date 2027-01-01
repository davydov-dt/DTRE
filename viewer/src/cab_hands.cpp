// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "cab_hands.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <map>
#include <set>
#include <utility>

#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/cab_description.hpp>
#include <openrts/simulation/train.hpp>
#include <openrts/trainplugin/legacy_consist.hpp>
#include <openrts/trainplugin/native_plugin.hpp>

#include "legacy_cab.hpp"
#include "ui_text.hpp"

namespace openrts::viewer {

namespace {

constexpr std::array<std::string_view, cab_role_count> role_keys{
    "", "throttle", "reverser", "train_brake", "independent_brake", "vigilance", "horn", "whistle", "sander", "epk", "engine_release"};

// The driver's brake valve's positions as everyone names them.
constexpr std::array<const char*, 7> valve_keys{"I", "II", "III", "IV", "Va", "V", "VI"};

// Without the brackets, the blanks at the ends and a colon after them.
[[nodiscard]] std::string plain(const std::string_view text) {
    std::string out;
    for (const char c : text)
        if (c != '[' && c != ']') out += c;
    const auto blank = [](const char c) { return c == ' ' || c == '\t' || c == ':'; };
    while (!out.empty() && blank(out.back())) out.pop_back();
    std::size_t first = 0;
    while (first < out.size() && (out[first] == ' ' || out[first] == '\t')) ++first;
    return out.substr(first);
}

// The role the switch's keys give it (one key: a button's or a switch's).
// `first_more`: its first key is the one towards the role's upper end.
[[nodiscard]] CabRole role_by_keys(const formats::CabSwitch& s, bool& first_more) {
    first_more = true;
    const auto key = [&](const std::size_t k) { return core::fold_case(plain(s.keys[k])); };
    if (s.keys.size() >= 2) {
        struct Pair {
            const char *more, *less;
            CabRole role;
        };
        static constexpr Pair pairs[] = {
            {"d", "a", CabRole::throttle}, {"w", "s", CabRole::reverser}, {"'", ";", CabRole::train_brake}, {"]", "[", CabRole::independent_brake}};
        // The brackets are its keys here, not a hint's.
        const auto raw = [&](const std::size_t k) { return s.keys[k] == "[" || s.keys[k] == "]" ? s.keys[k] : key(k); };
        const auto a = raw(0), b = raw(1);
        for (const auto& p : pairs) {
            if (a == p.more && b == p.less) return p.role;
            if (a == p.less && b == p.more) {
                first_more = false;
                return p.role;
            }
        }
        return CabRole::none;
    }
    if (s.keys.size() != 1) return CabRole::none;
    const auto k = key(0);
    if (k == "n" && (s.flags & formats::cab_non_fixed) == 0) return CabRole::epk;
    if ((s.flags & formats::cab_non_fixed) == 0) return CabRole::none;
    if (k == "z") return CabRole::vigilance;
    if (k == "space") return CabRole::horn;
    if (k == "b") return CabRole::whistle;
    if (k == "x") return CabRole::sander;
    if (k == "/") return CabRole::engine_release;
    return CabRole::none;
}

// Which way the States go by the cab's own words: +1 to the role's upper end
// (more traction, forward, more braking), -1 from it, 0 they do not say. A
// few cabs have the two keys of a pair changed over: the words go first, or
// a desk's handle would work them backwards.
[[nodiscard]] int way_by_words(const CabRole role, const formats::CabSwitch& s) {
    std::vector<std::string> hints;
    for (const auto& h : s.state_hints) hints.push_back(core::fold_case(plain(h)));
    if (hints.size() < 2) return 0;
    const auto towards = [](const int low, const int high) { return low < 0 || high < 0 || low == high ? 0 : high > low ? 1 : -1; };
    if (role == CabRole::train_brake) {
        const auto positions = trainplugin::valve_states(s);
        if (std::none_of(s.state_hints.begin(), s.state_hints.end(), [](const std::string& h) { return !plain(h).empty(); })) return 0;
        const auto known = [](const std::int8_t p) { return p >= 0; };
        const auto first = std::find_if(positions.begin(), positions.end(), known);
        const auto last = std::find_if(positions.rbegin(), positions.rend(), known);
        return first == positions.end() ? 0 : *last > *first ? 1 : *last < *first ? -1 : 0;
    }
    if (role == CabRole::reverser) {
        const auto find = [&](const char* word) {
            const auto at = std::find_if(hints.begin(), hints.end(), [&](const std::string& h) { return h.find(word) != std::string::npos; });
            return at == hints.end() ? -1 : static_cast<int>(at - hints.begin());
        };
        return towards(find("назад"), find("впер"));
    }
    if (role == CabRole::throttle) {
        // "+", "+1" ... "-1", "-".
        const auto &a = hints.front(), &b = hints.back();
        if (a.starts_with('+') && b.starts_with('-')) return -1;
        if (a.starts_with('-') && b.starts_with('+')) return 1;
        // "0", "1", "2" ...
        int up = 0, down = 0, before = -1;
        for (const auto& h : hints) {
            int number = 0;
            const auto [end, error] = std::from_chars(h.data(), h.data() + h.size(), number);
            if (h.empty() || h.front() == '-' || error != std::errc{} || end != h.data() + h.size()) continue;
            if (before >= 0) (number > before ? up : down) += number != before ? 1 : 0;
            before = number;
        }
        if (up > 0 && down == 0) return 1;
        if (down > 0 && up == 0) return -1;
    }
    return 0;
}

} // namespace

std::string_view cab_role_key(const CabRole role) noexcept { return role_keys[static_cast<std::size_t>(role)]; }

CabRole cab_role(const std::string_view key) noexcept {
    for (std::size_t i = 1; i < role_keys.size(); ++i)
        if (role_keys[i] == key) return static_cast<CabRole>(i);
    return CabRole::none;
}

const char* cab_role_name(const CabRole role) {
    switch (role) {
    case CabRole::throttle: return tr("Controller");
    case CabRole::reverser: return tr("Reverser");
    case CabRole::train_brake: return tr("Driver's brake valve");
    case CabRole::independent_brake: return tr("Independent brake valve");
    case CabRole::vigilance: return tr("Vigilance button");
    case CabRole::horn: return tr("Horn (typhon)");
    case CabRole::whistle: return tr("Whistle");
    case CabRole::sander: return tr("Sand");
    case CabRole::epk: return tr("EPK key");
    case CabRole::engine_release: return tr("Locomotive's brakes: release");
    case CabRole::none: break;
    }
    return "";
}

int CabControl::position_of(const std::string_view wanted) const noexcept {
    if (key && wanted == key_out_name) return key_out;
    for (std::size_t i = 0; i < positions.size(); ++i)
        if (positions[i].key == wanted) return static_cast<int>(i);
    return -2;
}

std::vector<CabControl> cab_controls(const formats::CabDescription& cab, const bool independent_smooth) {
    std::vector<CabControl> out;
    std::map<std::string, int> names;
    for (const auto& s : cab.switches) {
        // A piece of another control is worked through the one it follows.
        if (cab.root_switch(s.id) != s.id || s.num_states < 1) continue;
        CabControl c;
        c.id = s.id;
        c.name = s.name.empty() ? "#" + std::to_string(s.id) : s.name;
        if (const int n = ++names[c.name]; n > 1) c.name += "#" + std::to_string(n);
        c.label = plain(s.hint);
        if (c.label.empty()) c.label = c.name;
        bool first_more = true;
        c.role = role_by_keys(s, first_more);
        c.key = (s.flags & formats::cab_key) != 0;
        c.smooth = (s.flags & formats::cab_precise) != 0 && !c.key && s.num_states > 1;
        const int count = static_cast<int>(s.num_states);
        // A switch of one state is a button with a rest and nowhere to go.
        if (count < 2 && !c.key) continue;
        // The first key steps the State up: with it the role's lesser one,
        // the States go the other way.
        const int words = way_by_words(c.role, s);
        const bool reversed = words != 0 ? words < 0 : !first_more;
        const bool any_named = std::any_of(s.state_hints.begin(), s.state_hints.end(), [](const std::string& h) { return !plain(h).empty(); });
        const auto valve = c.role == CabRole::train_brake ? trainplugin::valve_states(s) : std::vector<std::int8_t>{};
        const int neutral_state = std::clamp(static_cast<int>(s.initial_state), 0, count - 1);
        c.neutral = reversed ? count - 1 - neutral_state : neutral_state;
        std::set<std::string> used;
        for (int p = 0; p < count; ++p) {
            const int k = reversed ? count - 1 - p : p;
            CabPosition position;
            position.state = static_cast<std::uint32_t>(k + (c.key ? 1 : 0));
            const auto at = static_cast<std::size_t>(k);
            position.label = at < s.state_hints.size() ? plain(s.state_hints[at]) : std::string{};
            position.named = !any_named || !position.label.empty();
            switch (c.role) {
            case CabRole::train_brake:
                if (at < valve.size() && valve[at] >= 0 && valve[at] < 7) {
                    position.key = valve_keys[static_cast<std::size_t>(valve[at])];
                    // A cab that says it in words alone: the numeral before them.
                    if (!position.label.empty() && position.label.front() != 'I' && position.label.front() != 'V') position.label = position.key + " " + position.label;
                }
                break;
            case CabRole::reverser:
                // Its next ones either side of the neutral; the field
                // weakening beyond them by the cab's words.
                if (p == c.neutral) position.key = "0";
                else if (p == c.neutral + 1) position.key = "forward";
                else if (p == c.neutral - 1) position.key = "back";
                break;
            case CabRole::independent_brake:
                // The 254 (6 positions, or 5 without the release): its steps
                // from the top.
                if (count == 5 || count == 6) {
                    static constexpr const char* steps[] = {"release", "running", "1", "2", "3", "4"};
                    position.key = steps[p + 6 - count];
                }
                break;
            default: break;
            }
            if (position.key.empty()) position.key = core::fold_case(position.label);
            if (position.key.empty()) position.key = "#" + std::to_string(p);
            if (position.label.empty()) {
                position.label = c.role == CabRole::reverser && position.key == "forward" ? tr("forward")
                                 : c.role == CabRole::reverser && position.key == "back"  ? tr("back")
                                 : c.role == CabRole::train_brake && position.key.front() != '#' ? position.key
                                                                                                 : std::to_string(p);
            }
            for (int n = 2; !used.insert(position.key).second; ++n) {
                const auto base = position.key.substr(0, position.key.rfind('~'));
                position.key = base + "~" + std::to_string(n);
            }
            c.positions.push_back(std::move(position));
        }
        if ((s.flags & formats::cab_non_fixed) != 0) {
            const int fixed = std::clamp(static_cast<int>(s.fixed_state) - (c.key ? 1 : 0), 0, count - 1);
            c.rest = reversed ? count - 1 - fixed : fixed;
        }
        if (c.role == CabRole::independent_brake && independent_smooth && !c.key && (count == 5 || count == 6)) c.smooth = true;
        out.push_back(std::move(c));
    }
    return out;
}

// ---------------------------------------------------------------------------

CabHands::CabHands() {
    static std::atomic<std::uint32_t> next{0};
    serial_ = ++next;
    std::fill(std::begin(roles_), std::end(roles_), -1);
}

int CabHands::named(const std::string_view name) const noexcept {
    for (std::size_t i = 0; i < controls_.size(); ++i)
        if (controls_[i].name == name) return static_cast<int>(i);
    return -1;
}

void CabHands::take(std::vector<CabControl> controls, const formats::CabDescription* cab) {
    controls_ = std::move(controls);
    reaches_.clear();
    std::fill(std::begin(roles_), std::end(roles_), -1);
    for (std::size_t i = 0; i < controls_.size(); ++i) {
        const auto& c = controls_[i];
        if (c.role == CabRole::none) continue;
        Reach r{.control = i};
        const auto* s = cab ? cab->find_switch(c.id) : nullptr;
        if (s && (s->flags & formats::cab_check_distance) != 0 && s->radius > 0.0f) {
            r.at = {s->position[0], s->position[1], s->position[2]};
            r.radius = s->radius;
        }
        reaches_.push_back(r);
        if (auto& role = roles_[static_cast<std::size_t>(c.role)]; role < 0) role = static_cast<int>(i);
    }
}

void CabHands::set_eye(const std::optional<glm::vec3>& eye) {
    if (!eye) return;
    const auto within = [&](const Reach& r) { return r.radius <= 0.0f || glm::distance(*eye, r.at) <= r.radius; };
    std::array<int, cab_role_count> near{};
    near.fill(-1);
    for (const auto& r : reaches_) {
        if (!within(r)) continue;
        const auto role = static_cast<std::size_t>(controls_[r.control].role);
        const int index = static_cast<int>(r.control);
        // The one it is stays while it is within reach.
        if (near[role] < 0 || index == roles_[role]) near[role] = index;
    }
    for (std::size_t role = 0; role < cab_role_count; ++role)
        if (near[role] >= 0) roles_[role] = near[role];
}

// ---------------------------------------------------------------------------

std::string cab_obstacle(const CabHands& hands, const CabControl& control) {
    const auto off_neutral = [&](const CabRole role) {
        const int index = hands.with_role(role);
        if (index < 0) return false;
        const auto s = hands.state(static_cast<std::size_t>(index));
        return s.known && s.asked != key_out && s.asked != hands.controls()[static_cast<std::size_t>(index)].neutral;
    };
    if (control.role == CabRole::reverser && off_neutral(CabRole::throttle)) return tr("the controller is not at 0");
    if (control.role == CabRole::throttle && hands.with_role(CabRole::reverser) >= 0 && !off_neutral(CabRole::reverser)) return tr("the reverser is at 0");
    return tr("the cab does not let it");
}

LegacyHands::LegacyHands(LegacyCab& legacy, const formats::CabDescription& cab, std::string cab_file) : legacy_(legacy) {
    cab_ = std::move(cab_file);
    take(cab_controls(cab, legacy.driver() != nullptr && legacy.own_brakes()), &cab);
}

namespace {

// A State as a position; key_out for a KEY switch's 0.
[[nodiscard]] int position_at(const CabControl& c, const std::uint32_t state) {
    if (c.key && state == 0) return key_out;
    for (std::size_t i = 0; i < c.positions.size(); ++i)
        if (c.positions[i].state == state) return static_cast<int>(i);
    return c.neutral;
}

// A State between two (the animation's) as a position between two.
[[nodiscard]] float exact_at(const CabControl& c, const float state) {
    if (c.positions.empty()) return 0.0f;
    const float first = static_cast<float>(c.positions.front().state);
    const float way = c.positions.size() > 1 && c.positions[1].state < c.positions[0].state ? -1.0f : 1.0f;
    return std::clamp((state - first) * way, 0.0f, static_cast<float>(c.positions.size() - 1));
}

[[nodiscard]] std::uint32_t state_of(const CabControl& c, const int position) {
    if (position < 0) return 0;
    return c.positions[(std::min)(static_cast<std::size_t>(position), c.positions.size() - 1)].state;
}

} // namespace

float state_between(const CabControl& c, const float exact) {
    if (c.positions.empty()) return 0.0f;
    const float way = c.positions.size() > 1 && c.positions[1].state < c.positions[0].state ? -1.0f : 1.0f;
    return static_cast<float>(c.positions.front().state) + exact * way;
}

CabControlState LegacyHands::state(const std::size_t control) const {
    CabControlState s;
    if (control >= controls_.size()) return s;
    const auto& c = controls_[control];
    const auto* out = legacy_.output_of();
    if (!out || c.id >= out->switches.size()) return s;
    const auto& sw = out->switches[c.id];
    s.at = position_at(c, sw.state);
    s.asked = position_at(c, sw.set_state);
    s.exact = exact_at(c, sw.current_frame);
    s.known = true;
    s.disabled = (sw.flags & formats::cab_disabled) != 0;
    s.in_hand = legacy_.in_hand(c.id);
    s.touched = legacy_.touched(c.id);
    return s;
}

bool LegacyHands::step(const std::size_t control, const int position) {
    if (control >= controls_.size()) return false;
    return legacy_.desk_set(controls_[control].id, state_of(controls_[control], position));
}

bool LegacyHands::slide(const std::size_t control, const float exact) {
    if (control >= controls_.size()) return false;
    const auto& c = controls_[control];
    const auto* out = legacy_.output_of();
    if (!c.smooth || !out || c.id >= out->switches.size() || c.positions.size() < 2) return false;
    const float way = c.positions[1].state < c.positions[0].state ? -1.0f : 1.0f;
    return legacy_.desk_slide(c.id, (exact - exact_at(c, out->switches[c.id].current_frame)) * way);
}

void LegacyHands::let_go(const std::size_t control) {
    if (control < controls_.size()) legacy_.desk_let_go(controls_[control].id);
}

void LegacyHands::hold(const std::size_t control, const bool held) {
    if (control < controls_.size()) legacy_.desk_hold(controls_[control].id, held, controls_[control].smooth);
}

// ---------------------------------------------------------------------------

NativeHands::NativeHands(trainplugin::NativeLocomotive& engine, const formats::CabDescription& cab, std::string cab_file,
                         const std::vector<std::uint32_t>& touched)
    : engine_(engine), touched_(touched) {
    cab_ = std::move(cab_file);
    take(cab_controls(cab, false), &cab);
}

CabControlState NativeHands::state(const std::size_t control) const {
    CabControlState s;
    if (control >= controls_.size()) return s;
    const auto& c = controls_[control];
    const auto& all = engine_.cab().controls();
    if (c.id >= all.size()) return s;
    const auto& x = all[c.id];
    const auto whole = [](const float v) { return static_cast<std::uint32_t>((std::max)(std::lround(v), 0l)); };
    s.at = position_at(c, whole(x.state));
    s.asked = position_at(c, whole(x.target));
    s.exact = exact_at(c, x.target);
    s.known = true;
    s.touched = c.id < touched_.size() ? touched_[c.id] : 0u;
    return s;
}

bool NativeHands::step(const std::size_t control, const int position) {
    if (control >= controls_.size()) return false;
    return engine_.operate(static_cast<OrtsHandle>(controls_[control].id), static_cast<float>(state_of(controls_[control], position)));
}

bool NativeHands::slide(const std::size_t control, const float exact) {
    if (control >= controls_.size() || controls_[control].positions.size() < 2) return false;
    const auto& c = controls_[control];
    return engine_.operate(static_cast<OrtsHandle>(c.id), state_between(c, exact));
}

void NativeHands::let_go(const std::size_t control) {
    if (control < controls_.size() && controls_[control].rest >= 0) (void)step(control, controls_[control].rest);
}

// ---------------------------------------------------------------------------

namespace {

// KeyboardHands' controls, in this order.
enum KeyboardControl : std::size_t {
    kb_throttle,
    kb_reverser,
    kb_brake,
    kb_independent,
    kb_ep,
    kb_horn,
    kb_whistle,
    kb_sander,
    kb_pantographs,
    kb_doors_left,
    kb_doors_right,
};

} // namespace

KeyboardHands::KeyboardHands(simulation::DriverHandles& handles, std::function<int()> forward)
    : handles_(handles), forward_(std::move(forward)) {
    std::vector<CabControl> all;
    const auto add = [&](const CabRole role, const char* name, std::string label, std::vector<CabPosition> positions, const int rest = -1) {
        all.push_back({.id = static_cast<std::uint32_t>(all.size()), .name = name, .label = std::move(label), .role = role, .positions = std::move(positions), .rest = rest});
    };
    std::vector<CabPosition> notches;
    for (std::uint32_t n = 0; n <= handles.notches; ++n) notches.push_back({.key = std::to_string(n), .label = std::to_string(n), .state = n});
    add(CabRole::throttle, "throttle", cab_role_name(CabRole::throttle), std::move(notches));
    add(CabRole::reverser, "reverser", cab_role_name(CabRole::reverser),
        {{"back", tr("back"), 0}, {"0", "0", 1}, {"forward", tr("forward"), 2}});
    all.back().neutral = 1;
    std::vector<CabPosition> valve;
    for (std::uint32_t p = 0; p < valve_keys.size(); ++p) valve.push_back({.key = valve_keys[p], .label = valve_keys[p], .state = p});
    add(CabRole::train_brake, "train_brake", cab_role_name(CabRole::train_brake), std::move(valve));
    all.back().neutral = 1;
    std::vector<CabPosition> steps;
    for (std::uint32_t p = 0; p <= 4; ++p) steps.push_back({.key = p == 0 ? "running" : std::to_string(p), .label = std::to_string(p), .state = p});
    add(CabRole::independent_brake, "independent_brake", cab_role_name(CabRole::independent_brake), std::move(steps));
    all.back().smooth = true;
    const auto off_on = [&] { return std::vector<CabPosition>{{"0", tr("not pressed"), 0}, {"1", tr("pressed"), 1}}; };
    add(CabRole::none, "ep", tr("Electro-pneumatic brake"), {{"0", tr("switched off"), 0}, {"1", tr("switched on"), 1}});
    add(CabRole::horn, "horn", cab_role_name(CabRole::horn), off_on(), 0);
    add(CabRole::whistle, "whistle", cab_role_name(CabRole::whistle), off_on(), 0);
    add(CabRole::sander, "sander", cab_role_name(CabRole::sander), off_on(), 0);
    add(CabRole::none, "pantographs", tr("Pantographs"), off_on(), 0);
    add(CabRole::none, "doors_left", tr("Doors, left"), off_on(), 0);
    add(CabRole::none, "doors_right", tr("Doors, right"), off_on(), 0);
    pressed_.assign(all.size(), 0);
    take(std::move(all), nullptr);
}

CabControlState KeyboardHands::state(const std::size_t control) const {
    CabControlState s;
    s.known = control < controls_.size();
    if (!s.known) return s;
    float exact = 0.0f;
    switch (control) {
    case kb_throttle: exact = static_cast<float>(handles_.throttle); break;
    case kb_reverser: exact = static_cast<float>(handles_.reverser * forward_() + 1); break;
    case kb_brake: exact = static_cast<float>(handles_.brake); break;
    case kb_independent: exact = handles_.independent; break;
    case kb_ep: exact = handles_.ep_brake ? 1.0f : 0.0f; break;
    default: exact = static_cast<float>(pressed_[control]); break;
    }
    s.exact = exact;
    s.at = s.asked = static_cast<int>(std::lround(exact));
    // The keys move these at once: off where this hand put them is touched.
    s.touched = static_cast<std::uint32_t>(std::lround(exact * 10.0f));
    return s;
}

bool KeyboardHands::step(const std::size_t control, const int position) {
    if (control >= controls_.size() || position < 0 || static_cast<std::size_t>(position) >= controls_[control].positions.size()) return false;
    switch (control) {
    case kb_throttle: handles_.throttle = static_cast<std::uint32_t>(position); return true;
    case kb_reverser: handles_.reverser = (position - 1) * forward_(); return true;
    case kb_brake: handles_.brake = static_cast<simulation::DriverHandles::BrakeHandle>(position); return true;
    case kb_independent: handles_.independent = static_cast<float>(position); return true;
    case kb_ep: handles_.ep_brake = position != 0; return true;
    default: break;
    }
    const bool pressed = position != 0 && pressed_[control] == 0;
    pressed_[control] = position != 0 ? 1 : 0;
    if (pressed) {
        if (control == kb_whistle) once_.bell = true;
        if (control == kb_pantographs) once_.pantographs = true;
        if (control == kb_doors_left) once_.doors_left = true;
        if (control == kb_doors_right) once_.doors_right = true;
    } else if (position == 0 && control == kb_whistle) {
        once_.bell = true; // the key turns it on and off
    }
    return true;
}

bool KeyboardHands::slide(const std::size_t control, const float exact) {
    if (control != kb_independent) return false;
    handles_.independent = std::clamp(exact, 0.0f, 4.0f);
    return true;
}

void KeyboardHands::let_go(const std::size_t control) {
    if (control < pressed_.size() && controls_[control].rest >= 0 && pressed_[control] != 0) (void)step(control, 0);
}

void KeyboardHands::hold(const std::size_t control, const bool held) {
    if (control == kb_brake) held_brake_ = held;
}

KeyboardHands::Systems KeyboardHands::take_systems() noexcept {
    Systems out = std::exchange(once_, {});
    out.horn = pressed_[kb_horn] != 0;
    out.sander = pressed_[kb_sander] != 0;
    return out;
}

} // namespace openrts::viewer
