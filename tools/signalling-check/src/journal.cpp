// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "journal.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <vector>

#include <openrts/core/json5.hpp>
#include <openrts/core/core.hpp>
#include <openrts/signalling/canonical.hpp>
#include <openrts/signalling/state.hpp>

namespace openrts::tools {

namespace {

namespace sg = signalling;
namespace canon = sg::canon;
using core::json5::Value;

using Words = std::map<std::string, const char*, std::less<>>;

std::string word(const Words& words, const std::string& key) {
    const auto it = words.find(key);
    return it == words.end() ? key : std::string(it->second);
}

const Words& differences() {
    static const Words w{{"permission", "один открыт, другой закрыт"}, {"speed", "другая скорость"}, {"next", "другое о следующем светофоре"}, {"lamps", "другие огни"}};
    return w;
}
const Words& causes() {
    static const Words w{{"hand", "показание задано в игре вручную"},
                         {"off_stretch", "проходного нет ни на одном перегоне openRTS"},
                         {"automatic", "карта оставила светофор автоматическим"},
                         {"direction", "перегон работает в другую сторону или меняет направление"},
                         {"unit", "светофор игры не последовал"},
                         {"way", "для игры стрелки ведут не туда"},
                         {"occupancy", "один видит поезд, другой нет"},
                         {"no_lamp", "на мачте карты нет таких огней"},
                         {"lamp_unknown", "openRTS не знает об огне мачты"},
                         {"no_next", "openRTS не знает следующего светофора"},
                         {"next_other", "следующие светофоры разные"},
                         {"next", "расхождение идёт от следующего светофора"},
                         {"rule", "видят одно, показывают разное"}};
    return w;
}
const Words& kinds() {
    static const Words w{{"entry", "входной"}, {"exit", "выходной"}, {"route", "маршрутный"}, {"shunt", "маневровый"}, {"block", "проходной"}};
    return w;
}

// "Y* Y stripe" -> "жёлтый мигающий, жёлтый, зелёная полоса".
std::string lamps(const std::string& text) {
    static const Words w{{"R", "красный"}, {"Y", "жёлтый"}, {"G", "зелёный"}, {"W", "белый"}, {"B", "синий"}, {"stripe", "зелёная полоса"}, {"-", "не горит"}};
    std::istringstream in(text);
    std::string out;
    for (std::string one; in >> one;) {
        const bool flashing = one.size() > 1 && one.back() == '*';
        if (flashing) one.pop_back();
        out += (out.empty() ? "" : ", ") + word(w, one) + (flashing ? " мигающий" : "");
    }
    return out;
}

std::string text(const Value* v, const std::string_view key) {
    return v ? canon::string(v->find(key)) : std::string();
}
long long whole(const Value* v, const std::string_view key) {
    return v ? static_cast<long long>(canon::integer(v->find(key))) : 0;
}
const std::vector<Value>& list(const Value* v, const std::string_view key) {
    static const std::vector<Value> none;
    const auto* found = v ? v->find(key) : nullptr;
    return found && found->is_array() ? found->items : none;
}

struct Case {
    Value value;
    double seconds = -1.0;
    std::string how;
};

std::string place(const Value& c) {
    return text(&c, "station") + ", " + text(&c, "signal");
}

// openRTS's own half played again: the group's snapshot read, the signal's aspect in it.
void snapshot_word(const std::filesystem::path& journal, const Case& c, const sg::Infrastructure* in) {
    auto file = journal;
    file.replace_filename(core::utf8_path(core::path_text(journal.stem()) + "-group" + std::to_string(whole(&c.value, "group")) + ".json5"));
    std::ifstream f(file, std::ios::binary);
    if (!f) return;
    std::printf("Снимок          %s", core::path_text(file.filename()).c_str());
    if (!in) {
        std::printf(" (проверить: добавь --root и --route)\n");
        return;
    }
    std::ostringstream bytes;
    bytes << f.rdbuf();
    const auto parsed = core::json5::parse(bytes.str());
    const auto* world = parsed.ok() ? parsed.value->find("world") : nullptr;
    const auto* state = world ? world->find("state") : nullptr;
    if (!state) {
        std::printf(": не читается\n");
        return;
    }
    if (const auto infra = canon::string(parsed.value->find("infra")); infra != in->hash) {
        std::printf(": схема путей другая (другая карта или версия openRTS)\n");
        return;
    }
    sg::State restored;
    if (const auto error = sg::state_from(*state, *in, restored); !error.empty()) {
        std::printf(": %s\n", error.c_str());
        return;
    }
    const auto key = text(&c.value, "key");
    const auto at = std::find_if(in->signals.begin(), in->signals.end(), [&](const auto& s) { return s.key == key; });
    if (at == in->signals.end() || key.empty()) {
        std::printf(": такого светофора нет\n");
        return;
    }
    // The snapshot is the group's first case's: the others' signals may stand otherwise in it.
    const auto now = canon::string(state->find("signals") ? state->find("signals")->find(key) ? state->find("signals")->find(key)->find("shown") : nullptr : nullptr, "red");
    std::printf(": восстановлен, такт %lld; светофор в нём — %s (в журнале %s)\n", static_cast<long long>(restored.tick), now.c_str(),
                text(c.value.find("native"), "aspect").c_str());
}

void card(const std::filesystem::path& journal, const Case& c, const sg::Infrastructure* in) {
    const auto& v = c.value;
    const auto* game = v.find("game");
    const auto* native = v.find("native");
    std::printf("\nСлучай %lld (группа %lld), %s, ", whole(&v, "case"), whole(&v, "group"), text(&v, "time").c_str());
    if (c.seconds < 0.0) std::printf("не кончился");
    else std::printf("%.0f с%s", c.seconds, c.how == "same" ? ", потом сошлись" : c.how == "changed" ? ", потом другая пара" : ", до остановки");
    std::printf("\n%s (%s)\n", place(v).c_str(), word(kinds(), text(&v, "kind")).c_str());
    std::printf("Расхождение     %s\nПричина         %s\n", word(differences(), text(&v, "difference")).c_str(), word(causes(), text(&v, "cause")).c_str());
    std::printf("Огни карты      %s\nОгни openRTS    %s\n", lamps(text(game, "lights")).c_str(), lamps(text(native, "lights")).c_str());
    // By which rule of the aspect table (signalling/data/cis/aspects.json5); a journal before 2026-12-31 has none.
    if (const auto rule = text(native, "rule"); !rule.empty()) {
        const auto mast = text(native, "mast_rule");
        std::printf("Правило openRTS %s%s\n", rule.c_str(), mast.empty() ? "" : (", линзы: " + mast).c_str());
    }
    if (const auto* next = native ? native->find("next") : nullptr; next && next->is_object())
        std::printf("Следующий, openRTS   %s: %s\n", text(next, "signal").c_str(), text(next, "aspect").c_str());
    else std::printf("Следующий, openRTS   не известен\n");
    for (const auto& unit : list(game, "units")) {
        std::printf("Светофор карты  блок %lld, %s, %s", whole(&unit, "unit"), text(&unit, "mode").c_str(), text(&unit, "aspect").c_str());
        if (const auto* next = unit.find("next"); next && next->is_object()) {
            const auto name = text(next, "signal");
            std::printf("; следующий %s: %s", name.empty() ? ("блок " + std::to_string(whole(next, "unit"))).c_str() : name.c_str(), text(next, "aspect").c_str());
        }
        std::printf("\n");
        for (const auto& head : list(&unit, "heads"))
            std::printf("  %-28s state %lld, draw %lld; видит: route_set %lld, block_state %lld, enabled %lld\n", text(&head, "type").c_str(), whole(&head, "state"),
                        whole(&head, "draw"), whole(&head, "route_set"), whole(&head, "block_state"), whole(&head, "enabled"));
    }
    if (const auto* route = v.find("route"); route && route->is_object()) {
        std::printf("Маршрут         %s, %s; стрелки", text(route, "name").c_str(), text(route, "phase").c_str());
        for (const auto& s : list(route, "switches")) {
            const auto wanted = text(&s, "wanted"), position = text(&s, "position");
            std::printf(" %s%s%s", text(&s, "number").c_str(), wanted == "minus" ? "-" : "+", wanted == position ? "" : (" (лежит " + position + ")").c_str());
        }
        std::printf("\n");
    }
    if (const auto& sections = list(&v, "sections"); !sections.empty()) {
        std::printf("Участки        ");
        for (const auto& s : sections) {
            const auto train = text(&s, "train");
            std::printf(" %s:%s%s", text(&s, "name").c_str(), text(&s, "state") == "free" ? "свободен" : text(&s, "state") == "occupied" ? "занят" : "не известно",
                        train.empty() ? "" : ("(" + train + ")").c_str());
        }
        std::printf("\n");
    }
    if (const auto* d = v.find("direction"); d && d->is_object())
        std::printf("Перегон         %s, путь %s, направление %s%s\n", text(d, "stretch").c_str(), text(d, "track").c_str(),
                    text(d, "runs") == "odd" ? "нечётное" : text(d, "runs") == "even" ? "чётное" : text(d, "runs").c_str(),
                    text(d, "runs") == text(d, "by_default") ? "" : " (по умолчанию другое)");
    snapshot_word(journal, c, in);
}

} // namespace

int journal_report(const std::filesystem::path& file, const std::vector<long long>& wanted, const sg::Infrastructure* in) {
    std::ifstream f(file, std::ios::binary);
    if (!f) {
        std::printf("%s не открывается\n", core::path_text(file).c_str());
        return 1;
    }
    std::vector<Case> cases;
    std::map<long long, std::size_t> by_number;
    Value header;
    std::size_t bad = 0;
    for (std::string line; std::getline(f, line);) {
        if (line.empty()) continue;
        auto parsed = core::json5::parse(line);
        // The last line of a server that was cut off may be a part of one.
        if (!parsed.ok()) {
            ++bad;
            continue;
        }
        auto& v = *parsed.value;
        if (v.find("journal")) header = std::move(v);
        else if (v.find("case")) {
            by_number[whole(&v, "case")] = cases.size();
            cases.push_back({.value = std::move(v)});
        } else if (const auto it = by_number.find(whole(&v, "end")); it != by_number.end()) {
            const auto* seconds = v.find("seconds");
            cases[it->second].seconds = seconds ? seconds->number : 0.0;
            cases[it->second].how = text(&v, "how");
        }
    }
    if (!header.is_object()) {
        std::printf("%s: это не журнал сравнения\n", core::path_text(file).c_str());
        return 1;
    }
    if (!wanted.empty()) {
        int missing = 0;
        for (const auto number : wanted) {
            const auto it = by_number.find(number);
            if (it == by_number.end()) {
                std::printf("\nСлучая %lld в журнале нет\n", number);
                ++missing;
            } else {
                card(file, cases[it->second], in);
            }
        }
        return missing ? 1 : 0;
    }
    std::printf("%s: светофоров %lld, случаев %zu", text(&header, "route").c_str(), whole(&header, "signals"), cases.size());
    if (bad) std::printf(", не прочитано строк %zu", bad);
    std::printf("\n");
    struct Group {
        std::size_t count = 0;
        std::set<std::string> signals;
        double longest = 0.0;
        const Case* first = nullptr;
    };
    std::map<long long, Group> groups;
    for (const auto& c : cases) {
        auto& g = groups[whole(&c.value, "group")];
        ++g.count;
        g.signals.insert(place(c.value));
        g.longest = (std::max)(g.longest, c.seconds);
        if (!g.first) g.first = &c;
    }
    std::vector<std::pair<long long, const Group*>> order;
    for (const auto& [number, g] : groups) order.emplace_back(number, &g);
    std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.second->count > b.second->count; });
    for (const auto& [number, g] : order) {
        const auto& v = g->first->value;
        std::printf("%5zu  группа %lld, %s%s: карта — %s; openRTS — %s. %s: %s. Светофоров %zu, самый долгий %.0f с; случай %lld: %s\n", g->count, number,
                    word(kinds(), text(&v, "kind")).c_str(), canon::flag(v.find("by_code")) ? " (по коду АЛСН)" : "", lamps(text(v.find("game"), "lights")).c_str(),
                    lamps(text(v.find("native"), "lights")).c_str(), word(differences(), text(&v, "difference")).c_str(), word(causes(), text(&v, "cause")).c_str(),
                    g->signals.size(), g->longest, whole(&v, "case"), place(v).c_str());
    }
    return 0;
}

} // namespace openrts::tools
