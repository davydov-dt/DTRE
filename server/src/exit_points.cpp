// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/server/exit_points.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>

#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/track_database.hpp>
#include <openrts/simulation/track_traveller.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::server {

using ui::tr;
using ui::trf;

namespace {

constexpr double end_near = 50000.0; // m: an end of the track so far is looked for
constexpr double same_place = 1.0;   // m: a label's place as the file has it

std::optional<std::uint32_t> number_of(const std::string_view text) {
    std::uint32_t value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || end != text.data() + text.size()) return std::nullopt;
    return value;
}

std::string error_line(const std::string& why) { return std::string(tr("error: ")) + why; }

// Metres from a place to the track's end that way; infinite: none near.
double to_the_end(const simulation::TrackNetwork& network, std::uint32_t node, const double offset, bool forward) {
    const auto* info = network.node(node);
    if (!info) return std::numeric_limits<double>::infinity();
    double far_off = forward ? info->length - offset : offset;
    for (int nodes = 0; nodes < 2000 && far_off < end_near; ++nodes) {
        const auto next = simulation::node_ahead(network, node, forward);
        if (!next) return far_off;
        node = next->node;
        forward = next->forward;
        info = network.node(node);
        if (!info) return far_off;
        far_off += info->length;
    }
    return std::numeric_limits<double>::infinity();
}

} // namespace

std::optional<std::string> exit_marker(const std::string_view label) {
    const auto space = [](const char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    auto text = label;
    while (!text.empty() && space(text.front())) text.remove_prefix(1);
    while (!text.empty() && space(text.back())) text.remove_suffix(1);
    std::size_t at = 0;
    for (const std::string_view letter : {"%E", "%e", "%\xD0\x95", "%\xD0\xB5"}) // the last two Cyrillic
        if (text.substr(0, letter.size()) == letter) at = letter.size();
    if (at == 0 || (text.size() > at && !space(text[at]) && text[at] != ':' && text[at] != '-')) return std::nullopt;
    const auto from = text.find_first_not_of(" \t:-", at);
    return from == text.npos ? std::string() : std::string(text.substr(from));
}

std::optional<bool> way_out(const simulation::TrackNetwork& network, const std::uint32_t node, const double offset) {
    const double along = to_the_end(network, node, offset, true), against = to_the_end(network, node, offset, false);
    if (std::isinf(along) && std::isinf(against)) return std::nullopt;
    return along <= against;
}

std::vector<ExitPoints::Mark> ExitPoints::Route::marks_of(const simulation::TrackNetwork& network) {
    struct Found {
        Mark mark;
        std::uint32_t item{}, linked{};
        double end{};
    };
    std::vector<Found> found;
    const auto& items = network.database().items;
    for (const auto& listed : network.database().nodes) {
        const auto* its = network.node(listed.index);
        if (!its) continue;
        const auto& node = *its;
        for (const auto& entry : node.items) {
            if (entry.item >= items.size() || items[entry.item].kind != formats::TrackItemKind::siding) continue;
            const auto name = exit_marker(items[entry.item].name);
            if (!name) continue;
            const bool forward = way_out(network, node.index, entry.offset).value_or(true);
            found.push_back({.mark = {.label = items[entry.item].name, .name = *name, .node = node.index, .offset = entry.offset, .forward = forward},
                             .item = entry.item,
                             .linked = items[entry.item].linked,
                             .end = to_the_end(network, node.index, entry.offset, forward)});
        }
    }
    // A label has two ends: the one nearer the track's end.
    std::vector<Mark> out;
    for (const auto& f : found) {
        const auto other = std::find_if(found.begin(), found.end(), [&](const Found& o) { return o.item == f.linked && o.item != f.item; });
        if (other != found.end() && (other->end < f.end || (other->end == f.end && other->item < f.item))) continue;
        out.push_back(f.mark);
    }
    return out;
}

ExitPoints::Route ExitPoints::Route::of(ServerRoute& route) {
    return {.network = &route.network(), .marks = marks_of(route.network()), .file = route.placements_folder().parent_path() / "exits.json5"};
}

ExitPoints::ExitPoints(GameServer& game, Route route) : game_(game), route_(std::move(route)) {}

ExitPoints::Point* ExitPoints::find(const std::uint32_t id) {
    const auto it = std::find_if(points_.begin(), points_.end(), [&](const Point& p) { return p.it.id == id; });
    return it == points_.end() ? nullptr : &*it;
}

std::string ExitPoints::title(const ExitPoint& point) const {
    return point.name.empty() ? trf("Exit %u", static_cast<unsigned>(point.id)) : point.name;
}

std::string ExitPoints::key(const ExitPoint& point) const {
    return "exit:" + (point.name.empty() ? "#" + std::to_string(point.id) : core::fold_case(point.name));
}

void ExitPoints::apply(const std::optional<std::pair<std::string, std::string>>& renamed) {
    std::vector<industry::Exit> exits;
    std::vector<simulation::TrafficExit> ways;
    ways_.clear();
    for (const auto& p : points_) {
        if (!p.it.on) continue;
        ways.push_back({.node = p.it.node, .offset = p.it.offset, .forward = p.it.forward});
        ways_.push_back(p.it.id);
        const auto its = key(p.it);
        auto same = std::find_if(exits.begin(), exits.end(), [&](const industry::Exit& e) { return e.key == its; });
        if (same == exits.end()) same = exits.insert(exits.end(), {.key = its, .name = title(p.it)});
        same->spots.push_back({p.it.node, p.it.offset});
    }
    game_.set_exits(exits, std::move(ways), renamed);
}

// ---- the file ------------------------------------------------------------------------------

std::string ExitPoints::load() {
    std::string text, out;
    if (!route_.file.empty()) {
        std::ifstream in(route_.file, std::ios::binary);
        if (in) text.assign(std::istreambuf_iterator<char>(in), {});
    }
    namespace json = core::json5;
    std::size_t left_out = 0;
    std::vector<Point> of_the_route; // the kept ones the route's labels made
    if (!text.empty()) {
        const auto parsed = json::parse(text);
        std::string why = parsed.error;
        const json::Value* list = nullptr;
        if (parsed.ok()) {
            const auto* format = parsed.value->find("format");
            const auto* version = parsed.value->find("version");
            list = parsed.value->find("points");
            if (!format || format->string != "openrts-exits" || !list || !list->is_array()) why = tr("not a list of exits");
            else if (version && version->number > 1.0) why = tr("made by a newer openRTS");
        }
        if (!why.empty()) {
            // The host's points are not lost to the next save.
            auto aside = route_.file;
            aside += ".broken";
            std::error_code failed;
            std::filesystem::rename(route_.file, aside, failed);
            out = failed ? trf("the points where trains leave were not read (%s): %s", core::path_text(route_.file).c_str(), why.c_str())
                         : trf("the points where trains leave were not read (%s), the file is kept as %s", why.c_str(), core::path_text(aside).c_str());
        } else {
            const auto number = [](const json::Value& object, const std::string_view name, const double otherwise) {
                const auto* v = object.find(name);
                return v && v->is_number() && std::isfinite(v->number) ? v->number : otherwise;
            };
            const auto whole = [&](const json::Value& object, const std::string_view name, const double otherwise) {
                return static_cast<std::uint32_t>(std::clamp(number(object, name, otherwise), 0.0, 4294967295.0));
            };
            const auto flag = [](const json::Value& object, const std::string_view name, const bool otherwise) {
                const auto* v = object.find(name);
                return v && v->is_boolean() ? v->boolean : otherwise;
            };
            const auto words = [](const json::Value& object, const std::string_view name) {
                const auto* v = object.find(name);
                return v && v->is_string() ? v->string : std::string();
            };
            random_ = flag(*parsed.value, "random", false);
            next_id_ = (std::max)(1u, whole(*parsed.value, "next", 1.0));
            for (const auto& v : list->items) {
                Point p;
                p.it = {.id = whole(v, "id", 0.0),
                        .name = words(v, "name"),
                        .node = whole(v, "node", 0.0),
                        .offset = number(v, "offset", 0.0),
                        .forward = flag(v, "forward", true),
                        .on = flag(v, "on", false),
                        .label = words(v, "label")};
                std::string error;
                if (p.it.id == 0 || find(p.it.id) || !check(p.it, error)) {
                    ++left_out;
                    continue;
                }
                next_id_ = (std::max)(next_id_, p.it.id + 1);
                (p.it.label.empty() ? points_ : of_the_route).push_back(std::move(p));
            }
        }
    }
    // The route's own as its labels have them now, on or off and their way
    // as the host left them; one whose label is gone goes too.
    for (const auto& m : route_.marks) {
        const auto kept = std::find_if(of_the_route.begin(), of_the_route.end(), [&](const Point& p) {
            return p.it.label == m.label && p.it.node == m.node && std::abs(p.it.offset - m.offset) <= same_place;
        });
        ExitPoint point{.name = m.name, .node = m.node, .offset = m.offset, .forward = m.forward, .label = m.label};
        if (kept != of_the_route.end()) {
            point.id = kept->it.id;
            point.on = kept->it.on;
            point.forward = kept->it.forward;
            of_the_route.erase(kept);
        } else {
            point.id = next_id_++;
        }
        points_.push_back({.it = std::move(point)});
    }
    std::sort(points_.begin(), points_.end(), [](const Point& a, const Point& b) { return a.it.id < b.it.id; });
    game_.set_random_destinations(random_);
    if (!points_.empty()) apply();
    const auto say = [&](const std::string& line) { out += (out.empty() ? "" : "; ") + line; };
    if (!points_.empty()) say(trf("points where trains leave: %zu", points_.size()));
    if (random_) say(tr("the cars' destinations are chosen at random"));
    if (left_out != 0) say(trf("left out, not on this route's track: %zu", left_out));
    return out;
}

void ExitPoints::save() {
    if (route_.file.empty()) return;
    using core::json5::number;
    using core::json5::quote;
    std::string text = "// openRTS: the points where trains leave the map (docs/server.md)\n{\n  format: \"openrts-exits\",\n  version: 1,\n";
    text += std::string("  random: ") + (random_ ? "true" : "false") + ",\n  next: " + number(next_id_) + ",\n  points: [\n";
    for (const auto& p : points_) {
        text += "    { id: " + number(p.it.id) + ", name: " + quote(p.it.name) + ", node: " + number(p.it.node) + ", offset: " + number(p.it.offset) +
                ", forward: " + (p.it.forward ? "true" : "false") + ", on: " + (p.it.on ? "true" : "false") +
                (p.it.label.empty() ? std::string() : ", label: " + quote(p.it.label)) + " },\n";
    }
    text += "  ],\n}\n";
    std::error_code error;
    std::filesystem::create_directories(route_.file.parent_path(), error);
    auto temporary = route_.file;
    temporary += ".new";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out << text;
        out.close();
        if (!out) error = std::make_error_code(std::errc::io_error);
        else std::filesystem::rename(temporary, route_.file, error);
    }
    if (error && !save_failed_) game_.log_line(trf("could not write %s: %s", core::path_text(route_.file).c_str(), error.message().c_str()));
    save_failed_ = static_cast<bool>(error);
}

// ---- the trains ------------------------------------------------------------------------------

void ExitPoints::step() {
    const auto come = game_.trains_at_exits();
    if (come.empty()) return;
    const auto trains = game_.trains();
    for (const auto& [id, way] : come) {
        auto* p = way < ways_.size() ? find(ways_[way]) : nullptr;
        const auto its = std::find_if(trains.begin(), trains.end(), [&, id = id](const TrainSummary& t) { return t.id == id; });
        if (!p || its == trains.end()) continue;
        std::string error;
        if (!game_.remove_train(id, error)) continue;
        ++p->trains;
        p->cars += static_cast<std::uint32_t>(its->cars);
        game_.log_line(trf("train %u (No. %u) has left the map: %s, cars: %zu", static_cast<unsigned>(id), static_cast<unsigned>(its->number), title(p->it).c_str(), its->cars));
    }
}

// ---- the host --------------------------------------------------------------------------------

bool ExitPoints::check(ExitPoint& point, std::string& error) const {
    const auto* node = route_.network->node(point.node);
    if (!node || node->kind != formats::TrackNodeKind::vector || !(point.offset >= 0.0) || point.offset > node->length + 0.5) {
        error = trf("no track at node %u", static_cast<unsigned>(point.node));
        return false;
    }
    point.offset = (std::min)(point.offset, node->length);
    return true;
}

std::optional<std::uint32_t> ExitPoints::add(ExitPoint point, std::string& error) {
    if (!check(point, error)) return std::nullopt;
    point.id = next_id_++;
    point.label.clear();
    points_.push_back({.it = std::move(point)});
    apply();
    save();
    return points_.back().it.id;
}

bool ExitPoints::change(const ExitPoint& point, std::string& error) {
    auto* p = find(point.id);
    if (!p) {
        error = trf("no exit %u", static_cast<unsigned>(point.id));
        return false;
    }
    auto now = point;
    now.label = p->it.label;
    if (!check(now, error)) return false;
    if (!now.label.empty() && (now.name != p->it.name || now.node != p->it.node || now.offset != p->it.offset)) {
        error = tr("the route's own exit: its name and place are its label's");
        return false;
    }
    const auto before = key(p->it), after = key(now);
    p->it = std::move(now);
    const bool others = std::any_of(points_.begin(), points_.end(), [&](const Point& o) { return o.it.on && key(o.it) == before; });
    apply(before != after && !others ? std::optional(std::pair(before, after)) : std::nullopt);
    save();
    return true;
}

bool ExitPoints::remove(const std::uint32_t id, std::string& error) {
    const auto* p = find(id);
    if (!p) {
        error = trf("no exit %u", static_cast<unsigned>(id));
        return false;
    }
    if (!p->it.label.empty()) {
        error = tr("the route's own exit: it can be switched off, not removed");
        return false;
    }
    std::erase_if(points_, [&](const Point& one) { return one.it.id == id; });
    apply();
    save();
    return true;
}

void ExitPoints::set_random(const bool on) {
    random_ = on;
    game_.set_random_destinations(on);
    save();
}

std::vector<ExitPoints::Row> ExitPoints::rows() const {
    std::vector<Row> out;
    const auto places = points_.empty() ? std::vector<RoutePlace>{} : game_.work_places();
    for (const auto& p : points_) {
        Row row{.point = p.it, .title = title(p.it), .trains = p.trains, .cars = p.cars};
        const auto its = key(p.it);
        const auto place = std::find_if(places.begin(), places.end(), [&](const RoutePlace& one) { return one.exit && one.key == its; });
        if (p.it.on && place != places.end()) row.going = place->going;
        out.push_back(std::move(row));
    }
    return out;
}

// ---- the console ---------------------------------------------------------------------------------

std::string ExitPoints::command(const std::vector<std::string>& words) {
    static constexpr const char* usage =
        "usage: despawn | despawn add <node> <offset> [forward|back] [name] | despawn <exit> on|off|turn|remove | "
        "despawn <exit> name <text> | move <node> <offset> [forward|back]";
    const auto arg = [&](const std::size_t i) -> std::string { return i < words.size() ? words[i] : std::string(); };
    const auto rest = [&](const std::size_t from) {
        std::string out;
        for (std::size_t i = from; i < words.size(); ++i) out += (i == from ? "" : " ") + words[i];
        return out;
    };
    // <node> <offset> [forward|back]: the words read, 0: not a place. No way
    // given: to the nearer end of the track.
    const auto place_words = [&](const std::size_t at, ExitPoint& point) -> std::size_t {
        const auto node = number_of(arg(at));
        double offset = 0.0;
        const auto text = arg(at + 1);
        const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), offset);
        if (!node || ec != std::errc{} || end != text.data() + text.size()) return 0;
        point.node = *node;
        point.offset = offset;
        const auto way = core::fold_case(arg(at + 2));
        if (way == "forward" || way == "back") {
            point.forward = way == "forward";
            return 3;
        }
        point.forward = way_out(*route_.network, point.node, point.offset).value_or(true);
        return 2;
    };
    const auto line = [&](const Row& r) {
        std::string out = "  " + std::to_string(r.point.id) + " " + r.title + ": " +
                          trf("node %u at %.0f m, the way out %s", static_cast<unsigned>(r.point.node), r.point.offset, r.point.forward ? tr("forward") : tr("back"));
        if (!r.point.on) out += std::string("; ") + tr("off (an exit)");
        out += "; " + trf("gone: trains %u, cars %u; cars going: %u", static_cast<unsigned>(r.trains), static_cast<unsigned>(r.cars), static_cast<unsigned>(r.going));
        if (!r.point.label.empty()) out += "; " + trf("the route's own: %s", r.point.label.c_str());
        return out + "\n";
    };
    std::string error;
    if (words.size() < 2) {
        if (points_.empty()) return tr("no points where trains leave: despawn add <node> <offset> [forward|back] [name], or on the window's map");
        std::string out;
        for (const auto& r : rows()) out += line(r);
        return out;
    }
    const auto what = core::fold_case(arg(1));
    if (what == "add") {
        ExitPoint point;
        const auto read = place_words(2, point);
        if (read == 0) return usage;
        point.name = rest(2 + read);
        const auto id = add(point, error);
        return id ? trf("exit %u is put", static_cast<unsigned>(*id)) : error_line(error);
    }
    const auto id = number_of(what);
    if (!id) return usage;
    const auto* p = find(*id);
    if (!p) return error_line(trf("no exit %u", static_cast<unsigned>(*id)));
    const auto verb = core::fold_case(arg(2));
    if (verb == "remove") return remove(*id, error) ? trf("exit %u is removed", static_cast<unsigned>(*id)) : error_line(error);
    auto point = p->it;
    if (verb.empty()) {
    } else if (verb == "on" || verb == "off") {
        point.on = verb == "on";
    } else if (verb == "turn") {
        point.forward = !point.forward;
    } else if (verb == "name") {
        point.name = rest(3);
    } else if (verb == "move") {
        if (place_words(3, point) == 0) return usage;
    } else {
        return usage;
    }
    if (!verb.empty() && !change(point, error)) return error_line(error);
    for (const auto& r : rows())
        if (r.point.id == *id) return line(r);
    return {};
}

} // namespace openrts::server
