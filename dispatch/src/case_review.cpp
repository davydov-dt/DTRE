// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A case of a wrong signal looked at (case_review.hpp).

#include "case_review.hpp"

#include <openrts/dispatch/blocks.hpp>
#include <openrts/dispatch/console.hpp>
#include <openrts/dispatch/why_block.hpp>
#include <openrts/signalling/canonical.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <system_error>
#include <utility>

#include <imgui.h>
#include <imgui_internal.h>

namespace openrts::dispatch {

namespace sg = signalling;
namespace sim = signalling::sim;
using sg::ix;
using ui::tr;
using ui::trf;

namespace {

constexpr int speeds[] = {1, 2, 5, 10, 20};
constexpr int max_ticks_per_frame = 40; // of a frame's time: a slow computer plays slower, it does not stop

[[nodiscard]] Tone tone_of(const sg::ReviewEvent::Kind kind) {
    using K = sg::ReviewEvent::Kind;
    switch (kind) {
    case K::difference: return Tone::error;
    case K::same: return Tone::ok;
    case K::command: return Tone::info;
    case K::setting: return Tone::info;
    case K::clock: return Tone::warn;
    default: return Tone::normal;
    }
}

// One letter of a mast's lenses, as UTF-8, and the count of its colour in a picture.
struct Lens {
    const char* letter;
    int steady, flashing;
};
// The picture on the mast's own lenses, top first; what the mast has no lens for is put under them.
void on_lenses(const sg::MastLights& lights, std::string& lenses, std::set<int>& lit, std::set<int>& flashing) {
    Lens left[] = {{"К", lights.red, 0}, {"Ж", lights.yellow, lights.yellow_flashing}, {"З", lights.green, lights.green_flashing}, {"Б", lights.white, lights.white_flashing}, {"С", lights.blue, 0}};
    int place = 0;
    for (std::size_t at = 0; at + 1 < lenses.size(); at += 2, ++place) // the letters are two bytes each
        for (auto& lens : left)
            if (lenses.compare(at, 2, lens.letter) == 0 && lens.steady + lens.flashing > 0) {
                if (lens.flashing > 0) --lens.flashing, flashing.insert(place);
                else --lens.steady;
                lit.insert(place);
            }
    for (auto& lens : left)
        for (; lens.steady + lens.flashing > 0; ++place) {
            lenses += lens.letter;
            if (lens.flashing > 0) --lens.flashing, flashing.insert(place);
            else --lens.steady;
            lit.insert(place);
        }
}

bool choice(const char* label, const bool chosen) {
    if (chosen) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool pressed = ImGui::Button(label);
    if (chosen) ImGui::PopStyleColor();
    return pressed;
}

} // namespace

// The session behind the windows: the state of the moment shown, no command goes anywhere.
class CaseReview::Look final : public sg::Session {
public:
    Look(const sim::Line& line, const sg::HistoryPlayer& player) : player_(player) {
        hello_.infra = line.infra;
        hello_.line = line.name;
        hello_.you.user = ~0u; // nobody of the line's
        hello_.you.role = sg::Role::dsp;
        hello_.start_s = player.start_s();
    }
    void tell(const int speed, const bool paused) {
        hello_.start_s = player_.start_s();
        hello_.settings = player_.world().settings();
        queue_.clear();
        queue_.emplace_back(sg::Snapshot{player_.world().state()});
        queue_.emplace_back(sg::Clock{player_.tick(), speed, paused, player_.start_s()});
    }
    [[nodiscard]] const sg::Hello& hello() const override { return hello_; }
    [[nodiscard]] bool connected() const override { return true; }
    std::uint64_t send(sg::CommandBody, std::string, std::uint64_t) override { return 0; }
    void preview(std::uint64_t, const sg::SetRoute&) override {}
    void resync() override {}
    void voice(const sg::VoiceAction&) override {}
    void send_document(sg::Document) override {}
    void mark(sg::GraphMark) override {}
    void poll(std::vector<sg::Message>& out) override {
        for (auto& m : queue_) out.push_back(std::move(m));
        queue_.clear();
    }

private:
    const sg::HistoryPlayer& player_;
    sg::Hello hello_;
    std::vector<sg::Message> queue_;
};

CaseReview::CaseReview(std::shared_ptr<const sim::Line> line, sg::SignalCase one, std::string name, std::string note, std::filesystem::path tests)
    : line_(std::move(line)), case_(std::move(one)), name_(std::move(name)), note_(std::move(note)), tests_(std::move(tests)) {
    only_ = !case_.head.signal.empty();
    reading_ = std::async(std::launch::async, [this, record = case_.history] {
        Ready ready;
        ready.player = std::make_unique<sg::HistoryPlayer>(record);
        ready.list = sg::review(*ready.player, [this] { return stop_.load(); });
        return ready;
    });
}

CaseReview::~CaseReview() {
    stop_ = true;
    if (reading_.valid()) reading_.wait();
    if (making_.valid()) making_.wait();
}

void CaseReview::open_station(const sg::StationId station) {
    if (station == sg::StationId::none || ix(station) >= line_->stations.size() || (desk_ && station == station_)) return;
    station_ = station;
    const auto& view = line_->stations[ix(station)];
    desk_ = std::make_unique<Desk>(*client_, station, view.layout);
    desk_->view_only = true;
    desk_->real_line = !line_->route.empty();
    if (!view.shapes.empty()) desk_->shapes = &view.shapes;
}

void CaseReview::choose(const sg::SignalId signal, const bool with_station) {
    const auto& in = *line_->infra;
    if (signal == sg::SignalId::none || ix(signal) >= in.signals.size()) return;
    signal_ = signal;
    sections_ = sg::signal_sections(in, signal);
    const auto& s = in.at(signal);
    if (with_station) {
        // Of a stretch's signal: the station its trains come to.
        auto station = s.station;
        if (station == sg::StationId::none && s.stretch != sg::StretchId::none) {
            const auto& stretch = in.at(s.stretch);
            station = s.dir > 0 ? stretch.b : stretch.a;
            if (station == sg::StationId::none) station = s.dir > 0 ? stretch.a : stretch.b;
        }
        open_station(station);
    }
    if (desk_) desk_->select({diagram::PickKind::signal, s.station == station_ ? s.name : s.key});
    if (only_) relist();
}

bool CaseReview::listed(const std::size_t event) const {
    const auto& e = list_.events[event];
    using K = sg::ReviewEvent::Kind;
    switch (show_) {
    case Show::all: break;
    case Show::differences:
        if (e.kind != K::difference && e.kind != K::same) return false;
        break;
    case Show::commands:
        if (e.kind != K::command && e.kind != K::setting && e.kind != K::message && e.kind != K::clock) return false;
        break;
    case Show::signals:
        if (e.kind != K::native && e.kind != K::game && e.kind != K::difference && e.kind != K::same) return false;
        break;
    case Show::trains:
        if (e.kind != K::train) return false;
        break;
    }
    return !only_ || sg::concerns(e, signal_, sections_, *line_->infra);
}

void CaseReview::relist() {
    rows_.clear();
    for (std::size_t i = 0; i < list_.events.size(); ++i)
        if (listed(i)) rows_.push_back(i);
    scroll_ = true;
}

void CaseReview::seek(const sg::Tick tick) {
    player_->seek(tick);
    playing_ = false;
    carry_ = 0.0;
    scroll_ = true;
}

void CaseReview::jump(const int way, const bool differences) {
    const auto now = player_->tick();
    const sg::ReviewEvent* found = nullptr;
    const auto fits = [&](const sg::ReviewEvent& e) {
        if (differences && e.kind != sg::ReviewEvent::Kind::difference) return false;
        return way > 0 ? e.tick > now : e.tick < now;
    };
    if (differences) {
        // Of every signal, unless the list is this one's alone.
        for (const auto& e : list_.events)
            if (fits(e) && (!only_ || e.signal == signal_) && (way < 0 || !found)) found = &e;
    } else {
        for (const auto row : rows_)
            if (const auto& e = list_.events[row]; fits(e) && (way < 0 || !found)) found = &e;
    }
    if (!found) return;
    const auto at = *found;
    seek(at.tick);
    if (differences) choose(at.signal, true);
}

void CaseReview::go_on() {
    auto own = std::make_shared<sim::Line>(*line_);
    own->route.clear(); // the trainer's own line from here on
    own->scenario = {};
    GoOn on;
    on.simulator = sim::Simulator::go_on(own, *player_);
    if (station_ != sg::StationId::none) on.station = own->infra->at(station_).name;
    on.from = name_ + ", " + sg::clock_text(player_->tick(), player_->start_s());
    go_on_ = std::move(on);
    playing_ = false;
}

void CaseReview::perform(const std::string& action) {
    const auto colon = action.find(':');
    const std::string what = action.substr(0, colon), rest = colon == std::string::npos ? std::string() : action.substr(colon + 1);
    if (!player_) return;
    const auto& in = *line_->infra;
    const int n = std::atoi(rest.c_str());
    if (what == "seek") seek(player_->begin() + static_cast<sg::Tick>(std::max(0, n)));
    else if (what == "step") seek(n < 0 && player_->tick() < static_cast<sg::Tick>(-n) ? 0 : player_->tick() + static_cast<sg::Tick>(static_cast<std::int64_t>(n)));
    else if (what == "event") jump(n, false);
    else if (what == "difference") jump(n, true);
    else if (what == "case") seek(case_.head.tick);
    else if (what == "signal") choose(in.signal(rest), true);
    else if (what == "station") open_station(in.station(rest));
    else if (what == "only") only_ = n != 0, relist();
    else if (what == "show") show_ = static_cast<Show>(std::clamp(n, 0, 4)), relist();
    else if (what == "speed") speed_ = std::clamp(n, 1, 20);
    else if (what == "play") playing_ = n != 0;
    else if (what == "go_on") go_on();
    else if (what == "why") why_open_ = (n & 1) != 0, why_game_open_ = (n & 2) != 0;
    else if (what == "test") {
        const auto end = rest.find(':');
        test_signal_ = signal_;
        should_ = -1;
        for (std::size_t i = 0; i < sg::case_aspects().size(); ++i)
            if (sg::aspect_key(sg::case_aspects()[i]) == rest.substr(0, end)) should_ = static_cast<int>(i);
        std::snprintf(grounds_, sizeof grounds_, "%s", end == std::string::npos ? "" : rest.substr(end + 1).c_str());
        test_open_ = true;
        make_test();
    }
}

void CaseReview::time_rows() {
    const auto now = player_->tick(), begin = player_->begin(), end = player_->end();
    // The clock, large enough to read; then to and fro.
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s", sg::clock_text(now, player_->start_s(), true).c_str());
    const auto button = [&](const char* label, const bool can) {
        ui::same_line_for(label);
        ImGui::BeginDisabled(!can);
        const bool pressed = ImGui::Button(label);
        ImGui::EndDisabled();
        return pressed;
    };
    if (button(playing_ ? tr("Pause") : tr("Run on"), playing_ || now < end)) playing_ = !playing_;
    if (button(tr("−1 s"), now > begin)) seek(now < begin + sg::ticks_per_second ? begin : now - sg::ticks_per_second);
    if (button(tr("−0.1 s"), now > begin)) seek(now - 1);
    if (button(tr("+0.1 s"), now < end)) seek(now + 1);
    if (button(tr("+1 s"), now < end)) seek(now + sg::ticks_per_second);
    if (button(tr("← event"), now > begin)) jump(-1, false);
    if (button(tr("event →"), now < end)) jump(+1, false);
    if (button(tr("← difference"), now > begin)) jump(-1, true);
    if (button(tr("difference →"), now < end)) jump(+1, true);
    if (!case_.head.signal.empty() && button(tr("To the report"), now != case_.head.tick)) {
        seek(case_.head.tick);
        choose(line_->infra->signal(case_.head.signal), true);
    }
    for (const int s : speeds) {
        const std::string label = "×" + std::to_string(s);
        ui::same_line_for(label.c_str());
        if (choice(label.c_str(), speed_ == s)) speed_ = s;
    }
    // The whole of it: the differences and the report stand on it.
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    ImGui::SetNextItemWidth(width);
    int tenths = static_cast<int>(now - begin);
    if (ImGui::SliderInt("##when", &tenths, 0, std::max(1, static_cast<int>(end - begin)), "", ImGuiSliderFlags_NoInput)) seek(begin + static_cast<sg::Tick>(std::max(0, tenths)));
    const float bottom = ImGui::GetItemRectMax().y;
    auto* draw = ImGui::GetWindowDrawList();
    const auto mark = [&](const sg::Tick tick, const ImU32 colour, const float up) {
        if (end <= begin || tick < begin || tick > end) return;
        const float grab = ImGui::GetStyle().GrabMinSize / 2 + 2.0f;
        const float x = at.x + grab + (width - 2 * grab) * static_cast<float>(tick - begin) / static_cast<float>(end - begin);
        draw->AddRectFilled({x - 1.0f, bottom - up}, {x + 1.0f, bottom}, colour);
    };
    for (const auto& e : list_.events)
        if (e.kind == sg::ReviewEvent::Kind::difference && (!only_ || e.signal == signal_)) mark(e.tick, diagram::colour("error"), 7.0f);
    if (!case_.head.signal.empty()) mark(case_.head.tick, diagram::colour("warn"), 13.0f);
}

void CaseReview::events_part(const float width, const float height) {
    ImGui::BeginChild("##review_events", {width, height}, ImGuiChildFlags_Borders);
    const char* shows[] = {tr("all events"), tr("the differences"), tr("commands and messages"), tr("signals"), tr("trains")};
    ImGui::SetNextItemWidth(std::min(230.0f, ImGui::GetContentRegionAvail().x));
    int which = static_cast<int>(show_);
    if (ImGui::Combo("##show", &which, shows, IM_ARRAYSIZE(shows))) {
        show_ = static_cast<Show>(which);
        relist();
    }
    if (ui::wrapped_checkbox(tr("Only the chosen signal"), &only_)) relist();
    // Among the chosen signal's own events its name is said once, over the list's signal: not in every row.
    const std::string own = only_ && signal_ != sg::SignalId::none ? sg::signal_full_name(*line_->infra, signal_) + ": " : std::string();
    const auto text_of = [&](const sg::ReviewEvent& e) { return e.text.c_str() + (!own.empty() && e.signal == signal_ && e.text.starts_with(own) ? own.size() : 0); };
    // The row of this moment: the last one not after it.
    const auto now = player_->tick();
    const auto after = std::upper_bound(rows_.begin(), rows_.end(), now, [&](const sg::Tick t, const std::size_t row) { return t < list_.events[row].tick; });
    const int current = static_cast<int>(after - rows_.begin()) - 1;
    if (rows_.empty()) ImGui::TextDisabled("%s", tr("nothing here"));
    else if (ImGui::BeginTable("##events", 2, ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("##time");
        ImGui::TableSetupColumn("##text");
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(rows_.size()));
        if (scroll_ && current >= 0) clipper.IncludeItemByIndex(current);
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const auto& e = list_.events[rows_[static_cast<std::size_t>(i)]];
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(i);
                if (ImGui::Selectable(sg::clock_text(e.tick, player_->start_s(), true).c_str(), i == current, ImGuiSelectableFlags_SpanAllColumns)) {
                    seek(e.tick);
                    if (e.signal != sg::SignalId::none) choose(e.signal, true);
                    scroll_ = false;
                    ImGui::PopID();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(text_of(e));
                    clipper.End(); // the list itself may have changed
                    ImGui::EndTable();
                    ImGui::EndChild();
                    return;
                }
                ImGui::PopID();
                if (scroll_ && i == current) {
                    ImGui::SetScrollHereY(0.5f);
                    scroll_ = false;
                }
                ImGui::TableNextColumn();
                const auto tone = tone_of(e.kind);
                const bool later = e.tick > now;
                ImGui::PushStyleColor(ImGuiCol_Text, later ? ImGui::GetColorU32(ImGuiCol_TextDisabled) : tone == Tone::normal ? ImGui::GetColorU32(ImGuiCol_Text) : tone_colour(tone));
                ImGui::TextUnformatted(text_of(e));
                ImGui::PopStyleColor();
            }
        ImGui::EndTable();
    }
    ImGui::EndChild();
}

void CaseReview::signal_part(const Fonts& fonts, const double time, const bool still) {
    const auto& in = *line_->infra;
    ImGui::BeginChild("##review_signal", {0.0f, 0.0f}, ImGuiChildFlags_Borders);
    // Any signal of the line, by its place.
    ImGui::SetNextItemWidth(-FLT_MIN);
    const std::string chosen = signal_ == sg::SignalId::none ? std::string(tr("choose a signal")) : sg::signal_full_name(in, signal_);
    if (ImGui::BeginCombo("##signal", chosen.c_str(), ImGuiComboFlags_HeightLarge)) {
        const auto of_here = [&](const sg::Signal& s) {
            if (s.station != sg::StationId::none) return s.station == station_;
            return s.stretch != sg::StretchId::none && (in.at(s.stretch).a == station_ || in.at(s.stretch).b == station_);
        };
        for (std::size_t i = 0; i < in.signals.size(); ++i) {
            if (!of_here(in.signals[i])) continue;
            const auto id = static_cast<sg::SignalId>(i);
            if (ImGui::Selectable(sg::signal_full_name(in, id).c_str(), id == signal_)) choose(id, false);
        }
        ImGui::EndCombo();
    }
    if (signal_ != sg::SignalId::none) {
        const auto& s = in.at(signal_);
        const auto native = player_->world().state().signals[ix(signal_)].shown;
        const auto* game = player_->game(signal_);
        if (ImGui::BeginTable("##two", 2, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_BordersInnerV)) {
            const auto side = [&](const char* title, const sg::MastLights* lights, const std::string& words) {
                ImGui::TableNextColumn();
                ui::wrapped_hint(title);
                if (lights) {
                    std::string lenses = s.als_only ? std::string() : sg::lenses_shown(in, signal_);
                    std::set<int> lit, flashing;
                    on_lenses(*lights, lenses, lit, flashing);
                    if (!lenses.empty()) {
                        const ImVec2 at = ImGui::GetCursorScreenPos();
                        const auto box = diagram::draw_signal_head(ImGui::GetWindowDrawList(), {at.x + 4.0f, at.y + 2.0f}, lenses, lit, 8.0f, {}, nullptr, IM_COL32_WHITE,
                                                                   IM_COL32(128, 128, 128, 255), flashing, still || static_cast<int>(time * 2.0) % 2 == 0, still);
                        ImGui::Dummy({box.GetWidth(), box.GetHeight() + 6.0f});
                    }
                }
                ui::wrapped_text(words.c_str());
            };
            const auto mine = sg::lights_of(native);
            side(tr("The route's signal, as written down"), game ? &game->lights : nullptr, game ? sg::lights_text(game->lights) : std::string(tr("nothing is written of it")));
            side(tr("openRTS, worked out anew"), &mine, sg::aspect_text(native));
            ImGui::EndTable();
        }
        if (game && !s.als_only) {
            const auto far = sg::difference(game->lights, sg::lights_of(native));
            ImGui::PushStyleColor(ImGuiCol_Text, tone_colour(far == sg::Difference::none ? Tone::ok : Tone::error));
            ui::wrapped_text(far == sg::Difference::none ? tr("the same") : trf("they differ: %s", sg::words_of(far)).c_str());
            ImGui::PopStyleColor();
        }
        const auto why = player_->world().explain(signal_);
        for (const auto& l : why.lines)
            if (l.part == sg::WhyPart::rule) ui::wrapped_text((std::string(sg::part_text(l.part)) + ": " + l.text).c_str());
        // Why each shows that at this moment: the world played again has the field of its tick, so everything is seen;
        // of the route's script, what it went by then.
        {
            Context context;
            context.fonts = &fonts;
            context.time = time;
            context.still = still;
            WhyShown shown{why_open_, {}, {}};
            if (desk_) {
                shown.object = desk_->object_shown();
                shown.can_show = [&](const sg::ObjectRef& object) { return desk_->selected() && desk_->can_show(object); }; // (a block signal is not on it)
            }
            auto conditions = why;
            std::erase_if(conditions.lines, [](const sg::WhyLine& l) { return l.part == sg::WhyPart::rule; }); // said above
            auto blocks = why_blocks(conditions, shown);
            if (game) blocks.push_back(why_block(sg::explain(*game), why_game_open_));
            draw_blocks(blocks, context);
            for (const auto& action : context.actions) {
                if (action == why_toggle) why_open_ = !why_open_;
                else if (action == why_game_toggle) why_game_open_ = !why_game_open_;
                else if (const auto object = why_object(action); object && desk_) desk_->show_object(*object);
            }
        }
        if (s.key == case_.head.signal) {
            if (!case_.head.words.empty()) ui::wrapped_text(trf("Reported: «%s»", case_.head.words.c_str()).c_str());
            if (const auto want = sg::aspect_from(case_.head.expected)) ui::wrapped_text(trf("Expected: %s", sg::aspect_text(*want).c_str()).c_str());
        }
        test_part();
        ImGui::Separator();
    }
    if (desk_) desk_->look_object(fonts, time, still);
    ImGui::EndChild();
}

// --- A test of the moment shown

void CaseReview::make_test() {
    if (making_.valid() || tests_.empty() || signal_ == sg::SignalId::none || should_ < 0 || sg::case_words(grounds_).empty()) return;
    playing_ = false;
    sg::SignalTest test;
    test.expected = sg::case_aspects()[static_cast<std::size_t>(should_)];
    test.grounds = grounds_;
    test.route = case_.head.route;
    test.from = name_;
    if (line_->infra->at(signal_).key == case_.head.signal) test.words = case_.head.words;
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char day[16];
    std::strftime(day, sizeof day, "%Y-%m-%d", &local);
    test.made = day;
    test_said_.clear();
    making_ = std::async(std::launch::async, [record = case_.history, signal = signal_, tick = player_->tick(), test = std::move(test)]() mutable {
        MadeTest made;
        made.error = sg::make_signal_test(record, signal, tick, test);
        made.test = std::move(test);
        return made;
    });
}

void CaseReview::test_made() {
    const auto made = making_.get();
    test_good_ = false;
    if (!made.error.empty()) {
        test_said_ = made.error;
        return;
    }
    // Named by what it is of: «Берёзово-Н-08-00-10»; one of that name there already: with a number.
    std::string name = made.test.station + "-" + made.test.name + "-" + made.test.time;
    for (char& c : name)
        if (static_cast<unsigned char>(c) < 0x80 && !std::isalnum(static_cast<unsigned char>(c)) && c != '.') c = '-';
    std::error_code ec;
    std::filesystem::create_directories(tests_, ec);
    std::filesystem::path file;
    for (int n = 1; n < 1000; ++n) {
        const std::string whole = name + (n == 1 ? "" : "-" + std::to_string(n)) + ".json5";
        file = tests_ / std::filesystem::path(std::u8string(whole.begin(), whole.end()));
        if (!std::filesystem::exists(file, ec)) break;
    }
    file.make_preferred();
    std::ofstream out(file, std::ios::binary);
    out << sg::write_signal_test(made.test);
    out.flush();
    const auto where = file.u8string();
    const std::string path(where.begin(), where.end());
    if (!out) {
        test_said_ = trf("Cannot write %s", path.c_str());
        return;
    }
    test_good_ = true;
    test_said_ = trf("Written: %s", path.c_str());
    if (made.test.shown != made.test.expected)
        test_said_ += "\n" + trf("openRTS shows %s here: the test fails until its rule is mended.", sg::aspect_text(made.test.shown).c_str());
}

void CaseReview::test_part() {
    if (tests_.empty()) return;
    if (std::exchange(test_open_, false)) ImGui::SetNextItemOpen(true);
    if (!ImGui::CollapsingHeader(tr("A test of this moment"))) return;
    if (test_signal_ != signal_) { // what one signal should show is nothing to another's
        test_signal_ = signal_;
        should_ = -1;
        test_said_.clear();
        if (line_->infra->at(signal_).key == case_.head.signal)
            for (std::size_t i = 0; i < sg::case_aspects().size(); ++i)
                if (sg::aspect_key(sg::case_aspects()[i]) == case_.head.expected) should_ = static_cast<int>(i);
    }
    ImGui::TextUnformatted(tr("Should show"));
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##should", should_ < 0 ? "" : sg::aspect_text(sg::case_aspects()[static_cast<std::size_t>(should_)]).c_str(), ImGuiComboFlags_HeightLarge)) {
        for (std::size_t i = 0; i < sg::case_aspects().size(); ++i)
            if (ImGui::Selectable(sg::aspect_text(sg::case_aspects()[i]).c_str(), should_ == static_cast<int>(i))) should_ = static_cast<int>(i);
        ImGui::EndCombo();
    }
    ui::wrapped_text(tr("The grounds: the instruction's place or a railwayman's answer"));
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("##grounds", grounds_, sizeof grounds_);
    const bool making = making_.valid();
    ImGui::BeginDisabled(making || should_ < 0 || sg::case_words(grounds_).empty());
    if (ImGui::Button(making ? tr("It is being made...") : tr("Save the test"))) make_test();
    ImGui::EndDisabled();
    if (!test_said_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, tone_colour(test_good_ ? Tone::ok : Tone::error));
        ui::wrapped_text(test_said_.c_str());
        ImGui::PopStyleColor();
    }
}

bool CaseReview::draw(const Fonts& fonts, const double time, const double dt, const bool still, const bool trainer) {
    if (making_.valid() && making_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) test_made();
    if (reading_.valid() && reading_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto ready = reading_.get();
        player_ = std::move(ready.player);
        list_ = std::move(ready.list);
        session_ = std::make_unique<Look>(*line_, *player_);
        client_ = std::make_unique<Client>(*session_);
        const auto& in = *line_->infra;
        auto signal = in.signal(case_.head.signal);
        if (signal == sg::SignalId::none)
            for (const auto& e : list_.events)
                if (signal == sg::SignalId::none && e.kind == sg::ReviewEvent::Kind::difference) signal = e.signal;
        seek(case_.head.signal.empty() ? player_->end() : case_.head.tick);
        choose(signal, true);
        if (!desk_) open_station(static_cast<sg::StationId>(0));
        relist();
    }
    if (player_ && playing_ && !still) {
        carry_ += std::min(dt, 0.25) * speed_ * sg::ticks_per_second;
        const int n = std::min(static_cast<int>(carry_), max_ticks_per_frame);
        carry_ -= n;
        if (carry_ > max_ticks_per_frame) carry_ = 0.0;
        for (int i = 0; i < n && player_->step(); ++i) {
        }
        if (n > 0) scroll_ = true;
        if (player_->tick() >= player_->end()) playing_ = false;
    }
    if (client_) {
        const auto now = player_->tick() * 64 + static_cast<std::uint64_t>(speed_) + (playing_ ? 32u : 0u);
        if (now != told_) {
            told_ = now;
            session_->tell(speed_, !playing_);
        }
        client_->pump();
    }
    const ImVec2 pos = work_pos(), size = work_size();
    ImGui::SetNextWindowPos({pos.x + size.x * 0.02f, pos.y + size.y * 0.03f}, ImGuiCond_Appearing);
    ImGui::SetNextWindowSize({size.x * 0.96f, size.y * 0.94f}, ImGuiCond_Appearing);
    ImGui::SetNextWindowSizeConstraints({560.0f, 360.0f}, {FLT_MAX, FLT_MAX});
    ImGui::SetNextWindowBgAlpha(1.0f);
    const std::string title = std::string(tr("A look at what has been (view only)")) + ": " + name_ + "###scb_review";
    const bool shown = begin_floating(title.c_str(), &open_, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse);
    focused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (shown) {
        const auto& h = case_.head;
        std::string about = h.route.empty() ? line_->name : h.route;
        if (!h.signal.empty()) about += " · " + h.station + ", " + h.name + " · " + h.time;
        else if (!h.time.empty()) about += " · " + h.time;
        if (!h.words.empty()) about += " · «" + h.words + "»";
        ui::wrapped_text(about.c_str());
        if (!note_.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, tone_colour(Tone::warn));
            ui::wrapped_text(note_.c_str());
            ImGui::PopStyleColor();
        }
        if (!player_) {
            ImGui::TextUnformatted(tr("It is being played through once..."));
        } else {
            if (!list_.same_end) {
                ImGui::PushStyleColor(ImGuiCol_Text, tone_colour(Tone::error));
                ui::wrapped_text(tr("Played again it comes to another state than it had: openRTS's side is not what it was then."));
                ImGui::PopStyleColor();
            }
            time_rows();
            const char* label = tr("Go on in the trainer, a copy");
            if (trainer) {
                ui::same_line_for(label);
                if (ImGui::Button(label)) go_on();
            }
            ui::same_line_if_fits(260.0f);
            ImGui::SetNextItemWidth(std::min(260.0f, ImGui::GetContentRegionAvail().x));
            if (ImGui::BeginCombo("##station", station_ == sg::StationId::none ? "" : line_->infra->at(station_).name.c_str(), ImGuiComboFlags_HeightLarge)) {
                for (std::size_t i = 0; i < line_->stations.size(); ++i)
                    if (ImGui::Selectable(line_->stations[i].name.c_str(), ix(station_) == i)) open_station(static_cast<sg::StationId>(i));
                ImGui::EndCombo();
            }
            const ImVec2 room = ImGui::GetContentRegionAvail();
            const float left = std::clamp(room.x * 0.27f, 200.0f, 480.0f), right = std::clamp(room.x * 0.22f, 200.0f, 380.0f), gap = ImGui::GetStyle().ItemSpacing.x;
            events_part(left, 0.0f);
            ImGui::SameLine();
            ImGui::BeginChild("##review_station", {std::max(120.0f, room.x - left - right - 2 * gap), 0.0f}, ImGuiChildFlags_Borders,
                              ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            if (desk_) {
                desk_->look(fonts, time, still);
                if (const auto& pick = desk_->console.interaction.clicked; pick && pick->kind == diagram::PickKind::signal) choose(line_->infra->signal(desk_->key_of(*pick)), false);
            }
            ImGui::EndChild();
            ImGui::SameLine();
            signal_part(fonts, time, still);
        }
        const auto& io = ImGui::GetIO();
        if (player_ && focused_ && !io.WantTextInput) {
            if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) playing_ = !playing_ && player_->tick() < player_->end();
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) seek(player_->tick() > player_->begin() ? player_->tick() - 1 : player_->begin());
            if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) seek(player_->tick() + 1);
        }
    }
    ImGui::End();
    return open_;
}

} // namespace openrts::dispatch
