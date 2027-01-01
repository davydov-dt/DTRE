// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The workplace of a hump yard's duty officer (hump_desk.hpp): what lies over the diagram, the «Роспуск» window, the
// keys. The sorting list is in sorting_list.cpp, the block console's look in hump_block_desk.cpp.

#include <openrts/dispatch/hump_desk.hpp>

#include "hump_look.hpp"

#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>

#include <imgui.h>
#include <imgui_internal.h>

namespace openrts::dispatch {

namespace sg = signalling;
using sg::ix;
using ui::tr;
using ui::trf;

namespace {

using What = sg::HumpAsk::What;

constexpr double beat_every = 0.3; // seconds: a retarder held is said to be so again (HumpControl lets it go after a second)

ImU32 window_colour() { return ImGui::GetColorU32(ImGuiCol_WindowBg); }

// A text of that size round a point; its box.
ImRect text_at(ImDrawList* list, ImFont* font, const float size, const ImVec2 centre, const ImU32 colour, const std::string& text) {
    const ImVec2 s = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str());
    const ImVec2 p{std::floor(centre.x - s.x / 2), std::floor(centre.y - s.y / 2)};
    list->AddText(font, size, p, colour, text.c_str());
    return {p, {p.x + s.x, p.y + s.y}};
}

// A button that is lit in its colour while it stands pressed.
bool lit_button(const char* label, const bool lit, const ImU32 colour, const ImVec2 size) {
    if (hump_look::on_plates()) return hump_look::key(label, lit, colour, size);
    const ImU32 ground = window_colour();
    if (lit) {
        ImGui::PushStyleColor(ImGuiCol_Button, diagram::mix(colour, ground, 0.35f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, diagram::mix(colour, ground, 0.25f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, diagram::mix(colour, ground, 0.15f));
    }
    const bool pressed = ImGui::Button(label, size);
    if (lit) ImGui::PopStyleColor(3);
    return pressed;
}

ImU32 aspect_colour(const sg::Aspect a) {
    switch (sg::hump_light(a)) {
    case sg::Hump::slow: return diagram::colour("lamp_yellow");
    case sg::Hump::normal: return diagram::colour("lamp_yellow");
    case sg::Hump::fast: return diagram::colour("lamp_green");
    case sg::Hump::back: return diagram::colour("lamp_white");
    default: return diagram::colour("lamp_red");
    }
}

const char* button_text(const sg::Aspect a) {
    switch (sg::hump_light(a)) {
    case sg::Hump::slow: return tr("Slow (a hump signal's button)");
    case sg::Hump::normal: return tr("Normal (a hump signal's button)");
    case sg::Hump::fast: return tr("Fast (a hump signal's button)");
    case sg::Hump::back: return tr("Back (a hump signal's button)");
    default: return tr("Stop (a hump signal's button)");
    }
}

// The part of a line from share `from` of its length to share `to`.
std::vector<diagram::Point> piece_of(const std::vector<diagram::Point>& line, const double from, const double to) {
    double whole = 0.0;
    for (std::size_t i = 1; i < line.size(); ++i) whole += std::hypot(line[i].x - line[i - 1].x, line[i].y - line[i - 1].y);
    const double a = std::clamp(from, 0.0, 1.0) * whole, b = std::clamp(to, 0.0, 1.0) * whole;
    std::vector<diagram::Point> out;
    double done = 0.0;
    for (std::size_t i = 1; i < line.size() && b > a; ++i) {
        const double step = std::hypot(line[i].x - line[i - 1].x, line[i].y - line[i - 1].y);
        const auto at = [&](const double along) {
            const double share = step > 0.0 ? (along - done) / step : 0.0;
            return diagram::Point{line[i - 1].x + (line[i].x - line[i - 1].x) * share, line[i - 1].y + (line[i].y - line[i - 1].y) * share};
        };
        if (a < done + step && b > done) {
            if (out.empty()) out.push_back(at(std::max(a, done)));
            out.push_back(at(std::min(b, done + step)));
        }
        done += step;
    }
    return out;
}

std::string decimal(const std::int32_t hundredths) {
    std::array<char, 24> text{};
    const auto tenths = (hundredths + 5) / 10;
    std::snprintf(text.data(), text.size(), "%d%c%d", tenths / 10, ui::ui_language() == ui::UiLanguage::russian ? ',' : '.', tenths % 10);
    return text.data();
}

// A round gauge: its scale from 0 to 1 over three quarters of the circle, the part to `red` marked.
void gauge(ImDrawList* list, const ImVec2 centre, const float radius, const float value, const float red, const int marks) {
    constexpr float pi = std::numbers::pi_v<float>;
    const float from = pi * 0.75f, sweep = pi * 1.5f;
    const auto on = [&](const float share, const float r) { return ImVec2{centre.x + std::cos(from + sweep * share) * r, centre.y + std::sin(from + sweep * share) * r}; };
    const ImU32 ground = window_colour(), ink = ImGui::GetColorU32(ImGuiCol_Text);
    list->AddCircleFilled(centre, radius, diagram::mix(ink, ground, 0.93f), 48);
    list->PathArcTo(centre, radius - 3.0f, from, from + sweep, 48);
    list->PathStroke(diagram::mix(ink, ground, 0.55f), 0, 2.0f);
    if (red > 0.0f) {
        list->PathArcTo(centre, radius - 3.0f, from, from + sweep * red, 32);
        list->PathStroke(diagram::colour("error"), 0, 4.0f);
    }
    for (int i = 0; i <= marks; ++i) {
        const float share = static_cast<float>(i) / static_cast<float>(marks);
        list->AddLine(on(share, radius - 4.0f), on(share, radius - (i % 5 == 0 ? 12.0f : 8.0f)), diagram::mix(ink, ground, 0.3f), 1.5f);
    }
    const float at = std::clamp(value, 0.0f, 1.0f);
    const ImU32 needle = hump_look::on_plates() ? IM_COL32(196, 32, 24, 255) : diagram::colour("other");
    list->AddLine(on(at, -radius * 0.18f), on(at, radius - 9.0f), needle, 2.5f);
    list->AddCircleFilled(centre, 4.0f, needle, 16);
}

} // namespace

HumpDesk::HumpDesk(Client& client, const sg::Hump& hump, const diagram::Layout& station)
    : desk(client, hump.station, hump_diagram(client.infra(), hump, station).layout), client_(client), hump_(hump), diagram_(hump_diagram(client.infra(), hump, station)), blocks_(hump_blocks(client.infra(), hump, station)) {
    lay_tiles();
    hotkeys_ = hump_hotkeys(hump_);
    desk.for_hump(hump_);
    desk.shapes = &diagram_.shapes;
    desk.console.over = [this](const diagram::Geometry& g, const ImRect& rect, const bool hovered) {
        const bool taken = by_blocks_ ? over_blocks(g, rect, hovered) : over(g, rect, hovered);
        warning_plate(rect);
        return taken;
    };
    desk.console.bar_action = [this](const std::string& action) {
        if (action.starts_with("hump.view:")) view_asked_ = action.substr(10) == tr("block (the hump console's look)");
    };
    held_.assign(hump.brakes.size(), false);
    wanted_ = scripted_ = held_;
    beat_.assign(hump.brakes.size(), -1.0e9);
    aimed_.resize(hump.brakes.size());
}

const sg::HumpView& HumpDesk::seen() const {
    static const sg::HumpView nothing;
    return view ? *view : nothing;
}

bool HumpDesk::live() const { return client_.link && ask && view && desk.commands(); }

bool HumpDesk::raised(const std::size_t brake) const { return brake < seen().brakes.size() && (seen().brakes[brake] & 1) != 0; }
bool HumpDesk::latched(const std::size_t brake) const { return brake < seen().brakes.size() && (seen().brakes[brake] & 2) != 0; }
bool HumpDesk::lowered(const std::size_t brake) const { return brake < seen().brakes.size() && (seen().brakes[brake] & sg::HumpView::lowered) != 0; }

// «II 28–33»: the position and the tracks past it; one before them all: the position alone.
std::string HumpDesk::brake_name(const std::size_t brake) const {
    constexpr std::array<const char*, 5> roman{"I", "II", "III", "IV", "V"};
    const auto& b = hump_.brakes[brake];
    std::string name = b.position >= 1 && b.position <= roman.size() ? roman[b.position - 1u] : std::to_string(b.position);
    if (b.tracks.empty() || b.tracks.size() == hump_.tracks.size()) return name;
    name += " " + hump_.tracks[b.tracks.front()].number;
    if (b.tracks.size() > 1) name += "–" + hump_.tracks[b.tracks.back()].number;
    return name;
}

int HumpDesk::throwing() const {
    const auto& st = client_.state();
    return static_cast<int>(std::count_if(hump_.tree.begin(), hump_.tree.end(), [&](const sg::SwitchId s) { return st.switches[ix(s)].position == sg::Position::moving; }));
}

void HumpDesk::send(const What what, std::string track, const bool on, const std::int32_t brake) {
    if (!live()) return;
    sg::HumpAsk a;
    a.what = what;
    a.track = std::move(track);
    a.on = on;
    a.brake = brake;
    ask(a);
}

// --- The keys

std::vector<HumpHotkey> hump_hotkeys(const sg::Hump& hump) {
    std::vector<HumpHotkey> out;
    for (int d = 0; d <= 9; ++d)
        for (const auto first : {ImGuiKey_0, ImGuiKey_Keypad0}) out.push_back({static_cast<ImGuiKey>(first + d), "hump.key:" + std::to_string(d)});
    for (const auto key : {ImGuiKey_Enter, ImGuiKey_KeypadEnter}) out.push_back({key, "hump.enter"});
    for (const auto key : {ImGuiKey_Backspace, ImGuiKey_Escape}) out.push_back({key, "hump.erase"});
    out.push_back({ImGuiKey_KeypadMultiply, "hump.replace", true});
    out.push_back({ImGuiKey_End, "hump.stop"});
    // The positions down the slope, each by its arrow: the retarder there that a cut is over or comes to.
    for (const auto& [key, position] : {std::pair{ImGuiKey_LeftArrow, 1}, std::pair{ImGuiKey_DownArrow, 2}, std::pair{ImGuiKey_RightArrow, 3}})
        if (std::any_of(hump.brakes.begin(), hump.brakes.end(), [&](const sg::Hump::Brake& b) { return b.position == position; })) out.push_back({key, "hump.position:" + std::to_string(position), true});
    // The retarders before the tracks, in their order; the tracks' own have none.
    auto key = static_cast<int>(ImGuiKey_F9);
    for (std::size_t b = 0; b < hump.brakes.size() && key <= ImGuiKey_F12; ++b)
        if (hump.brakes[b].tracks.size() > 1) out.push_back({static_cast<ImGuiKey>(key++), "hump.brake:" + std::to_string(b + 1), true});
    return out;
}

std::string hotkey_name(const ImGuiKey key) {
    switch (key) {
    case ImGuiKey_KeypadMultiply: return "Num *";
    case ImGuiKey_KeypadDivide: return "Num /";
    case ImGuiKey_KeypadAdd: return "Num +";
    case ImGuiKey_KeypadSubtract: return "Num -";
    case ImGuiKey_KeypadDecimal: return "Num .";
    case ImGuiKey_LeftArrow: return "←";
    case ImGuiKey_RightArrow: return "→";
    case ImGuiKey_UpArrow: return "↑";
    case ImGuiKey_DownArrow: return "↓";
    default: return ImGui::GetKeyName(key);
    }
}

std::optional<bool> hump_pressed(const sg::HumpView& view, const std::size_t brake) {
    if (!view.automatic || brake >= view.brakes.size()) return std::nullopt;
    const auto bits = view.brakes[brake];
    if ((bits & sg::HumpView::lowered) != 0) return false;
    // One left raised is by hand already.
    if ((bits & sg::HumpView::works) != 0 && (bits & sg::HumpView::stays) == 0) return true;
    return std::nullopt;
}

void own_hotkeys(const std::vector<HumpHotkey>& keys) {
    // Enter and Escape stay a dialog's too.
    for (const auto& k : keys)
        if (k.key != ImGuiKey_Enter && k.key != ImGuiKey_KeypadEnter && k.key != ImGuiKey_Escape) ImGui::SetKeyOwner(k.key, ImHashStr("the hump's console"));
}

std::string HumpDesk::key_of(const std::string& action) const {
    const auto it = std::find_if(hotkeys_.begin(), hotkeys_.end(), [&](const HumpHotkey& k) { return k.action == action; });
    return it == hotkeys_.end() ? std::string() : hotkey_name(it->key);
}

bool HumpDesk::key_held(const std::string& action) const {
    return live() && keys_enabled() && !ImGui::GetIO().WantTextInput &&
           std::any_of(hotkeys_.begin(), hotkeys_.end(), [&](const HumpHotkey& k) { return k.held && k.action == action && ImGui::IsKeyDown(k.key); });
}

// Whatever window is in front. The held ones with their buttons on the console and a script's words.
void HumpDesk::press_hotkeys() {
    if (live() && keys_enabled() && !ImGui::GetIO().WantTextInput) {
        own_hotkeys(hotkeys_);
        for (const auto& k : hotkeys_)
            if (!k.held && key_pressed(k.key)) perform(k.action);
    }
    for (std::size_t b = 0; b < wanted_.size(); ++b)
        if (key_held("hump.brake:" + std::to_string(b + 1))) wanted_[b] = true;
    for (const auto& [position, brakes] : aims_)
        if (scripted_positions_.contains(position) || key_held("hump.position:" + std::to_string(position)))
            for (const auto b : brakes) wanted_[b] = true;
    replace(live() && (replace_button_ || key_held("hump.replace") || replace_script_));
}

// What each position's key would work now: another one as soon as a cut has gone over it.
void HumpDesk::find_aims() {
    aims_.clear();
    aimed_.assign(hump_.brakes.size(), {});
    for (const auto& b : hump_.brakes)
        if (live() && !aims_.contains(b.position)) aims_[b.position] = sg::hump_aim(hump_, seen(), b.position);
    for (const auto& [position, brakes] : aims_)
        for (const auto b : brakes) aimed_[b] = key_of("hump.position:" + std::to_string(position));
}

void HumpDesk::stop() {
    for (const auto& a : hump_.approaches)
        if (client_.state().signals[ix(a.signal)].hump != sg::Aspect::red) light(a, sg::Aspect::red);
}

// --- «Маршрут»

void HumpDesk::type(const char digit) {
    typed_ += digit;
    wrong_.clear();
    bool begins = false, longer = false, whole = false;
    for (const auto& t : hump_.tracks) {
        if (!t.number.starts_with(typed_)) continue;
        begins = true;
        if (t.number.size() == typed_.size()) whole = true;
        else longer = true;
    }
    if (!begins) {
        wrong_ = trf("There is no track %s on this hump", typed_.c_str());
        wrong_until_ = time_ + 4.0;
        typed_.clear();
    } else if (whole && !longer && !replacing_) {
        enter();
    }
}

void HumpDesk::enter() {
    if (typed_.empty() || replacing_) return;
    send(What::add, std::exchange(typed_, {}));
    joined_until_ = time_ + 1.5;
}

void HumpDesk::replace(const bool down) {
    if (down == replacing_) return;
    replacing_ = down;
    if (down) {
        typed_.clear();
        send(What::replace_down);
    } else {
        send(What::replace_up, std::exchange(typed_, {}));
    }
}

void HumpDesk::grab(const std::size_t brake) {
    if (const auto lower = hump_pressed(seen(), brake)) send(What::lower, {}, *lower, static_cast<std::int32_t>(brake));
    else pressed_ = brake;
}

void HumpDesk::latch(const std::size_t brake) { send(What::latch, {}, !latched(brake), static_cast<std::int32_t>(brake)); }

void HumpDesk::light(const sg::Hump::Approach& approach, const sg::Aspect aspect) { desk.give(sg::LightHump{approach.signal, aspect}, true); }

// The retarders held by the mouse, a key or a script: said to the server while they are, and once when they are let go.
void HumpDesk::hold_brakes() {
    if (pressed_) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) wanted_[*pressed_] = true;
        else pressed_.reset();
    }
    for (std::size_t b = 0; b < held_.size(); ++b) {
        const bool now = wanted_[b] || scripted_[b];
        if (now && (!held_[b] || time_ - beat_[b] >= beat_every)) {
            send(What::brake, {}, true, static_cast<std::int32_t>(b));
            beat_[b] = time_;
        } else if (!now && held_[b]) {
            send(What::brake, {}, false, static_cast<std::int32_t>(b));
        }
        held_[b] = now;
    }
}

void HumpDesk::perform(const std::string& action) {
    std::vector<std::string> part{std::string()};
    for (const char c : action) {
        if (c == ':') part.emplace_back();
        else part.back() += c;
    }
    const auto& verb = part.front();
    const auto word = [&](const std::size_t i) { return i < part.size() ? part[i] : std::string(); };
    const auto number = [&](const std::size_t i) { return static_cast<std::size_t>(std::max(0, std::atoi(word(i).c_str()))); };
    const auto approach = [&]() -> const sg::Hump::Approach* {
        for (const auto& a : hump_.approaches)
            if (a.track == word(1) || client_.infra().at(a.signal).name == word(1)) return &a;
        return nullptr;
    };
    if (verb == "hump.key") {
        for (const char c : word(1)) type(c);
    } else if (verb == "hump.enter") {
        enter();
    } else if (verb == "hump.erase") {
        typed_.clear();
    } else if (verb == "hump.replace") {
        replace_script_ = word(1) == "1";
    } else if (verb == "hump.mode") {
        send(What::mode, {}, word(1) == "1");
    } else if (verb == "hump.clear") {
        send(What::clear);
    } else if (verb == "hump.uncouple") {
        send(What::uncouple, {}, word(1) == "1");
    } else if (verb == "hump.light") {
        const auto what = word(2);
        if (const auto* a = approach())
            light(*a, what == "slow" ? sg::Aspect::yellow : what == "normal" ? sg::Aspect::yellow_green : what == "fast" ? sg::Aspect::green : what == "back" ? sg::Aspect::white : sg::Aspect::red);
    } else if (verb == "hump.consent" || verb == "hump.pull") {
        if (const auto* a = approach()) desk.give(sg::HumpButton{a->signal, verb == "hump.pull", word(2) == "1"}, true);
    } else if (verb == "hump.brake") {
        if (const auto b = number(1); b >= 1 && b <= scripted_.size()) scripted_[b - 1] = word(2) == "1";
    } else if (verb == "hump.position") {
        if (word(2) == "1") scripted_positions_.insert(static_cast<std::uint8_t>(number(1)));
        else scripted_positions_.erase(static_cast<std::uint8_t>(number(1)));
    } else if (verb == "hump.stop") {
        stop();
    } else if (verb == "hump.automatic") {
        send(What::automatic, {}, word(1) == "1");
    } else if (verb == "hump.press") {
        if (const auto b = number(1); b >= 1 && b <= hump_.brakes.size() && b <= seen().brakes.size() && live()) grab(b - 1);
    } else if (verb == "hump.latch") {
        if (const auto b = number(1); b >= 1 && b <= hump_.brakes.size()) send(What::latch, {}, word(2) == "1", static_cast<std::int32_t>(b - 1));
    } else if (verb == "hump.list") {
        const auto what = word(1);
        if (what == "take") {
            take_wanted_ = true;
        } else if (what == "by") {
            by_cars_ = word(2) == "cars";
        } else if (what == "program") {
            const auto cuts = list_.cuts().size();
            if (cuts == 0) return;
            const auto row = list_row_ >= 0 ? static_cast<std::size_t>(list_row_) : std::min(static_cast<std::size_t>(rolled_), cuts - 1);
            rolled_ = static_cast<std::int32_t>(row);
            sg::HumpAsk a;
            a.what = What::program;
            a.row = static_cast<std::int32_t>(row);
            if (live()) ask(a);
        } else {
            if (what == "turn") list_.turn();
            else if (what == "add") list_.add();
            else if (what == "clear") list_.clear();
            else if (what == "track" && number(2) >= 1) list_.set_track(number(2) - 1, word(3));
            else if (what == "cars" && number(2) >= 1) list_.set_cars(number(2) - 1, std::atoi(word(3).c_str()));
            else if (what == "mark" && number(2) >= 1) list_.set_mark(number(2) - 1, word(3));
            else if ((what == "roll" || what == "marks" || what == "note") && number(2) >= 1)
                list_.set_car(number(2) - 1, what == "roll" ? SortingList::Field::roll : what == "marks" ? SortingList::Field::marks : SortingList::Field::note, word(3));
            else return;
            track_texts_.clear();
            send_list();
        }
    } else if (verb == "hump.view") {
        set_blocks(word(1) == "blocks");
    } else if (verb == "hump.sheet") {
        if (word(1) == "cuts" || word(1) == "cars") sheet_.open(word(1) == "cars" ? HumpSheet::cars : HumpSheet::cuts);
        else if (word(1) == "pdf") sheet_.save(sheet_data());
        else sheet_.close();
    } else {
        desk.perform(action);
    }
}

void HumpDesk::update() {
    desk.update();
    if (!view) return;
    // The list as the server keeps it: another console's of before this one, or this one's own come back.
    if (list_.heard(view->list, view->paper, time_)) {
        track_texts_.clear();
        list_row_ = -1;
    }
    for (const auto& c : view->cuts) rolled_ = std::max(rolled_, c.row + 1);
}

// --- Over the diagram

// What the ДСПГ is to do, large, and why: in the corner over the approach tracks, which is free in both looks.
void HumpDesk::warning_plate(const ImRect& rect) {
    using Kind = sg::HumpView::Warning::Kind;
    const auto& w = seen().warning;
    if (!view || w.kind == Kind::none || !fonts_) return;
    const std::string does = w.kind == Kind::soon ? trf("Stop humping after cut %u", static_cast<unsigned>(w.ahead)) : w.kind == Kind::stop ? std::string(tr("Stop humping")) : w.kind == Kind::wait ? std::string(tr("Wait, do not hump yet")) : std::string(tr("A cut is catching up"));
    const std::string why = w.ahead == 0 || w.behind == 0 ? w.where : trf("cut %u will catch up with cut %u, %s", static_cast<unsigned>(w.behind), static_cast<unsigned>(w.ahead), w.where.c_str());
    ImFont* const bold = fonts_->diagram.sans_bold ? fonts_->diagram.sans_bold : ImGui::GetFont();
    constexpr float large = 26.0f, small = 18.0f, side = 14.0f, edge = 12.0f;
    const float most = rect.GetWidth() - 2 * (side + edge);
    if (most < 120.0f) return;
    const ImVec2 a = bold->CalcTextSizeA(large, FLT_MAX, most, does.c_str()), b = bold->CalcTextSizeA(small, FLT_MAX, most, why.c_str());
    const ImVec2 size{std::max(a.x, b.x) + 2 * side, a.y + b.y + 16.0f};
    const float x = drawn().leftwards ? rect.Max.x - edge - size.x : rect.Min.x + edge;
    const ImRect box{{x, rect.Min.y + edge}, {x + size.x, rect.Min.y + edge + size.y}};
    // «Остановите» flashes: it is a matter of seconds.
    const bool now = w.kind == Kind::stop, bright = !now || std::fmod(time_, 0.8) < 0.5;
    const bool red = now || w.kind == Kind::late;
    const ImU32 ground = red ? (bright ? IM_COL32(214, 30, 22, 255) : IM_COL32(122, 16, 12, 255)) : IM_COL32(250, 190, 40, 255), ink = red ? IM_COL32(255, 255, 255, 255) : IM_COL32(24, 18, 4, 255);
    auto* list = ImGui::GetWindowDrawList();
    list->AddRectFilled({box.Min.x + 2.0f, box.Min.y + 3.0f}, {box.Max.x + 2.0f, box.Max.y + 3.0f}, IM_COL32(0, 0, 0, 90), 5.0f);
    list->AddRectFilled(box.Min, box.Max, ground, 5.0f);
    list->AddRect(box.Min, box.Max, ink, 5.0f, 0, 2.0f);
    list->AddText(bold, large, {box.Min.x + side, box.Min.y + 7.0f}, ink, does.c_str(), nullptr, most);
    list->AddText(bold, small, {box.Min.x + side, box.Min.y + 8.0f + a.y}, ink, why.c_str(), nullptr, most);
}

bool HumpDesk::over(const diagram::Geometry& g, const ImRect& rect, const bool hovered) {
    if (!fonts_) return false;
    auto* list = ImGui::GetWindowDrawList();
    list->PushClipRect(rect.Min, rect.Max, true);
    const auto& v = seen();
    const float unit = g.unit;
    ImFont* const sans = fonts_->diagram.sans ? fonts_->diagram.sans : ImGui::GetFont();
    ImFont* const bold = fonts_->diagram.sans_bold ? fonts_->diagram.sans_bold : sans;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    bool taken = pressed_.has_value();

    // The borders with the station's console.
    const ImU32 border = diagram::mix(diagram::colour("release"), window_colour(), 0.35f);
    const auto dashes = [&](const double x, double high, double low) {
        const ImVec2 a = g.to_screen({x, high + 0.7}), b = g.to_screen({x, low - 0.7});
        for (float y = a.y; y < b.y; y += 14.0f) list->AddLine({a.x, y}, {a.x, std::min(y + 8.0f, b.y)}, border, 2.0f);
    };
    dashes(diagram_.left, diagram_.top, diagram_.bottom);
    dashes(diagram_.right, diagram_.top, diagram_.bottom);

    // The cars on each track, right of its number.
    const float small = std::clamp(unit * 0.44f, 11.0f, 17.0f);
    for (std::size_t t = 0; t < diagram_.tracks.size() && t < v.on_track.size(); ++t) {
        const auto cars = v.on_track[t];
        const ImVec2 p = g.to_screen(diagram_.tracks[t]);
        const std::string text = cars == 0                ? std::string(tr("empty (a track of the hump)"))
                                 : t < v.metres.size() ? trf("%d cars, %d m (on a track of the hump)", cars, v.metres[t])
                                                       : trf("%d cars (on a track of the hump)", cars);
        list->AddText(sans, small, {std::floor(p.x + unit * 0.75f), std::floor(p.y - g.line / 2 - 3.0f - small)}, cars == 0 ? diagram::colour("section_label") : diagram::colour("label"), text.c_str());
    }

    // ... and where they are on it: pale while they stand, the colour of a cut's tag while they roll.
    const auto& in = client_.infra();
    for (const auto& l : v.lying) {
        if (l.track >= hump_.tracks.size() || hump_.tracks[l.track].section == sg::SectionId::none) continue;
        const auto& edges = in.at(hump_.tracks[l.track].section).edges;
        const auto shape = l.edge < edges.size() ? diagram_.shapes.find(edges[l.edge]) : diagram_.shapes.end();
        if (shape == diagram_.shapes.end()) continue;
        const auto piece = piece_of(shape->second, l.from * 1000.0 / std::max(1, in.edges[edges[l.edge]].length_mm), l.to * 1000.0 / std::max(1, in.edges[edges[l.edge]].length_mm));
        if (piece.size() < 2) continue;
        std::vector<ImVec2> line;
        for (const auto& p : piece) line.push_back(g.to_screen(p));
        const ImU32 ink = l.rolling ? diagram::colour("other") : diagram::mix(diagram::colour("occupied"), IM_COL32_WHITE, 0.55f);
        list->AddPolyline(line.data(), static_cast<int>(line.size()), ink, 0, g.line + 3.0f);
    }

    // The retarders: a box on the track, filled while it is raised; its state in a word under it (not of a far one: the
    // numbers of the next track are there).
    const float bw = std::clamp(unit * 1.55f, 26.0f, 64.0f), bh = std::clamp(unit * 0.5f, 10.0f, 20.0f);
    const bool may = live();
    for (std::size_t b = 0; b < diagram_.brakes.size(); ++b) {
        const ImVec2 c = g.to_screen(diagram_.brakes[b]);
        const ImRect box{{c.x - bw / 2, c.y - bh / 2}, {c.x + bw / 2, c.y + bh / 2}};
        ImRect reach = box;
        reach.Expand(3.0f);
        const bool here = hovered && may && !hump_.brakes[b].rest && reach.Contains(mouse);
        if (here) {
            taken = true;
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) grab(b);
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) latch(b);
        }
        const bool up = raised(b), stays = latched(b);
        const ImU32 ink = up ? diagram::colour("blocked") : diagram::colour("track");
        list->AddRectFilled(box.Min, box.Max, up ? diagram::mix(ink, window_colour(), 0.25f) : diagram::mix(ink, window_colour(), 0.8f), 2.0f);
        list->AddRect(box.Min, box.Max, here || pressed_ == b ? diagram::colour("selected") : ink, 2.0f, 0, 2.0f);
        for (const float k : {-0.22f, 0.22f}) list->AddLine({box.Min.x + 3, c.y + bh * k}, {box.Max.x - 3, c.y + bh * k}, up ? IM_COL32(20, 14, 8, 255) : ink, 1.5f);
        if (stays) diagram::draw_icon(list, "lock", {box.Max.x + 9.0f, c.y}, 12.0f, diagram::colour("blocked"), window_colour());
        if (unit >= 17.0f && !hump_.brakes[b].rest) {
            // The arrow that would work it now after the word: that stays in its place.
            const float size = std::clamp(unit * 0.36f, 10.0f, 14.0f);
            const std::string word = up ? tr("raised (a retarder)") : lowered(b) ? tr("lowered by hand (a retarder)") : tr("released (a retarder)");
            const ImU32 colour = up ? diagram::colour("blocked") : lowered(b) ? diagram::colour("error") : aimed_[b].empty() ? diagram::colour("section_label") : diagram::colour("selected");
            text_at(list, sans, size, {c.x, box.Max.y + unit * 0.24f}, colour, word);
            if (!aimed_[b].empty()) text_at(list, sans, size, {c.x + sans->CalcTextSizeA(size, FLT_MAX, 0.0f, word.c_str()).x / 2 + size * 0.8f, box.Max.y + unit * 0.24f}, colour, aimed_[b]);
        }
    }

    // The cuts on their way: the track each goes to and its cars.
    std::map<std::pair<int, int>, int> stacked;
    for (const auto& cut : v.cuts) {
        std::optional<std::size_t> track;
        for (std::size_t t = 0; t < hump_.tracks.size(); ++t)
            if (hump_.tracks[t].number == cut.track) track = t;
        const auto at = diagram_.place(cut.at, track);
        if (!at) continue;
        ImVec2 p = g.to_screen(*at);
        p.y -= bh / 2 + small * 0.5f + 7.0f; // over the track: a retarder may lie there
        p.y -= static_cast<float>(stacked[{static_cast<int>(at->x * 10), static_cast<int>(at->y * 10)}]++) * (small + 12.0f);
        const bool alarm = cut.standing || !cut.meant.empty() || cut.track.empty();
        const std::string text = (cut.track.empty() ? std::string("?") : cut.track) + " · " + std::to_string(cut.cars);
        const ImVec2 s = bold->CalcTextSizeA(small + 2.0f, FLT_MAX, 0.0f, text.c_str());
        // On a track of the yard: past its number and its cars, not over them.
        for (std::size_t t = 0; t < hump_.tracks.size() && t < diagram_.tracks.size(); ++t)
            if (hump_.tracks[t].section == cut.at)
                p.x = std::max(p.x, g.to_screen(diagram_.tracks[t]).x + unit * 0.75f + sans->CalcTextSizeA(small, FLT_MAX, 0.0f, trf("%d cars (on a track of the hump)", 99).c_str()).x + 14.0f + s.x / 2);
        const ImRect box{{p.x - s.x / 2 - 6, p.y - s.y / 2 - 3}, {p.x + s.x / 2 + 6, p.y + s.y / 2 + 3}};
        const ImU32 ink = alarm ? diagram::colour("error") : diagram::colour("other");
        list->AddRectFilled(box.Min, box.Max, IM_COL32(12, 13, 16, 255), 4.0f);
        list->AddRect(box.Min, box.Max, ink, 4.0f, 0, 2.0f);
        text_at(list, bold, small + 2.0f, p, ink, text);
    }
    list->PopClipRect();
    return taken;
}

// --- «Роспуск»

// How fast a light lets a train be pushed, km/h; empty: the hump's file does not say.
std::string HumpDesk::push_text(const sg::Aspect aspect) const {
    const auto light = sg::hump_light(aspect);
    const std::size_t at = light == sg::Hump::slow ? 0 : light == sg::Hump::normal ? 1 : light == sg::Hump::fast ? 2 : 3;
    const auto& push = seen().push;
    if (at >= push.size() || push[at] <= 0) return {};
    return push[at] % 10 == 0 ? std::to_string(push[at] / 10) : decimal(push[at] * 10);
}

void HumpDesk::approach_part(const sg::Hump::Approach& a, const std::size_t index, const float width, const Fonts& fonts) {
    const auto& in = client_.infra();
    const auto& st = client_.state();
    const auto& s = st.signals[ix(a.signal)];
    const auto h = static_cast<std::size_t>(&hump_ - in.humps.data());
    ImGui::PushID(static_cast<int>(index));
    ImGui::BeginGroup();
    ImGui::GetCurrentWindow()->DC.CurrLineTextBaseOffset = 0.0f; // not the last button's of the part beside it
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float r = ImGui::GetTextLineHeight() * 0.36f;
        const bool lit = sg::hump_light(s.shown) != 0;
        auto* list = ImGui::GetWindowDrawList();
        list->AddCircleFilled({p.x + r, p.y + ImGui::GetTextLineHeight() / 2}, r, lit ? aspect_colour(s.shown) : diagram::colour("lamp_red"), 16);
        if (hump_look::on_plates()) list->AddCircle({p.x + r, p.y + ImGui::GetTextLineHeight() / 2}, r + 1.0f, IM_COL32(60, 64, 62, 255), 16, 1.5f);
        ImGui::SetCursorScreenPos({p.x + 2 * r + 6.0f, p.y});
        ImGui::PushFont(fonts.bold);
        const std::string& name = in.at(a.signal).name;
        std::string words = s.hump != sg::Aspect::red && !lit ? std::string(tr("waits for the switches (the hump signal)")) : std::string(sg::hump_aspect_text(lit ? s.shown : sg::Aspect::red));
        if (const auto speed = lit ? push_text(s.shown) : std::string(); !speed.empty()) {
            const float room = width - 2 * r - 6.0f;
            const auto fits = [&](const std::string& text) { return ImGui::CalcTextSize((name + ": " + text).c_str()).x <= room; };
            if (const auto both = trf("%s, %s km/h (a hump signal)", words.c_str(), speed.c_str()); fits(both)) words = both;
            else if (const auto alone = trf("%s km/h (a hump signal)", speed.c_str()); fits(alone)) words = alone;
        }
        ImGui::TextUnformatted((name + ": " + words).c_str());
        ImGui::PopFont();
        ImGui::TextUnformatted(trf("Track %s (an approach track)", a.track.c_str()).c_str());
    }
    struct Light {
        std::uint8_t bit;
        sg::Aspect aspect;
    };
    const auto button = [&](const sg::Aspect aspect, const float w) {
        const auto speed = push_text(aspect);
        if (lit_button((button_text(aspect) + (speed.empty() ? speed : " " + speed)).c_str(), s.hump == aspect && aspect != sg::Aspect::red, aspect_colour(aspect), {w, 0.0f}) && s.hump != aspect) light(a, aspect);
    };
    std::vector<sg::Aspect> on;
    for (const auto& l : {Light{sg::Hump::slow, sg::Aspect::yellow}, Light{sg::Hump::normal, sg::Aspect::yellow_green}, Light{sg::Hump::fast, sg::Aspect::green}, Light{sg::Hump::back, sg::Aspect::white}})
        if ((a.lights & l.bit) != 0) on.push_back(l.aspect);
    const float half = std::floor((width - gap) / 2);
    for (std::size_t i = 0; i < on.size(); ++i) {
        if (i % 2 == 1) ImGui::SameLine();
        button(on[i], half);
    }
    const ImU32 red = diagram::colour("error");
    const ImVec2 size{width, ImGui::GetFrameHeight() * 1.25f};
    const std::string words = button_text(sg::Aspect::red) + (" (" + key_of("hump.stop") + ")");
    if (hump_look::on_plates()) {
        if (hump_look::key(words.c_str(), true, s.hump == sg::Aspect::red ? IM_COL32(150, 40, 34, 255) : IM_COL32(226, 44, 34, 255), size)) light(a, sg::Aspect::red);
    } else {
        ImGui::PushStyleColor(ImGuiCol_Button, diagram::mix(red, window_colour(), s.hump == sg::Aspect::red ? 0.75f : 0.4f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, diagram::mix(red, window_colour(), 0.3f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, diagram::mix(red, window_colour(), 0.15f));
        if (ImGui::Button(words.c_str(), size)) light(a, sg::Aspect::red);
        ImGui::PopStyleColor(3);
    }
    if (seen().warning.kind == sg::HumpView::Warning::Kind::stop && s.hump != sg::Aspect::red && std::fmod(time_, 0.8) < 0.5) {
        const ImVec2 p = ImGui::GetItemRectMin(), q = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddRect({p.x - 1.0f, p.y - 1.0f}, {q.x + 1.0f, q.y + 1.0f}, IM_COL32(255, 220, 60, 255), 3.0f, 0, 3.0f);
    }
    if (h < st.humps.size()) {
        const bool consent = (st.humps[h].consent >> index & 1u) != 0;
        if (lit_button(consent ? tr("Consent to push: given") : tr("Consent to push: none"), consent, diagram::colour("ok"), {width, 0.0f})) desk.give(sg::HumpButton{a.signal, false, !consent}, true);
        if (a.pull_up != sg::SignalId::none) {
            const bool pull = (st.humps[h].held >> index & 1u) == 0;
            const auto text = pull ? trf("Pulling up to %s: yes", in.at(a.pull_up).name.c_str()) : trf("Pulling up to %s: no", in.at(a.pull_up).name.c_str());
            if (lit_button(text.c_str(), pull, diagram::colour("ok"), {width, 0.0f})) desk.give(sg::HumpButton{a.signal, true, !pull}, true);
        }
    }
    ImGui::EndGroup();
    ImGui::PopID();
}

// The three displays: the one being typed, the next, the one after it.
void HumpDesk::displays(const Fonts& fonts, const float width) {
    const auto& v = seen();
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    auto* list = ImGui::GetWindowDrawList();
    const float dw = std::floor((width - 2 * gap) / 3), dh = 40.0f;
    const auto display = [&](const char* label, const std::string& text, const ImU32 colour) {
        ImGui::BeginGroup();
        ImGui::TextUnformatted(label);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImFont* const font = fonts.title ? fonts.title : ImGui::GetFont();
        if (hump_look::on_plates()) {
            hump_look::display(list, {p.x + 2.0f, p.y + 2.0f}, {dw - 4.0f, dh - 4.0f}, text.c_str(), text != "—" && text != "00", fonts.diagram.mono_bold ? fonts.diagram.mono_bold : font);
        } else {
            list->AddRectFilled(p, {p.x + dw, p.y + dh}, IM_COL32(8, 9, 11, 255), 3.0f);
            list->AddRect(p, {p.x + dw, p.y + dh}, diagram::colour("lamp_off"), 3.0f, 0, 1.5f);
            text_at(list, font, 30.0f, {p.x + dw / 2, p.y + dh / 2}, colour, text);
        }
        ImGui::Dummy({dw, dh});
        ImGui::EndGroup();
    };
    display(tr("Being typed"), typed_.empty() ? "—" : typed_, typed_.empty() ? diagram::colour("lamp_off") : diagram::colour("lamp_yellow"));
    ImGui::SameLine();
    display(tr("Next (a cut's track)"), v.zero ? "00" : v.queue.empty() ? "—" : v.queue[0].track, v.zero || v.queue.empty() ? diagram::colour("lamp_off") : diagram::colour("lamp_green"));
    ImGui::SameLine();
    display(tr("After it (a cut's track)"), v.queue.size() < 2 ? "—" : v.queue[1].track, v.queue.size() < 2 ? diagram::colour("lamp_off") : diagram::colour("lamp_green"));
}

// The lamps: «ГАЦ» blinks as a track joins the queue, «Накопитель» says how many stand there.
void HumpDesk::queue_lamps() {
    const auto& v = seen();
    auto* list = ImGui::GetWindowDrawList();
    const bool joined = time_ < joined_until_;
    const bool on = joined && std::fmod(time_, 0.4) < 0.25;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float r = ImGui::GetTextLineHeight() * 0.36f, y = p.y + ImGui::GetTextLineHeight() / 2;
    const auto lamp = [&](const float x, const bool lit, const ImU32 colour) { list->AddCircleFilled({x + r, y}, r, lit ? colour : diagram::colour("lamp_off"), 16); };
    lamp(p.x, on, diagram::colour("lamp_red"));
    ImGui::SetCursorScreenPos({p.x + 2 * r + 5.0f, p.y});
    ImGui::TextUnformatted(tr("GAC (a lamp)"));
    ImGui::SameLine(0.0f, 18.0f);
    const ImVec2 q = ImGui::GetCursorScreenPos();
    lamp(q.x, !v.queue.empty(), diagram::colour("lamp_green"));
    ImGui::SetCursorScreenPos({q.x + 2 * r + 5.0f, q.y});
    ImGui::TextUnformatted(trf("Queue of the cuts: %d of %d", static_cast<int>(v.queue.size()), v.program ? static_cast<int>(sg::hump_program_most) : 1).c_str());
}

void HumpDesk::keypad(const float width, const float height) {
    const float gap = ImGui::GetStyle().ItemSpacing.x, kw = std::floor((width - 2 * gap) / 3);
    ImGui::BeginGroup();
    for (const char* row : {"789", "456", "123"}) {
        for (int i = 0; i < 3; ++i) {
            if (i > 0) ImGui::SameLine();
            const std::string label(1, row[i]);
            if (lit_button(label.c_str(), false, 0, {kw, height})) type(row[i]);
        }
    }
    if (lit_button("0", false, 0, {kw, height})) type('0');
    ImGui::SameLine();
    if (lit_button(tr("Erase (a typed track)"), false, 0, {kw * 2 + gap, height})) typed_.clear();
    ImGui::EndGroup();
}

// «М»: one cut at a time; «П»: the program.
void HumpDesk::mode_keys(const float width, const float height) {
    const auto& v = seen();
    ImGui::BeginGroup();
    if (lit_button(tr("M: one cut"), !v.program, diagram::colour("info"), {width, height})) send(What::mode, {}, false);
    if (lit_button(tr("P: a program"), v.program, diagram::colour("info"), {width, height})) send(What::mode, {}, true);
    (void)lit_button(trf("Replace: hold (%s)", key_of("hump.replace").c_str()).c_str(), replacing_, diagram::colour("release"), {width, height});
    replace_button_ = ImGui::IsItemActive();
    if (lit_button(tr("Empty the program"), false, 0, {width, height})) send(What::clear);
    ImGui::EndGroup();
}

void HumpDesk::route_part(const Fonts& fonts) {
    const auto& v = seen();
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const float width = ImGui::GetContentRegionAvail().x;
    displays(fonts, width);
    queue_lamps();
    std::string rest;
    for (std::size_t i = 2; i < v.queue.size(); ++i) rest += (rest.empty() ? "" : "  ") + v.queue[i].track;
    if (!rest.empty()) ui::wrapped_hint(trf("Then: %s", rest.c_str()).c_str());
    if (!wrong_.empty() && time_ < wrong_until_) {
        ImGui::PushStyleColor(ImGuiCol_Text, tone_colour(Tone::error));
        ui::wrapped_text(wrong_.c_str());
        ImGui::PopStyleColor();
    }

    ImGui::BeginDisabled(!live());
    keypad(width * 0.44f, 28.0f);
    ImGui::SameLine(0.0f, gap * 2);
    mode_keys(ImGui::GetContentRegionAvail().x, 28.0f);
    ImGui::EndDisabled();
}

void HumpDesk::brake_part() {
    ImGui::BeginDisabled(!live());
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const float width = ImGui::GetContentRegionAvail().x;
    int position = 0, column = 0;
    for (std::size_t b = 0; b < hump_.brakes.size(); ++b) {
        const auto& brake = hump_.brakes[b];
        if (brake.rest) continue; // it works by itself
        // The positions before the tracks by their names and keys, wide; the tracks' own six in a row.
        const bool wide = brake.tracks.size() > 1;
        const int per_row = wide ? 2 : 6;
        if (brake.position != position || column == per_row) column = 0;
        else ImGui::SameLine();
        position = brake.position;
        std::string label = wide ? brake_name(b) : brake.tracks.empty() ? brake_name(b) : hump_.tracks[brake.tracks.front()].number;
        if (const auto key = key_of("hump.brake:" + std::to_string(b + 1)); !key.empty()) label += " " + key;
        if (!aimed_[b].empty()) label += " " + aimed_[b];
        if (wide) label += std::string(": ") + (latched(b) ? tr("left raised (a retarder)") : raised(b) ? tr("raised (a retarder)") : lowered(b) ? tr("by hand (the retarders)") : tr("released (a retarder)"));
        else if (latched(b)) label += " •";
        else if (lowered(b)) label += std::string(" ") + tr("by hand (on a retarder's lever)");
        ImGui::PushID(static_cast<int>(b));
        const bool alone = wide && (b + 1 >= hump_.brakes.size() || hump_.brakes[b + 1].position != brake.position) && column == 0;
        const float w = alone ? width : std::floor((width - gap * static_cast<float>(per_row - 1)) / static_cast<float>(per_row));
        (void)lit_button(label.c_str(), raised(b) || lowered(b), diagram::colour(lowered(b) ? "error" : "blocked"), {w, 0.0f});
        if (ImGui::IsItemActivated() && b < seen().brakes.size()) grab(b);
        if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) latch(b);
        ImGui::PopID();
        ++column;
    }
    ImGui::EndDisabled();
    braking_part();
}

void HumpDesk::braking_part() {
    const auto& v = seen();
    ImGui::BeginDisabled(!live());
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(tr("Braking (who works the retarders):"));
    ImGui::SameLine();
    const float half = std::floor((ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2);
    if (lit_button(tr("by hand (the retarders)"), !v.automatic, diagram::colour("info"), {half, 0.0f}) && v.automatic) send(What::automatic, {}, false);
    ImGui::SameLine();
    if (lit_button(tr("automatic (the retarders)"), v.automatic, diagram::colour("ok"), {half, 0.0f}) && !v.automatic) send(What::automatic, {}, true);
    ImGui::EndDisabled();
    if (!v.automatic) return;
    // A retarder somebody has taken from the automation, and how it is given back; else what the automation goes by.
    for (std::size_t b = 0; b < hump_.brakes.size(); ++b) {
        if (!lowered(b) && !latched(b)) continue;
        ImGui::PushStyleColor(ImGuiCol_Text, hump_look::tone_ink(Tone::warn));
        ui::wrapped_text((lowered(b) ? trf("%s: lowered till the cut has left, a click gives it back", brake_name(b).c_str()) : trf("%s: left raised, RMB gives it back", brake_name(b).c_str())).c_str());
        ImGui::PopStyleColor();
        return;
    }
    const auto kmh = [](const std::int32_t tenths) { return tenths % 10 == 0 ? std::to_string(tenths / 10) : decimal(tenths * 10); };
    std::string words;
    for (std::size_t b = 0; b < std::min(hump_.brakes.size(), v.exits.size()); ++b) {
        const auto same = [&](const std::size_t other) { return hump_.brakes[other].position == hump_.brakes[b].position; };
        if (b > 0 && same(b - 1)) continue;
        const auto position = trf("RP %d (a retarder position)", static_cast<int>(hump_.brakes[b].position));
        // The one reckoned for the cut that comes to it; with none coming, what the position goes by.
        std::int32_t aim = 0;
        for (std::size_t other = b; other < v.aims.size() && other < hump_.brakes.size() && same(other); ++other) aim = std::max(aim, v.aims[other]);
        const auto exit = v.exits[b];
        const bool number = exit > 0 && exit < sg::hump_exit_rest;
        std::string word = aim > 0 ? kmh(aim) : exit == 0 ? tr("does not brake (a position)") : exit == sg::hump_exit_by_next ? tr("by the next one (a position)") : exit == sg::hump_exit_by_join ? tr("for the joining (a position)") : exit == sg::hump_exit_rest ? tr("holds (a position)") : kmh(exit);
        if (aim > 0 && number && aim > exit) word += " " + trf("(norm %s)", kmh(exit).c_str());
        words += (words.empty() ? "" : ", ") + position + " " + word;
    }
    ui::wrapped_hint(trf("Leaving at, km/h: %s", words.c_str()).c_str());
}

void HumpDesk::cut_part() {
    const auto& v = seen();
    const bool narrow = hump_look::on_plates();
    if (v.cuts.empty()) {
        ui::wrapped_hint(trf("none now, gone since the start: %u", static_cast<unsigned>(v.gone)).c_str());
        return;
    }
    if (!ImGui::BeginTable("##on_hump", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) return;
    ImGui::TableSetupColumn(tr("No. (a cut)"), ImGuiTableColumnFlags_WidthFixed, narrow ? 24.0f : 34.0f);
    ImGui::TableSetupColumn(narrow ? tr("Track (a cut goes to)") : tr("Onto track"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn(tr("Cars (a sorting list)"), ImGuiTableColumnFlags_WidthFixed, narrow ? 58.0f : 64.0f);
    ImGui::TableSetupColumn(tr("km/h (a cut's speed)"), ImGuiTableColumnFlags_WidthFixed, narrow ? 36.0f : 70.0f);
    ImGui::TableHeadersRow();
    for (const auto& c : v.cuts) {
        const bool alarm = c.standing || !c.meant.empty() || c.track.empty();
        ImGui::TableNextRow();
        if (alarm) ImGui::PushStyleColor(ImGuiCol_Text, hump_look::tone_ink(Tone::error));
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(std::to_string(c.number).c_str());
        ImGui::TableNextColumn();
        std::string where = c.track.empty() ? std::string(tr("as the switches lie")) : c.track;
        if (!c.meant.empty()) where += " " + trf("(was to go to %s)", c.meant.c_str());
        ui::wrapped_text(where.c_str());
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(std::to_string(c.cars).c_str());
        ImGui::TableNextColumn();
        if (c.standing) ImGui::TextUnformatted(tr("stands (a cut)"));
        else ImGui::TextUnformatted(std::to_string(c.speed_kmh).c_str());
        if (alarm) ImGui::PopStyleColor();
    }
    ImGui::EndTable();
}

void HumpDesk::air_part(const Fonts& fonts) {
    const auto& v = seen();
    const float width = ImGui::GetContentRegionAvail().x;
    const float r = hump_look::on_plates() ? 36.0f : std::clamp(width * 0.12f, 34.0f, 52.0f);
    const float half = width / 2;
    auto* list = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImFont* const bold = fonts.bold ? fonts.bold : ImGui::GetFont();
    const float line = ImGui::GetTextLineHeight();
    // The manometer, 0 to 10 kg/cm², red up to the pressure the signal closes at.
    const bool low = view && v.air * 10 < hump_.air.closes;
    const auto words = [&](const float x, const std::vector<std::pair<std::string, ImU32>>& lines) {
        float y = p.y + 4.0f;
        for (const auto& [text, colour] : lines) {
            const float wrap = p.x + (x < half ? half : width) - (p.x + x) - 4.0f;
            list->AddText(&lines.front().first == &text ? bold : ImGui::GetFont(), ImGui::GetFontSize(), {p.x + x, y}, colour, text.c_str(), nullptr, wrap);
            y += ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize(), FLT_MAX, wrap, text.c_str()).y + 2.0f;
        }
        return y;
    };
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text), dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const int moving = throwing();
    const std::vector<std::pair<std::string, ImU32>> air{{trf("%s kg/cm2", decimal(v.air).c_str()), low ? hump_look::tone_ink(Tone::error) : ink},
                                                         {trf("closes at %s", decimal(hump_.air.closes / 10).c_str()), dim},
                                                         {v.compressor ? tr("compressor: runs") : tr("compressor: off"), v.compressor ? hump_look::tone_ink(Tone::ok) : dim}};
    const std::vector<std::pair<std::string, ImU32>> current{{tr("The switches' current"), ink},
                                                             {moving > 0 ? trf("being thrown: %d", moving) : std::string(tr("none is being thrown")), moving > 0 ? hump_look::tone_ink(Tone::moving) : dim}};
    if (hump_look::on_plates()) {
        // Each gauge over its words.
        const auto column = [&](const float x, const std::vector<std::pair<std::string, ImU32>>& lines) {
            float y = p.y + 2 * r - 4.0f;
            for (const auto& [text, colour] : lines) {
                ImFont* const font = &lines.front().first == &text ? bold : ImGui::GetFont();
                // Under the middle of the gauge, inside the plate.
                const float words_half = font->CalcTextSizeA(ImGui::GetFontSize(), FLT_MAX, 0.0f, text.c_str()).x / 2;
                text_at(list, font, ImGui::GetFontSize(), {std::max(p.x + words_half, std::min(x, p.x + width - words_half)), y + line / 2}, colour, text);
                y += line;
            }
            return y;
        };
        const float left = p.x + width * 0.29f, right = p.x + width * 0.79f; // the pressure has the longer words
        gauge(list, {left, p.y + r + 2}, r, static_cast<float>(v.air) / 1000.0f, static_cast<float>(hump_.air.closes) / 10000.0f, 10);
        gauge(list, {right, p.y + r + 2}, r, static_cast<float>(moving) / 4.0f, 0.0f, 8);
        ImGui::Dummy({width, std::max(column(left, air), column(right, current)) - p.y});
        return;
    }
    gauge(list, {p.x + r + 2, p.y + r + 2}, r, static_cast<float>(v.air) / 1000.0f, static_cast<float>(hump_.air.closes) / 10000.0f, 10);
    const float a = words(2 * r + 12.0f, air);
    gauge(list, {p.x + half + r + 2, p.y + r + 2}, r, static_cast<float>(moving) / 4.0f, 0.0f, 8);
    const float b = words(half + 2 * r + 12.0f, current);
    ImGui::Dummy({width, std::max({2 * r + 6.0f, a - p.y, b - p.y, line})});
}

void HumpDesk::uncouple_part(const bool named) {
    if (named) ImGui::TextUnformatted(tr("Uncoupling (at the hump)"));
    ImGui::BeginDisabled(!live());
    const float half = std::floor((ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2);
    if (lit_button(tr("the shunter (uncouples)"), !seen().uncouple, diagram::colour("info"), {half, 0.0f})) send(What::uncouple, {}, false);
    ImGui::SameLine();
    if (lit_button(tr("the server, by the list"), seen().uncouple, diagram::colour("info"), {half, 0.0f})) send(What::uncouple, {}, true);
    ImGui::EndDisabled();
}

void HumpDesk::work_window(const Fonts& fonts) {
    if (ImGui::Begin((std::string(tr("Humping")) + "###hump").c_str())) {
        const auto& v = seen();
        if (!view && client_.link) ImGui::TextDisabled("%s", tr("the server is asked for the hump..."));
        const float gap = ImGui::GetStyle().ItemSpacing.x;
        ImGui::BeginDisabled(!desk.commands() || !client_.link);
        const auto count = hump_.approaches.size();
        const std::size_t per_row = count < 2 || ImGui::GetContentRegionAvail().x < 300.0f ? 1 : 2;
        const float w = std::floor((ImGui::GetContentRegionAvail().x - gap * static_cast<float>(per_row - 1)) / static_cast<float>(per_row));
        for (std::size_t i = 0; i < count; ++i) {
            if (i % per_row != 0) ImGui::SameLine();
            approach_part(hump_.approaches[i], i, w, fonts);
        }
        ImGui::EndDisabled();
        ImGui::SeparatorText(tr("The route of the cuts"));
        route_part(fonts);
        if (!v.note.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, tone_colour(Tone::warn));
            ui::wrapped_text(v.note.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::SeparatorText(tr("Cuts on the hump"));
        cut_part();
        ImGui::SeparatorText(v.automatic ? tr("Retarders: LMB by hand, RMB leaves raised") : tr("Retarders: LMB holds, RMB leaves raised"));
        brake_part();
        ImGui::SeparatorText(tr("Uncoupling (at the hump)"));
        uncouple_part(false);
        ImGui::SeparatorText(tr("Air and current"));
        air_part(fonts);
    }
    ImGui::End();
}

void HumpDesk::draw(const Fonts& fonts, const double time) {
    time_ = time;
    fonts_ = &fonts;
    std::fill(wanted_.begin(), wanted_.end(), false);
    replace_button_ = false;
    if (!live()) {
        std::fill(scripted_.begin(), scripted_.end(), false);
        scripted_positions_.clear();
    }
    find_aims();
    take_train();
    {
        Item look;
        look.kind = "segment";
        look.options = {tr("diagram (the hump console's look)"), tr("block (the hump console's look)")};
        look.selected = by_blocks_ ? 1 : 0;
        look.action = "hump.view";
        Item name;
        name.text = tr("View: (the hump console's look)");
        desk.console.bar_items = {std::move(name), std::move(look)};
    }
    desk.draw(fonts, time);
    if (by_blocks_) shelf_window(fonts);
    else work_window(fonts);
    if (view_asked_) set_blocks(*std::exchange(view_asked_, {}));
    list_window(fonts);
    if (sheet_.shown()) sheet_.draw(sheet_data(), fonts);
    press_hotkeys();
    hold_brakes();
}

} // namespace openrts::dispatch
