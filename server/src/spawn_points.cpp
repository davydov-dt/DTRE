// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/server/spawn_points.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>

#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/server/console.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/track_traveller.hpp>
#include <openrts/ui/cargo_text.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::server {

using ui::tr;
using ui::trf;

namespace {

constexpr double look_every = 1.0;         // s: what of the points' trains is on the track
constexpr double try_again = 600.0;        // s: where nothing suited
constexpr double late_window = 60.0;       // s
constexpr double late_step = 0.15;         // s after the one before: a step came late (as the game's own count, console "ticks")
constexpr std::size_t late_most = 5;       // so many in the window: the server does not keep up
constexpr double junction_apart = 50.0;    // m of the track kept free by a junction behind the train
constexpr double shortest_track = 150.0;   // m up to that junction: less, and the train stands over it
constexpr double longest_over = 1000.0;    // m, a train over junctions
constexpr double signals_ahead = 30000.0;  // m: the direction is read from a signal's name so far
constexpr std::uint32_t first_number = 2001, last_number = 2998; // the freight trains'
constexpr std::uint64_t highest_number = std::uint64_t{1} << 48; // a car's lasting number in the points' file: more is no number of the server's
constexpr std::size_t gone_kept = 40;      // of a point's trains off the track, for one lifted or a placement put back

// A train's direction by a signal's name: Ч… even 1, Н… odd -1, the
// automatic block's by its number, 0 not known.
int direction_of(const std::string_view name) {
    if (name.empty()) return 0;
    if (name.size() >= 2 && static_cast<unsigned char>(name[0]) == 0xD0) {
        const auto c = static_cast<unsigned char>(name[1]);
        return c == 0xA7 ? 1 : c == 0x9D ? -1 : 0;
    }
    std::size_t digits = 0;
    while (digits < name.size() && name[digits] >= '0' && name[digits] <= '9') ++digits;
    if (digits == 0) return 0;
    return (name[digits - 1] - '0') % 2 == 0 ? 1 : -1;
}

std::optional<std::uint32_t> number_of(const std::string_view text) {
    std::uint32_t value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || end != text.data() + text.size()) return std::nullopt;
    return value;
}

std::string error_line(const std::string& why) { return std::string(tr("error: ")) + why; }

} // namespace

SpawnPoints::Route SpawnPoints::Route::of(ServerRoute& route) {
    return {.network = &route.network(),
            .line = &route.line(),
            .signals = route.signals(),
            .signal_names = route.signal_item_names(),
            .industries = route.industries(),
            .stock = [&route]() -> std::optional<FreightStock> {
                route.start_consist_summaries();
                const auto* consists = route.consist_summaries();
                if (!consists) return std::nullopt;
                return FreightStock{.consists = consists, .vehicles = &route.consist_vehicles(), .load = [&vfs = route.vfs()](const std::string& path) {
                                        return formats::load_consist(vfs, path);
                                    }};
            },
            .cars = [&route](const std::vector<formats::ConsistEntry>& entries, const float max_velocity, const std::uint32_t number) {
                return route.cars(entries, max_velocity, number);
            },
            .file = route.placements_folder().parent_path() / "spawn_points.json5"};
}

SpawnPoints::SpawnPoints(GameServer& game, Route route)
    : game_(game), route_(std::move(route)), seed_(static_cast<std::uint32_t>(std::chrono::system_clock::now().time_since_epoch().count())) {}

SpawnPoints::~SpawnPoints() = default; // job_'s future waits for its thread

SpawnPoints::Point* SpawnPoints::find(const std::uint32_t id) {
    const auto it = std::find_if(points_.begin(), points_.end(), [&](const Point& p) { return p.it.id == id; });
    return it == points_.end() ? nullptr : &*it;
}

std::string SpawnPoints::title(const SpawnPoint& point) const {
    return point.name.empty() ? trf("Point %u", static_cast<unsigned>(point.id)) : point.name;
}

// ---- the file ------------------------------------------------------------------------------

std::string SpawnPoints::load() {
    if (route_.file.empty()) return {};
    std::string text;
    {
        std::ifstream in(route_.file, std::ios::binary);
        if (!in) return {};
        text.assign(std::istreambuf_iterator<char>(in), {});
    }
    namespace json = core::json5;
    const auto parsed = json::parse(text);
    std::string why = parsed.error;
    const json::Value* list = nullptr;
    if (parsed.ok()) {
        const auto* format = parsed.value->find("format");
        const auto* version = parsed.value->find("version");
        list = parsed.value->find("points");
        if (!format || format->string != "openrts-spawn-points" || !list || !list->is_array()) why = tr("not a list of points");
        else if (version && version->number > 1.0) why = tr("made by a newer openRTS");
    }
    if (!why.empty()) {
        // The host's points are not lost to the next save.
        auto aside = route_.file;
        aside += ".broken";
        std::error_code failed;
        std::filesystem::rename(route_.file, aside, failed);
        return failed ? trf("the points where trains appear were not read (%s): %s", core::path_text(route_.file).c_str(), why.c_str())
                      : trf("the points where trains appear were not read (%s), the file is kept as %s", why.c_str(), core::path_text(aside).c_str());
    }
    const auto number = [](const json::Value& object, const std::string_view key, const double otherwise) {
        const auto* v = object.find(key);
        return v && v->is_number() && std::isfinite(v->number) ? v->number : otherwise;
    };
    const auto whole = [&](const json::Value& object, const std::string_view key, const double otherwise) {
        return static_cast<std::uint32_t>(std::clamp(number(object, key, otherwise), 0.0, 4294967295.0));
    };
    const auto flag = [](const json::Value& object, const std::string_view key, const bool otherwise) {
        const auto* v = object.find(key);
        return v && v->is_boolean() ? v->boolean : otherwise;
    };
    const auto words = [](const json::Value& object, const std::string_view key) {
        const auto* v = object.find(key);
        return v && v->is_string() ? v->string : std::string();
    };
    limit_ = std::clamp(whole(*parsed.value, "limit", usual_trains), 1u, most_trains);
    next_id_ = (std::max)(1u, whole(*parsed.value, "next", 1.0));
    std::size_t left_out = 0;
    std::uint64_t highest = 0;
    for (const auto& v : list->items) {
        Point p;
        p.it = {.id = whole(v, "id", 0.0),
                .name = words(v, "name"),
                .node = whole(v, "node", 0.0),
                .offset = number(v, "offset", 0.0),
                .forward = flag(v, "forward", true),
                .on = flag(v, "on", false),
                .keep = whole(v, "keep", 1.0),
                .every = number(v, "every", 60.0),
                .consists = words(v, "consists"),
                .industry = words(v, "industry")};
        std::string error;
        if (p.it.id == 0 || find(p.it.id) || !check(p.it, error)) {
            ++left_out;
            continue;
        }
        if (const auto* trains = v.find("trains"); trains && trains->is_array()) {
            for (const auto& t : trains->items) {
                Kept kept;
                for (const auto& car : t.items) {
                    std::uint64_t id = 0;
                    const auto* end = car.string.data() + car.string.size();
                    const auto read = std::from_chars(car.string.data(), end, id);
                    if (id == 0 || id > highest_number || read.ptr == end || *read.ptr != ' ') continue;
                    kept.cars.emplace_back(id, std::string(read.ptr + 1, end));
                    highest = (std::max)(highest, id);
                }
                if (!kept.cars.empty()) p.trains.push_back(std::move(kept));
            }
        }
        next_id_ = (std::max)(next_id_, p.it.id + 1);
        points_.push_back(std::move(p));
    }
    // This run gives none of these numbers to another car.
    if (highest != 0) game_.keep_car_numbers(highest);
    std::string out;
    if (!points_.empty()) out = trf("points where trains appear: %zu", points_.size());
    if (left_out != 0) out += (out.empty() ? "" : "; ") + trf("left out, not on this route's track: %zu", left_out);
    return out;
}

void SpawnPoints::save() {
    if (route_.file.empty()) return;
    using core::json5::number;
    using core::json5::quote;
    std::string text = "// openRTS: the points where trains appear (docs/server.md)\n{\n  format: \"openrts-spawn-points\",\n  version: 1,\n";
    text += "  limit: " + number(limit_) + ",\n  next: " + number(next_id_) + ",\n  points: [\n";
    for (const auto& p : points_) {
        text += "    { id: " + number(p.it.id) + ", name: " + quote(p.it.name) + ", node: " + number(p.it.node) + ", offset: " + number(p.it.offset) +
                ", forward: " + (p.it.forward ? "true" : "false") + ",\n      on: " + (p.it.on ? "true" : "false") + ", keep: " + number(p.it.keep) +
                ", every: " + number(p.it.every) + ", consists: " + quote(p.it.consists) + ", industry: " + quote(p.it.industry) + ",\n      trains: [";
        for (std::size_t i = 0; i < p.trains.size(); ++i) {
            text += i == 0 ? "[" : ", [";
            for (std::size_t k = 0; k < p.trains[i].cars.size(); ++k) text += (k == 0 ? "" : ", ") + quote(std::to_string(p.trains[i].cars[k].first) + " " + p.trains[i].cars[k].second);
            text += "]";
        }
        text += "] },\n";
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

// ---- the host --------------------------------------------------------------------------------

bool SpawnPoints::check(SpawnPoint& point, std::string& error) const {
    const auto* node = route_.network->node(point.node);
    if (!node || node->kind != formats::TrackNodeKind::vector || !(point.offset >= 0.0) || point.offset > node->length + 0.5) {
        error = trf("no track at node %u", static_cast<unsigned>(point.node));
        return false;
    }
    point.offset = (std::min)(point.offset, node->length);
    point.keep = std::clamp(point.keep, 1u, most_kept);
    point.every = std::isfinite(point.every) ? std::clamp(point.every, shortest_look, longest_look) : 60.0;
    return true;
}

std::optional<std::uint32_t> SpawnPoints::add(SpawnPoint point, std::string& error) {
    if (!check(point, error)) return std::nullopt;
    point.id = next_id_++;
    Point p;
    p.it = std::move(point);
    points_.push_back(std::move(p));
    save();
    return points_.back().it.id;
}

bool SpawnPoints::change(const SpawnPoint& point, std::string& error) {
    auto* p = find(point.id);
    if (!p) {
        error = trf("no point %u", static_cast<unsigned>(point.id));
        return false;
    }
    auto now = point;
    if (!check(now, error)) return false;
    // Another train, unless the one made suits yet.
    if (now.node != p->it.node || now.offset != p->it.offset || now.forward != p->it.forward || now.consists != p->it.consists || now.industry != p->it.industry) {
        p->ready.reset();
        if (job_ && job_->point == now.id) job_->point = 0; // its answer is dropped
        p->stop = Stop::none;
        p->again = 0.0;
        p->said.clear();
    }
    if (now.every != p->it.every || (now.on && !p->it.on)) p->next = now.on && !p->it.on ? now_ + look_every : -1.0;
    p->it = std::move(now);
    save();
    return true;
}

bool SpawnPoints::remove(const std::uint32_t id) {
    if (std::erase_if(points_, [&](const Point& p) { return p.it.id == id; }) == 0) return false;
    save();
    return true;
}

void SpawnPoints::set_limit(const std::uint32_t trains) {
    limit_ = std::clamp(trains, 1u, most_trains);
    save();
}

std::uint32_t SpawnPoints::trains() const {
    std::uint32_t n = 0;
    for (const auto& p : points_) n += p.there;
    return n;
}

// ---- in words ----------------------------------------------------------------------------------

std::string SpawnPoints::stop_text(const Point& p) const {
    const auto by = static_cast<unsigned>(p.by);
    switch (p.stop) {
    case Stop::none: return {};
    case Stop::reading: return tr("the consists are still being read");
    case Stop::picking: return tr("a train is being made up");
    case Stop::nothing:
        switch (p.nothing) {
        case NoFreight::none: return {};
        case NoFreight::no_industries: return tr("the route has no industries for cars");
        case NoFreight::no_consists: return p.it.consists.empty() ? std::string(tr("no freight consists are installed")) : trf("no freight consist has \"%s\" in its name or folder", p.it.consists.c_str());
        case NoFreight::no_cars: return p.it.industry.empty() ? tr("no installed cars suit the industries the track leads to") : tr("no installed cars suit its industry, or no track leads there");
        case NoFreight::no_engine: return tr("no installed engine suits: by the line's current, by its power");
        case NoFreight::no_room: return tr("the track is too short for a train");
        }
        return {};
    case Stop::failed: return trf("the train could not be made: %s", p.failed.c_str());
    case Stop::paused: return tr("the game is paused");
    case Stop::late: return tr("the server does not keep up, no trains are put");
    case Stop::limit: return trf("the limit of all the points: %u", static_cast<unsigned>(limit_));
    case Stop::no_track: return tr("the track is shorter than the train");
    case Stop::junction: return trf("junction %u by the train is in use or lies the other way", by);
    case Stop::train: return trf("the track is taken: train No. %u", by);
    case Stop::route: return p.by != 0 ? trf("the track is on the route of train No. %u", by) : std::string(tr("the track is on a route"));
    }
    return {};
}

std::string SpawnPoints::state_text(const Point& p) const {
    std::string out = p.it.on ? trf("has %u of %u", static_cast<unsigned>(p.there), static_cast<unsigned>(p.it.keep))
                              : p.there != 0 ? trf("switched off, its trains: %u", static_cast<unsigned>(p.there)) : std::string(tr("switched off"));
    if (!wants(p) && p.stop != Stop::nothing && p.stop != Stop::failed) return out;
    if (const auto why = stop_text(p); !why.empty()) return out + "; " + why;
    if (p.it.on && p.next > now_) out += trf("; looks in %.0f s", std::ceil(p.next - now_));
    return out;
}

std::vector<SpawnPoints::Row> SpawnPoints::rows() const {
    std::vector<Row> out;
    for (const auto& p : points_) {
        Row row{.point = p.it, .title = title(p.it), .there = p.there, .state = state_text(p),
                .trouble = p.stop == Stop::nothing || p.stop == Stop::failed || p.stop == Stop::no_track};
        for (const auto& t : p.trains)
            if (t.there && t.train != 0) row.trains.push_back(t.train);
        out.push_back(std::move(row));
    }
    return out;
}

void SpawnPoints::hold(Point& p, const Stop stop, const std::uint32_t by) {
    p.stop = stop;
    p.by = by;
    if ((stop == Stop::train || stop == Stop::route) && by != 0) {
        const auto trains = game_.trains();
        const auto it = std::find_if(trains.begin(), trains.end(), [&](const TrainSummary& t) { return t.id == by; });
        if (it != trains.end()) p.by = it->number;
    }
}

// Once: what the host has to put right.
void SpawnPoints::tell_trouble(Point& p) {
    const auto why = stop_text(p);
    if (why.empty() || why == p.said) return;
    p.said = why;
    game_.log_line(title(p.it) + ": " + why);
}

// ---- the trains --------------------------------------------------------------------------------

std::vector<SpawnPoints::Car> SpawnPoints::cars_of(const std::uint32_t train) const {
    const auto numbers = game_.car_numbers(train);
    const auto names = game_.car_names(train);
    std::vector<Car> out;
    for (std::size_t i = 0; i < numbers.size() && i < names.size(); ++i) out.emplace_back(numbers[i], names[i]);
    return out;
}

void SpawnPoints::look() {
    std::set<std::uint32_t> ids;
    for (const auto& t : game_.trains()) ids.insert(t.id);
    std::map<Car, std::uint32_t> cars; // a car -> its train
    bool read = false;
    bool changed = false;
    for (auto& p : points_) {
        p.there = 0;
        for (auto& t : p.trains) {
            t.there = ids.contains(t.train);
            if (!t.there) {
                // Put again (moved, a placement, the server's new run) or
                // coupled into another: by most of its cars.
                if (!read) {
                    for (const auto id : ids)
                        for (auto& car : cars_of(id)) cars.emplace(std::move(car), id);
                    read = true;
                }
                std::map<std::uint32_t, std::size_t> in;
                std::size_t found = 0;
                for (const auto& car : t.cars) {
                    const auto it = cars.find(car);
                    if (it == cars.end()) continue;
                    ++in[it->second];
                    ++found;
                }
                if (found * 2 >= t.cars.size() && found != 0) {
                    t.there = true;
                    t.train = std::max_element(in.begin(), in.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first;
                }
            }
            p.there += t.there ? 1u : 0u;
        }
        auto gone = p.trains.size() - p.there;
        changed = changed || gone > gone_kept;
        std::erase_if(p.trains, [&](const Kept& t) { return !t.there && gone > gone_kept && gone-- != 0; });
    }
    if (changed) save();
}

SpawnPoints::Stop SpawnPoints::stopped(const bool asked) const {
    if (!asked && game_.paused()) return Stop::paused;
    if (late_.size() >= late_most) return Stop::late;
    if (trains() >= limit_) return Stop::limit;
    return Stop::none;
}

// How long a train may be: up to the junction behind the point, or, where
// that is near, along the junctions as they lie.
double SpawnPoints::room(const SpawnPoint& point) const {
    const auto* node = route_.network->node(point.node);
    if (!node || node->pins.size() < 2) return 0.0;
    double back = point.forward ? point.offset : node->length - point.offset;
    const auto* behind = route_.network->node(node->pins[point.forward ? 0 : 1].node);
    if (!behind || behind->kind != formats::TrackNodeKind::junction) return back;
    if (back - junction_apart >= shortest_track) return back - junction_apart;
    auto at = point.node;
    bool on = !point.forward;
    while (back < longest_over) {
        simulation::MoveStop stop = simulation::MoveStop::completed;
        const auto next = simulation::next_vector_node(*route_.network, at, on, stop);
        if (!next) break;
        at = next->node;
        on = next->forward;
        const auto* info = route_.network->node(at);
        if (!info || info->length <= 0.0) break;
        back += info->length;
    }
    return (std::min)(back, longest_over);
}

int track_parity(const simulation::TrackNetwork& network, const std::vector<simulation::SignalHead>& heads,
                 const std::map<std::uint32_t, std::string>& names, const simulation::TrackLocation& start) {
    std::multimap<std::uint32_t, const simulation::SignalHead*> by_node;
    for (const auto& h : heads)
        if (h.placed) by_node.emplace(h.node, &h);
    auto at = start.node;
    auto from = start.offset;
    bool on = start.forward;
    for (double passed = 0.0; passed < signals_ahead;) {
        const auto* info = network.node(at);
        if (!info) break;
        std::vector<std::pair<double, int>> here;
        const auto [a, b] = by_node.equal_range(at);
        for (auto it = a; it != b; ++it) {
            const auto& h = *it->second;
            const double ahead = on ? h.offset - from : from - h.offset;
            const auto name = names.find(h.track_item);
            if (ahead < 0.0 || name == names.end()) continue;
            const auto direction = direction_of(name->second);
            if (direction != 0) here.emplace_back(ahead, h.forward == on ? direction : -direction);
        }
        if (!here.empty()) return std::min_element(here.begin(), here.end())->second;
        passed += (std::max)(1.0, on ? info->length - from : from);
        simulation::MoveStop stop = simulation::MoveStop::completed;
        const auto next = simulation::next_vector_node(network, at, on, stop);
        if (!next) break;
        at = next->node;
        on = next->forward;
        const auto* entered = network.node(at);
        from = on || !entered ? 0.0 : entered->length;
    }
    return 0;
}

std::uint32_t SpawnPoints::free_number(const int parity) const {
    std::set<std::uint32_t> used;
    for (const auto& t : game_.trains()) used.insert(t.number);
    for (auto n = first_number + (parity > 0 ? 1u : 0u); n <= last_number; n += parity == 0 ? 1u : 2u)
        if (!used.contains(n)) return n;
    return game_.free_number();
}

void SpawnPoints::pick(Point& p, FreightStock stock) {
    FreightOrder order{.from = {p.it.node, p.it.offset},
                       .room = room(p.it),
                       .consists = p.it.consists,
                       .industry = p.it.industry,
                       .seed = seed_++,
                       .line = FreightLine::of(*route_.line, *route_.network)};
    for (const auto& place : game_.work_places()) order.going.push_back(place.going);
    job_ = Job{.point = p.it.id, .answer = std::async(std::launch::async, [stock = std::move(stock), order = std::move(order), industries = route_.industries, network = route_.network] {
                   static const industry::RouteIndustries no_industries;
                   return make_freight(stock, industries ? *industries : no_industries, *network, order);
               })};
    p.stop = Stop::picking;
}

void SpawnPoints::take_answer() {
    if (!job_ || job_->answer.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    auto* p = find(job_->point);
    FreightAnswer answer;
    std::string failed;
    try {
        answer = job_->answer.get();
    } catch (const std::exception& e) {
        failed = e.what();
    }
    job_.reset();
    if (!p) return;
    if (answer.train) {
        // The files of its cars are read one a step (step()).
        Ready ready{.train = std::move(*answer.train)};
        std::set<std::string> seen;
        for (const auto& e : ready.train.entries)
            if (seen.insert(core::fold_case(e.folder + "\\" + e.name + (e.engine ? ".eng" : ".wag"))).second) ready.unread.push_back(e);
        p->ready = std::move(ready);
        p->stop = Stop::none;
        return;
    }
    p->nothing = answer.why;
    p->failed = failed;
    p->again = now_ + try_again;
    p->asked = false;
    hold(*p, failed.empty() ? Stop::nothing : Stop::failed);
    tell_trouble(*p);
}

void SpawnPoints::try_place(Point& p) {
    const bool asked = std::exchange(p.asked, false);
    p.next = now_ + p.it.every;
    const auto refused = [&] {
        if (asked) game_.log_line(title(p.it) + ": " + trf("the train is not put: %s", stop_text(p).c_str()));
    };
    if (const auto why = stopped(asked); why != Stop::none) {
        hold(p, why);
        return refused();
    }
    const auto& train = p.ready->train;
    const auto place = game_.check_place(p.it.node, p.it.offset, p.it.forward, train.length);
    using Why = GameServer::PlaceCheck::Why;
    if (place.why != Why::free) {
        hold(p, place.why == Why::no_track ? Stop::no_track : place.why == Why::junction ? Stop::junction : place.why == Why::train ? Stop::train : Stop::route, place.by);
        if (place.why == Why::no_track) tell_trouble(p);
        // The junctions as they lie now may leave another length.
        if (place.why == Why::no_track) p.ready.reset();
        return refused();
    }
    const auto failed = [&](std::string why) {
        p.failed = std::move(why);
        p.ready.reset();
        p.again = now_ + try_again;
        hold(p, Stop::failed);
        tell_trouble(p);
    };
    const auto number = free_number(route_.signals ? track_parity(*route_.network, route_.signals->heads(), route_.signal_names, {p.it.node, p.it.offset, p.it.forward}) : 0);
    auto cars = route_.cars(train.entries, train.max_velocity, number);
    if (!cars.ok()) return failed(cars.error);
    auto made = made_train(std::move(cars), number);
    made.node = p.it.node;
    made.offset = p.it.offset;
    made.forward = p.it.forward;
    made.destinations = train.destinations;
    std::string error;
    const auto id = game_.add_train(std::move(made), error);
    if (!id) return failed(error);
    p.trains.push_back({.train = *id, .cars = cars_of(*id), .there = true});
    ++p.there;
    p.stop = Stop::none;
    p.said.clear();
    game_.log_line(title(p.it) + ": " +
                   trf("train No. %u stands, waiting for a driver: %s and %s, cars: %zu, %.0f t, %.0f m", static_cast<unsigned>(number), train.engine.c_str(),
                       train.cars.c_str(), static_cast<std::size_t>(std::count_if(train.destinations.begin(), train.destinations.end(), [](const std::string& d) { return !d.empty(); })),
                       train.mass, train.length));
    p.ready.reset();
    save();
}

void SpawnPoints::step(const double now) {
    // Whether the server keeps up: its steps' own pace, whatever is late.
    if (last_step_ >= 0.0 && now - last_step_ > late_step && !std::exchange(worked_, false)) late_.push_back(now);
    worked_ = false;
    last_step_ = now;
    while (!late_.empty() && late_.front() < now - late_window) late_.pop_front();
    now_ = now;
    if (points_.empty() && !job_) return;
    if (now >= next_look_) {
        next_look_ = now + look_every;
        look();
    }
    take_answer();
    for (auto& p : points_)
        if (p.next < 0.0) p.next = now + p.it.every;

    // One thing a step: a car's file read, or a train put.
    for (auto& p : points_) {
        if (!p.ready || !wants(p)) continue;
        auto& unread = p.ready->unread;
        if (!unread.empty()) {
            const auto car = route_.cars({unread.back()}, 0.0f, 0);
            unread.pop_back();
            worked_ = true;
            if (car.ok()) return;
            p.failed = car.error;
            p.ready.reset();
            p.again = now + try_again;
            p.asked = false;
            hold(p, Stop::failed);
            tell_trouble(p);
            return;
        }
        if (!p.asked && now < p.next) continue;
        try_place(p);
        worked_ = true;
        return;
    }

    if (job_) return;
    for (auto& p : points_) {
        if (p.ready || !wants(p) || now < p.again) continue;
        if (!p.asked && p.next - now > late_window) continue; // made up shortly before its look
        if (stopped(p.asked) != Stop::none) {
            hold(p, stopped(p.asked));
            if (std::exchange(p.asked, false)) game_.log_line(title(p.it) + ": " + trf("the train is not put: %s", stop_text(p).c_str()));
            continue;
        }
        auto stock = route_.stock();
        if (!stock) {
            p.stop = Stop::reading;
            continue;
        }
        pick(p, std::move(*stock));
        return;
    }
}

std::string SpawnPoints::place_now(const std::uint32_t id) {
    auto* p = find(id);
    if (!p) return error_line(trf("no point %u", static_cast<unsigned>(id)));
    if (const auto why = stopped(true); why != Stop::none) {
        hold(*p, why);
        return error_line(stop_text(*p));
    }
    p->asked = true;
    p->again = 0.0;
    p->said.clear();
    return title(p->it) + ": " + tr("a train is being made up, what comes of it is in the journal");
}

// ---- the console ---------------------------------------------------------------------------------

std::string SpawnPoints::command(const std::vector<std::string>& words) {
    static constexpr const char* usage =
        "usage: spawn | spawn add <node> <offset> <forward|back> [name] | spawn limit <trains> | spawn <point> now|on|off|remove | "
        "spawn <point> keep <trains> | every <s> | name <text> | consists <text>|any | place <industry>|any | move <node> <offset> <forward|back>";
    const auto arg = [&](const std::size_t i) -> std::string { return i < words.size() ? words[i] : std::string(); };
    const auto rest = [&](const std::size_t from) {
        std::string out;
        for (std::size_t i = from; i < words.size(); ++i) out += (i == from ? "" : " ") + words[i];
        return out;
    };
    const auto place_words = [&](const std::size_t at, SpawnPoint& point) {
        const auto node = number_of(arg(at));
        double offset = 0.0;
        const auto text = arg(at + 1);
        const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), offset);
        const auto way = core::fold_case(arg(at + 2));
        if (!node || ec != std::errc{} || end != text.data() + text.size() || (way != "forward" && way != "back")) return false;
        point.node = *node;
        point.offset = offset;
        point.forward = way == "forward";
        return true;
    };
    const auto industry_name = [&](const std::string& key) {
        for (const auto& place : game_.work_places())
            if (place.key == key) return std::to_string(place.number) + " " + ui::work_place_text(place.name, place.tracks) + (place.purpose.empty() ? "" : " (" + place.purpose + ")");
        return key;
    };
    const auto line = [&](const Row& r) {
        std::string out = "  " + std::to_string(r.point.id);
        if (!r.point.name.empty()) out += " " + r.point.name;
        out += ": " + trf("node %u at %.0f m, %s; %s; every %.0f s", static_cast<unsigned>(r.point.node), r.point.offset,
                          r.point.forward ? tr("forward") : tr("back"), r.state.c_str(), r.point.every);
        if (!r.point.consists.empty()) out += trf("; consists: %s", r.point.consists.c_str());
        if (!r.point.industry.empty()) out += trf("; place: %s", industry_name(r.point.industry).c_str());
        return out + "\n";
    };
    std::string error;
    if (words.size() < 2) {
        std::string out = trf("trains of the points: %u, at most %u", static_cast<unsigned>(trains()), static_cast<unsigned>(limit_)) + "\n";
        if (points_.empty()) return out + tr("no points where trains appear: spawn add <node> <offset> <forward|back>, or on the window's map");
        for (const auto& r : rows()) out += line(r);
        return out;
    }
    const auto what = core::fold_case(arg(1));
    if (what == "add") {
        SpawnPoint point;
        if (!place_words(2, point)) return usage;
        point.name = rest(5);
        const auto id = add(point, error);
        return id ? trf("point %u is put: its first train in %.0f s", static_cast<unsigned>(*id), point.every) : error_line(error);
    }
    if (what == "limit") {
        const auto n = number_of(arg(2));
        if (!n || *n == 0) return usage;
        set_limit(*n);
        return trf("trains of the points: %u, at most %u", static_cast<unsigned>(trains()), static_cast<unsigned>(limit_));
    }
    const auto id = number_of(what);
    if (!id) return usage;
    auto* p = find(*id);
    if (!p) return error_line(trf("no point %u", static_cast<unsigned>(*id)));
    const auto verb = core::fold_case(arg(2));
    if (verb == "now") return place_now(*id);
    if (verb == "remove") {
        remove(*id);
        return trf("point %u is removed, its trains stay", static_cast<unsigned>(*id));
    }
    auto point = p->it;
    if (verb.empty()) {
    } else if (verb == "on" || verb == "off") {
        point.on = verb == "on";
    } else if (verb == "keep") {
        const auto n = number_of(arg(3));
        if (!n || *n == 0) return usage;
        point.keep = *n;
    } else if (verb == "every") {
        const auto n = number_of(arg(3));
        if (!n || *n == 0) return usage;
        point.every = *n;
    } else if (verb == "name") {
        point.name = rest(3);
    } else if (verb == "consists") {
        point.consists = core::fold_case(rest(3)) == "any" ? std::string() : rest(3);
    } else if (verb == "place") {
        if (core::fold_case(arg(3)) == "any") {
            point.industry.clear();
        } else {
            const auto n = number_of(arg(3));
            const auto places = game_.work_places();
            const auto it = std::find_if(places.begin(), places.end(), [&](const RoutePlace& place) { return n && place.number == *n; });
            if (it == places.end()) return error_line(tr("no such place (see: destination)"));
            point.industry = it->key;
        }
    } else if (verb == "move") {
        if (!place_words(3, point)) return usage;
    } else {
        return usage;
    }
    if (!verb.empty() && !change(point, error)) return error_line(error);
    for (const auto& r : rows())
        if (r.point.id == *id) return line(r);
    return {};
}

} // namespace openrts::server
