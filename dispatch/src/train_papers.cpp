// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The windows of a train's card that hold its cars and its locomotives, car by
// car (docs/native-signalling-implementation.md, "The card's window"): the
// натурный лист, the cars by their destinations and by their cargo, the
// locomotives with their runs. The server tells them while such a window is
// open (signalling/train_papers.hpp); a dispatcher writes what the game does not know.

#include "sheet_table.hpp"

#include <openrts/dispatch/console.hpp>
#include <openrts/dispatch/line_desk.hpp>
#include <openrts/etsng/etsng.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <map>

#include <imgui.h>

namespace openrts::dispatch {

namespace sg = signalling;
using ui::tr;
using ui::trf;

namespace {

const std::string dash = "\xE2\x80\x94";

std::string or_dash(const std::string& text) { return text.empty() ? dash : text; }

// Tonnes with a tenth, as the language writes them.
std::string tonnes(const double kg) {
    char text[32];
    std::snprintf(text, sizeof text, "%.1f", kg / 1000.0);
    std::string out = text;
    if (ui::ui_language() == ui::UiLanguage::russian) std::ranges::replace(out, '.', ',');
    return out;
}

std::string tonnes_or_dash(const std::int32_t kg) { return kg < 0 ? dash : tonnes(kg); }

std::string kilometres(const double metres) {
    char text[32];
    std::snprintf(text, sizeof text, "%.1f", metres / 1000.0);
    std::string out = text;
    if (ui::ui_language() == ui::UiLanguage::russian) std::ranges::replace(out, '.', ',');
    return out;
}

// A car's kind by the server's word for it (server/train_sheets.hpp, car_kind).
std::string kind_name(const std::string& kind) {
    if (kind == "locomotive") return tr("locomotive (a car's kind)");
    if (kind == "motor") return tr("motor car (a car's kind)");
    if (kind == "tender") return tr("tender (a car's kind)");
    if (kind == "passenger") return tr("passenger (a car's kind)");
    if (kind == "hopper") return tr("hopper (a car's kind)");
    if (kind == "gondola") return tr("gondola (a car's kind)");
    if (kind == "boxcar") return tr("boxcar (a car's kind)");
    if (kind == "tanker") return tr("tank car (a car's kind)");
    if (kind == "flatcar") return tr("flat car (a car's kind)");
    if (kind == "dumpcar") return tr("dump car (a car's kind)");
    if (kind == "isothermic") return tr("refrigerator car (a car's kind)");
    if (kind == "mail") return tr("mail car (a car's kind)");
    return kind;
}

std::string note_of(const sg::PaperCar& car) {
    if (!car.note.empty() || car.action == 0) return car.note;
    const char* what = car.action == 1 ? tr("to be loaded (a car's note)") : tr("to be unloaded (a car's note)");
    return car.tracks.empty() ? std::string(what) : trf("%s, tracks %s", what, car.tracks.c_str());
}

// Where it goes: the station with its ЕСР code before it, where the route's author has given one.
std::string station_of(const sg::PaperCar& car) {
    return car.station_code.empty() || car.destination.empty() ? car.destination : car.station_code + " " + car.destination;
}

// Its cargo in full: of one written by its code the server sends the beginning of its name.
std::string cargo_of(const sg::PaperCar& car) {
    const auto* cargo = etsng::classifier().find(car.code);
    return cargo && sg::car_text(cargo->name) == car.cargo ? std::string(cargo->name) : car.cargo;
}

// Cars counted together: how many, what they carry and weigh, and whether some of that is not known.
struct Sum {
    int cars = 0, loaded = 0, empty = 0;
    double load = 0.0, tare = 0.0;
    bool load_known = true, tare_known = true;
    void add(const sg::PaperCar& car) {
        ++cars;
        if (car.load_kg > 0) ++loaded;
        if (car.load_kg == 0) ++empty;
        if (car.load_kg >= 0) load += car.load_kg;
        else if (car.kind != "passenger" && car.kind != "motor") load_known = false;
        if (car.tare_kg >= 0) tare += car.tare_kg;
        else tare_known = false;
    }
    [[nodiscard]] static std::string text(const double kg, const bool known) {
        if (known) return tonnes(kg);
        return kg > 0.0 ? trf("over %s", tonnes(kg).c_str()) : dash;
    }
    [[nodiscard]] std::string load_text() const { return text(load, load_known); }
    [[nodiscard]] std::string gross_text() const { return text(load + tare, load_known && tare_known); }
};

// The next of a row of controls: beside the last one where it fits, else under it.
void beside(const float width) {
    const float right = ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width;
    if (right <= ImGui::GetWindowPos().x + ImGui::GetWindowSize().x - ImGui::GetStyle().WindowPadding.x) ImGui::SameLine();
}

float button_width(const char* text) { return ImGui::CalcTextSize(text, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f; }

template <std::size_t N> void put(std::array<char, N>& to, const std::string& text) {
    const auto n = std::min(text.size(), N - 1);
    std::copy_n(text.begin(), n, to.begin());
    to[n] = '\0';
}

// Words of the dispatcher's own, or the name of a station of the line from the list beside. True: changed.
template <std::size_t N> bool station_input(const char* id, std::array<char, N>& text, const float width, const sg::Infrastructure& in, bool& entered) {
    ImGui::PushID(id);
    // A long name is seen whole.
    ImGui::SetNextItemWidth(std::clamp(ImGui::CalcTextSize(text.data()).x + ImGui::GetStyle().FramePadding.x * 2.0f + 2.0f, width, width * 2.0f));
    const std::string was = text.data();
    if (ImGui::InputText("##text", text.data(), text.size(), ImGuiInputTextFlags_EnterReturnsTrue)) entered = true;
    ImGui::SameLine(0.0f, 0.0f);
    if (ImGui::BeginCombo("##stations", "", ImGuiComboFlags_NoPreview | ImGuiComboFlags_HeightLarge)) {
        for (const auto& station : in.stations)
            if (ImGui::Selectable(station.name.c_str(), station.name == text.data())) put(text, station.name);
        ImGui::EndCombo();
    }
    ImGui::PopID();
    return was != text.data();
}

constexpr std::array<const char*, sg::car_fields> field_words{"destination", "consignee", "oversize", "dangerous", "note", "cargo"};

const char* field_name(const sg::CarField field) {
    switch (field) {
    case sg::CarField::destination: return tr("Destination station (a car's column)");
    case sg::CarField::consignee: return tr("Consignee (a car's column)");
    case sg::CarField::oversize: return tr("Out of gauge (a car's column)");
    case sg::CarField::dangerous: return tr("Dangerous cargo (a car's column)");
    case sg::CarField::note: return tr("Note (a car's column)");
    case sg::CarField::cargo: return tr("Cargo (a car's column)");
    }
    return "";
}

} // namespace

// Its cars or locomotives as the server told them last; none: nothing to show yet, and why is said.
const sg::TrainPapers* GraphDesk::told_of(const TrainSheet& s, const sg::TrainPapers::Part part) {
    if (!client_.ask_papers || s.facts.id == 0) {
        ImGui::TextDisabled("%s", s.facts.who == TrainFacts::Who::trainer ? tr("the trainer's trains have no cars") : tr("the server does not tell it (a train card)"));
        return nullptr;
    }
    if (s.here) client_.want(s.facts.id, part, ImGui::GetTime());
    const auto* consist = client_.papers(s.facts.id, part);
    if (!consist) ImGui::TextDisabled("%s", s.here ? tr("asked of the server...") : tr("no more on the line"));
    return consist;
}

void GraphDesk::ask(sg::PapersAsk what) {
    if (!client_.ask_papers) return;
    client_.papers_refusal.clear();
    client_.ask_papers(what);
}

// The натурный лист: the train's cars from its head, under the columns and in the order the dispatcher
// among the testers gave (2026-12-27). What the game does not know is written for the cars marked.
void GraphDesk::draw_consist(const TrainSheet& s) {
    const auto* consist = told_of(s, sg::TrainPapers::Part::cars);
    if (!consist) return;
    auto& p = papers_;
    if (p.train != consist->train) {
        p = {};
        p.train = consist->train;
    }
    std::erase_if(p.marked, [&](const std::uint64_t id) { return std::none_of(consist->cars.begin(), consist->cars.end(), [&](const sg::PaperCar& c) { return c.id == id; }); });

    // The train's own: where it is from and to.
    const auto& in = client_.infra();
    const bool may = s.here && client_.link;
    const float letter = ImGui::GetFontSize();
    if (!p.ends_changed) {
        put(p.from, consist->from.empty() ? s.formed : consist->from);
        put(p.to, consist->to.empty() ? s.bound : consist->to);
    }
    bool entered = false;
    ImGui::BeginDisabled(!may);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(tr("Formed at (a train card's column)"));
    ImGui::SameLine();
    if (station_input("##from", p.from, letter * 11.0f, in, entered)) p.ends_changed = true;
    beside(ImGui::CalcTextSize(tr("Bound for (a train card's column)")).x + letter * 14.0f);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(tr("Bound for (a train card's column)"));
    ImGui::SameLine();
    if (station_input("##to", p.to, letter * 11.0f, in, entered)) p.ends_changed = true;
    beside(button_width(tr("Write it down")));
    ImGui::BeginDisabled(!p.ends_changed);
    if (ImGui::Button((std::string(tr("Write it down")) + "##ends").c_str()) || (entered && p.ends_changed)) {
        ask({.train = p.train, .what = sg::PapersAsk::What::write_ends, .from = p.from.data(), .to = p.to.data()});
        p.ends_changed = false;
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();

    Sum all;
    for (const auto& car : consist->cars)
        if (!car.traction) all.add(car);
    std::string summary = trf("Cars %d: loaded %d, empty %d", all.cars, all.loaded, all.empty);
    if (const int untold = sg::cars_load(consist->cars).unknown; untold > 0) summary += trf(", not known %d", untold);
    ui::wrapped_text((summary + trf(". Cargo %s t, with the tare %s t", all.load_text().c_str(), all.gross_text().c_str())).c_str());

    // The code goes with the cargo after the station, as a real sheet has them.
    SheetTable table{.id = "##page_cars", .right = {0, 3, 4}, .freeze = 2};
    table.titles = {tr("No. (a car's column)"),        tr("Car's number (a car's column)"), tr("Kind (a car's column)"),        tr("Cargo's weight, t (a car's column)"), tr("Tare, t (a car's column)"),
                    field_name(sg::CarField::destination), tr("Code (a car's column)"),  field_name(sg::CarField::cargo),      field_name(sg::CarField::consignee),      field_name(sg::CarField::oversize),
                    field_name(sg::CarField::dangerous),   field_name(sg::CarField::note)};
    int number = 0;
    for (const auto& car : consist->cars)
        table.rows.push_back({car.traction ? dash : std::to_string(++number), car.number.empty() && car.traction ? or_dash(car.name) : or_dash(car.number), or_dash(kind_name(car.kind)),
                              tonnes_or_dash(car.load_kg), tonnes_or_dash(car.tare_kg), or_dash(station_of(car)), or_dash(car.code), or_dash(cargo_of(car)), or_dash(car.consignee),
                              or_dash(car.oversize), !car.danger.empty() ? car.danger : car.dangerous ? std::string(tr("yes (dangerous cargo)")) : dash, note_of(car)});
    table.marked = [&](const std::size_t r) { return p.marked.contains(consist->cars[r].id); };
    table.click = [&](const std::size_t r) {
        const auto id = consist->cars[r].id;
        const auto& io = ImGui::GetIO();
        if (io.KeyShift && p.anchor < consist->cars.size()) {
            if (!io.KeyCtrl) p.marked.clear();
            for (std::size_t i = std::min(r, p.anchor); i <= std::max(r, p.anchor); ++i) p.marked.insert(consist->cars[i].id);
            return;
        }
        p.anchor = r;
        const bool only = p.marked.size() == 1 && p.marked.contains(id);
        if (!io.KeyCtrl) p.marked.clear();
        if (io.KeyCtrl && p.marked.contains(id)) p.marked.erase(id);
        else if (!only) p.marked.insert(id);
    };
    // Under the table its own row or two: what is written for the cars marked.
    const auto& style = ImGui::GetStyle();
    const float room = ImGui::GetContentRegionAvail().x;
    const float bar = letter * 13.0f + letter * 18.0f + button_width(tr("Write it down")) + style.ItemSpacing.x * 3.0f;
    // A cargo is chosen from the classifier: while one is typed, those it may be are under it.
    const float choice = p.field == sg::CarField::cargo && p.text[0] != '\0' ? (ImGui::GetTextLineHeight() + style.CellPadding.y * 2.0f) * 8.0f : 0.0f;
    const float under = (ImGui::GetFrameHeightWithSpacing()) * (room > bar ? 2.0f : room > letter * 32.0f ? 3.0f : 4.0f) + style.ItemSpacing.y +
                        (choice > 0.0f ? choice + style.ItemSpacing.y : 0.0f) + (client_.papers_refusal.empty() ? 0.0f : ImGui::GetTextLineHeightWithSpacing() * 2.0f);
    // As large as its table, where the screen has the room, and as the table grows by what comes and what
    // is written; once the dispatcher has given it a size of his own, that one stays.
    const ImVec2 now = ImGui::GetWindowSize();
    if (fit_consist_ || (std::abs(now.x - fitted_.x) < 1.5f && std::abs(now.y - fitted_.y) < 1.5f)) {
        const ImVec2 whole = sheet_table_size(table);
        const float high = ImGui::GetCursorPosY() + whole.y + under + style.WindowPadding.y + style.ItemSpacing.y;
        // Past the screen's bottom edge it is moved up: the list of cargoes has its room there too.
        const float down = std::min(std::max(letter * 20.0f + choice, work_pos().y + work_size().y - ImGui::GetWindowPos().y - style.ItemSpacing.y), work_size().y - style.ItemSpacing.y * 2.0f);
        const float wide = std::max(whole.x + style.WindowPadding.x * 2.0f, letter * 34.0f) + (high > down ? style.ScrollbarSize : 0.0f);
        const float across = std::max(letter * 24.0f, work_size().x - style.ItemSpacing.x * 2.0f); // past the screen's edge it is moved back
        fitted_ = {std::floor(std::min(wide, across)), std::floor(std::min(high, down))};
        if (fit_consist_ || std::abs(now.x - fitted_.x) >= 1.0f || std::abs(now.y - fitted_.y) >= 1.0f) ImGui::SetWindowSize(fitted_);
        fit_consist_ = false;
    }
    draw_sheet_table(table, {room, std::max(ImGui::GetTextLineHeightWithSpacing() * 4.0f, ImGui::GetContentRegionAvail().y - under)});

    ImGui::BeginDisabled(!may);
    ImGui::AlignTextToFramePadding();
    if (p.marked.empty()) ImGui::TextDisabled("%s", tr("Mark the cars by a click (with Ctrl, Shift: several)"));
    else ImGui::TextUnformatted(trf("Cars marked: %d", static_cast<int>(p.marked.size())).c_str());
    beside(button_width(tr("Mark all")));
    if (ImGui::Button(tr("Mark all")))
        for (const auto& car : consist->cars)
            if (!car.traction) p.marked.insert(car.id);
    beside(button_width(tr("Unmark")));
    if (ImGui::Button(tr("Unmark"))) p.marked.clear();

    ImGui::SetNextItemWidth(letter * 13.0f);
    if (ImGui::BeginCombo("##field", field_name(p.field))) {
        for (std::size_t i = 0; i < sg::car_fields; ++i)
            if (ImGui::Selectable(field_name(static_cast<sg::CarField>(i)), p.field == static_cast<sg::CarField>(i)) && p.field != static_cast<sg::CarField>(i)) {
                p.field = static_cast<sg::CarField>(i);
                p.text.fill('\0');
            }
        ImGui::EndCombo();
    }
    beside(letter * 18.0f);
    entered = false;
    if (p.field == sg::CarField::destination) (void)station_input("##value", p.text, letter * 16.0f, in, entered);
    else {
        ImGui::SetNextItemWidth(letter * 16.0f);
        entered = ImGui::InputText("##value", p.text.data(), p.text.size(), ImGuiInputTextFlags_EnterReturnsTrue);
    }
    const char* write = p.text[0] == '\0' ? tr("Take it off") : tr("Write it down");
    beside(button_width(write));
    ImGui::BeginDisabled(p.marked.empty());
    if (ImGui::Button((std::string(write) + "##cars").c_str()) || (entered && !p.marked.empty())) write_cars(p.field, p.text.data());
    ImGui::EndDisabled();
    if (choice > 0.0f) draw_cargo_choice(choice, may);
    ImGui::EndDisabled();
    draw_refusal();
}

void GraphDesk::write_cars(const sg::CarField field, std::string text) {
    sg::PapersAsk what{.train = papers_.train, .what = sg::PapersAsk::What::write_cars, .ids = {papers_.marked.begin(), papers_.marked.end()}, .field = field, .text = std::move(text)};
    if (const auto* cargo = field == sg::CarField::cargo ? etsng::classifier().typed(what.text) : nullptr) {
        what.code = cargo->code;
        what.text = sg::car_text(cargo->name); // what an older server keeps
    }
    ask(std::move(what));
}

// The classifier's cargoes for what is typed, the best first; one clicked is written for the cars marked.
void GraphDesk::draw_cargo_choice(const float height, const bool may) {
    auto& p = papers_;
    const bool other_words = p.found_for != p.text.data();
    if (other_words) {
        p.found_for = p.text.data();
        p.found = etsng::classifier().search(p.found_for);
    }
    if (p.found.empty()) {
        ImGui::TextDisabled("%s", tr("not in the classifier (a cargo)"));
        return;
    }
    constexpr std::size_t most = 100; // rows: more of them is a word too common to look through
    const float letter = ImGui::GetFontSize();
    const float room = ImGui::GetContentRegionAvail().x;
    const float code = ImGui::CalcTextSize("000000").x + 1.0f, group = std::min(letter * 16.0f, room * 0.35f);
    if (!ImGui::BeginTable("##cargo_choice", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoSavedSettings, {room, height})) return;
    if (other_words) ImGui::SetScrollY(0.0f); // the best ones are at the top
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(tr("Code (a car's column)"), ImGuiTableColumnFlags_WidthFixed, code);
    ImGui::TableSetupColumn(field_name(sg::CarField::cargo), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn(tr("Group (of cargoes)"), ImGuiTableColumnFlags_WidthFixed, group);
    ImGui::TableHeadersRow();
    const etsng::Cargo* chosen = nullptr;
    const auto text = [](const std::string_view words) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(words.data(), words.data() + words.size());
        ImGui::PopTextWrapPos();
    };
    for (std::size_t i = 0; i < p.found.size() && i < most; ++i) {
        const auto& cargo = *p.found[i];
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        const ImVec2 at = ImGui::GetCursorPos();
        ImGui::TableSetColumnIndex(1);
        const float name_width = ImGui::GetContentRegionAvail().x;
        const auto tall = [](const std::string_view words, const float width) { return ImGui::CalcTextSize(words.data(), words.data() + words.size(), false, width).y; };
        const float high = std::max({ImGui::GetTextLineHeight(), tall(cargo.name, name_width), tall(cargo.group, group)});
        ImGui::TableSetColumnIndex(0);
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::Selectable("##cargo", false, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap, {0.0f, high})) chosen = &cargo;
        ImGui::PopID();
        ImGui::SetCursorPos(at);
        text(cargo.code);
        ImGui::TableSetColumnIndex(1);
        text(cargo.name);
        ImGui::TableSetColumnIndex(2);
        text(cargo.group);
    }
    if (p.found.size() > most) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(1);
        ImGui::TextDisabled("%s", trf("and %d more", static_cast<int>(p.found.size() - most)).c_str());
    }
    ImGui::EndTable();
    if (!chosen || !may) return;
    put(p.text, std::string(chosen->code));
    if (!p.marked.empty()) write_cars(sg::CarField::cargo, std::string(chosen->code));
}

void GraphDesk::draw_refusal() {
    if (client_.papers_refusal.empty()) return;
    ImGui::PushStyleColor(ImGuiCol_Text, tone_colour(Tone::error));
    ui::wrapped_text(client_.papers_refusal.c_str());
    ImGui::PopStyleColor();
}

// The same cars by where they go.
void GraphDesk::draw_destinations(const TrainSheet& s, const ImVec2 room) {
    const auto* consist = told_of(s, sg::TrainPapers::Part::cars);
    if (!consist) return;
    std::vector<std::string> order; // as they come from the head; those of no destination last
    std::map<std::string, Sum> sums;
    std::map<std::string, std::string> coded; // a station's code: its name as the first car has it, however the others write it
    Sum all;
    for (const auto& car : consist->cars) {
        if (car.traction) continue;
        const auto station = car.station_code.empty() ? station_of(car) : coded.try_emplace(car.station_code, station_of(car)).first->second;
        if (!station.empty() && !sums.contains(station)) order.push_back(station);
        sums[station].add(car);
        all.add(car);
    }
    if (sums.contains({})) order.emplace_back();
    SheetTable table{.id = "##page_destinations", .right = {1, 2, 3}, .total = true};
    table.titles = {field_name(sg::CarField::destination), tr("Cars (of a sum)"), tr("Cargo's weight, t (a car's column)"), tr("With the tare, t (of a sum)")};
    for (const auto& name : order) {
        const auto& sum = sums[name];
        table.rows.push_back({name.empty() ? std::string(tr("not given (a destination)")) : name, std::to_string(sum.cars), sum.load_text(), sum.gross_text()});
    }
    table.rows.push_back({tr("All (of a sum)"), std::to_string(all.cars), all.load_text(), all.gross_text()});
    draw_sheet_table(table, room);
}

// And by what they carry.
void GraphDesk::draw_cargo(const TrainSheet& s, const ImVec2 room) {
    const auto* consist = told_of(s, sg::TrainPapers::Part::cars);
    if (!consist) return;
    // By the classifier's groups, both as they come from the head; those of several groups and those of no code last.
    struct Cargo {
        std::string key, code, name;
        Sum sum;
    };
    struct Group {
        std::string name;
        std::vector<Cargo> cargoes;
        Sum sum;
    };
    const std::string other = tr("other (a group of cargoes)"), uncoded = tr("without a code (cargoes)");
    std::vector<Group> groups;
    Sum all, empty;
    for (const auto& car : consist->cars) {
        if (car.traction) continue;
        all.add(car);
        if (car.cargo.empty() && car.load_kg == 0) {
            empty.add(car);
            continue;
        }
        std::string name(etsng::classifier().group_of(car.code).value_or(other));
        if (name.empty()) name = uncoded;
        auto group = std::find_if(groups.begin(), groups.end(), [&](const Group& g) { return g.name == name; });
        if (group == groups.end()) {
            groups.push_back({.name = name, .cargoes = {}, .sum = {}});
            group = std::prev(groups.end());
        }
        group->sum.add(car);
        const std::string cargo_name = car.cargo.empty() ? std::string(tr("not given (a cargo)")) : cargo_of(car), key = car.code.empty() ? cargo_name : car.code;
        auto cargo = std::find_if(group->cargoes.begin(), group->cargoes.end(), [&](const Cargo& c) { return c.key == key; });
        if (cargo == group->cargoes.end()) {
            group->cargoes.push_back({.key = key, .code = car.code, .name = cargo_name, .sum = {}});
            cargo = std::prev(group->cargoes.end());
        }
        cargo->sum.add(car);
        // One code under two names, the game's and the classifier's: by the classifier's.
        if (const auto* known = cargo->name == cargo_name ? nullptr : etsng::classifier().find(car.code)) cargo->name = known->name;
    }
    std::stable_sort(groups.begin(), groups.end(), [&](const Group& a, const Group& b) {
        const auto place = [&](const Group& g) { return g.name == uncoded ? 2 : g.name == other ? 1 : 0; };
        return place(a) < place(b);
    });
    SheetTable table{.id = "##page_cargo", .right = {2, 3, 4}, .total = true};
    table.titles = {tr("Code (a car's column)"), field_name(sg::CarField::cargo), tr("Cars (of a sum)"), tr("Cargo's weight, t (a car's column)"), tr("With the tare, t (of a sum)")};
    const auto row = [&](const std::string& code, const std::string& name, const Sum& sum) {
        table.rows.push_back({code, name, std::to_string(sum.cars), sum.load_text(), sum.gross_text()});
    };
    for (const auto& group : groups) {
        table.heads.push_back(table.rows.size());
        row({}, group.name, group.sum);
        for (const auto& cargo : group.cargoes) row(or_dash(cargo.code), cargo.name, cargo.sum);
    }
    if (empty.cars > 0) row({}, tr("empty (cars)"), empty);
    row({}, tr("All (of a sum)"), all);
    draw_sheet_table(table, room);
}

// Its locomotives: their depots, written here, and what each has run in this session.
void GraphDesk::draw_locomotives(const TrainSheet& s, const ImVec2 room) {
    const auto* consist = told_of(s, sg::TrainPapers::Part::locos);
    if (!consist) return;
    auto& p = loco_papers_;
    if (p.train != consist->train) {
        p = {};
        p.train = consist->train;
    }
    if (consist->locos.empty()) {
        ImGui::TextDisabled("%s", tr("the train has no locomotive"));
        return;
    }
    const auto chosen = std::find_if(consist->locos.begin(), consist->locos.end(), [&](const sg::PaperLoco& l) { return l.id == p.chosen; });
    const auto& loco = chosen == consist->locos.end() ? consist->locos.front() : *chosen;
    SheetTable table{.id = "##page_loco", .right = {2}};
    table.titles = {tr("Series, number (a train card's column)"), tr("Home depot (a train card's row)"), tr("Run in the session, km")};
    for (const auto& l : consist->locos) table.rows.push_back({or_dash(l.name), or_dash(l.depot), kilometres(static_cast<double>(l.metres))});
    if (consist->locos.size() > 1) {
        table.marked = [&](const std::size_t r) { return consist->locos[r].id == loco.id; };
        table.click = [&](const std::size_t r) { p.chosen = consist->locos[r].id; };
    }
    draw_sheet_table(table, {room.x, room.y * 0.4f});

    const float letter = ImGui::GetFontSize();
    ImGui::BeginDisabled(!s.here || !client_.link);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(tr("Home depot (a train card's row)"));
    ImGui::SameLine();
    if (p.depot_of != loco.id || p.depot_known != loco.depot) { // another one's, or written since
        p.depot_of = loco.id;
        p.depot_known = loco.depot;
        put(p.depot, loco.depot);
    }
    ImGui::SetNextItemWidth(letter * 11.0f);
    const bool entered = ImGui::InputText("##depot", p.depot.data(), p.depot.size(), ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    const bool one = ImGui::Button((std::string(tr("Write it down")) + "##depot").c_str()) || entered;
    bool every = false;
    if (consist->locos.size() > 1) {
        ImGui::SameLine();
        every = ImGui::Button(tr("For all of them"));
    }
    ImGui::EndDisabled();
    if (one || every) {
        sg::PapersAsk what{.train = p.train, .what = sg::PapersAsk::What::write_depot, .text = p.depot.data()};
        for (const auto& l : consist->locos)
            if (every || l.id == loco.id) what.ids.push_back(l.id);
        ask(std::move(what));
    }
    draw_refusal();

    ImGui::Spacing();
    ui::wrapped_text(consist->locos.size() > 1 ? trf("Runs in the session: %s", loco.name.c_str()).c_str() : tr("Runs in the session"));
    if (loco.trips.empty()) {
        ImGui::TextDisabled("%s", tr("none yet (runs)"));
        return;
    }
    const std::int64_t start = client_.hello().start_s;
    const auto clock = [&](const std::int64_t seconds) {
        const std::int64_t total = start + seconds;
        char text[16];
        std::snprintf(text, sizeof text, "%02d:%02d", static_cast<int>(total / 3600 % 24), static_cast<int>(total / 60 % 60));
        return std::string(text);
    };
    SheetTable trips{.id = "##page_trips", .right = {5}};
    trips.titles = {tr("Train (of a run)"), tr("From (of a run)"), tr("Set out (of a run)"), tr("To (of a run)"), tr("Came (of a run)"), tr("km (of a run)")};
    // The latest first.
    for (auto t = loco.trips.rbegin(); t != loco.trips.rend(); ++t)
        trips.rows.push_back({or_dash(t->number), or_dash(t->from), clock(t->start_s), or_dash(t->to), t->to.empty() ? dash : clock(t->end_s), kilometres(t->metres)});
    draw_sheet_table(trips, {room.x, room.y * 0.5f});
}

// A capture's script (GraphDesk::perform): graph.paper.<...>
bool GraphDesk::perform_papers(const std::string& action) {
    constexpr std::string_view start = "graph.paper.";
    if (!action.starts_with(start)) return false;
    const std::string what = action.substr(start.size());
    const auto colon = what.find(':');
    const std::string word = what.substr(0, colon), rest = colon == std::string::npos ? std::string() : what.substr(colon + 1);
    const auto page = pages_[static_cast<std::size_t>(word == "depot" ? SheetPage::locomotive : SheetPage::consist)];
    const auto* facts = client_.facts_of(page.empty() ? sheet_ : page);
    if (!facts || facts->id == 0) return true;
    if (word == "mark") {
        // graph.paper.mark:<from>-<to>, the cars by their numbers in the list
        const auto* consist = client_.papers(facts->id, sg::TrainPapers::Part::cars);
        const int from = std::atoi(rest.c_str());
        const auto line = rest.find('-');
        const int to = line == std::string::npos ? from : std::atoi(rest.c_str() + line + 1);
        papers_.train = facts->id;
        papers_.marked.clear();
        int number = 0;
        if (consist)
            for (const auto& car : consist->cars)
                if (!car.traction && ++number >= from && number <= to) papers_.marked.insert(car.id);
    } else if (word == "ends") {
        const auto bar = rest.find('|');
        ask({.train = facts->id, .what = sg::PapersAsk::What::write_ends, .from = rest.substr(0, bar), .to = bar == std::string::npos ? std::string() : rest.substr(bar + 1)});
    } else if (word == "depot") {
        sg::PapersAsk depot{.train = facts->id, .what = sg::PapersAsk::What::write_depot, .text = rest};
        if (const auto* consist = client_.papers(facts->id, sg::TrainPapers::Part::locos))
            for (const auto& l : consist->locos) depot.ids.push_back(l.id);
        ask(std::move(depot));
    } else if (const auto field = std::find(field_words.begin(), field_words.end(), word); field != field_words.end()) {
        // graph.paper.<destination, consignee, oversize, dangerous, note or cargo>:<words>, for the cars marked; a cargo's code is its cargo
        papers_.train = facts->id;
        write_cars(static_cast<sg::CarField>(field - field_words.begin()), rest);
    } else if (word == "find") {
        // graph.paper.find:<words>, a cargo typed
        papers_.train = facts->id;
        papers_.field = sg::CarField::cargo;
        put(papers_.text, rest);
    }
    return true;
}

} // namespace openrts::dispatch
