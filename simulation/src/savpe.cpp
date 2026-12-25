#include <openrts/simulation/savpe.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>

#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/simulation/milepost.hpp>
#include <openrts/simulation/savpe_timetable.hpp>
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

// The next code point of UTF-8 text (a stray byte as it is).
char32_t next_code(const std::string_view s, std::size_t& at) {
    const auto c = static_cast<unsigned char>(s[at]);
    int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (at + static_cast<std::size_t>(more) >= s.size()) more = 0;
    char32_t code = more == 3 ? c & 0x07u : more == 2 ? c & 0x0Fu : more == 1 ? c & 0x1Fu : c;
    ++at;
    for (int k = 0; k < more; ++k) code = (code << 6) | (static_cast<unsigned char>(s[at++]) & 0x3Fu);
    return code;
}

// Russian and Ukrainian letters in Latin ones (а..я, then ё і ї є ґ).
const char* latin(const char32_t code) {
    static const char* const russian[32] = {"a", "b", "v", "g", "d", "e", "zh", "z", "i", "j", "k", "l", "m", "n", "o", "p",
                                            "r", "s", "t", "u", "f", "h", "c", "ch", "sh", "sch", "", "y", "", "e", "ju", "ja"};
    char32_t c = code;
    if (c >= 0x410 && c <= 0x42F) c += 0x20;
    if (c >= 0x430 && c <= 0x44F) return russian[c - 0x430];
    switch (c) {
    case 0x401: case 0x451: case 0x404: case 0x454: return "e";
    case 0x406: case 0x456: case 0x407: case 0x457: return "i";
    case 0x490: case 0x491: return "g";
    default: return nullptr;
    }
}

// A key's words (savpe_name_key before they are joined).
std::vector<std::string> name_words(const std::string_view name) {
    std::vector<std::string> words;
    std::string word;
    const auto end_word = [&] {
        if (!word.empty()) words.push_back(std::move(word));
        word.clear();
    };
    for (std::size_t at = 0; at < name.size();) {
        const char32_t code = next_code(name, at);
        if (code < 0x80 && std::isalnum(static_cast<int>(code))) {
            word += static_cast<char>(std::tolower(static_cast<int>(code)));
        } else if (const char* l = latin(code)) {
            word += l; // ъ, ь: nothing, inside the word
        } else {
            end_word();
        }
    }
    end_word();
    // A halt's or station's mark in front: "о.п.", "пл.", "платформа", "ст.", "рзд.".
    static const std::set<std::string> marks = {"o", "p", "op", "pl", "platforma", "st", "stancija", "rzd", "razezd"};
    while (words.size() > 1 && marks.contains(words.front())) words.erase(words.begin());
    return words;
}

// A file's name without its folder and extension.
std::string file_stem(const std::string_view file) {
    const auto slash = file.find_last_of("/\\");
    auto name = slash == std::string_view::npos ? file : file.substr(slash + 1);
    if (const auto dot = name.rfind('.'); dot != std::string_view::npos && dot > 0) name = name.substr(0, dot);
    return std::string(name);
}

std::string digits_of(const std::string_view key) {
    std::string out;
    for (const char c : key)
        if (c >= '0' && c <= '9') out += c;
    return out;
}

// The name a point is known by (its name's file, else its arrival's first):
// empty for a numbered phrase ("87.wav").
std::string point_key(const SavpeVoicePoint& p) {
    const auto& file = !p.name.empty() ? p.name : p.arrival.empty() ? std::string() : p.arrival.front();
    if (file.empty()) return {};
    auto key = savpe_name_key(file_stem(file));
    if (digits_of(key).size() == key.size()) key.clear();
    return key;
}

bool sound_file(const std::string_view name) {
    const auto dot = name.rfind('.');
    if (dot == std::string_view::npos) return false;
    const auto ext = core::fold_case(name.substr(dot));
    return ext == ".wav" || ext == ".ogg" || ext == ".mp3" || ext == ".flac";
}

// The common phrase a file's name is, by its key.
std::string* own_phrase(SavpePhrases& phrases, const std::string& key) {
    static const std::map<std::string, int> names = {
        {"sledujuschaja", 0}, {"sledujuschajaostanovka", 0}, {"next", 0}, {"nastupna", 0}, {"nastupnazupinka", 0},
        {"dverizakryvajutsja", 1}, {"ostorozhnodverizakryvajutsja", 1}, {"doors", 1}, {"dverizachinjajutsja", 1},
        {"oberezhnodverizachinjajutsja", 1},
        {"dobropozhalovat", 2}, {"welcome", 2}, {"laskavoprosimo", 2},
        {"sovsemiostanovkami", 3}, {"allstops", 3}, {"zusimazupinkami", 3},
        {"konechnaja", 4}, {"terminus", 4}, {"kinceva", 4},
        {"krome", 5}, {"except", 5}, {"krim", 5},
        {"peredkonechnoj", 6}, {"beforeterminus", 6}, {"peredkincevoju", 6},
        {"veschi", 7}, {"belongings", 7}, {"rechi", 7},
        {"sovsemiostanovkamikrome", 8}, {"allstopsexcept", 8}, {"zusimazupinkamikrim", 8},
        {"bezostanovok", 9}, {"nostops", 9}, {"bezzupinok", 9},
        {"sostanovkami", 10}, {"withstops", 10}, {"izzupinkami", 10}, {"zzupinkami", 10}};
    const auto it = names.find(key);
    if (it == names.end()) return nullptr;
    switch (it->second) {
    case 0: return &phrases.next;
    case 1: return &phrases.doors;
    case 2: return &phrases.welcome;
    case 3: return &phrases.all_stops;
    case 4: return &phrases.terminus;
    case 5: return &phrases.except;
    case 6: return &phrases.before_terminus;
    case 7: return &phrases.belongings;
    case 8: return &phrases.all_stops_except;
    case 9: return &phrases.no_stops;
    default: return &phrases.with_stops;
    }
}

// "сл" in front of a name (a whole departure phrase, as the installed lines name them).
constexpr std::string_view departure_mark = "\xD1\x81\xD0\xBB"; // "сл"

// A stop's keys to look its own voice up by: its whole name, however short
// («о.п. ЗИП», testers 2026-12-24), then without its last words
// ("Москва-Сорт-Киевская": "Москва-Сорт", "Москва"), 4 letters at least.
std::vector<std::string> stop_keys(const std::string_view name) {
    std::vector<std::string> keys;
    std::string_view rest = name;
    for (bool whole = true;; whole = false) {
        const auto key = savpe_name_key(rest);
        if (!key.empty() && (whole || key.size() >= 4) && (keys.empty() || keys.back() != key)) keys.push_back(key);
        const auto cut = rest.find_last_of(" -");
        if (cut == std::string_view::npos || cut == 0) break;
        rest = rest.substr(0, cut);
    }
    return keys;
}

} // namespace

std::string savpe_name_key(const std::string_view name) {
    std::string key;
    for (const auto& word : name_words(name)) key += word;
    return key;
}

bool savpe_names_agree(const std::string_view a, const std::string_view b) {
    if (a.empty() || b.empty()) return false;
    const auto da = digits_of(a), db = digits_of(b);
    if (!da.empty() && !db.empty() && da != db) return false;
    if (a == b) return true;
    std::size_t n = 0;
    while (n < a.size() && n < b.size() && a[n] == b[n]) ++n;
    return n >= 4 || (n >= 3 && n == (std::min)(a.size(), b.size()));
}

bool savpe_halt_name(const std::string_view name) {
    return halt_name(std::string(name));
}

void savpe_mark_halts(std::vector<SavpeStop>& stops, const std::vector<std::string>& stations) {
    // The base's names as keys; a stop's key equal to one, or one letter
    // off (the TDB's "Сухордрев" for the base's "Суходрев", "Зерново" and
    // "Зернове") with the same digits, is a station.
    std::vector<std::string> keys;
    for (const auto& s : stations) {
        auto key = savpe_name_key(s);
        if (!key.empty()) keys.push_back(std::move(key));
    }
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    const auto one_off = [](const std::string& a, const std::string& b) {
        if (a.size() < 6 || b.size() < 6 || digits_of(a) != digits_of(b)) return false;
        const std::size_t na = a.size(), nb = b.size();
        if ((na > nb ? na - nb : nb - na) > 1) return false;
        std::size_t i = 0;
        while (i < na && i < nb && a[i] == b[i]) ++i;
        if (na == nb) return a.compare(i + 1, std::string::npos, b, i + 1, std::string::npos) == 0;
        return na > nb ? a.compare(i + 1, std::string::npos, b, i, std::string::npos) == 0
                       : b.compare(i + 1, std::string::npos, a, i, std::string::npos) == 0;
    };
    for (auto& stop : stops) {
        // By its station's name (its name may be a platform's).
        const auto& name = stop.station_name.empty() ? stop.name : stop.station_name;
        if (halt_name(name)) {
            stop.station = false;
            continue;
        }
        if (keys.empty()) {
            stop.station = true;
            continue;
        }
        const auto key = savpe_name_key(name);
        stop.station = std::binary_search(keys.begin(), keys.end(), key) ||
                       std::any_of(keys.begin(), keys.end(), [&](const std::string& k) { return one_off(key, k); });
    }
}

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
        stop.station_name = item.station.empty() ? item.name : item.station;
        stop.name = stop.station_name;
        stop.station = !halt_name(stop.station_name);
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
    // One station stopped at twice, on two of its platforms far apart
    // (Pavlovsk's Ильичёвск-II, its parks Взлётная and Аэропорт; testers
    // 2026-12-21): each by its platform's own name.
    std::map<std::string, std::size_t> times;
    for (const auto& s : stops) ++times[s.name];
    for (auto& s : stops) {
        if (times[s.station_name] < 2 || s.item >= items.size()) continue;
        if (const auto& own = items[s.item].name; !own.empty() && own != s.name) s.name = own;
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
    std::map<std::uint32_t, std::pair<int, int>> odd_votes; // per line: the odd way's votes, the trains that voted
    for (const auto& [key, number] : named) {
        if (key.rfind("mdd_info_r", 0) != 0 || key.size() < 8 || key.compare(key.size() - 7, 7, "_number") != 0) continue;
        const auto route = static_cast<std::uint32_t>(std::strtoul(key.c_str() + 10, nullptr, 10));
        const std::string prefix = "mdd_info_r" + std::to_string(route) + "_" + std::to_string(number) + "_";
        auto& line = lines[route];
        line.route = route;
        line.trains.push_back(number);
        // Its welcome: "добро пожаловать", the last stop, "со всеми
        // остановками"; or a phrase and stops after it (2026-12-22, testers:
        // Pavlovsk's 6061 "welcome, Немцово, welcomeExcept, 726 км, Остров"
        // took Остров for "со всеми остановками"), below.
        const auto* wel = files_of(value(prefix + "wel_sound"));
        if (wel && wel->size() >= 3 && line.welcome.empty()) line.welcome = wel->front();
        if (wel && wel->size() == 3 && line.all_stops.empty()) line.all_stops = wel->back();
        const auto count = value(prefix + "count");
        std::vector<std::string> leaving; // said leaving the stop before (S odd, POS 0)
        const std::size_t first = line.points.size();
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
        // The train's way: its first stop's km to its last's; each stop's
        // next (its arrival phrase names it).
        if (line.points.size() >= first + 2) {
            const float from = line.points[first].km, to = line.points.back().km;
            const int direction = to > from ? 1 : to < from ? -1 : 0;
            for (std::size_t k = first; k < line.points.size(); ++k) line.points[k].direction = direction;
            // An odd train votes for its way, an even one for the other.
            if (direction != 0) {
                auto& [votes, trains] = odd_votes[route];
                votes += number % 2 == 1 ? direction : -direction;
                ++trains;
            }
            for (std::size_t k = first; k + 1 < line.points.size(); ++k) line.points[k].then_km = line.points[k + 1].km;
        }
        // Stops after the welcome's phrase that the train does not stop at:
        // the phrase is "со всеми остановками, кроме" (those it stops at:
        // "со следующими остановками", Moscow's expresses, not taken).
        if (wel && wel->size() > 3 && line.all_stops_except.empty() && line.points.size() >= first + 2) {
            const auto stops_at = [&](const std::string& file) {
                for (std::size_t k = first; k < line.points.size(); ++k) {
                    const auto& p = line.points[k];
                    if (p.name == file || (!p.arrival.empty() && p.arrival.front() == file)) return true;
                }
                return false;
            };
            if (std::none_of(wel->begin() + 3, wel->end(), stops_at)) line.all_stops_except = (*wel)[2];
        }
    }
    std::vector<SavpeVoiceLine> out;
    for (auto& [route, line] : lines) {
        // Most of its trains agreeing (a few may run over a reset of the
        // kilometres, a junction's new count).
        if (const auto it = odd_votes.find(route); it != odd_votes.end()) {
            const auto [votes, trains] = it->second;
            if (trains >= 2 && std::abs(votes) * 3 >= trains) line.odd_direction = votes > 0 ? 1 : -1;
        }
        // Each stop once, by km: the same phrase at the same km the same way
        // to the same next stop counts its trains (match_savpe_voices takes
        // what most of them say).
        const auto key = [](const SavpeVoicePoint& p) { return p.arrival.empty() ? std::string() : p.arrival.front(); };
        std::stable_sort(line.points.begin(), line.points.end(), [&](const auto& a, const auto& b) {
            if (a.km != b.km) return a.km < b.km;
            if (key(a) != key(b)) return key(a) < key(b);
            if (a.direction != b.direction) return a.direction < b.direction;
            return a.then_km < b.then_km;
        });
        std::vector<SavpeVoicePoint> points;
        for (auto& p : line.points) {
            if (!points.empty() && points.back().km == p.km && key(points.back()) == key(p) && points.back().direction == p.direction &&
                points.back().then_km == p.then_km) {
                ++points.back().weight;
                continue;
            }
            points.push_back(std::move(p));
        }
        line.points = std::move(points);
        out.push_back(std::move(line));
    }
    return out;
}

std::vector<std::uint32_t> savpe_announcement_codes(const formats::SoundScript& script) {
    std::map<std::string, std::uint32_t> named;
    for (const auto& [name, value] : script.named_triggers) named[core::fold_case(name)] = value;
    std::set<std::uint32_t> codes;
    for (const auto& [key, value] : named) {
        if (key.rfind("mdd_info_r", 0) != 0) continue;
        if (key.ends_with("_sound")) codes.insert(value); // _S<n>_SOUND, _WEL_SOUND
    }
    return {codes.begin(), codes.end()};
}

std::vector<std::uint32_t> savpe_key_beep_codes(const formats::SoundScript& script) {
    std::set<std::uint32_t> codes;
    for (const auto& group : script.groups)
        for (const auto& stream : group.streams)
            for (const auto& trigger : stream.triggers) {
                if (trigger.kind != formats::SoundTriggerKind::discrete) continue;
                for (const auto& action : trigger.actions)
                    for (const auto& file : action.files)
                        if (core::fold_case(file_stem(file.name)) == "savpe_pick") codes.insert(trigger.code);
            }
    return {codes.begin(), codes.end()};
}

int match_savpe_voices(std::vector<SavpeStop>& stops, const std::vector<SavpeVoiceLine>& lines, const float tolerance,
                       const float name_tolerance) {
    std::vector<std::string> keys;
    std::size_t with_km = 0;
    for (const auto& stop : stops) {
        keys.push_back(savpe_name_key(stop.name));
        if (stop.km >= 0.0f) ++with_km;
    }
    for (auto& stop : stops) {
        stop.voice.clear();
        stop.approach.clear();
        stop.arrival.clear();
        stop.next.clear();
        stop.doors.clear();
        stop.own = false;
    }
    // The line: the most stops agreeing by name, then lying near its points.
    int chosen = -1;
    std::size_t best = 0;
    std::vector<std::string> chosen_keys;
    for (std::size_t l = 0; l < lines.size(); ++l) {
        const auto& points = lines[l].points;
        std::vector<std::string> pk;
        bool named = false;
        for (const auto& p : points) {
            pk.push_back(point_key(p));
            named = named || !pk.back().empty();
        }
        std::size_t agree = 0, near = 0;
        for (std::size_t i = 0; i < stops.size(); ++i) {
            if (stops[i].km < 0.0f) continue;
            bool by_name = false, close = false;
            for (std::size_t j = 0; j < points.size(); ++j) {
                const float d = std::abs(points[j].km - stops[i].km);
                if (d <= name_tolerance && savpe_names_agree(pk[j], keys[i])) by_name = true;
                if (d <= tolerance) close = true;
            }
            agree += by_name ? 1 : 0;
            near += by_name || close ? 1 : 0;
        }
        // Numbered phrases alone: a few stops near them by chance (another
        // line on the same numbers of km) are not a fit.
        const bool fits = named ? agree >= 2 : near >= 3 || (near >= 2 && near == with_km);
        const std::size_t score = 2 * agree + near;
        if (fits && score > best) {
            best = score;
            chosen = static_cast<int>(l);
            chosen_keys = std::move(pk);
        }
    }
    if (chosen < 0) return -1;
    const auto& line = lines[static_cast<std::size_t>(chosen)];
    const auto& points = line.points;
    const int direction = savpe_direction(stops);
    // The route's stop a km is at: the nearest within name_tolerance, else none (stops.size()).
    const auto stop_at = [&](const float km) {
        std::size_t at = stops.size();
        for (std::size_t k = 0; k < stops.size(); ++k)
            if (stops[k].km >= 0.0f && std::abs(stops[k].km - km) <= name_tolerance &&
                (at == stops.size() || std::abs(stops[k].km - km) < std::abs(stops[at].km - km)))
                at = k;
        return at;
    };
    for (std::size_t i = 0; i < stops.size(); ++i) {
        auto& stop = stops[i];
        if (stop.km < 0.0f) continue;
        std::vector<const SavpeVoicePoint*> found;
        for (std::size_t j = 0; j < points.size(); ++j)
            if (std::abs(points[j].km - stop.km) <= name_tolerance && savpe_names_agree(chosen_keys[j], keys[i])) found.push_back(&points[j]);
        if (found.empty()) {
            // By km alone: not a point named as another stop of the route.
            for (std::size_t j = 0; j < points.size(); ++j) {
                if (std::abs(points[j].km - stop.km) > tolerance) continue;
                bool elsewhere = false;
                for (std::size_t k = 0; k < stops.size() && !chosen_keys[j].empty() && !elsewhere; ++k)
                    elsewhere = k != i && savpe_names_agree(chosen_keys[j], keys[k]);
                if (!elsewhere) found.push_back(&points[j]);
            }
            // A line of parts: a name to make the announcements of, first.
            if (line.made_of_parts() && std::any_of(found.begin(), found.end(), [](const auto* p) { return !p->name.empty(); }))
                std::erase_if(found, [](const auto* p) { return p->name.empty(); });
        }
        // The trains going the route's way. With none of them, another
        // way's train's numbered phrases are not said: each says its own
        // way's stops ("…, следующая …"; testers 2026-12-17, Chernyshevsk:
        // the express to Chernyshevsk spoke on the way from it). Its one
        // file named by the stop, the name alone, still is.
        if (direction != 0 && std::any_of(found.begin(), found.end(), [&](const auto* p) { return p->direction == direction || p->direction == 0; }))
            std::erase_if(found, [&](const auto* p) { return p->direction != direction && p->direction != 0; });
        else if (direction != 0 && !line.made_of_parts())
            std::erase_if(found, [&](const auto* p) { return p->direction != direction && p->direction != 0 && point_key(*p).empty(); });
        // The phrase most trains have, the nearest of equals. An arrival
        // phrase saying more than the stop's name (of parts: the name,
        // "следующая" and the next one's, or "конечная"; numbered: the
        // Moscow line's do the same) names its train's next stop: only a
        // train's whose next stop is the route's next (testers 2026-12-17:
        // another train's goes by a stop or turns back). One file named by
        // the stop (line 33's "Зеньково.wav") is its name alone.
        const auto better = [&](const SavpeVoicePoint* q, const SavpeVoicePoint* than) {
            return !than || q->weight > than->weight ||
                   (q->weight == than->weight && std::abs(q->km - stop.km) < std::abs(than->km - stop.km));
        };
        const auto names_next = [&](const SavpeVoicePoint* q) {
            if (q->arrival.size() == 1 && !point_key(*q).empty()) return true;
            if (i + 1 == stops.size()) return q->then_km < 0.0f;
            return q->then_km >= 0.0f && stop_at(q->then_km) == i + 1;
        };
        const SavpeVoicePoint* p = nullptr;
        const SavpeVoicePoint* a = nullptr;
        for (const auto* q : found) {
            if (better(q, p)) p = q;
            if (names_next(q) && better(q, a)) a = q;
        }
        if (!p) continue;
        stop.voice = p->name;
        stop.approach = p->approach;
        if (a) stop.arrival = a->arrival;
        // "Следующая" and "двери закрываются" in the voice of its name.
        if (p->approach.size() >= 3) {
            stop.next = p->approach.front();
            stop.doors = p->approach.back();
        }
    }
    return chosen;
}

void savpe_keep_existing(std::vector<SavpeVoiceLine>& lines, const std::function<bool(const std::string&)>& exists) {
    std::map<std::string, bool> known;
    const auto there = [&](const std::string& file) -> bool {
        if (const auto it = known.find(file); it != known.end()) return it->second;
        return known[file] = exists(file);
    };
    const auto whole = [&](std::vector<std::string>& files) {
        if (!std::all_of(files.begin(), files.end(), there)) files.clear();
    };
    for (auto& line : lines) {
        for (auto* f : {&line.next, &line.doors, &line.welcome, &line.all_stops, &line.terminus, &line.all_stops_except})
            if (!f->empty() && !there(*f)) f->clear();
        for (auto& p : line.points) {
            if (!p.name.empty() && !there(p.name)) p.name.clear();
            whole(p.approach);
            whole(p.arrival);
        }
        std::erase_if(line.points, [](const SavpeVoicePoint& p) { return p.name.empty() && p.approach.empty() && p.arrival.empty(); });
    }
}

SavpePhrases savpe_line_phrases(const SavpeVoiceLine& line) {
    return {.next = line.next,
            .doors = line.doors,
            .welcome = line.welcome,
            .all_stops = line.all_stops,
            .terminus = line.terminus,
            .all_stops_except = line.all_stops_except};
}

std::vector<std::string> savpe_own_voice_folders(const std::string_view route_folder) {
    std::vector<std::string> out = {"SOUND/OPENRTS/SAVPE"};
    if (!route_folder.empty()) {
        out.push_back("ROUTES/" + std::string(route_folder) + "/SOUND/SAVPE");
        out.push_back("SOUND/OPENRTS/SAVPE/" + std::string(route_folder));
    }
    return out;
}

void savpe_add_own_voices(SavpeOwnVoices& own, const std::vector<std::string>& files) {
    for (const auto& path : files) {
        const auto slash = path.find_last_of("/\\");
        const std::string_view name = slash == std::string::npos ? std::string_view(path) : std::string_view(path).substr(slash + 1);
        if (!sound_file(name)) continue;
        const auto stem = file_stem(name);
        if (auto* phrase = own_phrase(own.phrases, savpe_name_key(stem))) {
            *phrase = path;
            continue;
        }
        const auto folded = core::fold_case(stem);
        const auto same = std::find_if(own.files.begin(), own.files.end(), [&](const auto& f) { return core::fold_case(f.first) == folded; });
        if (same != own.files.end()) same->second = path;
        else own.files.emplace_back(stem, path);
    }
}

std::size_t savpe_apply_own_voices(std::vector<SavpeStop>& stops, const SavpeOwnVoices& own) {
    // The names' files and the "сл" ones by their keys (a name beginning
    // with "сл", Слюдянка, is in both: its own key, and the rest's).
    std::map<std::string, std::string> names, departures;
    for (const auto& [stem, path] : own.files) {
        names.emplace(savpe_name_key(stem), path);
        const auto folded = core::fold_case(stem);
        if (folded.starts_with(departure_mark) && folded.size() > departure_mark.size())
            departures.emplace(savpe_name_key(std::string_view(stem).substr(departure_mark.size())), path);
    }
    std::size_t given = 0;
    for (auto& stop : stops) {
        std::string voice, departure;
        for (const auto& key : stop_keys(stop.name)) {
            if (const auto it = names.find(key); voice.empty() && it != names.end()) voice = it->second;
            if (const auto it = departures.find(key); departure.empty() && it != departures.end()) departure = it->second;
        }
        if (voice.empty() && departure.empty()) continue;
        stop.voice = voice;
        stop.approach.clear();
        if (!departure.empty()) stop.approach.push_back(departure);
        stop.arrival.clear();
        stop.next = own.phrases.next;
        stop.doors = own.phrases.doors;
        stop.own = true;
        ++given;
    }
    return given;
}

std::string savpe_voice_file_name(const std::string_view stop_name) {
    std::string name(stop_name);
    const auto trim = [&] {
        while (!name.empty() && (name.front() == ' ' || name.front() == '.')) name.erase(name.begin());
        while (!name.empty() && (name.back() == ' ' || name.back() == '.')) name.pop_back();
    };
    trim();
    for (bool cut = true; cut;) {
        cut = false;
        const auto folded = core::fold_case(name);
        for (const char* mark : {"о.п.", "о. п.", "о.п ", "оп ", "пл.", "платформа ", "ст.", "станция ", "рзд.", "разъезд "}) {
            const std::string_view m = mark;
            // Only a mark with more after it (a name of its own, "Пл.140км.").
            if (folded.starts_with(m) && folded.size() > m.size()) {
                name.erase(0, m.size()); // fold_case keeps the bytes' count of Cyrillic letters
                trim();
                cut = true;
                break;
            }
        }
    }
    std::string out;
    for (const char c : name)
        if (!std::strchr("\\/:*?\"<>|", c)) out += c;
    return out + ".wav";
}

SavpeVoicing savpe_voice_stops(std::vector<SavpeStop>& stops, const std::vector<SavpeVoiceLine>& lines,
                               const std::optional<core::VirtualPath>& script_folder, const core::Vfs& vfs, const std::string_view route_folder) {
    SavpeVoicing out;
    // The installed files as the VFS's paths, those there alone (an
    // installation may lack some: the Moscow line's names, testers
    // 2026-12-17); the lines keep their order (out.line indexes `lines`).
    auto there = lines;
    if (script_folder) {
        const auto full = [&](std::string& file) {
            if (file.empty()) return;
            if (const auto path = script_folder->resolve(file)) file = path->str();
        };
        for (auto& line : there) {
            for (auto* f : {&line.next, &line.doors, &line.welcome, &line.all_stops, &line.terminus, &line.all_stops_except}) full(*f);
            for (auto& p : line.points) {
                full(p.name);
                for (auto& f : p.approach) full(f);
                for (auto& f : p.arrival) full(f);
            }
        }
        savpe_keep_existing(there, [&](const std::string& file) {
            const auto path = core::VirtualPath::parse(file);
            return path && vfs.exists(*path);
        });
    }
    out.line = match_savpe_voices(stops, there);
    if (out.line >= 0) out.phrases = savpe_line_phrases(there[static_cast<std::size_t>(out.line)]);
    // The own voices, over the installed ones.
    SavpeOwnVoices own;
    for (const auto& folder : savpe_own_voice_folders(route_folder)) {
        const auto path = core::VirtualPath::parse(folder);
        if (!path || !vfs.is_directory(*path)) continue;
        std::vector<std::string> files;
        for (const auto& entry : vfs.list(*path))
            if (!entry.directory) files.push_back(entry.path.str());
        savpe_add_own_voices(own, files);
    }
    out.own_files = own.files.size();
    for (const auto* f : {&own.phrases.next, &own.phrases.doors, &own.phrases.welcome, &own.phrases.all_stops, &own.phrases.terminus,
                          &own.phrases.except, &own.phrases.before_terminus, &own.phrases.belongings, &own.phrases.all_stops_except,
                          &own.phrases.no_stops, &own.phrases.with_stops})
        out.own_files += f->empty() ? 0 : 1;
    out.own = savpe_apply_own_voices(stops, own);
    const auto over = [](std::string& phrase, const std::string& mine) {
        if (!mine.empty()) phrase = mine;
    };
    over(out.phrases.next, own.phrases.next);
    over(out.phrases.doors, own.phrases.doors);
    over(out.phrases.welcome, own.phrases.welcome);
    over(out.phrases.all_stops, own.phrases.all_stops);
    over(out.phrases.terminus, own.phrases.terminus);
    over(out.phrases.except, own.phrases.except);
    over(out.phrases.before_terminus, own.phrases.before_terminus);
    over(out.phrases.belongings, own.phrases.belongings);
    over(out.phrases.all_stops_except, own.phrases.all_stops_except);
    over(out.phrases.no_stops, own.phrases.no_stops);
    over(out.phrases.with_stops, own.phrases.with_stops);
    for (const auto& stop : stops) out.installed += stop.voiced() && !stop.own ? 1 : 0;
    return out;
}

std::string SavpeTrainRecording::folder() const {
    const std::string* first = !welcome.empty() ? &welcome.front() : nullptr;
    for (std::size_t i = 0; !first && i < stops.size(); ++i)
        first = !stops[i].approach.empty() ? &stops[i].approach.front() : !stops[i].arrival.empty() ? &stops[i].arrival.front() : nullptr;
    if (!first) return {};
    const auto slash = first->find_last_of("/\\");
    return slash == std::string::npos ? std::string() : first->substr(0, slash);
}

std::vector<SavpeTrainRecording> savpe_train_recordings(const formats::SoundScript& script) {
    std::map<std::string, std::uint32_t> named;
    for (const auto& [name, value] : script.named_triggers) named[core::fold_case(name)] = value;
    // A discrete code's files (its first PlayOneShot), as savpe_voice_lines.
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
    std::vector<SavpeTrainRecording> out;
    for (const auto& [key, number] : named) {
        if (key.rfind("mdd_info_r", 0) != 0 || key.size() < 8 || key.compare(key.size() - 7, 7, "_number") != 0) continue;
        SavpeTrainRecording recording;
        recording.route = static_cast<std::uint32_t>(std::strtoul(key.c_str() + 10, nullptr, 10));
        recording.number = number;
        const std::string prefix = "mdd_info_r" + std::to_string(recording.route) + "_" + std::to_string(number) + "_";
        bool whole = true;
        if (const auto wel = value(prefix + "wel_sound"); wel >= 0) {
            const auto* f = files_of(wel);
            whole = whole && f && f->size() == 1;
            if (f) recording.welcome = *f;
        }
        // What is said leaving, entry by entry, since the last arrival; the
        // row of arrivals being read.
        std::vector<std::vector<std::string>> leaving;
        std::optional<SavpeRecordedStop> row;
        const auto count = value(prefix + "count");
        for (long long s = 1; s <= count; ++s) {
            const auto* f = files_of(value(prefix + "s" + std::to_string(s) + "_sound"));
            whole = whole && f && f->size() == 1;
            if (!f) continue;
            if (value(prefix + "s" + std::to_string(s) + "_pos") <= 0) {
                if (row) {
                    recording.stops.push_back(std::move(*row));
                    row.reset();
                }
                leaving.push_back(*f);
                continue;
            }
            const auto km = static_cast<float>(value(prefix + "s" + std::to_string(s) + "_pos")) / 10.0f;
            if (row) {
                // On the way: the row goes on to the stop.
                row->arrival.insert(row->arrival.end(), f->begin(), f->end());
                row->km = km;
                continue;
            }
            row.emplace();
            row->km = km;
            row->arrival = *f;
            // Before the first stop: all but the last leaving entry are the
            // welcome's (6452 has no _WEL_SOUND: its 1.wav).
            std::size_t k = 0;
            if (recording.stops.empty())
                for (; k + 1 < leaving.size(); ++k) recording.welcome.insert(recording.welcome.end(), leaving[k].begin(), leaving[k].end());
            for (; k < leaving.size(); ++k) row->approach.insert(row->approach.end(), leaving[k].begin(), leaving[k].end());
            leaving.clear();
        }
        if (row) recording.stops.push_back(std::move(*row));
        if (recording.stops.empty()) continue;
        recording.whole = whole;
        out.push_back(std::move(recording));
    }
    return out;
}

SavpeRecordingFit savpe_fit_recording(const SavpeTrainRecording& recording, const std::vector<SavpeStop>& stops, const std::vector<double>& along,
                                      const std::vector<std::uint8_t>& stopping, const float tolerance) {
    SavpeRecordingFit fit;
    const std::size_t n = stops.size();
    fit.at.assign(n, -1);
    if (recording.stops.empty() || n < 2 || along.size() < n || stopping.size() < n) return fit;
    // Each stop's km; one without (a station off the line's count) from
    // the two known around it by the metres along, or the nearest two.
    std::vector<double> km(n, -1.0);
    std::vector<std::size_t> known;
    for (std::size_t i = 0; i < n; ++i)
        if (stops[i].km >= 0.0f) {
            km[i] = stops[i].km;
            known.push_back(i);
        }
    if (known.size() < 2) return fit;
    for (std::size_t i = 0; i < n; ++i) {
        if (km[i] >= 0.0) continue;
        const auto upper = std::upper_bound(known.begin(), known.end(), i);
        std::size_t a = 0, b = 0;
        if (upper == known.begin()) {
            a = known[0];
            b = known[1];
        } else if (upper == known.end()) {
            a = known[known.size() - 2];
            b = known.back();
        } else {
            a = *(upper - 1);
            b = *upper;
        }
        const double span = along[b] - along[a];
        km[i] = std::abs(span) < 1.0 ? km[a] : km[a] + (along[i] - along[a]) * (km[b] - km[a]) / span;
    }
    // The timetable's way: its first stop to its last.
    std::size_t first = n, last = n;
    for (std::size_t i = 0; i < n; ++i)
        if (stopping[i]) {
            if (first == n) first = i;
            last = i;
        }
    if (first == n || first == last) return fit;
    const double way = km[last] - km[first];
    if (std::abs(way) < 0.01) return fit;
    const double direction = way > 0.0 ? 1.0 : -1.0;
    // Their way by most of their steps: a line's km count can change on the
    // way (Новокузнецк's trains go from 386.5 km of one line to 11.4 km of
    // another).
    double theirs = recording.stops.back().km - km[first];
    if (recording.stops.size() >= 2) {
        int up = 0, down = 0;
        for (std::size_t r = 1; r < recording.stops.size(); ++r) {
            const float d = recording.stops[r].km - recording.stops[r - 1].km;
            if (d > 0.0f) ++up;
            else if (d < 0.0f) ++down;
        }
        theirs = up > down ? 1.0 : down > up ? -1.0 : recording.stops.back().km - recording.stops.front().km;
    }
    if (theirs * direction <= 0.0) return fit;
    bool same = true;
    // Each recorded stop its platform: the nearest within the tolerance,
    // after the one before.
    std::size_t from = 0;
    for (std::size_t r = 0; r < recording.stops.size(); ++r) {
        const double k = recording.stops[r].km;
        std::size_t best = n;
        double nearest = tolerance;
        for (std::size_t i = from; i < n; ++i)
            if (const double d = std::abs(km[i] - k); d <= nearest) {
                best = i;
                nearest = d;
            }
        if (best < n) {
            fit.at[best] = static_cast<int>(r);
            from = best + 1;
            continue;
        }
        // No platform there: let be on the timetable's way, else they run beyond it.
        if ((k - km[first]) * direction > 0.0 && (km[last] - k) * direction > -tolerance) ++fit.no_platform;
        else same = false;
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (fit.at[i] < 0) {
            if (stopping[i] && i > first) fit.unrecorded.push_back(stops[i].name);
            continue;
        }
        // They stop at its first stop (they start before it) or beyond its last.
        if (i <= first || i > last) same = false;
        else if (!stopping[i]) fit.passed.push_back(stops[i].name);
    }
    if (fit.at[last] != static_cast<int>(recording.stops.size()) - 1) same = false;
    fit.way = same;
    return fit;
}

void savpe_apply_recording(std::vector<SavpeStop>& stops, const SavpeTrainRecording& recording, const SavpeRecordingFit& fit) {
    for (std::size_t i = 0; i < stops.size() && i < fit.at.size(); ++i) {
        if (fit.at[i] < 0 || static_cast<std::size_t>(fit.at[i]) >= recording.stops.size()) continue;
        const auto& r = recording.stops[static_cast<std::size_t>(fit.at[i])];
        auto& stop = stops[i];
        stop.voice.clear();
        stop.next.clear();
        stop.doors.clear();
        stop.own = false;
        stop.approach = r.approach;
        stop.arrival = r.arrival;
    }
}

SavpeDevice::SavpeDevice(std::vector<SavpeStop> stops, std::vector<double> along, SavpePhrases phrases)
    : stops_(std::move(stops)), along_(std::move(along)), phrases_(std::move(phrases)) {
    along_.resize(stops_.size(), 0.0);
    arrived_.assign(stops_.size(), 0);
    departed_.assign(stops_.size(), 0);
    stood_.assign(stops_.size(), 0);
    told_.assign(stops_.size(), 0);
}

SavpeDevice::SavpeDevice(std::vector<SavpeStop> stops, std::vector<double> along, const SavpeVoiceLine* line)
    : SavpeDevice(std::move(stops), std::move(along), line ? savpe_line_phrases(*line) : SavpePhrases{}) {}

std::optional<std::size_t> SavpeDevice::next_stop() const noexcept {
    for (std::size_t i = 0; i < stops_.size(); ++i)
        if (!arrived_[i]) return i;
    return std::nullopt;
}

SavpeAllStops savpe_all_stops_files(const SavpePhrases& phrases, const std::vector<SavpeStop>& left_out) {
    SavpeAllStops out;
    if (left_out.empty()) {
        if (!phrases.all_stops.empty()) out.files.push_back(phrases.all_stops);
        return out;
    }
    // "Со всеми остановками" and "кроме", else the two in one recording.
    const bool joined = !phrases.all_stops_except.empty() && (phrases.except.empty() || phrases.all_stops.empty());
    if (phrases.all_stops.empty() && !joined) return out;
    out.except_missing = !joined && phrases.except.empty();
    for (const auto& stop : left_out)
        if (stop.voice.empty()) out.silent.push_back(stop.name);
    if (out.said_alone()) {
        if (!phrases.all_stops.empty()) out.files.push_back(phrases.all_stops);
        return out;
    }
    if (joined) {
        out.files.push_back(phrases.all_stops_except);
    } else {
        out.files.push_back(phrases.all_stops);
        out.files.push_back(phrases.except);
    }
    for (const auto& stop : left_out) out.files.push_back(stop.voice);
    return out;
}

SavpeAllStops savpe_stops_files(const SavpePhrases& phrases, const std::vector<SavpeStop>& left_out, const std::vector<SavpeStop>& made,
                                const bool express) {
    if (left_out.size() <= made.size()) return savpe_all_stops_files(phrases, left_out);
    std::vector<std::string> silent_made;
    for (const auto& stop : made)
        if (stop.voice.empty()) silent_made.push_back(stop.name);
    const auto name_made = [&](SavpeAllStops& out) {
        for (const auto& stop : made) out.files.push_back(stop.voice);
    };
    SavpeAllStops out;
    // An express: "с остановками" and the stops it makes.
    if (express && !made.empty() && !phrases.with_stops.empty() && silent_made.empty()) {
        out.form = SavpeStopsForm::with_stops;
        out.files.push_back(phrases.with_stops);
        name_made(out);
        return out;
    }
    // "Без остановок", "кроме" and the stops it makes (none: alone).
    if (!phrases.no_stops.empty() && (made.empty() || (!phrases.except.empty() && silent_made.empty()))) {
        out.form = SavpeStopsForm::no_stops;
        out.files.push_back(phrases.no_stops);
        if (!made.empty()) {
            out.files.push_back(phrases.except);
            name_made(out);
        }
    } else {
        out = savpe_all_stops_files(phrases, left_out);
    }
    // What kept it from the form wanted.
    out.with_stops_missing = express && !made.empty() && phrases.with_stops.empty();
    out.no_stops_missing = phrases.no_stops.empty();
    out.silent_made = std::move(silent_made);
    return out;
}

std::vector<std::string> SavpeDevice::welcome_files() const {
    // "Добро пожаловать, поезд следует до" the last stop's name, "со всеми
    // остановками" (", кроме" the stops its timetable leaves out); a
    // train's own recording of it as it is.
    if (!stops_.empty() && !phrases_.welcome_whole.empty()) return phrases_.welcome_whole;
    if (stops_.empty() || phrases_.welcome.empty() || stops_.back().voice.empty()) return {};
    std::vector<std::string> out{phrases_.welcome, stops_.back().voice};
    // The stops it makes between its first and its last.
    std::vector<SavpeStop> made;
    if (stops_.size() > 2) made.assign(stops_.begin() + 1, stops_.end() - 1);
    for (auto& f : savpe_stops_files(phrases_, left_out_, made, express_).files) out.push_back(std::move(f));
    return out;
}

std::vector<std::string> SavpeDevice::departure_files(const std::size_t next) const {
    if (next >= stops_.size()) return {};
    const auto& stop = stops_[next];
    if (!stop.approach.empty()) return stop.approach;
    if (stop.voice.empty()) return {};
    std::vector<std::string> out;
    if (const auto& n = stop.next.empty() ? phrases_.next : stop.next; !n.empty()) out.push_back(n);
    out.push_back(stop.voice);
    if (const auto& d = stop.doors.empty() ? phrases_.doors : stop.doors; !d.empty()) out.push_back(d);
    return out;
}

std::vector<std::string> SavpeDevice::arrival_files(const std::size_t i) const {
    if (i >= stops_.size()) return {};
    const auto& stop = stops_[i];
    if (stop.voice.empty()) return stop.arrival;
    if (i + 1 == stops_.size()) {
        // The last: "перед конечной", its name, "конечная", "вещи" (each but the name optional).
        std::vector<std::string> out;
        for (const auto* f : {&phrases_.before_terminus, &stop.voice, &phrases_.terminus, &phrases_.belongings})
            if (!f->empty()) out.push_back(*f);
        return out;
    }
    std::vector<std::string> out{stop.voice};
    if (const auto& following = stops_[i + 1]; !following.voice.empty()) {
        // "Следующая" in the voice that says the next name.
        const auto& n = !following.next.empty() ? following.next : !stop.next.empty() ? stop.next : phrases_.next;
        if (!n.empty()) {
            out.push_back(n);
            out.push_back(following.voice);
        }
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

void SavpeDevice::set_power(const bool on) noexcept {
    if (on == powered_) return;
    powered_ = on;
    started_ = false;
    // Switched on again it says the next stop anew on ПУСК.
    std::fill(told_.begin(), told_.end(), std::uint8_t{0});
    standing_at_.reset();
    standing_ = 0.0f;
}

void SavpeReckoning::on_path(const double along, const double moved) noexcept {
    // Which way its metres go when it moves forward (a reverse point turns it).
    if (at_ && std::abs(moved) > 1.0e-3 && std::abs(along - *at_) > 1.0e-3) sign_ = (along - *at_) * moved > 0.0 ? 1 : -1;
    at_ = along;
    off_ = 0.0;
}

std::optional<double> SavpeReckoning::off_path(const double moved, const std::vector<SavpeBeside>& beside) {
    if (!at_) {
        // Never on its path: the farthest place right beside either end.
        for (const auto& b : beside)
            if (b.off <= near && (!at_ || b.along > *at_)) at_ = b.along;
        off_ = 0.0;
        return at_;
    }
    *at_ += sign_ * moved;
    off_ += std::abs(moved);
    const SavpeBeside* best = nullptr;
    for (const auto& b : beside) {
        if (b.front != front_leads() || b.off > beside_reach || std::abs(b.along - *at_) > agrees_within) continue;
        if (!best || std::abs(b.along - *at_) < std::abs(best->along - *at_)) best = &b;
    }
    if (best) {
        at_ = best->along;
        off_ = 0.0;
    } else if (off_ > lost_after) {
        at_.reset();
        off_ = 0.0;
    }
    return at_;
}

bool SavpeDevice::at_stop(const std::size_t i, const double at) const noexcept {
    if (i >= stops_.size() || i >= along_.size()) return false;
    const double length = (std::max)(stops_[i].length, 50.0);
    const double from = along_[i] - length - 20.0 - (i == 0 ? start_reach : 0.0);
    return at >= from && at <= along_[i] + beyond(i);
}

double SavpeDevice::beyond(const std::size_t i) const noexcept {
    if (i + 1 >= along_.size() || i + 1 >= stops_.size()) return passed_beyond;
    // The next stop's reach begins its platform and 20 m before its far end (at_stop).
    const double next_from = along_[i + 1] - (std::max)(stops_[i + 1].length, 50.0) - 20.0;
    return std::clamp(next_from - along_[i], passed_least, passed_beyond);
}

void SavpeDevice::follow_silently(const double at) {
    const std::size_t n = stops_.size();
    for (std::size_t i = 0; i < n; ++i) {
        if (along_[i] - arrival_before <= at) arrived_[i] = 1;
        if (i + 1 < n && along_[i] + beyond(i) < at) {
            arrived_[i] = 1;
            departed_[i + 1] = 1;
            moved_ = true;
        }
    }
}

std::vector<SavpeAnnouncement> SavpeDevice::go() {
    std::vector<SavpeAnnouncement> out;
    if (!powered_ || stops_.empty()) return out;
    const std::size_t n = stops_.size();
    std::optional<std::size_t> here;
    if (place_)
        for (std::size_t i = 0; i < n; ++i)
            if (at_stop(i, *place_)) here = i;
    if (keyed_ && !started_) {
        started_ = true;
        // The first ПУСК: the welcome, unless it stands at the last stop or
        // said it when the train was chosen (then this ПУСК is as any).
        if (!welcomed_) {
            if (!(here && *here + 1 >= n)) {
                welcomed_ = true;
                out.push_back({.kind = SavpeAnnouncement::Kind::welcome, .stop = n - 1, .files = welcome_files()});
            }
            return out;
        }
    }
    // Any other ПУСК starts the screen's count alone: "следующая" comes by
    // the timer (update; testers 2026-12-21, the old one's logic).
    return out;
}

bool SavpeDevice::departure_due(const std::size_t i) const noexcept {
    if (i >= departures_.size() || departures_[i] < 0.0 || !clock_) return true;
    // Seconds left, across midnight either way.
    double left = std::fmod(departures_[i] - *clock_, 86400.0);
    if (left > 43200.0) left -= 86400.0;
    if (left < -43200.0) left += 86400.0;
    return left < departure_lead;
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
            if (i == 0 || along_[i - 1] + beyond(i - 1) < at) departed_[i] = 1;
        }
    }
    place_ = at;
    // The train just chosen (driven by ПУСК): the welcome, standing at a
    // stop before its last (testers 2026-12-21).
    if (std::exchange(choice_, false) && powered_ && !welcomed_ && !moved_ && std::abs(speed) < standing_speed) {
        std::optional<std::size_t> standing_at;
        for (std::size_t i = 0; i < n; ++i)
            if (at_stop(i, at)) standing_at = i;
        if (standing_at && *standing_at + 1 < n) {
            welcomed_ = true;
            started_ = true; // its timer on from now, as after the first ПУСК
            say(SavpeAnnouncement::Kind::welcome, n - 1, welcome_files());
        }
    }
    // Without power, or driven by ПУСК before the first one: on by the
    // place alone, nothing said.
    if (!powered_ || (keyed_ && !started_)) {
        follow_silently(at);
        standing_at_.reset();
        standing_ = 0.0f;
        return out;
    }
    const auto zone = [&](const std::size_t i) { return at_stop(i, at); };
    const float v = std::abs(speed);
    // Arriving: some 200 m before the platform's far end, moving.
    for (std::size_t i = 0; i < n; ++i) {
        if (arrived_[i] || at < along_[i] - arrival_before) continue;
        arrived_[i] = 1;
        if (at <= along_[i] + beyond(i) && v > standing_speed) {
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
        stood_[i] = 1;
    }
    // The welcome's timer is a device's without ПУСК (with it, the first
    // ПУСК says it); the next stop's is both's (testers 2026-12-21, the old
    // one's: 15 s standing, under 15 s to the departure, no pause).
    if (standing_at_) {
        const auto i = *standing_at_;
        if (!keyed_ && !welcomed_ && !moved_ && i + 1 < n && standing_ >= welcome_after) {
            welcomed_ = true;
            say(SavpeAnnouncement::Kind::welcome, n - 1, welcome_files());
        }
        if (i + 1 < n && !departed_[i + 1] && !paused_ && standing_ >= departure_after && departure_due(i)) {
            departed_[i + 1] = 1;
            told_[i + 1] = 1;
            say(SavpeAnnouncement::Kind::departure, i + 1, departure_files(i + 1));
        }
    }
    // Gone by a stop without standing there: the next one is announced past
    // it. Driven by ПУСК, a stop it stood at waits for ПУСК (not pressed
    // there: nothing said, as the real one).
    for (std::size_t i = 0; i + 1 < n; ++i) {
        if (departed_[i + 1] || at <= along_[i] + beyond(i)) continue;
        arrived_[i] = 1;
        departed_[i + 1] = 1;
        moved_ = true;
        if (keyed_ && stood_[i]) continue;
        told_[i + 1] = 1;
        say(SavpeAnnouncement::Kind::departure, i + 1, departure_files(i + 1));
    }
    return out;
}

} // namespace openrts::simulation
