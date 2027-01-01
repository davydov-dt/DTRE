// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "cab_api.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>

#include <openrts/core/core.hpp>
#include <openrts/formats/cab_description.hpp>

#include "ui_text.hpp"

namespace openrts::viewer {

namespace json5 = core::json5;

namespace {

constexpr double refused_after = 0.6;   // s the cab is asked again before it is "refused"
constexpr double given_up_after = 15.0; // s on the way (a controller of 48 positions takes some 5)
constexpr double answer_wait = 0.6;     // s for the DLL to have taken a step
constexpr std::size_t asked_most = 256; // lines of one client waiting

// The values the same in every locomotive, in CabApi::Listener::train's order.
constexpr std::array train_names{"speed", "brake_pipe", "equalising_reservoir", "main_reservoir", "brake_cylinder", "line_voltage", "line_current"};
[[nodiscard]] std::array<float, train_names.size()> train_values(const CabReadout& r) {
    return {r.speed, r.brake_pipe, r.equalising, r.main_reservoir, r.brake_cylinder, r.line_voltage, r.line_current};
}

// As told: finer than a needle shows it, without the last digits' trembling.
[[nodiscard]] float rounded(const float value, const float full) {
    const double steps = full < 25.0f ? 1000.0 : full < 250.0f ? 100.0 : 10.0;
    return std::isfinite(value) ? static_cast<float>(std::round(static_cast<double>(value) * steps) / steps) : not_known;
}
[[nodiscard]] float full_of(const CabInstruments::One& g) { return (std::max)(std::abs(g.low), std::abs(g.high)); }
constexpr std::array train_full{100.0f, 10.0f, 10.0f, 10.0f, 10.0f, 1000.0f, 1000.0f};

[[nodiscard]] bool same(const float a, const float b) { return a == b || (std::isnan(a) && std::isnan(b)); }

[[nodiscard]] std::string text(const std::string_view s) { return json5::quote(s); }
[[nodiscard]] std::string number(const float value) { return std::isfinite(value) ? json5::number(static_cast<double>(value), true) : "null"; }

// "a": 1, "b": 2 ...
void member(std::string& out, const std::string_view name, const std::string& value) {
    if (!out.empty()) out += ",";
    out += text(name) + ":" + value;
}

// Without the spaces the files leave at the ends of names.
[[nodiscard]] std::string trimmed(std::string s) {
    s.erase(0, (std::min)(s.find_first_not_of(' '), s.size()));
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

// The control is where it was sent: `exact` of a smooth one.
[[nodiscard]] bool is_there(const CabControl& c, const CabControlState& now, const int position, const std::optional<float>& exact) {
    if (exact) return std::abs(now.exact - *exact) < 0.005f;
    return now.asked == position || (now.asked == key_out && position == c.neutral && !c.key);
}

[[nodiscard]] CabInstruments::One instrument(const formats::CabDisplay& d, std::map<std::string, int>& names) {
    CabInstruments::One one{.id = d.id, .name = trimmed(d.name), .label = trimmed(d.hint), .low = d.range[0], .high = d.range[1]};
    if (one.name.empty()) one.name = "#" + std::to_string(d.id);
    if (const int n = ++names[one.name]; n > 1) one.name += "#" + std::to_string(n);
    return one;
}

} // namespace

CabInstruments cab_instruments(const formats::CabDescription* cab, std::string locomotive) {
    CabInstruments out{.locomotive = trimmed(std::move(locomotive))};
    if (!cab) return out;
    std::map<std::string, int> names;
    for (const auto& d : cab->displays) {
        if (d.type == formats::CabDisplayType::arrow) out.gauges.push_back(instrument(d, names));
        else if (d.type == formats::CabDisplayType::lamp) out.lamps.push_back(instrument(d, names));
    }
    return out;
}

void CabApi::joined(const Client client) {
    clients_.push_back({.client = client, .next_at = clock_});
    std::string line = "{\"type\":\"hello\",\"api\":" + std::to_string(cab_api_version) + ",\"game\":" + text("openRTS " + std::string(core::version())) + "}\n";
    lines_.emplace_back(client, std::move(line));
}

void CabApi::left(const Client client, CabHands* hands) {
    std::erase_if(clients_, [&](const Listener& l) { return l.client == client; });
    std::erase_if(asked_, [&](const Asked& a) { return a.client == client; });
    std::erase_if(orders_, [&](const Order& o) { return o.client == client; });
    std::erase_if(pictures_, [&](const Picture& p) { return p.client == client; });
    std::erase_if(held_, [&](const Held& h) {
        if (h.client != client) return false;
        if (hands && hands->serial() == cab_) let_go(h, *hands);
        return true;
    });
}

void CabApi::left_all(CabHands* hands) {
    while (!clients_.empty()) left(clients_.back().client, hands);
    lines_.clear();
}

void CabApi::said(const Client client, const std::string_view line) {
    const auto waiting = std::count_if(asked_.begin(), asked_.end(), [&](const Asked& a) { return a.client == client; });
    if (static_cast<std::size_t>(waiting) >= asked_most) return failed(client, {}, "too_many", tr("too many commands at once"));
    asked_.push_back({.client = client, .line = std::string(line)});
}

void CabApi::done(const Client client, const std::string& id) {
    lines_.emplace_back(client, "{\"type\":\"done\"" + (id.empty() ? std::string{} : ",\"id\":" + id) + "}\n");
}

void CabApi::failed(const Client client, const std::string& id, const std::string_view error, const std::string& why) {
    lines_.emplace_back(client, "{\"type\":\"error\"" + (id.empty() ? std::string{} : ",\"id\":" + id) + ",\"error\":" + text(error) + ",\"text\":" + text(why) + "}\n");
}

void CabApi::let_go(const Held& held, CabHands& hands) {
    if (held.control >= hands.controls().size()) return;
    if (held.button) hands.let_go(held.control);
    hands.hold(held.control, false);
}

void CabApi::hold(const Client client, const std::size_t control, const bool button, CabHands& hands) {
    std::erase_if(held_, [&](const Held& h) { return h.control == control; });
    held_.push_back({.client = client, .control = control, .button = button});
    hands.hold(control, true);
}

void CabApi::leave(CabHands& hands) {
    if (hands.serial() != cab_) return;
    for (const auto& h : held_) let_go(h, hands);
    held_.clear();
    pictures_.clear();
    cab_ = cab_left;
}

void CabApi::set(const Client client, const std::string& id, CabHands& hands, const std::size_t control, const json5::Value& message) {
    const auto& c = hands.controls()[control];
    const int last = static_cast<int>(c.positions.size()) - 1;
    Order order{.client = client, .id = id, .control = control, .since = clock_};
    if (const auto* at = message.find("at"); at && at->is_number() && std::isfinite(at->number)) {
        const auto wanted = static_cast<float>(std::clamp(at->number, 0.0, static_cast<double>(last)));
        order.position = static_cast<int>(std::lround(wanted));
        if (c.smooth) order.exact = wanted;
        else if (std::abs(wanted - static_cast<float>(order.position)) > 0.001f) return failed(client, id, "no_position", tr("it stands only at its positions"));
    } else if (const auto* key = message.find("position"); key && key->is_string()) {
        order.position = c.position_of(key->string);
        if (order.position == -2) {
            // By the cab's own word for it.
            const auto same_label = std::find_if(c.positions.begin(), c.positions.end(), [&](const CabPosition& p) { return p.label == key->string; });
            if (same_label == c.positions.end()) return failed(client, id, "no_position", trf("%s has no position \"%s\"", c.label.c_str(), key->string.c_str()));
            order.position = static_cast<int>(same_label - c.positions.begin());
        }
        if (c.smooth && order.position >= 0) order.exact = static_cast<float>(order.position);
    } else {
        return failed(client, id, "bad_message", "\"position\" or \"at\" is not given");
    }
    if (c.rest >= 0) return failed(client, id, "a_button", tr("it is a button: press it and release it"));
    // The last word counts.
    std::erase_if(orders_, [&](const Order& o) {
        if (o.control != control) return false;
        failed(o.client, o.id, "replaced", tr("another command came for it"));
        return true;
    });
    auto& p = picture(client, control);
    p.position = order.position;
    p.exact = order.exact;
    orders_.push_back(std::move(order));
}

void CabApi::press(const Client client, const std::string& id, CabHands& hands, const std::size_t control, const json5::Value& message) {
    const auto& c = hands.controls()[control];
    if (c.rest < 0) return failed(client, id, "not_a_button", tr("it stays where it is put: set its position"));
    int to = -2;
    if (const auto* key = message.find("position"); key && key->is_string()) to = c.position_of(key->string);
    else if (c.positions.size() > 1) to = c.rest == 0 ? 1 : 0;
    if (to < 0 || to == c.rest) return failed(client, id, "no_position", tr("it has no such position"));
    const auto now = hands.state(control);
    if (now.disabled) return failed(client, id, "refused", tr("the cab has it switched off"));
    if (!hands.step(control, to)) return failed(client, id, "refused", cab_obstacle(hands, c));
    hold(client, control, true, hands);
    done(client, id);
}

void CabApi::draw(const Client client, const std::string& id, const CabHands& hands, const std::size_t control, const json5::Value& message) {
    const auto* at = message.find("at");
    if (!at || !(at->is_null() || (at->is_number() && std::isfinite(at->number)))) return failed(client, id, "bad_message", "\"at\" is not given");
    auto& p = picture(client, control);
    const auto last = static_cast<double>((std::max)(hands.controls()[control].positions.size(), std::size_t{1}) - 1);
    if (at->is_null()) p.at.reset();
    else p.at = static_cast<float>(std::clamp(at->number, 0.0, last));
    // It comes each time the real handle moves: answered only to an `id`.
    if (!id.empty()) done(client, id);
}

CabApi::Picture& CabApi::picture(const Client client, const std::size_t control) {
    const auto mine = std::find_if(pictures_.begin(), pictures_.end(), [&](const Picture& p) { return p.client == client && p.control == control; });
    if (mine != pictures_.end()) std::rotate(mine, mine + 1, pictures_.end());
    else pictures_.push_back({.client = client, .control = control});
    return pictures_.back();
}

bool CabApi::goes_along(Picture& p, const CabHands& hands) const {
    CabWay way = std::exchange(p.way, {}); // gone on with below, else forgotten
    if (!p.at) return false;
    const auto& c = hands.controls()[p.control];
    const auto now = hands.state(p.control);
    if (!now.known || now.disabled || now.in_hand) return false;
    if (p.position == -2) return std::abs((c.smooth ? now.exact : static_cast<float>(now.asked == key_out ? c.neutral : now.asked)) - *p.at) < 1.0f;
    const float sent = p.exact ? *p.exact : static_cast<float>(p.position == key_out ? c.neutral : p.position);
    if (std::abs(sent - *p.at) >= 1.0f) return false;
    const auto order = std::find_if(orders_.begin(), orders_.end(), [&](const Order& o) { return o.client == p.client && o.control == p.control; });
    // Over, done or refused: there, or it is the cab's to show.
    if (order == orders_.end()) return is_there(c, now, p.position, p.exact);
    if (order->refused_since >= 0.0) return false;
    p.way = way;
    return p.way.goes(now, clock_);
}

std::optional<float> CabApi::drawn(const CabHands& hands, const std::size_t control) const {
    if (hands.serial() != cab_) return {};
    for (auto p = pictures_.rbegin(); p != pictures_.rend(); ++p)
        if (p->control == control && p->along) return p->at;
    return {};
}

void CabApi::answer(const Asked& asked, CabHands* hands) {
    const auto parsed = json5::parse(asked.line);
    if (!parsed.ok() || !parsed.value->is_object()) return failed(asked.client, {}, "bad_message", parsed.ok() ? "not an object" : parsed.error);
    const auto& m = *parsed.value;
    std::string id;
    if (const auto* given = m.find("id"); given && (given->is_number() || given->is_string())) id = json5::write(*given, {.strict = true});
    const auto* type = m.find("type");
    if (!type || !type->is_string()) return failed(asked.client, id, "bad_message", "\"type\" is not given");
    const auto listener = std::find_if(clients_.begin(), clients_.end(), [&](const Listener& l) { return l.client == asked.client; });
    if (listener == clients_.end()) return;
    if (type->string == "hello") return;
    if (type->string == "rate") {
        const auto* hz = m.find("hz");
        if (!hz || !hz->is_number() || !(hz->number > 0.0)) return failed(asked.client, id, "bad_message", "\"hz\" is not given");
        listener->period = 1.0 / std::clamp(hz->number, 1.0, 100.0);
        listener->next_at = clock_;
        return done(asked.client, id);
    }
    if (type->string == "state") {
        listener->everything = true;
        listener->next_at = clock_;
        return done(asked.client, id);
    }
    const bool to_set = type->string == "set", to_press = type->string == "press", to_release = type->string == "release", to_draw = type->string == "draw";
    if (!to_set && !to_press && !to_release && !to_draw) return failed(asked.client, id, "unknown_type", type->string);
    if (!hands) return failed(asked.client, id, "no_cab", tr("the player has no cab to work now"));
    const auto* name = m.find("control");
    if (!name || !name->is_string()) return failed(asked.client, id, "bad_message", "\"control\" is not given");
    int control = hands->named(name->string);
    if (const auto role = cab_role(name->string); control < 0 && role != CabRole::none) control = hands->with_role(role);
    if (control < 0) return failed(asked.client, id, "no_control", trf("this cab has no control \"%s\"", name->string.c_str()));
    const auto at = static_cast<std::size_t>(control);
    if (to_set) return set(asked.client, id, *hands, at, m);
    if (to_press) return press(asked.client, id, *hands, at, m);
    if (to_draw) return draw(asked.client, id, *hands, at, m);
    const auto held = std::find_if(held_.begin(), held_.end(), [&](const Held& h) { return h.client == asked.client && h.control == at && h.button; });
    if (held != held_.end()) {
        let_go(*held, *hands);
        held_.erase(held);
    }
    done(asked.client, id);
}

bool CabApi::step(Order& o, CabHands& hands) {
    const auto& c = hands.controls()[o.control];
    const auto now = hands.state(o.control);
    const auto over = [&](const std::string_view error, const std::string& why) {
        failed(o.client, o.id, error, why);
        return true;
    };
    if (now.disabled) return over("refused", tr("the cab has it switched off"));
    if (is_there(c, now, o.position, o.exact)) {
        done(o.client, o.id);
        return true;
    }
    if (clock_ - o.since > given_up_after) return over("refused", cab_obstacle(hands, c));
    if (now.in_hand || clock_ < o.next_at) return false; // the player has it in his hand
    bool moved = false;
    if (o.exact) {
        hold(o.client, o.control, false, hands); // it stays between two while the client is here
        moved = hands.slide(o.control, *o.exact);
        o.next_at = clock_ + 1.0 / 40.0;
    } else {
        // As a desk's handle goes (DeskControls::go): one position after
        // another, each when the cab has taken the last.
        if (o.sent != -2 && o.sent != now.asked) {
            if (now.asked == o.sent_from && clock_ - o.sent_at < answer_wait) return false;
            if (now.asked != o.sent_from && ++o.turned_away > 1) return over("refused", tr("the cab moved it back"));
        }
        int next = 0;
        if (now.asked == key_out) next = c.neutral;
        else if (o.position == key_out) next = now.asked == c.neutral ? key_out : now.asked + (c.neutral > now.asked ? 1 : -1);
        else next = now.asked + (o.position > now.asked ? 1 : -1);
        moved = hands.step(o.control, next);
        if (moved) {
            o.sent = next;
            o.sent_from = now.asked;
            o.sent_at = clock_;
        }
    }
    if (moved) {
        o.refused_since = -1.0;
        return false;
    }
    if (o.refused_since < 0.0) o.refused_since = clock_;
    if (clock_ - o.refused_since > refused_after) return over("refused", cab_obstacle(hands, c));
    o.next_at = clock_ + 0.2;
    return false;
}

std::string CabApi::cab_line(const CabHands* hands) const {
    if (!hands) return "{\"type\":\"cab\",\"locomotive\":null}\n";
    std::string out = "{\"type\":\"cab\",\"locomotive\":" + text(instruments_.locomotive) + ",\"controls\":[";
    bool first = true;
    for (const auto& c : hands->controls()) {
        out += std::exchange(first, false) ? "{\"name\":" : ",{\"name\":";
        out += text(c.name) + ",\"label\":" + text(c.label);
        if (c.role != CabRole::none && hands->with_role(c.role) == hands->named(c.name)) out += ",\"role\":" + text(cab_role_key(c.role));
        if (c.rest >= 0) out += ",\"button\":true";
        if (c.smooth) out += ",\"smooth\":true";
        if (c.key) out += ",\"key\":true";
        // A hundred positions of a blind have no names: how many is enough.
        if (c.positions.size() > 60) {
            out += ",\"count\":" + std::to_string(c.positions.size()) + "}";
            continue;
        }
        out += ",\"positions\":[";
        for (std::size_t p = 0; p < c.positions.size(); ++p)
            out += (p ? ",{\"position\":" : "{\"position\":") + text(c.positions[p].key) + ",\"label\":" + text(c.positions[p].label) + "}";
        out += "]}";
    }
    out += "],\"gauges\":[";
    first = true;
    for (const auto& g : instruments_.gauges) {
        out += std::exchange(first, false) ? "{\"name\":" : ",{\"name\":";
        out += text(g.name) + ",\"label\":" + text(g.label) + ",\"low\":" + number(g.low) + ",\"high\":" + number(g.high) + "}";
    }
    out += "],\"lamps\":[";
    first = true;
    for (const auto& l : instruments_.lamps) out += (std::exchange(first, false) ? "{\"name\":" : ",{\"name\":") + text(l.name) + ",\"label\":" + text(l.label) + "}";
    return out + "]}\n";
}

void CabApi::tell(Listener& to, const CabHands* hands) {
    if (!to.told_cab) {
        to.told_cab = true;
        to.everything = true;
        lines_.emplace_back(to.client, cab_line(hands));
    }
    if (!hands) return;
    const bool all = std::exchange(to.everything, false);
    std::string controls, gauges, lamps, train;
    to.controls.resize(controls_.size());
    for (std::size_t i = 0; i < controls_.size(); ++i) {
        const auto& now = controls_[i];
        if (!all && now == to.controls[i]) continue;
        to.controls[i] = now;
        const auto& c = hands->controls()[i];
        std::string one = "{\"position\":";
        one += now.asked == key_out ? text(key_out_name)
                                    : text(now.asked >= 0 && static_cast<std::size_t>(now.asked) < c.positions.size() ? c.positions[static_cast<std::size_t>(now.asked)].key : std::string{});
        one += ",\"at\":" + number(now.exact);
        if (now.disabled) one += ",\"off\":true";
        member(controls, c.name, one + "}");
    }
    to.gauges.resize(instruments_.gauges.size(), not_known);
    for (std::size_t i = 0; i < to.gauges.size() && i < now_.gauges.size(); ++i) {
        const float value = rounded(now_.gauges[i], full_of(instruments_.gauges[i]));
        if (!all && same(value, to.gauges[i])) continue;
        to.gauges[i] = value;
        member(gauges, instruments_.gauges[i].name, number(value));
    }
    to.lamps.resize(instruments_.lamps.size());
    for (std::size_t i = 0; i < to.lamps.size() && i < now_.lamps.size(); ++i) {
        if (!all && now_.lamps[i] == to.lamps[i]) continue;
        to.lamps[i] = now_.lamps[i];
        member(lamps, instruments_.lamps[i].name, now_.lamps[i] ? "true" : "false");
    }
    const auto values = train_values(now_);
    to.train.resize(values.size(), not_known);
    for (std::size_t i = 0; i < values.size(); ++i) {
        const float value = rounded(values[i], train_full[i]);
        if (!all && same(value, to.train[i])) continue;
        to.train[i] = value;
        member(train, train_names[i], number(value));
    }
    if (all || to.signal != now_.signal) {
        to.signal = now_.signal;
        member(train, "signal", to.signal.empty() ? "null" : text(to.signal));
    }
    std::string out;
    for (const auto& [name, part] : {std::pair{"controls", &controls}, std::pair{"gauges", &gauges}, std::pair{"lamps", &lamps}, std::pair{"train", &train}})
        if (!part->empty()) out += "," + text(name) + ":{" + *part + "}";
    if (!out.empty()) lines_.emplace_back(to.client, "{\"type\":\"state\"" + out + "}\n");
}

void CabApi::update(CabHands* hands, const CabPanel& panel, const double dt) {
    clock_ += dt;
    if (clients_.empty()) return;
    const auto serial = hands ? hands->serial() : 0u;
    if (serial != cab_) {
        // Another cab (or none): what was on its way there is over.
        cab_ = serial;
        held_.clear();
        pictures_.clear();
        for (const auto& o : orders_) failed(o.client, o.id, "no_cab", tr("the player went to another cab"));
        orders_.clear();
        instruments_ = hands && panel.list ? panel.list() : CabInstruments{};
        for (auto& c : clients_) c.told_cab = false;
    }
    for (const auto& a : std::exchange(asked_, {})) answer(a, hands);
    if (hands) std::erase_if(orders_, [&](Order& o) { return step(o, *hands); });
    if (hands)
        for (auto& p : pictures_) p.along = goes_along(p, *hands);
    for (auto& c : clients_) c.frames = (std::min)(c.frames + 1, 5);
    if (std::none_of(clients_.begin(), clients_.end(), [&](const Listener& l) { return clock_ >= l.next_at; })) return;
    now_ = {};
    controls_.clear();
    if (hands) {
        if (panel.read) panel.read(now_);
        for (std::size_t i = 0; i < hands->controls().size(); ++i) {
            const auto s = hands->state(i);
            controls_.push_back({.asked = s.asked, .exact = std::round(s.exact * 100.0f) / 100.0f, .disabled = s.disabled});
        }
    }
    for (auto& c : clients_) {
        // "No cab" only once it is sure (Listener::frames).
        if (clock_ < c.next_at || (!c.told_cab && !hands && c.frames < 5)) continue;
        c.next_at = (std::max)(c.next_at + c.period, clock_ - c.period);
        tell(c, hands);
    }
}

} // namespace openrts::viewer
