// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "desk_controls.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <utility>

#include <openrts/core/json5.hpp>

#include "ui_text.hpp"

namespace openrts::viewer {

namespace {

namespace json5 = core::json5;

// Slower than this the train stands, m/s: the controls take the real
// handles' places at once.
constexpr double standing = 0.3;
// A device just come: its potentiometers settle, s.
constexpr double settle = 0.3;
// A press shorter than a frame is held so long, s (the DLLs step every 50 ms).
constexpr double shortest_press = 0.2;
// A step asked and not seen yet: asked again after, s.
constexpr double answer_wait = 0.25;
// A press that sends a control somewhere: it goes there so long, s.
constexpr double push_time = 5.0;
// How far an axis moves before a smooth control follows it (a
// potentiometer's trembling), of the whole axis.
constexpr float tremble = 0.004f;

constexpr std::array<std::string_view, 5> does_keys{"at", "on_off", "flip", "up", "down"};

} // namespace

// --- an axis's division -----------------------------------------------------

std::vector<std::size_t> layout_order(const DeskLayout& layout) {
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < layout.points.size(); ++i)
        if (layout.points[i] >= 0.0f) order.push_back(i);
    std::stable_sort(order.begin(), order.end(), [&](const std::size_t a, const std::size_t b) { return layout.points[a] < layout.points[b]; });
    return order;
}

namespace {

void halve(DeskLayout& layout, const std::vector<std::size_t>& order, const std::size_t border) {
    layout.borders[border] = (layout.points[order[border]] + layout.points[order[border + 1]]) * 0.5f;
}

// Every border halfway.
void halve_all(DeskLayout& layout) {
    const auto order = layout_order(layout);
    layout.borders.assign(order.empty() ? 0 : order.size() - 1, 0.0f);
    for (std::size_t k = 0; k < layout.borders.size(); ++k) halve(layout, order, k);
}

} // namespace

DeskLayout even_layout(const std::vector<CabPosition>& positions, const float low, const float high) {
    DeskLayout out;
    const auto named = static_cast<std::size_t>(std::count_if(positions.begin(), positions.end(), [](const CabPosition& p) { return p.named; }));
    const bool all = named < 2;
    const std::size_t n = all ? positions.size() : named;
    std::size_t i = 0;
    for (const auto& p : positions) {
        out.positions.push_back(p.key);
        if (!all && !p.named) {
            out.points.push_back(not_on_handle);
            continue;
        }
        out.points.push_back(n < 2 ? (low + high) * 0.5f : low + (high - low) * static_cast<float>(i) / static_cast<float>(n - 1));
        ++i;
    }
    halve_all(out);
    return out;
}

void set_layout_point(DeskLayout& layout, const std::size_t position, const float at) {
    if (position >= layout.points.size()) return;
    const auto before = layout_order(layout);
    layout.points[position] = std::clamp(at, 0.0f, 1.0f);
    const auto order = layout_order(layout);
    if (order != before) {
        halve_all(layout);
        return;
    }
    for (std::size_t k = 0; k < layout.borders.size(); ++k)
        if (order[k] == position || order[k + 1] == position) halve(layout, order, k);
}

void set_layout_used(DeskLayout& layout, const std::size_t position, const bool used) {
    if (position >= layout.points.size() || used == (layout.points[position] >= 0.0f)) return;
    if (!used) {
        if (layout_order(layout).size() > 1) layout.points[position] = not_on_handle;
    } else {
        std::size_t below = position, above = position;
        while (below > 0 && layout.points[below] < 0.0f) --below;
        while (above + 1 < layout.points.size() && layout.points[above] < 0.0f) ++above;
        const float low = layout.points[below] >= 0.0f ? layout.points[below] : layout.points[above];
        const float high = layout.points[above] >= 0.0f ? layout.points[above] : low;
        layout.points[position] = (low + high) * 0.5f;
    }
    halve_all(layout);
}

int layout_position(const DeskLayout& layout, const float value, const int now) {
    const auto order = layout_order(layout);
    if (order.empty() || layout.borders.size() + 1 != order.size()) return -1;
    std::size_t zone = 0;
    while (zone < layout.borders.size() && value > layout.borders[zone]) ++zone;
    if (now >= 0) {
        const auto old = static_cast<std::size_t>(std::find(order.begin(), order.end(), static_cast<std::size_t>(now)) - order.begin());
        if (old == order.size()) return static_cast<int>(order[zone]);
        if (old + 1 == zone || zone + 1 == old) {
            const auto border = (std::min)(old, zone);
            const float gap = layout.points[order[border + 1]] - layout.points[order[border]];
            const float margin = (std::min)(0.015f, 0.2f * gap);
            if (std::abs(value - layout.borders[border]) <= margin) return now;
        }
    }
    return static_cast<int>(order[zone]);
}

float layout_exact(const DeskLayout& layout, const float value) {
    const auto order = layout_order(layout);
    if (order.empty()) return 0.0f;
    if (value <= layout.points[order.front()]) return static_cast<float>(order.front());
    for (std::size_t k = 1; k < order.size(); ++k) {
        const float from = layout.points[order[k - 1]], to = layout.points[order[k]];
        if (value > to) continue;
        const float share = to > from ? (value - from) / (to - from) : 1.0f;
        return std::lerp(static_cast<float>(order[k - 1]), static_cast<float>(order[k]), share);
    }
    return static_cast<float>(order.back());
}

std::string_view desk_does_key(const DeskBinding::Does does) noexcept { return does_keys[static_cast<std::size_t>(does)]; }

namespace {

// A controller's handle marked out in one cab, in another whose controller
// has other positions. Every one of these there: where they are there (0..15
// of a handle marked out on a locomotive that also brakes with it). A handle
// that begins at 0 begins at 0 here too: a diesel's 0..15 in the hand is no
// electric braking on a locomotive whose controller goes on below 0; above
// it, evenly over its travel.
[[nodiscard]] std::optional<DeskLayout> controller_layout(const DeskBinding& binding, const CabControl& control) {
    const auto& there = control.positions;
    if (control.neutral < 0 || control.neutral >= static_cast<int>(there.size())) return {};
    const auto neutral = static_cast<std::size_t>(control.neutral);
    for (auto l = binding.layouts.rbegin(); l != binding.layouts.rend(); ++l) {
        if (l->points.size() != l->positions.size()) continue;
        const auto place = [&](const std::string& key) {
            const auto at = std::find(l->positions.begin(), l->positions.end(), key);
            return at == l->positions.end() ? not_on_handle : l->points[static_cast<std::size_t>(at - l->positions.begin())];
        };
        const auto lowest = std::find_if(l->points.begin(), l->points.end(), [](const float p) { return p >= 0.0f; });
        if (lowest == l->points.end() || place(there[neutral].key) < 0.0f) continue;
        const bool from_zero = l->positions[static_cast<std::size_t>(lowest - l->points.begin())] == there[neutral].key;
        DeskLayout out;
        bool all = true;
        std::size_t above = 0;
        for (std::size_t i = 0; i < there.size(); ++i) {
            const bool wanted = there[i].named && (i >= neutral || !from_zero);
            const float at = place(there[i].key);
            all = all && (!wanted || at >= 0.0f);
            above += wanted && i > neutral ? 1 : 0;
            out.positions.push_back(there[i].key);
            out.points.push_back(wanted ? at : not_on_handle);
        }
        if (!all) {
            if (!from_zero) continue;
            const float low = *lowest;
            const auto highest = std::find_if(l->points.rbegin(), l->points.rend(), [](const float p) { return p >= 0.0f; });
            std::size_t n = 0;
            for (std::size_t i = neutral; i < there.size(); ++i)
                if (there[i].named || i == neutral) out.points[i] = above == 0 ? low : low + (*highest - low) * static_cast<float>(n++) / static_cast<float>(above);
        }
        halve_all(out);
        return out;
    }
    return {};
}

} // namespace

DeskLayout binding_layout(const DeskBinding& binding, const CabControl& control) {
    const auto even = [&] { return binding.inverted ? even_layout(control.positions, binding.high, binding.low) : even_layout(control.positions, binding.low, binding.high); };
    const auto same = [&](const DeskLayout& l) {
        return l.positions.size() == control.positions.size()
               && std::equal(l.positions.begin(), l.positions.end(), control.positions.begin(),
                             [](const std::string& key, const CabPosition& p) { return key == p.key; });
    };
    for (const auto& l : binding.layouts)
        if (same(l)) return l;
    if (control.role == CabRole::throttle) {
        if (auto known = controller_layout(binding, control)) return *std::move(known);
    }
    // The brakes' and the reverser's positions are the same thing in every
    // cab: the handle marked out in one with Va is right in one without.
    if (control.role != CabRole::train_brake && control.role != CabRole::reverser && control.role != CabRole::independent_brake) return even();
    const DeskLayout* like = nullptr;
    std::size_t most = 1;
    for (const auto& l : binding.layouts) {
        const auto common = static_cast<std::size_t>(std::count_if(control.positions.begin(), control.positions.end(), [&](const CabPosition& p) {
            return std::find(l.positions.begin(), l.positions.end(), p.key) != l.positions.end();
        }));
        if (common > most) {
            most = common;
            like = &l;
        }
    }
    if (!like) return even();
    DeskLayout out = even();
    std::vector<int> from(out.points.size(), -1);
    for (std::size_t i = 0; i < out.points.size(); ++i) {
        const auto at = std::find(like->positions.begin(), like->positions.end(), out.positions[i]);
        if (at != like->positions.end()) from[i] = static_cast<int>(at - like->positions.begin());
        if (from[i] >= 0) out.points[i] = like->points[static_cast<std::size_t>(from[i])];
    }
    // The ones it does not know: evenly between the ones beside them, the
    // ends at the ends of the travel (even() has them there).
    for (std::size_t i = 1; i + 1 < out.points.size(); ++i) {
        if (from[i] >= 0 || out.points[i] < 0.0f) continue;
        std::size_t next = i + 1, before = i - 1;
        while (next + 1 < out.points.size() && (from[next] < 0 || out.points[next] < 0.0f)) ++next;
        while (before > 0 && out.points[before] < 0.0f) --before;
        if (out.points[before] < 0.0f || out.points[next] < 0.0f) continue;
        out.points[i] = out.points[before] + (out.points[next] - out.points[before]) / static_cast<float>(next - i + 1);
    }
    const auto order = layout_order(out);
    const auto theirs = layout_order(*like);
    halve_all(out);
    for (std::size_t k = 0; k < out.borders.size(); ++k) {
        // A border moved by hand between two that are neighbours there too.
        for (std::size_t t = 0; t + 1 < theirs.size(); ++t)
            if (from[order[k]] == static_cast<int>(theirs[t]) && from[order[k + 1]] == static_cast<int>(theirs[t + 1])) out.borders[k] = like->borders[t];
    }
    return out;
}

bool binding_smooth(const DeskBinding& binding, const CabControl& control) {
    return control.smooth && binding.smooth.value_or(true) && !binding.axis.empty();
}

// --- what is assigned -------------------------------------------------------

void DeskControls::changed() { rebuild_ = true; }

void DeskControls::set_enabled(const bool on) {
    if (enabled_ == on) return;
    enabled_ = on;
    rebuild_ = true;
}

std::string DeskControls::save(const std::vector<DeskRegistry::Known>& known) const {
    const auto text = [](const std::string_view s) { return json5::quote(s); };
    const auto number = [](const float v) { return json5::number(std::round(static_cast<double>(v) * 1e5) / 1e5); };
    const auto list = [](const auto& items, const auto& one) {
        std::string out = "[";
        for (std::size_t i = 0; i < items.size(); ++i) out += (i ? ", " : "") + one(items[i]);
        return out + "]";
    };
    std::string out = "// openRTS: the player's own control desks (docs/control-desk.md).\n{\n  format: 1,\n";
    out += std::string("  enabled: ") + (enabled_ ? "true" : "false") + ",\n  devices: [\n";
    for (const auto& d : known)
        out += "    { id: " + text(d.id) + ", name: " + text(d.name) + ", serial: " + text(d.serial) + ", path: " + text(d.path) + " },\n";
    out += "  ],\n  assignments: [\n";
    for (const auto& b : bindings_) {
        out += "    { " + std::string(b.role ? "role: " : "control: ") + text(b.control);
        if (!b.role) out += ", label: " + text(b.label);
        if (!b.cab.empty()) out += ", cab: " + text(b.cab);
        out += ", device: " + text(b.device);
        if (!b.axis.empty()) {
            out += ", axis: " + text(b.axis) + ", from: " + number(b.low) + ", to: " + number(b.high);
            if (b.inverted) out += ", inverted: true";
            if (b.smooth) out += std::string(", smooth: ") + (*b.smooth ? "true" : "false");
            if (b.follow_axis) out += ", follow_axis: true";
            if (!b.layouts.empty()) {
                out += ",\n      divisions: [\n";
                for (const auto& l : b.layouts)
                    out += "        { positions: " + list(l.positions, text) + ",\n          points: " + list(l.points, number)
                           + ",\n          borders: " + list(l.borders, number) + " },\n";
                out += "      ]";
            }
        } else {
            out += ", button: " + text(b.button) + ", does: " + text(desk_does_key(b.does));
            if (b.does == DeskBinding::Does::at) out += ", position: " + text(b.position);
        }
        out += " },\n";
    }
    return out + "  ],\n}\n";
}

bool DeskControls::load(const std::string_view text, std::vector<DeskRegistry::Known>& known, std::string& error) {
    const auto read = json5::parse(text);
    if (!read.ok() || !read.value->is_object()) {
        error = read.ok() ? "no object" : read.error;
        return false;
    }
    const auto string = [](const json5::Value& v, const char* key) {
        const auto* m = v.find(key);
        return m && m->is_string() ? m->string : std::string{};
    };
    const auto truth = [](const json5::Value& v, const char* key) -> std::optional<bool> {
        const auto* m = v.find(key);
        return m && m->is_boolean() ? std::optional<bool>{m->boolean} : std::nullopt;
    };
    const auto share = [](const json5::Value& v, const char* key, const float otherwise) {
        const auto* m = v.find(key);
        return m && m->is_number() && std::isfinite(m->number) ? std::clamp(static_cast<float>(m->number), 0.0f, 1.0f) : otherwise;
    };
    enabled_ = truth(*read.value, "enabled").value_or(true);
    known.clear();
    if (const auto* devices = read.value->find("devices"); devices && devices->is_array()) {
        for (const auto& d : devices->items) {
            DeskRegistry::Known k{.id = string(d, "id"), .serial = string(d, "serial"), .path = string(d, "path"), .name = string(d, "name")};
            if (!k.id.empty()) known.push_back(std::move(k));
        }
    }
    bindings_.clear();
    if (const auto* all = read.value->find("assignments"); all && all->is_array()) {
        for (const auto& a : all->items) {
            DeskBinding b;
            b.control = string(a, "role");
            b.role = !b.control.empty();
            if (!b.role) b.control = string(a, "control");
            b.label = string(a, "label");
            b.cab = string(a, "cab");
            b.device = string(a, "device");
            b.axis = string(a, "axis");
            b.button = string(a, "button");
            // One this version does not know (a newer file's role) or of no use.
            if (b.control.empty() || b.device.empty() || b.axis.empty() == b.button.empty()) continue;
            if (b.role && cab_role(b.control) == CabRole::none) continue;
            if (!b.axis.empty()) {
                b.low = share(a, "from", 0.0f);
                b.high = share(a, "to", 1.0f);
                if (b.high - b.low < 0.01f) {
                    b.low = 0.0f;
                    b.high = 1.0f;
                }
                b.inverted = truth(a, "inverted").value_or(false);
                b.smooth = truth(a, "smooth");
                b.follow_axis = truth(a, "follow_axis").value_or(false);
                if (const auto* divisions = a.find("divisions"); divisions && divisions->is_array()) {
                    for (const auto& d : divisions->items) {
                        DeskLayout l;
                        const auto numbers = [&](const char* key, std::vector<float>& to) {
                            if (const auto* list = d.find(key); list && list->is_array())
                                for (const auto& n : list->items)
                                    to.push_back(!n.is_number() || !std::isfinite(n.number) ? 0.0f
                                                 : n.number < 0.0                          ? not_on_handle
                                                                                           : (std::min)(static_cast<float>(n.number), 1.0f));
                        };
                        if (const auto* list = d.find("positions"); list && list->is_array())
                            for (const auto& p : list->items) l.positions.push_back(p.string);
                        numbers("points", l.points);
                        numbers("borders", l.borders);
                        if (l.positions.empty() || l.points.size() != l.positions.size()) continue;
                        const auto order = layout_order(l);
                        if (order.empty()) continue;
                        bool sound = l.borders.size() + 1 == order.size();
                        for (std::size_t k = 0; sound && k < l.borders.size(); ++k)
                            sound = l.borders[k] >= l.points[order[k]] && l.borders[k] <= l.points[order[k + 1]];
                        if (!sound) halve_all(l);
                        b.layouts.push_back(std::move(l));
                    }
                }
            } else {
                const auto does = std::find(does_keys.begin(), does_keys.end(), string(a, "does"));
                if (does == does_keys.end()) continue;
                b.does = static_cast<DeskBinding::Does>(does - does_keys.begin());
                b.position = string(a, "position");
                if (b.does == DeskBinding::Does::at && b.position.empty()) continue;
            }
            bindings_.push_back(std::move(b));
        }
    }
    rebuild_ = true;
    return true;
}

// --- at work ----------------------------------------------------------------

const DeskDevice* DeskControls::device(const std::string_view id) const noexcept {
    for (const auto& d : devices_)
        if (d.id == id) return &d;
    return nullptr;
}

void DeskControls::devices(const std::vector<DeskDevice>& now) {
    const auto used = [&](const std::string& id) {
        return enabled_ && std::any_of(bindings_.begin(), bindings_.end(), [&](const DeskBinding& b) { return b.device == id; });
    };
    for (const auto& d : devices_) {
        const bool here = std::any_of(now.begin(), now.end(), [&](const DeskDevice& n) { return n.id == d.id; });
        if (!here && used(d.id)) notes_.push_back(trf("Control desk %s is gone: the controls stay as they are", d.name.c_str()));
    }
    for (const auto& n : now)
        if (known_devices_ && !device(n.id) && used(n.id)) notes_.push_back(trf("Control desk %s is connected", n.name.c_str()));
    devices_ = now;
    known_devices_ = true;
}

std::vector<std::size_t> DeskControls::bindings_of(const CabHands& hands, const std::size_t control) const {
    std::vector<std::size_t> any, here;
    if (control >= hands.controls().size()) return any;
    const auto& c = hands.controls()[control];
    for (std::size_t i = 0; i < bindings_.size(); ++i) {
        const auto& b = bindings_[i];
        if (b.role) {
            const auto role = cab_role(b.control);
            if (role == CabRole::none || role != c.role || hands.with_role(role) != static_cast<int>(control)) continue;
        } else if (b.control != c.name || b.label != c.label) {
            continue;
        }
        if (b.cab.empty()) any.push_back(i);
        else if (b.cab == hands.cab()) here.push_back(i);
    }
    return here.empty() ? any : here;
}

bool DeskControls::stale(const CabHands& hands) const {
    if (rebuild_ || cab_ != hands.serial()) return true;
    for (std::size_t r = 1; r < cab_role_count; ++r)
        if (roles_[r] != hands.with_role(static_cast<CabRole>(r))) return true;
    return false;
}

void DeskControls::rebuild(const CabHands& hands) {
    const bool same_cab = cab_ == hands.serial();
    const auto old = std::exchange(tracks_, {});
    for (std::size_t i = 0; i < hands.controls().size(); ++i) {
        const auto mine = bindings_of(hands, i);
        if (mine.empty()) continue;
        const auto& c = hands.controls()[i];
        Track t;
        t.control = i;
        std::size_t places = 0;
        for (const auto index : mine) {
            const auto& b = bindings_[index];
            Source s{.binding = index};
            if (!b.axis.empty()) {
                s.layout = binding_layout(b, c);
                s.smooth = binding_smooth(b, c);
                t.lever = true;
            } else {
                if (b.does == DeskBinding::Does::at) {
                    s.at = c.position_of(b.position);
                    if (s.at != -2) ++places;
                }
                if (b.does == DeskBinding::Does::on_off) t.lever = true;
            }
            t.sources.push_back(std::move(s));
        }
        if (places > 1) t.lever = true;
        if (c.rest >= 0 && std::none_of(mine.begin(), mine.end(), [&](const std::size_t b) { return !bindings_[b].axis.empty(); })) t.lever = false;
        // An assignment changed at work: the control goes on from where it was.
        if (same_cab) {
            for (const auto& o : old) {
                if (o.control != i) continue;
                t.anew = o.anew;
                t.waiting = o.waiting;
                t.quiet = o.quiet;
                t.found = o.found;
                t.last = o.last;
                t.pressing = o.pressing;
                t.held = o.held;
                for (auto& s : t.sources)
                    for (const auto& from : o.sources) {
                        const auto& b = bindings_[s.binding];
                        const auto* d = device(b.device);
                        if (!d || !from.here || from.session != d->session) continue;
                        // Known already: not a device that has just come.
                        s.here = true;
                        s.session = d->session;
                        if (const auto* button = d->button(b.button)) s.presses = button->presses;
                    }
            }
        }
        tracks_.push_back(std::move(t));
    }
    cab_ = hands.serial();
    for (std::size_t r = 0; r < cab_role_count; ++r) roles_[r] = hands.with_role(static_cast<CabRole>(r));
    rebuild_ = false;
}

void DeskControls::let_go(Track& track, CabHands& hands) {
    if (std::exchange(track.pressing, false)) hands.let_go(track.control);
    if (std::exchange(track.held, false)) hands.hold(track.control, false);
    track.goal.reset();
    track.arrived = false;
}

void DeskControls::leave(CabHands& hands) {
    if (cab_ != hands.serial()) return;
    for (auto& t : tracks_) let_go(t, hands);
    tracks_.clear();
    cab_ = 0;
    rebuild_ = true;
}

void DeskControls::update(CabHands* hands, const Moment& moment) {
    clock_ += moment.dt;
    if (!hands) return;
    if (!wanted()) {
        if (!tracks_.empty()) leave(*hands);
        return;
    }
    if (stale(*hands)) {
        if (cab_ == hands->serial()) {
            // What is no longer assigned here (or is another desk of the cab
            // now) is let go.
            for (auto& t : tracks_) {
                const bool stays = !bindings_of(*hands, t.control).empty();
                if (!stays) let_go(t, *hands);
            }
        }
        rebuild(*hands);
    }
    for (auto& t : tracks_) work(t, *hands, moment);
}

DeskControls::Wish DeskControls::wish(Track& track, const CabControl& control, Change& change) {
    Wish out;
    const int last = static_cast<int>(control.positions.size()) - 1;
    std::vector<int> down; // the positions whose buttons are down, the newest press last
    for (auto& s : track.sources) {
        const auto& b = bindings_[s.binding];
        const auto* d = device(b.device);
        if (!d) {
            if (s.here) {
                s = Source{.binding = s.binding, .layout = std::move(s.layout), .smooth = s.smooth, .at = s.at};
                track.anew = true;
                track.waiting = false;
            }
            continue;
        }
        const auto* button = b.button.empty() ? nullptr : d->button(b.button);
        if (!s.here || s.session != d->session) {
            s.here = true;
            s.session = d->session;
            s.ready = clock_ + settle;
            s.value.reset();
            s.position = -1;
            s.presses = button ? button->presses : 0;
            s.down = button && button->down.value_or(false);
            track.anew = true;
            track.waiting = false;
        }
        if (!b.axis.empty()) {
            const auto* axis = d->axis(b.axis);
            if (!axis || !axis->value || clock_ < s.ready || out.here || last < 0) continue;
            const float raw = *axis->value;
            float first = 1.0f, end = 0.0f;
            for (const float p : s.layout.points) {
                if (p < 0.0f) continue;
                first = (std::min)(first, p);
                end = (std::max)(end, p);
            }
            const bool at_end = raw <= first + tremble || raw >= end - tremble;
            if (!s.value || at_end) s.value = raw;
            else if (raw > *s.value + tremble) s.value = raw - tremble;
            else if (raw < *s.value - tremble) s.value = raw + tremble;
            if (s.smooth) {
                out.exact = layout_exact(s.layout, *s.value);
                out.position = static_cast<int>(std::lround(out.exact));
            } else {
                s.position = layout_position(s.layout, raw, s.position);
                out.position = s.position;
                out.exact = static_cast<float>(s.position);
            }
            out.here = out.position >= 0;
            // The picture by the value as it came: its trembling is not
            // seen, a handle behind the hand is.
            if (out.here && b.follow_axis) out.drawn = layout_exact(s.layout, raw);
            continue;
        }
        if (!button || !button->down) continue;
        const auto presses = button->presses - s.presses;
        s.presses = button->presses;
        s.down = *button->down;
        switch (b.does) {
        case DeskBinding::Does::at:
            if (s.at == -2) break;
            if (presses > 0 && !s.down) {
                s.pulse = clock_ + shortest_press;
                // A push button that sends a control somewhere: it goes on
                // there after the press.
                if (control.rest < 0 && !track.lever) {
                    track.goal = s.at;
                    track.goal_until = clock_ + push_time;
                }
            }
            if (s.down && control.rest < 0 && !track.lever) {
                track.goal = s.at;
                track.goal_until = clock_ + push_time;
            }
            if (s.down || clock_ < s.pulse) down.push_back(s.at);
            break;
        case DeskBinding::Does::on_off:
            out.here = true;
            out.position = s.down ? last : 0;
            out.exact = static_cast<float>(out.position);
            out.drawn.reset();
            break;
        case DeskBinding::Does::flip: change.turned = change.turned != ((presses & 1u) != 0); break;
        case DeskBinding::Does::up: change.steps += static_cast<int>(presses); break;
        case DeskBinding::Does::down: change.steps -= static_cast<int>(presses); break;
        }
    }
    if (!out.here && !down.empty()) {
        // Two at once, one letting go as the next is pressed: the old one
        // till it is up.
        const bool still = track.last.here && std::find(down.begin(), down.end(), track.last.position) != down.end();
        out.here = true;
        out.position = still ? track.last.position : down.back();
        out.exact = static_cast<float>(out.position);
    }
    return out;
}

namespace {

// Where the control is, as a wish has it.
[[nodiscard]] float place(const CabControl& control, const CabControlState& now, const bool smooth) {
    if (smooth) return now.exact;
    return static_cast<float>(now.asked == key_out ? control.neutral : now.asked);
}

} // namespace

void DeskControls::work(Track& track, CabHands& hands, const Moment& moment) {
    const auto& c = hands.controls()[track.control];
    const auto now = hands.state(track.control);
    track.drawn.reset();
    CabWay way = std::exchange(track.way, {}); // gone on with below, else forgotten
    Change change;
    Wish w = wish(track, c, change);
    if (std::none_of(track.sources.begin(), track.sources.end(), [](const Source& s) { return s.here; })) {
        let_go(track, hands);
        track.status = {.state = State::away};
        return;
    }
    if (!now.known || c.positions.empty()) {
        track.status = {};
        return;
    }
    const int last = static_cast<int>(c.positions.size()) - 1;
    if (!w.here && (change.steps != 0 || change.turned)) {
        // Steps and turns count from where the control goes.
        int from = track.goal ? *track.goal : now.asked;
        if (from == key_out) from = c.neutral;
        if (change.turned) from = from == last ? 0 : last;
        track.goal = std::clamp(from + change.steps, 0, last);
        track.goal_until = clock_ + push_time;
        track.anew = false;
    }
    if (!w.here && track.goal) {
        const bool there = *track.goal == now.asked || (now.asked == key_out && *track.goal == c.neutral);
        if (there || clock_ > track.goal_until) {
            track.goal.reset();
        } else {
            w = {.here = true, .position = *track.goal, .exact = static_cast<float>(*track.goal)};
            go(track, hands, w, now, moment.helping);
            track.last = w;
            return;
        }
    }
    if (!w.here) {
        if (track.pressing || track.held) let_go(track, hands);
        if (!track.lever) track.anew = false;
        track.arrived = false;
        track.status = {.state = track.waiting ? State::waits : State::between, .text = track.waiting ? track.status.text : std::string{}};
        return;
    }
    if (track.lever) {
        track.goal.reset();
        const bool smooth = std::any_of(track.sources.begin(), track.sources.end(), [](const Source& s) { return s.smooth; });
        const float real = smooth ? w.exact : static_cast<float>(w.position == key_out ? c.neutral : w.position);
        const float cab = place(c, now, smooth);
        const float near = smooth ? 0.15f : 0.01f;
        const bool stands = std::abs(moment.speed) <= standing;
        const bool same = std::abs(real - cab) <= near;
        if (track.anew) {
            track.anew = false;
            track.found = w;
            track.quiet = moment.helping && !same;
            track.waiting = !moment.helping && !same && !stands;
            track.last = w;
            if (track.waiting) {
                const auto name = [&](const float at) { return c.positions[static_cast<std::size_t>(std::clamp(static_cast<int>(std::lround(at)), 0, last))].label; };
                track.status.text = trf("the desk's handle is at \"%s\", the cab's at \"%s\": move it through \"%s\"", name(real).c_str(), name(cab).c_str(), name(cab).c_str());
                notes_.push_back(trf("Control desk, %s: %s", c.label.c_str(), track.status.text.c_str()));
            }
        }
        const float found = smooth ? track.found.exact : static_cast<float>(track.found.position == key_out ? c.neutral : track.found.position);
        if (track.quiet) {
            if (std::abs(real - found) > (smooth ? 0.15f : 0.5f)) track.quiet = false;
            else {
                track.status = {.state = State::waits};
                return;
            }
        }
        if (track.waiting) {
            const float before = smooth ? track.last.exact : static_cast<float>(track.last.position == key_out ? c.neutral : track.last.position);
            const bool passed = same || (before - cab) * (real - cab) < 0.0f;
            const bool brake = c.role == CabRole::train_brake || c.role == CabRole::independent_brake;
            const float moved = real - found;
            const bool safer = (brake && moved > 0.4f && real > cab) || (c.role == CabRole::throttle && moved < -0.4f && real < cab);
            if (stands || passed || safer) track.waiting = false;
            else {
                track.last = w;
                track.status.state = State::waits;
                return;
            }
        }
    } else {
        track.anew = false;
    }
    go(track, hands, w, now, moment.helping);
    track.last = w;
    // The picture (drawn()): by the axis while the cab is where the axis has
    // it, or on its way there and not held up; `arrived` and still off: the
    // mouse moved it, and it goes back in a moment.
    if (now.in_hand) return;
    bool along = track.status.state == State::follows;
    if (track.status.state == State::moving && !track.arrived && track.refused_since < 0.0) {
        along = way.goes(now, clock_);
        track.way = way;
    }
    if (along) track.drawn = w.drawn;
}

void DeskControls::go(Track& track, CabHands& hands, const Wish& w, const CabControlState& now, const bool helping) {
    const auto& c = hands.controls()[track.control];
    const bool smooth = !track.goal && std::any_of(track.sources.begin(), track.sources.end(), [](const Source& s) { return s.smooth; });
    if (now.disabled) {
        track.status = {.state = State::refused, .text = tr("the cab has it switched off")};
        return;
    }
    // Against the wish it was last sent by, not the last frame's: an axis turned slowly moves less than
    // that a frame, and the cab, left behind, was taken to have moved the handle itself.
    const bool wish_same = track.last.here && track.last.position == w.position && (!smooth || std::abs(track.wished - w.exact) < 0.001f);
    if (!wish_same) {
        track.wished = w.exact;
        track.arrived = false;
        track.refused_since = -1.0;
        track.refused_said = false;
        track.next_at = 0.0;
        track.off_since = -1.0;
        track.turned_away = 0;
        track.sent = -2;
    }
    if (c.rest >= 0) track.pressing = w.position != c.rest;
    const float off = smooth ? std::abs(w.exact - now.exact)
                             : (now.asked == w.position || (now.asked == key_out && w.position == c.neutral)) ? 0.0f : 1.0f;
    // Its ends exactly: a valve almost shut leaks.
    const bool at_end = smooth && (w.exact <= 0.0f || w.exact >= static_cast<float>(c.positions.size() - 1));
    if (off <= (smooth ? (at_end ? 0.0005f : 0.01f) : 0.0f)) {
        track.arrived = true;
        track.touched = now.touched;
        track.refused_since = -1.0;
        track.off_since = -1.0;
        if (!std::exchange(track.held, true)) hands.hold(track.control, true);
        track.status = {.state = State::follows};
        return;
    }
    if (now.in_hand) { // the mouse has it: taken back after
        track.status = {.state = State::moving};
        return;
    }
    if (track.arrived) {
        // It was there and is off it. The mouse or a key moved it: back
        // where the real handle stands; the cab itself: it knows better.
        if (helping || now.touched == track.touched) {
            track.status = {.state = State::taken, .text = tr("the cab moved it back")};
            return;
        }
        if (track.off_since < 0.0) track.off_since = clock_;
        track.status = {.state = State::moving};
        if (clock_ - track.off_since < 0.5) return;
        track.arrived = false;
        track.turned_away = 0;
        track.sent = -2;
    }
    if (clock_ < track.next_at) return;
    if (!std::exchange(track.held, true)) hands.hold(track.control, true);
    bool done = false;
    if (smooth) {
        done = hands.slide(track.control, w.exact);
        track.next_at = clock_ + 1.0 / 40.0;
    } else {
        track.status = {.state = State::moving};
        if (track.sent != -2 && track.sent != now.asked) {
            if (now.asked == track.sent_from && clock_ - track.sent_at < answer_wait) return;
            // Some cabs send a handle on by themselves (a controller of "+"
            // and "-", from 0 straight to "+1"): once is its way there;
            // again and again it is a position it does not stand in.
            if (now.asked != track.sent_from && ++track.turned_away > 1) {
                track.arrived = true;
                track.touched = now.touched;
                track.status = {.state = State::taken, .text = tr("the cab moved it back")};
                return;
            }
        }
        int next = w.position;
        if (now.asked == key_out) next = c.neutral;
        else if (w.position == key_out) next = now.asked == c.neutral ? key_out : now.asked + (c.neutral > now.asked ? 1 : -1);
        else next = now.asked + (w.position > now.asked ? 1 : -1);
        done = hands.step(track.control, next);
        if (done) {
            track.sent = next;
            track.sent_from = now.asked;
            track.sent_at = clock_;
        }
    }
    if (done) {
        track.refused_since = -1.0;
        track.status = {.state = State::moving};
        return;
    }
    if (track.refused_since < 0.0) track.refused_since = clock_;
    const double refused = clock_ - track.refused_since;
    track.next_at = clock_ + (refused > 3.0 ? 1.0 : 0.3);
    track.status = {.state = State::refused, .text = cab_obstacle(hands, c)};
    if (!track.refused_said && refused > 0.5) {
        track.refused_said = true;
        notes_.push_back(trf("Control desk, %s: %s", c.label.c_str(), track.status.text.c_str()));
    }
}

DeskControls::Status DeskControls::status(const std::size_t control) const {
    for (const auto& t : tracks_)
        if (t.control == control) return t.status;
    return {};
}

std::optional<float> DeskControls::drawn(const CabHands& hands, const std::size_t control) const {
    if (cab_ != hands.serial()) return {};
    for (const auto& t : tracks_)
        if (t.control == control) return t.drawn;
    return {};
}

} // namespace openrts::viewer
