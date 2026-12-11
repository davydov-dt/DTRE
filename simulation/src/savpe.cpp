#include <openrts/simulation/savpe.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <set>

#include <openrts/core/virtual_path.hpp>
#include <openrts/simulation/milepost.hpp>
#include <openrts/simulation/timetable.hpp>
#include <openrts/simulation/track_network.hpp>

namespace openrts::simulation {

namespace {

// A halt (о.п.) by its name: "пл.", "о.п.", "платформа", "... км".
bool halt_name(const std::string& name) {
    const auto n = core::fold_case(name);
    for (const char* mark : {"пл.", "о.п", "о. п", "платформа", "пп.", " км", "км "})
        if (n.find(mark) != std::string::npos) return true;
    return false;
}

} // namespace

std::vector<SavpeStop> savpe_stops(const TrackNetwork& network, const TrainRoute& route) {
    std::vector<SavpeStop> stops;
    const auto& items = network.database().items;
    std::set<std::uint32_t> seen;
    for (const auto& pass : platform_passes(network, route)) {
        if (pass.far_item >= items.size()) continue;
        const auto& item = items[pass.far_item];
        // Each platform once (both its ends).
        if (seen.contains(pass.far_item) || (item.linked != 0xFFFFFFFFu && seen.contains(item.linked))) continue;
        seen.insert(pass.far_item);
        SavpeStop stop;
        stop.name = item.station.empty() ? item.name : item.station;
        stop.station = !halt_name(stop.name);
        stop.leg = pass.leg;
        stop.far = pass.far;
        stop.length = pass.length;
        stop.item = pass.far_item;
        if (pass.leg < route.legs.size()) {
            if (const auto at = route.legs[pass.leg].at(pass.far)) {
                MilepostState milepost;
                update_milepost(milepost, network, at->node, at->offset, at->forward);
                stop.km = milepost.base;
            }
        }
        // A station's several platforms in a row (the route on one of its
        // tracks, then the next of the same station): one stop.
        if (!stops.empty() && stops.back().name == stop.name && stops.back().leg == stop.leg && stop.far - stops.back().far < 400.0) {
            stops.back() = stop;
            continue;
        }
        stops.push_back(std::move(stop));
    }
    // A stop without a milepost (no post within 5 km of it: the path's
    // start on a station's far track) from its neighbour on the same leg,
    // by the metres between them, the numbers' way as theirs.
    for (std::size_t i = 0; i < stops.size(); ++i) {
        if (stops[i].km >= 0.0f) continue;
        for (const std::size_t j : {i + 1, i + 2}) {
            if (j >= stops.size() || stops[j].leg != stops[i].leg || stops[j].km < 0.0f) continue;
            // The way the numbers run: from the pair after it.
            const std::size_t k = j + 1;
            const bool rising = k >= stops.size() || stops[k].km < 0.0f || stops[k].km >= stops[j].km;
            const auto metres = static_cast<float>(stops[j].far - stops[i].far);
            const float km = stops[j].km + (rising ? -metres : metres) / 1000.0f;
            if (km >= 0.0f) stops[i].km = km;
            break;
        }
    }
    return stops;
}

std::vector<SavpeVoiceLine> savpe_voice_lines(const formats::SoundScript& script) {
    std::map<std::string, std::uint32_t> named;
    for (const auto& [name, value] : script.named_triggers) named[core::fold_case(name)] = value;
    // A discrete code's files (its PlayOneShot).
    std::map<std::uint32_t, std::vector<std::string>> files;
    for (const auto& group : script.groups)
        for (const auto& stream : group.streams)
            for (const auto& trigger : stream.triggers) {
                if (trigger.kind != formats::SoundTriggerKind::discrete) continue;
                for (const auto& action : trigger.actions) {
                    if (action.kind != formats::SoundActionKind::play_one_shot || action.files.empty()) continue;
                    auto& list = files[trigger.code];
                    if (!list.empty()) continue;
                    for (const auto& f : action.files) list.push_back(f.name);
                }
            }
    const auto value = [&](const std::string& key) -> long long {
        const auto it = named.find(key);
        return it == named.end() ? -1 : static_cast<long long>(it->second);
    };
    const auto files_of = [&](const long long code) -> const std::vector<std::string>* {
        if (code < 0) return nullptr;
        const auto it = files.find(static_cast<std::uint32_t>(code));
        return it == files.end() ? nullptr : &it->second;
    };
    // The trains: MDD_INFO_R<route>_<train>_NUMBER.
    std::map<std::uint32_t, SavpeVoiceLine> lines;
    for (const auto& [key, number] : named) {
        if (key.rfind("mdd_info_r", 0) != 0 || key.size() < 8 || key.compare(key.size() - 7, 7, "_number") != 0) continue;
        const auto route = static_cast<std::uint32_t>(std::strtoul(key.c_str() + 10, nullptr, 10));
        const std::string prefix = "mdd_info_r" + std::to_string(route) + "_" + std::to_string(number) + "_";
        auto& line = lines[route];
        line.route = route;
        line.trains.push_back(number);
        if (const auto* w = files_of(value(prefix + "wel_sound")); w && w->size() >= 3) {
            if (line.welcome.empty()) line.welcome = w->front();
            if (line.all_stops.empty()) line.all_stops = w->back();
        }
        const auto count = value(prefix + "count");
        std::vector<std::string> leaving; // said leaving the stop before (S odd, POS 0)
        for (long long s = 1; s <= count; ++s) {
            const auto* f = files_of(value(prefix + "s" + std::to_string(s) + "_sound"));
            if (!f) continue;
            const auto pos = value(prefix + "s" + std::to_string(s) + "_pos");
            if (pos <= 0) {
                leaving = *f;
                continue;
            }
            SavpeVoicePoint point{.km = static_cast<float>(pos) / 10.0f, .name = {}, .approach = leaving, .arrival = *f};
            leaving.clear();
            // Made of parts: leaving "следующая", the name, "двери
            // закрываются"; arriving the name, "следующая" and the next
            // one's, or "конечная".
            if (point.approach.size() >= 3) {
                point.name = point.approach[1];
                if (line.next.empty()) line.next = point.approach.front();
                if (line.doors.empty()) line.doors = point.approach.back();
            }
            if (f->size() >= 2 && point.name.empty() && line.made_of_parts()) point.name = f->front();
            if (f->size() == 2 && line.terminus.empty() && line.made_of_parts()) line.terminus = (*f)[1];
            line.points.push_back(std::move(point));
        }
    }
    std::vector<SavpeVoiceLine> out;
    for (auto& [_, line] : lines) {
        // Each stop once (the first train's), by km.
        const auto key = [](const SavpeVoicePoint& p) { return p.arrival.empty() ? std::string() : p.arrival.front(); };
        std::stable_sort(line.points.begin(), line.points.end(), [&](const auto& a, const auto& b) {
            return a.km < b.km || (a.km == b.km && key(a) < key(b));
        });
        line.points.erase(std::unique(line.points.begin(), line.points.end(),
                                      [&](const auto& a, const auto& b) { return a.km == b.km && key(a) == key(b); }),
                          line.points.end());
        out.push_back(std::move(line));
    }
    return out;
}

int match_savpe_voices(std::vector<SavpeStop>& stops, const std::vector<SavpeVoiceLine>& lines, const float tolerance) {
    // The nearest point of a line to a km, within the tolerance.
    const auto nearest = [&](const SavpeVoiceLine& line, const float km) -> const SavpeVoicePoint* {
        const SavpeVoicePoint* best = nullptr;
        for (const auto& p : line.points) {
            const float d = std::abs(p.km - km);
            if (d <= tolerance && (!best || d < std::abs(best->km - km))) best = &p;
        }
        return best;
    };
    int chosen = -1;
    std::size_t most = 1;
    for (std::size_t l = 0; l < lines.size(); ++l) {
        std::size_t fit = 0;
        for (const auto& stop : stops)
            if (stop.km >= 0.0f && nearest(lines[l], stop.km)) ++fit;
        if (fit > most) {
            most = fit;
            chosen = static_cast<int>(l);
        }
    }
    for (auto& stop : stops) {
        stop.voice.clear();
        stop.approach.clear();
        stop.arrival.clear();
        if (chosen < 0 || stop.km < 0.0f) continue;
        if (const auto* p = nearest(lines[static_cast<std::size_t>(chosen)], stop.km)) {
            stop.voice = p->name;
            stop.approach = p->approach;
            stop.arrival = p->arrival;
        }
    }
    return chosen;
}

SavpeDevice::SavpeDevice(std::vector<SavpeStop> stops, std::vector<double> along, const SavpeVoiceLine* line)
    : stops_(std::move(stops)), along_(std::move(along)) {
    along_.resize(stops_.size(), 0.0);
    arrived_.assign(stops_.size(), 0);
    departed_.assign(stops_.size(), 0);
    if (line) {
        parts_ = line->made_of_parts();
        next_ = line->next;
        doors_ = line->doors;
        welcome_ = line->welcome;
        all_stops_ = line->all_stops;
        terminus_ = line->terminus;
    }
}

std::optional<std::size_t> SavpeDevice::next_stop() const noexcept {
    for (std::size_t i = 0; i < stops_.size(); ++i)
        if (!arrived_[i]) return i;
    return std::nullopt;
}

std::vector<std::string> SavpeDevice::welcome_files() const {
    if (stops_.empty() || welcome_.empty()) return {};
    if (!parts_) return {welcome_};
    const auto& last = stops_.back().voice;
    if (last.empty()) return {};
    std::vector<std::string> out{welcome_, last};
    if (!all_stops_.empty()) out.push_back(all_stops_);
    return out;
}

std::vector<std::string> SavpeDevice::departure_files(const std::size_t next) const {
    if (next >= stops_.size()) return {};
    const auto& stop = stops_[next];
    if (!parts_) return stop.approach;
    if (stop.voice.empty() || next_.empty()) return {};
    std::vector<std::string> out{next_, stop.voice};
    if (!doors_.empty()) out.push_back(doors_);
    return out;
}

std::vector<std::string> SavpeDevice::arrival_files(const std::size_t i) const {
    if (i >= stops_.size()) return {};
    const auto& stop = stops_[i];
    if (!parts_) return stop.arrival;
    if (stop.voice.empty()) return {};
    std::vector<std::string> out{stop.voice};
    if (i + 1 == stops_.size()) {
        if (!terminus_.empty()) out.push_back(terminus_);
    } else if (!stops_[i + 1].voice.empty() && !next_.empty()) {
        out.push_back(next_);
        out.push_back(stops_[i + 1].voice);
    }
    return out;
}

std::optional<double> SavpeDevice::along_by_km(const float km) const {
    std::vector<std::size_t> known;
    for (std::size_t i = 0; i < stops_.size(); ++i)
        if (stops_[i].km >= 0.0f) known.push_back(i);
    if (known.size() < 2) return std::nullopt;
    // The pair around it, else the nearest end's pair.
    std::size_t a = known[0], b = known[1];
    bool found = false;
    for (std::size_t k = 0; k + 1 < known.size(); ++k) {
        const float x = stops_[known[k]].km, y = stops_[known[k + 1]].km;
        if ((km - x) * (km - y) <= 0.0f) {
            a = known[k];
            b = known[k + 1];
            found = true;
            break;
        }
    }
    if (!found && std::abs(km - stops_[known.back()].km) < std::abs(km - stops_[known.front()].km)) {
        a = known[known.size() - 2];
        b = known.back();
    }
    const float span = stops_[b].km - stops_[a].km;
    if (std::abs(span) < 1.0e-4f) return along_[a];
    return along_[a] + static_cast<double>((km - stops_[a].km) / span) * (along_[b] - along_[a]);
}

std::vector<SavpeAnnouncement> SavpeDevice::update(const std::optional<double> along, const float speed, const float dt) {
    std::vector<SavpeAnnouncement> out;
    if (!along || stops_.empty()) return out;
    const double at = *along;
    const std::size_t n = stops_.size();
    const auto say = [&](const SavpeAnnouncement::Kind kind, const std::size_t stop, std::vector<std::string> files) {
        out.push_back({.kind = kind, .stop = stop, .files = std::move(files)});
    };
    // The first place: what lies behind is done, silently (nobody heard it
    // board); the stop it stands at is reached, its departure still to come.
    if (!place_) {
        for (std::size_t i = 0; i < n; ++i) {
            if (along_[i] - arrival_before <= at) arrived_[i] = 1;
            if (i == 0 || along_[i - 1] + passed_beyond < at) departed_[i] = 1;
        }
    }
    place_ = at;
    const auto zone = [&](const std::size_t i) {
        const double length = (std::max)(stops_[i].length, 50.0);
        return at >= along_[i] - length - 20.0 && at <= along_[i] + passed_beyond;
    };
    const float v = std::abs(speed);
    // Arriving: some 200 m before the platform's far end, moving.
    for (std::size_t i = 0; i < n; ++i) {
        if (arrived_[i] || at < along_[i] - arrival_before) continue;
        arrived_[i] = 1;
        if (at <= along_[i] + passed_beyond && v > standing_speed) {
            say(SavpeAnnouncement::Kind::arrival, i, arrival_files(i));
            moved_ = true;
        }
    }
    // Standing at a stop: the welcome at the first one (the train's start),
    // the next stop some 15 s on.
    std::optional<std::size_t> here;
    if (v < standing_speed)
        for (std::size_t i = 0; i < n; ++i)
            if (zone(i)) here = i;
    if (here && here == standing_at_) {
        standing_ += dt;
    } else {
        standing_at_ = here;
        standing_ = here ? dt : 0.0f;
    }
    if (standing_at_) {
        const auto i = *standing_at_;
        arrived_[i] = 1;
        if (!welcomed_ && !moved_ && i + 1 < n && standing_ >= welcome_after) {
            welcomed_ = true;
            say(SavpeAnnouncement::Kind::welcome, n - 1, welcome_files());
        }
        if (i + 1 < n && !departed_[i + 1] && standing_ >= departure_after) {
            departed_[i + 1] = 1;
            say(SavpeAnnouncement::Kind::departure, i + 1, departure_files(i + 1));
        }
    }
    // Gone by a stop without standing there: the next one is announced past it.
    for (std::size_t i = 0; i + 1 < n; ++i) {
        if (departed_[i + 1] || at <= along_[i] + passed_beyond) continue;
        arrived_[i] = 1;
        departed_[i + 1] = 1;
        moved_ = true;
        say(SavpeAnnouncement::Kind::departure, i + 1, departure_files(i + 1));
    }
    return out;
}

} // namespace openrts::simulation
