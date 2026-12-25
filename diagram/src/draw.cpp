// Drawing a station's diagram into an ImGui draw list
// (include/openrts/diagram/draw.hpp): the `arm` style of the consoles.

#include <openrts/diagram/draw.hpp>

#include <openrts/core/system_fonts.hpp>

#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

namespace openrts::diagram {
namespace {

constexpr ImU32 rgb(const int r, const int g, const int b, const int a = 255) {
    return IM_COL32(r, g, b, a);
}

// The colours by meaning (the mock-ups' kit.py P table, 2026-12-13/14: the
// dispatcher among the testers' colours).
struct Named {
    std::string_view name;
    ImU32 colour;
};
constexpr Named palette[] = {
    {"track", rgb(122, 128, 138)},        {"route", rgb(60, 206, 104)},          {"shunt_route", rgb(240, 200, 40)},
    {"occupied", rgb(236, 52, 52)},       {"release", rgb(255, 168, 36)},        {"nocontrol", rgb(255, 72, 72)},
    {"blocked", rgb(255, 150, 40)},       {"sw_lock", rgb(235, 50, 50)},         {"local", rgb(64, 214, 200)},
    {"preview", rgb(120, 226, 255)},      {"queued", rgb(40, 186, 255)},         {"candidate", rgb(130, 205, 255)},
    {"selected", rgb(90, 200, 255)},      {"nodata", rgb(232, 72, 220)},         {"joint", rgb(214, 218, 226)},
    {"joint_foul", rgb(235, 60, 60)},     {"platform", rgb(62, 70, 86)},         {"lamp_red", rgb(255, 46, 46)},
    {"lamp_yellow", rgb(255, 206, 40)},   {"lamp_green", rgb(40, 222, 100)},     {"lamp_white", rgb(228, 234, 255)},
    {"lamp_blue", rgb(64, 122, 255)},     {"lamp_off", rgb(54, 58, 64)},         {"pass", rgb(255, 140, 110)},
    {"freight", rgb(122, 176, 255)},      {"suburb", rgb(112, 226, 140)},        {"shunt", rgb(226, 226, 234)},
    {"other", rgb(255, 214, 90)},         {"ok", rgb(84, 204, 124)},             {"warn", rgb(242, 190, 72)},
    {"error", rgb(242, 84, 72)},          {"info", rgb(88, 164, 250)},           {"neutral", rgb(150, 154, 162)},
    {"callout", rgb(180, 132, 255)},      {"mast", rgb(150, 156, 166)},          {"label", rgb(214, 220, 230)},
    {"section_label", rgb(126, 134, 146)}, {"switch_number", rgb(190, 196, 206)}, {"stroke", rgb(226, 230, 236)},
    {"platform_edge", rgb(176, 186, 204)},
};

ImU32 named(const std::string_view name) noexcept {
    for (const auto& n : palette)
        if (n.name == name) return n.colour;
    return rgb(255, 0, 255);
}

ImVec2 operator+(const ImVec2 a, const ImVec2 b) noexcept { return {a.x + b.x, a.y + b.y}; }
ImVec2 operator-(const ImVec2 a, const ImVec2 b) noexcept { return {a.x - b.x, a.y - b.y}; }
ImVec2 operator*(const ImVec2 a, const float k) noexcept { return {a.x * k, a.y * k}; }
float length(const ImVec2 v) noexcept { return std::sqrt(v.x * v.x + v.y * v.y); }

double distance(const Point a, const Point b) noexcept { return std::hypot(a.x - b.x, a.y - b.y); }

// A font of the list nearest `size` (they are loaded at fixed sizes: text
// at its loaded size stays sharp).
struct Sized {
    ImFont* font = nullptr;
    float size = 13.0f;
};

std::vector<std::pair<float, ImFont*>>& sans_sizes() {
    static std::vector<std::pair<float, ImFont*>> list;
    return list;
}
std::vector<std::pair<float, ImFont*>>& sans_bold_sizes() {
    static std::vector<std::pair<float, ImFont*>> list;
    return list;
}
std::vector<std::pair<float, ImFont*>>& mono_bold_sizes() {
    static std::vector<std::pair<float, ImFont*>> list;
    return list;
}

Sized pick(const std::vector<std::pair<float, ImFont*>>& list, const float size) {
    Sized out{nullptr, size};
    float best = FLT_MAX;
    for (const auto& [s, font] : list) {
        if (std::abs(s - size) < best) {
            best = std::abs(s - size);
            out = {font, s};
        }
    }
    if (!out.font) out = {ImGui::GetFont(), size};
    return out;
}

// Text at an anchor: two letters, horizontal (l, m, r) and vertical (t, m,
// b) as Pillow's. Returns its box.
ImRect text(ImDrawList* list, const Sized& f, const ImVec2 at, const char* anchor, const ImU32 colour, const std::string_view s) {
    const char* begin = s.data();
    const char* end = s.data() + s.size();
    const ImVec2 size = f.font->CalcTextSizeA(f.size, FLT_MAX, 0.0f, begin, end);
    ImVec2 p = at;
    if (anchor[0] == 'm') p.x -= size.x / 2;
    else if (anchor[0] == 'r') p.x -= size.x;
    if (anchor[1] == 'm') p.y -= size.y / 2;
    else if (anchor[1] == 'b') p.y -= size.y;
    p = {std::floor(p.x + 0.5f), std::floor(p.y + 0.5f)};
    list->AddText(f.font, f.size, p, colour, begin, end);
    return {p, p + size};
}

void dashed(ImDrawList* list, const std::vector<ImVec2>& points, const ImU32 colour, const float thickness, const float dash, const float gap) {
    bool on = true;
    float left = dash;
    for (std::size_t i = 0; i + 1 < points.size(); ++i) {
        ImVec2 a = points[i];
        const ImVec2 b = points[i + 1];
        float seg = length(b - a);
        if (seg <= 0.0f) continue;
        const ImVec2 u = (b - a) * (1.0f / seg);
        while (seg > 0.0f) {
            const float step = std::min(left, seg);
            const ImVec2 c = a + u * step;
            if (on) list->AddLine(a, c, colour, thickness);
            a = c;
            seg -= step;
            left -= step;
            if (left <= 0.0f) {
                on = !on;
                left = on ? dash : gap;
            }
        }
    }
}

void ring(ImDrawList* list, const ImVec2 centre, const float r, const ImU32 colour) {
    std::vector<ImVec2> points;
    for (int a = 0; a <= 36; ++a) {
        const float t = static_cast<float>(a) / 18.0f * std::numbers::pi_v<float>;
        points.push_back({centre.x + r * std::cos(t), centre.y + r * std::sin(t)});
    }
    dashed(list, points, colour, 1.5f, 3.0f, 2.5f);
}

void triangle(ImDrawList* list, const ImVec2 a, const ImVec2 b, const ImVec2 c, const ImU32 colour) {
    list->AddTriangleFilled(a, b, c, colour);
}

ImU32 train_colour(const TrainKind kind) {
    switch (kind) {
    case TrainKind::passenger: return named("pass");
    case TrainKind::freight: return named("freight");
    case TrainKind::suburban: return named("suburb");
    case TrainKind::shunting: return named("shunt");
    case TrainKind::other: return named("other");
    }
    return named("other");
}

ImU32 lens_colour(const std::string_view lens) {
    if (lens == "Ж") return named("lamp_yellow");
    if (lens == "З") return named("lamp_green");
    if (lens == "К") return named("lamp_red");
    if (lens == "Б") return named("lamp_white");
    if (lens == "С") return named("lamp_blue");
    return named("lamp_off");
}

// A UTF-8 string's letters.
std::vector<std::string_view> letters(const std::string_view s) {
    std::vector<std::string_view> out;
    for (std::size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        const std::size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
        out.push_back(s.substr(i, n));
        i += n;
    }
    return out;
}

bool still_lit(const DrawOptions& options) {
    // A flashing lens is lit 0.6 of each second; always in a still picture.
    return options.still || std::fmod(options.time, 1.0) < 0.6;
}

} // namespace

ImU32 colour(const std::string_view meaning) noexcept { return named(meaning); }

ImU32 mix(const ImU32 a, const ImU32 b, const float t) noexcept {
    const auto channel = [&](int shift) {
        const float x = static_cast<float>((a >> shift) & 0xFF);
        const float y = static_cast<float>((b >> shift) & 0xFF);
        return static_cast<ImU32>(std::lround(x + (y - x) * t)) << shift;
    };
    return channel(IM_COL32_R_SHIFT) | channel(IM_COL32_G_SHIFT) | channel(IM_COL32_B_SHIFT) | (a & IM_COL32_A_MASK);
}

std::optional<Aspect> aspect_from(const std::string_view key) noexcept {
    static constexpr std::pair<std::string_view, Aspect> keys[] = {
        {"R", Aspect::red},          {"Y", Aspect::yellow},           {"YY", Aspect::two_yellow},
        {"G", Aspect::green},        {"Gf", Aspect::green_flashing},  {"Yf", Aspect::yellow_flashing},
        {"YfY", Aspect::yellow_flashing_yellow}, {"W", Aspect::white}, {"B", Aspect::blue},
        {"INV", Aspect::invitation}, {"OFF", Aspect::off},            {"?", Aspect::unknown},
        {"YW", Aspect::yellow_white}, {"GW", Aspect::green_white},    {"YYW", Aspect::two_yellow_white},
        {"YfYW", Aspect::yellow_flashing_yellow_white},
    };
    for (const auto& [k, a] : keys)
        if (k == key) return a;
    return std::nullopt;
}

std::optional<SwitchPosition> switch_position_from(const std::string_view key) noexcept {
    if (key == "plus") return SwitchPosition::plus;
    if (key == "minus") return SwitchPosition::minus;
    if (key == "moving") return SwitchPosition::moving;
    if (key == "nocontrol") return SwitchPosition::no_control;
    if (key == "trailed") return SwitchPosition::trailed;
    return std::nullopt;
}

std::optional<TrainKind> train_kind_from(const std::string_view key) noexcept {
    if (key == "pass") return TrainKind::passenger;
    if (key == "freight") return TrainKind::freight;
    if (key == "suburb") return TrainKind::suburban;
    if (key == "shunt") return TrainKind::shunting;
    if (key == "other") return TrainKind::other;
    return std::nullopt;
}

void aspect_lenses(const Aspect aspect, const std::string_view lenses, std::set<int>& lit, std::set<int>& flashing) {
    struct Lamp {
        std::string_view lens;
        int nth;
        bool flashing;
    };
    std::vector<Lamp> lamps;
    switch (aspect) {
    case Aspect::red: lamps = {{"К", 0, false}}; break;
    case Aspect::yellow: lamps = {{"Ж", 0, false}}; break;
    case Aspect::two_yellow: lamps = {{"Ж", 0, false}, {"Ж", 1, false}}; break;
    case Aspect::green: lamps = {{"З", 0, false}}; break;
    case Aspect::green_flashing: lamps = {{"З", 0, true}}; break;
    case Aspect::yellow_flashing: lamps = {{"Ж", 0, true}}; break;
    case Aspect::yellow_flashing_yellow: lamps = {{"Ж", 0, true}, {"Ж", 1, false}}; break;
    case Aspect::white: lamps = {{"Б", 0, false}}; break;
    case Aspect::blue: lamps = {{"С", 0, false}}; break;
    case Aspect::invitation: lamps = {{"К", 0, false}, {"Б", 0, true}}; break;
    case Aspect::yellow_white: lamps = {{"Ж", 0, false}, {"Б", 0, false}}; break;
    case Aspect::green_white: lamps = {{"З", 0, false}, {"Б", 0, false}}; break;
    case Aspect::two_yellow_white: lamps = {{"Ж", 0, false}, {"Ж", 1, false}, {"Б", 0, false}}; break;
    case Aspect::yellow_flashing_yellow_white: lamps = {{"Ж", 0, true}, {"Ж", 1, false}, {"Б", 0, false}}; break;
    case Aspect::off:
    case Aspect::unknown: break;
    }
    const auto all = letters(lenses);
    for (const auto& lamp : lamps) {
        std::vector<int> found;
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i] == lamp.lens) found.push_back(static_cast<int>(i));
        if (found.empty()) continue;
        const int i = found[static_cast<std::size_t>(std::min<int>(lamp.nth, static_cast<int>(found.size()) - 1))];
        lit.insert(i);
        if (lamp.flashing) flashing.insert(i);
    }
}

void LiveState::set_route(const RouteDef& route) {
    for (const auto& [number, branch] : route.switches) {
        auto& s = switches[number];
        s.position = branch == Branch::minus ? SwitchPosition::minus : SwitchPosition::plus;
        s.in_route = true;
    }
    routes.push_back({route.shunting, route.path});
}

Fonts add_fonts() {
    auto& io = ImGui::GetIO();
    // With every arrow and the mathematical operators (≥, ≈, −) the fonts have.
    static const ImWchar ranges[] = {0x0020, 0x00FF, 0x0400, 0x052F, 0x2010, 0x205E, 0x2116, 0x2116, 0x2190, 0x21FF, 0x2200, 0x22FF, 0};
    const auto load = [&](std::vector<std::pair<float, ImFont*>>& list, std::initializer_list<const char*> files,
                          std::initializer_list<float> sizes) {
        list.clear();
        if (const auto file = core::system_font_file(files)) {
            for (const float size : sizes)
                if (auto* font = io.Fonts->AddFontFromFileTTF(file->c_str(), size, nullptr, ranges)) list.emplace_back(size, font);
        }
    };
    // Arial's pixel size in ImGui is its ascent to descent, 1.117 em: these
    // are the mock-ups' 12..21 px em sizes.
    load(sans_sizes(), {"arial.ttf", "Arial", "segoeui.ttf", "Segoe UI", "DejaVuSans.ttf"},
         {14.0f, 15.0f, 16.0f, 17.0f, 18.0f, 19.0f, 21.0f});
    load(sans_bold_sizes(), {"arialbd.ttf", "Arial Bold", "segoeuib.ttf", "Segoe UI Bold", "DejaVuSans-Bold.ttf"},
         {14.0f, 15.0f, 16.0f, 17.0f, 18.0f, 19.0f, 21.0f, 23.0f, 25.0f});
    load(mono_bold_sizes(), {"consolab.ttf", "Consolas Bold", "courbd.ttf", "Courier New Bold", "DejaVuSansMono-Bold.ttf"},
         {13.0f, 14.0f, 15.0f, 16.0f});
    Fonts fonts;
    if (!sans_sizes().empty()) fonts.sans = sans_sizes().front().second;
    if (!sans_bold_sizes().empty()) fonts.sans_bold = sans_bold_sizes().front().second;
    if (!mono_bold_sizes().empty()) fonts.mono_bold = mono_bold_sizes().front().second;
    return fonts;
}

void draw_icon(ImDrawList* list, const std::string_view name, const ImVec2 c, const float s, const ImU32 col, const ImU32 bg) {
    const float w = std::max(1.4f, s * 0.12f);
    if (name == "lock") {
        list->PathArcTo({c.x, c.y - s * 0.12f}, s * 0.26f, std::numbers::pi_v<float>, 2.0f * std::numbers::pi_v<float>, 12);
        list->PathStroke(col, 0, w);
        list->AddLine({c.x - s * 0.26f, c.y - s * 0.12f}, {c.x - s * 0.26f, c.y}, col, w);
        list->AddLine({c.x + s * 0.26f, c.y - s * 0.12f}, {c.x + s * 0.26f, c.y}, col, w);
        list->AddRectFilled({c.x - s * 0.38f, c.y - s * 0.02f}, {c.x + s * 0.38f, c.y + s * 0.44f}, col, s * 0.06f);
        list->AddCircleFilled({c.x, c.y + s * 0.2f}, s * 0.07f, bg);
    } else if (name == "key") {
        list->AddCircle({c.x - s * 0.22f, c.y}, s * 0.22f, col, 16, std::max(1.4f, s * 0.11f));
        list->AddLine(c, {c.x + s * 0.46f, c.y}, col, w);
        list->AddLine({c.x + s * 0.34f, c.y}, {c.x + s * 0.34f, c.y + s * 0.2f}, col, std::max(1.4f, s * 0.11f));
        list->AddLine({c.x + s * 0.46f, c.y}, {c.x + s * 0.46f, c.y + s * 0.24f}, col, std::max(1.4f, s * 0.11f));
    } else if (name == "cross") {
        const float k = 0.32f;
        list->AddLine({c.x - s * k, c.y - s * k}, {c.x + s * k, c.y + s * k}, col, std::max(1.5f, s * 0.13f));
        list->AddLine({c.x - s * k, c.y + s * k}, {c.x + s * k, c.y - s * k}, col, std::max(1.5f, s * 0.13f));
    } else if (name == "bell") {
        list->PathArcTo({c.x, c.y - s * 0.05f}, s * 0.3f, std::numbers::pi_v<float>, 2.0f * std::numbers::pi_v<float>, 12);
        list->PathLineTo({c.x + s * 0.38f, c.y + s * 0.25f});
        list->PathLineTo({c.x - s * 0.38f, c.y + s * 0.25f});
        list->PathFillConvex(col);
        list->AddRectFilled({c.x - s * 0.3f, c.y - s * 0.05f}, {c.x + s * 0.3f, c.y + s * 0.25f}, col);
        list->AddCircleFilled({c.x, c.y + s * 0.36f}, s * 0.09f, col);
    } else if (name == "shared") {
        list->AddCircle({c.x - s * 0.18f, c.y}, s * 0.26f, col, 16, w);
        list->AddCircle({c.x + s * 0.18f, c.y}, s * 0.26f, col, 16, w);
    }
    (void)bg;
}

ImVec2 train_badge_size(const TrainTag& train, const float size) {
    const Sized f = pick(mono_bold_sizes(), size);
    const Sized small = pick(mono_bold_sizes(), 13.0f);
    const float tw = f.font->CalcTextSizeA(f.size, FLT_MAX, 0.0f, train.number.c_str()).x;
    const float aw = train.dir ? 10.0f : 0.0f;
    const float dw = train.delay.empty() ? 0.0f : small.font->CalcTextSizeA(small.size, FLT_MAX, 0.0f, train.delay.c_str()).x + 7.0f;
    return {tw + 10.0f + aw + dw, f.size + 7.0f};
}

ImRect draw_train_badge(ImDrawList* list, const ImVec2 centre, const TrainTag& train, const Fonts* fonts, const float size,
                        const ImU32 background, const bool dimmed, const bool top_left) {
    (void)fonts;
    const Sized f = pick(mono_bold_sizes(), size);
    const Sized small = pick(mono_bold_sizes(), 13.0f);
    ImU32 col = train_colour(train.kind);
    if (dimmed) col = mix(col, background, 0.5f);
    const float tw = f.font->CalcTextSizeA(f.size, FLT_MAX, 0.0f, train.number.c_str()).x;
    const float aw = train.dir ? 10.0f : 0.0f;
    const float dw = train.delay.empty() ? 0.0f : small.font->CalcTextSizeA(small.size, FLT_MAX, 0.0f, train.delay.c_str()).x + 7.0f;
    const float w = tw + 10.0f + aw + dw;
    const float h = f.size + 7.0f;
    const ImVec2 p0 = top_left ? ImVec2{std::floor(centre.x), std::floor(centre.y)}
                               : ImVec2{std::floor(centre.x - w / 2), std::floor(centre.y - h / 2)};
    if (train.selected) list->AddRect(p0 - ImVec2{3, 3}, p0 + ImVec2{w + 3, h + 3}, named("selected"), 3.0f, 0, 2.0f);
    list->AddRectFilled(p0, p0 + ImVec2{w, h}, background, 2.0f);
    list->AddRect(p0, p0 + ImVec2{w, h}, col, 2.0f, 0, 1.5f);
    const float tx = p0.x + 5.0f + (train.dir < 0 ? aw : 0.0f);
    text(list, f, {tx, p0.y + h / 2}, "lm", col, train.number);
    if (train.dir) {
        const float ax = train.dir > 0 ? p0.x + w - 5.0f - dw - 3.0f : p0.x + 7.0f;
        const float ay = p0.y + h / 2;
        const float d = train.dir > 0 ? 1.0f : -1.0f;
        triangle(list, {ax - 3.5f * d, ay - 4.5f}, {ax + 3.5f * d, ay}, {ax - 3.5f * d, ay + 4.5f}, col);
    }
    if (!train.delay.empty()) {
        const bool early = train.delay.starts_with("-") || train.delay.starts_with("\xE2\x88\x92");
        int minutes = 0;
        for (const char ch : train.delay)
            if (ch >= '0' && ch <= '9') minutes = minutes * 10 + (ch - '0');
        ImU32 dcol = early ? named("ok") : (minutes >= 5 ? named("error") : named("warn"));
        if (dimmed) dcol = mix(dcol, background, 0.5f);
        list->AddLine({p0.x + w - dw - 1, p0.y + 3}, {p0.x + w - dw - 1, p0.y + h - 3}, mix(col, background, 0.5f));
        text(list, small, {p0.x + w - 4, p0.y + h / 2}, "rm", dcol, train.delay);
    }
    return {p0, p0 + ImVec2{w, h}};
}

ImRect draw_signal_head(ImDrawList* list, const ImVec2 top_left, const std::string_view lenses, const std::set<int>& lit, const float r,
                        const std::vector<std::string>& texts, ImFont* font, const ImU32 text_lit, const ImU32 text_dark,
                        const std::set<int>& flashing, const bool flash_lit, const bool still) {
    const auto all = letters(lenses);
    const float pad = 5.0f;
    const float hw = 2 * r + 2 * pad;
    const float hh = static_cast<float>(all.size()) * (2 * r + 5) + 2 * pad - 5;
    const float x = top_left.x;
    const float y = top_left.y;
    const ImU32 mast = rgb(120, 126, 136);
    list->AddLine({x + hw / 2 - 1.5f, y + hh}, {x + hw / 2 - 1.5f, y + hh + 3 * r}, mast, 3.0f);
    list->AddLine({x + hw / 2 - 2 * r, y + hh + 3 * r}, {x + hw / 2 + 2 * r, y + hh + 3 * r}, mast, 3.0f);
    list->AddRectFilled({x, y}, {x + hw, y + hh}, rgb(22, 24, 28), r);
    list->AddRect({x, y}, {x + hw, y + hh}, rgb(96, 102, 112), r, 0, 1.5f);
    float right = x + hw;
    if (!font) font = ImGui::GetFont();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const float cy = y + pad + r + static_cast<float>(i) * (2 * r + 5);
        const ImU32 col = lens_colour(all[i]);
        const bool flashes = flashing.contains(static_cast<int>(i));
        const bool on = lit.contains(static_cast<int>(i)) && (!flashes || flash_lit || still);
        list->AddCircleFilled({x + hw / 2, cy}, r, on ? col : mix(col, rgb(22, 24, 28), 0.82f), 24);
        list->AddCircle({x + hw / 2, cy}, r, rgb(70, 74, 82), 24, 1.0f);
        if (flashes && still) ring(list, {x + hw / 2, cy}, r + 3.0f, col);
        if (i < texts.size()) {
            const Sized f{font, font->FontSize};
            const auto box = text(list, f, {x + hw + 10, cy}, "lm", on ? text_lit : text_dark, texts[i]);
            right = std::max(right, box.Max.x);
        }
    }
    return {{x, y}, {right, y + hh + 3 * r}};
}

std::optional<ImRect> object_box(const Layout& layout, const Geometry& g, const Pick& pick) {
    const float LW = g.line;
    switch (pick.kind) {
    case PickKind::signal:
        if (const auto it = g.signal_boxes.find(pick.key); it != g.signal_boxes.end()) return it->second;
        return std::nullopt;
    case PickKind::switch_:
        if (const auto* s = layout.find_switch(pick.key)) {
            const ImVec2 p = g.to_screen(s->at);
            return ImRect{p - ImVec2{LW * 2.4f, LW * 2.4f}, p + ImVec2{LW * 2.4f, LW * 2.4f}};
        }
        return std::nullopt;
    case PickKind::train:
        if (const auto it = g.train_boxes.find(pick.key); it != g.train_boxes.end())
            return ImRect{it->second.Min - ImVec2{2, 2}, it->second.Max + ImVec2{2, 2}};
        return std::nullopt;
    case PickKind::section: {
        ImRect b{{FLT_MAX, FLT_MAX}, {-FLT_MAX, -FLT_MAX}};
        bool any = false;
        for (const auto& t : layout.tracks)
            if (t.section == pick.key) {
                b.Add(g.to_screen(t.a));
                b.Add(g.to_screen(t.b));
                any = true;
            }
        if (!any) return std::nullopt;
        return ImRect{{b.Min.x - 4, b.Min.y - LW * 1.6f}, {b.Max.x + 4, b.Max.y + LW * 1.6f}};
    }
    }
    return std::nullopt;
}

Geometry draw(ImDrawList* list, const ImRect& rect, const Layout& layout, const LiveState& st, const DrawOptions& options,
              Interaction* interaction) {
    const std::array<double, 4> view = options.view.value_or(std::array<double, 4>{layout.view[0], layout.view[1], layout.view[2], layout.view[3]});
    const float w = rect.GetWidth();
    const float h = rect.GetHeight();
    Geometry g;
    const float vx = static_cast<float>(view[2] - view[0]);
    const float vy = static_cast<float>(view[3] - view[1]);
    const float xscale = options.xscale > 0.0f ? options.xscale : 1.0f;
    g.glyph = std::min(w / (vx * xscale), h / (vy * options.yscale));
    g.unit = g.glyph * xscale;
    g.unit_y = g.glyph * options.yscale;
    g.origin = {rect.Min.x + (w - vx * g.unit) / 2 - static_cast<float>(view[0]) * g.unit,
                rect.Min.y + h / 2 + static_cast<float>((view[1] + view[3]) / 2) * g.unit_y};
    const float U = g.glyph;
    const auto G = [&](const Point p) { return g.to_screen(p); };
    const ImU32 bg = options.background;
    const float LW = std::clamp(U * 0.2f, 3.0f, 8.0f);
    g.line = LW;
    // Arial at the mock-ups' em sizes times 1.117 (ImGui's size is ascent to descent).
    constexpr float arial = 1.117f;
    const Sized f_track = pick(sans_bold_sizes(), std::clamp(U * 0.72f, 14.0f, 22.0f) * arial);
    const Sized f_sig = pick(sans_sizes(), std::clamp(U * 0.58f, 13.0f, 17.0f) * arial);
    const Sized f_sw = pick(sans_bold_sizes(), std::clamp(U * 0.58f, 13.0f, 17.0f) * arial);
    const Sized f_sec = pick(sans_sizes(), std::clamp(U * 0.5f, 13.0f, 15.0f) * arial);
    const Sized f_small = pick(sans_sizes(), 13.0f * arial);
    const float badge_size = std::clamp(U * 0.6f, 13.0f, 16.0f);

    list->PushClipRect(rect.Min, rect.Max, true);

    const bool nodata_all = st.nodata_all;
    const auto in_nodata = [&](std::string_view section) { return nodata_all || st.nodata.contains(section); };

    std::vector<std::vector<Point>> train_paths;
    std::vector<std::vector<Point>> shunt_paths;
    for (const auto& r : st.routes) (r.shunting ? shunt_paths : train_paths).push_back(r.path);
    std::set<std::string, std::less<>> occupied = st.occupied;
    for (const auto& t : st.trains)
        if (t.occupies && !t.section.empty()) occupied.insert(t.section);

    // The switches: plus by default, as the routes set them, then as told.
    std::map<std::string, SwitchState, std::less<>> sw;
    for (const auto& s : layout.switches) sw[s.number] = {};
    for (const auto& [n, s] : st.switches) sw[n] = s;

    std::vector<Point> extra;
    for (const auto* paths : {&st.routes, &st.queued, &st.preview})
        for (const auto& r : *paths) extra.insert(extra.end(), r.path.begin(), r.path.end());
    const auto pieces = layout.cut(extra);
    // No joint between two stretch arrows: only where the stretch meets the station.
    std::vector<Point> joints;
    for (const auto& j : layout.joints) {
        bool all_stretch = true;
        for (const auto& t : layout.tracks)
            if ((distance(t.a, j) < 1e-6 || distance(t.b, j) < 1e-6) && t.stretch_dir == 0) all_stretch = false;
        if (options.stretch_arrows && all_stretch) continue;
        joints.push_back(j);
    }
    const auto is_joint = [&](const Point p) {
        return std::any_of(joints.begin(), joints.end(), [&](const Point j) { return distance(j, p) < 1e-3; });
    };
    const auto is_foul = [&](const Point p) {
        return std::any_of(st.foul_joints.begin(), st.foul_joints.end(), [&](const Point j) { return distance(j, p) < 1e-3; });
    };

    // Platforms. A bar runs its platform's whole length (dispatchers
    // 2026-12-24: «платформы короткие», cut around every name and head they
    // kept 40-60 % of it); a text or a signal over it stands on a backing of
    // the band's colour with a trace of the bar's (testers 2026-12-21: a bar
    // never hides a text). The bars go to the bottom layer, the backings
    // over them, everything else on top.
    ImDrawListSplitter layers;
    layers.Split(list, 3);
    layers.SetCurrentChannel(list, 0);
    std::vector<ImRect> bars;
    const ImU32 backing_col = mix(bg, named("platform"), 0.25f);
    if (options.platforms) {
        for (const auto& p : layout.platforms) {
            const ImVec2 a = G(p.a);
            const ImVec2 b = G(p.b);
            const ImRect box{{std::min(a.x, b.x), std::min(a.y, b.y)}, {std::max(a.x, b.x), std::max(a.y, b.y)}};
            bars.push_back(box);
            // A bar seen at once, as a console's: a lighter fill than the
            // band and a light outline, apart from the track's grey and the
            // routes' and occupancy's colours (testers 2026-12-21: the dim
            // box was «платформа для карликов»). Its text, a name of its
            // own, only where it fits inside.
            list->AddRectFilled(box.Min, box.Max, named("platform"));
            list->AddRect(box.Min, box.Max, named("platform_edge"), 0.0f, 0, std::max(1.0f, LW * 0.5f));
            const ImVec2 size = f_small.font->CalcTextSizeA(f_small.size, FLT_MAX, 0.0f, p.text.data(), p.text.data() + p.text.size());
            if (!p.text.empty() && box.GetHeight() >= size.y + 2.0f && box.GetWidth() >= size.x + 6.0f)
                text(list, f_small, box.GetCenter(), "mm", named("label"), p.text);
        }
    }
    layers.SetCurrentChannel(list, 2);
    // A text's or a signal's backing where it stands over a bar (2 px round it).
    const auto backing = [&](const ImRect& r) {
        if (bars.empty()) return;
        layers.SetCurrentChannel(list, 1);
        for (const auto& b : bars) {
            const ImVec2 lo{std::max(r.Min.x - 2.0f, b.Min.x), std::max(r.Min.y - 2.0f, b.Min.y)};
            const ImVec2 hi{std::min(r.Max.x + 2.0f, b.Max.x), std::min(r.Max.y + 2.0f, b.Max.y)};
            if (hi.x > lo.x && hi.y > lo.y) list->AddRectFilled(lo, hi, backing_col);
        }
        layers.SetCurrentChannel(list, 2);
    };
    // Candidate tracks glow under the lines.
    for (const auto& t : layout.tracks)
        if (st.candidate_tracks.contains(t.section)) list->AddLine(G(t.a), G(t.b), mix(named("candidate"), bg, 0.66f), LW * 2.3f);

    // The track: each piece in its section's colour, gaps where a switch's
    // way is not set, short gaps at the joints, arrows on the stretches.
    enum Kind { free_, nodata_, train_, shunt_, release_, occupied_ };
    struct Drawn {
        int order;
        const Layout::Piece* piece;
        double da;
        double db;
        ImU32 colour;
        Kind kind;
        std::vector<Point> caps;
    };
    std::vector<Drawn> drawn;
    constexpr double gap = 0.55; // the dispatcher, 2026-12-14: «Разрывы чуть побольше»
    // An occupied switch section lights only the way its switch stands: the
    // stem and the set branch; the branch not set stays grey with its gap.
    // Both branches red only when the switch has no control or is trailed (the
    // dispatcher, 2026-12-14: «Стрелка при занятости или ложной занятости
    // горит только в том направлении, в котором переведена!»).
    // Found for a train's section too, occupied or not: its number stands on
    // the set way (train_place below).
    std::set<std::string, std::less<>> with_train;
    for (const auto& t : st.trains)
        if (!t.section.empty()) with_train.insert(t.section);
    std::set<const Layout::Piece*> unlit;
    for (const auto& s : layout.switches) {
        const auto& state = sw[s.number];
        if (state.position == SwitchPosition::no_control || state.position == SwitchPosition::trailed) continue;
        for (const auto& piece : pieces) {
            if (!occupied.contains(piece.section) && !with_train.contains(piece.section)) continue;
            const bool at_a = distance(piece.a, s.at) < 1e-6;
            if (!at_a && distance(piece.b, s.at) >= 1e-6) continue;
            const Branch br = Layout::branch_of(s, s.at, at_a ? piece.b : piece.a);
            const bool set = (br == Branch::plus && state.position == SwitchPosition::plus) ||
                             (br == Branch::minus && state.position == SwitchPosition::minus);
            if (br == Branch::stem || set) continue;
            std::vector<const Layout::Piece*> stack{&piece}; // the whole branch, within the section
            while (!stack.empty()) {
                const auto* p = stack.back();
                stack.pop_back();
                if (!unlit.insert(p).second) continue;
                for (const Point e : {p->a, p->b}) {
                    if (distance(e, s.at) < 1e-6) continue;
                    for (const auto& q : pieces)
                        if (q.section == p->section && (distance(q.a, e) < 1e-6 || distance(q.b, e) < 1e-6))
                            stack.push_back(&q);
                }
            }
        }
    }
    for (const auto& piece : pieces) {
        const Point mid{(piece.a.x + piece.b.x) / 2, (piece.a.y + piece.b.y) / 2};
        ImU32 col = named("track");
        Kind kind = free_;
        if (st.nodata.contains(piece.section)) {
            col = named("nodata");
            kind = nodata_;
        } else if (occupied.contains(piece.section) && !unlit.contains(&piece)) {
            col = named("occupied");
            kind = occupied_;
        } else if (st.release.contains(piece.section)) {
            col = named("route");
            kind = release_;
        } else if (Layout::on_path(mid, train_paths)) {
            col = named("route");
            kind = train_;
        } else if (Layout::on_path(mid, shunt_paths)) {
            col = named("shunt_route");
            kind = shunt_;
        }
        if (nodata_all) col = kind == free_ ? named("nodata") : mix(col, bg, 0.5f);
        Drawn d{0, &piece, 0.0, 0.0, col, kind, {}};
        d.order = kind == occupied_ ? 3 : kind == release_ ? 2 : (kind == train_ || kind == shunt_) ? 1 : 0;
        for (const auto& [end, other, first] : {std::tuple{piece.a, piece.b, true}, std::tuple{piece.b, piece.a, false}}) {
            bool gapped = false;
            if (const auto* s = layout.switch_at(end)) {
                const Branch br = Layout::branch_of(*s, end, other);
                const auto& state = sw[s->number];
                const bool set = (br == Branch::plus && state.position == SwitchPosition::plus) ||
                                 (br == Branch::minus && state.position == SwitchPosition::minus);
                if (br != Branch::stem && !set) {
                    gapped = true;
                    (first ? d.da : d.db) = gap;
                }
            }
            if (is_joint(end)) {
                double& cut = first ? d.da : d.db;
                cut = std::max(cut, 0.08);
            } else if (!gapped) {
                d.caps.push_back(end);
            }
        }
        drawn.push_back(std::move(d));
    }
    std::stable_sort(drawn.begin(), drawn.end(), [](const Drawn& a, const Drawn& b) { return a.order < b.order; });
    for (const auto& d : drawn) {
        const auto& piece = *d.piece;
        if (options.stretch_arrows && piece.stretch_dir != 0) {
            const ImU32 acol = (d.kind == occupied_ || d.kind == nodata_) ? d.colour : named("track");
            const bool forward = (piece.b.x - piece.a.x) * piece.stretch_dir > 0;
            const ImVec2 A = forward ? G(piece.a) : G(piece.b);
            const ImVec2 B = forward ? G(piece.b) : G(piece.a);
            const float ls = length(B - A);
            if (ls <= 1.0f) continue;
            const ImVec2 u = (B - A) * (1.0f / ls);
            const float alen = std::min(ls - LW * 2.4f, std::max(U * 0.9f, LW * 5.0f));
            const float m0 = ls / 2 - alen / 2;
            const ImVec2 s0 = A + u * m0;
            const ImVec2 tip = A + u * (m0 + alen);
            const float hl = LW * 1.6f;
            const float hw = LW * 1.15f;
            const ImVec2 base = tip - u * hl;
            list->AddLine(s0, base, acol, LW * 0.62f);
            triangle(list, tip, {base.x - u.y * hw, base.y + u.x * hw}, {base.x + u.y * hw, base.y - u.x * hw}, acol);
            continue;
        }
        const double l = distance(piece.a, piece.b);
        const double ux = (piece.b.x - piece.a.x) / l;
        const double uy = (piece.b.y - piece.a.y) / l;
        // The gaps are grid units along the piece. Where the columns are not a
        // unit apart (a layout with its own spacing) they keep their size on
        // the screen instead — the unit's part a level piece has on a square
        // grid — or a crossover one column long would be all gap.
        double da = d.da, db = d.db;
        if (xscale != 1.0f) {
            const double px = length(G(piece.b) - G(piece.a)) / l; // px per grid unit along it
            if (px > 1e-6) {
                da *= U * 1.1 / px;
                db *= U * 1.1 / px;
            }
        }
        const Point p{piece.a.x + ux * da, piece.a.y + uy * da};
        const Point q{piece.b.x - ux * db, piece.b.y - uy * db};
        list->AddLine(G(p), G(q), d.colour, LW);
        for (const auto& e : d.caps) list->AddCircleFilled(G(e), LW / 2 - 0.2f, d.colour, 12);
        if (d.kind == release_) {
            const ImVec2 P0 = G(p);
            const ImVec2 Q0 = G(q);
            const float lp = length(Q0 - P0);
            const ImVec2 n{-(Q0.y - P0.y) / lp, (Q0.x - P0.x) / lp};
            const float step = std::max(7.0f, U * 0.42f);
            for (float t = step / 2; t < lp; t += step) {
                const ImVec2 c = P0 + (Q0 - P0) * (t / lp);
                list->AddLine(c - n * (LW * 0.75f), c + n * (LW * 0.75f), named("release"), std::max(2.0f, LW * 0.45f));
            }
        }
    }

    // Queued routes: a dotted line beside the path; the preview dashed over it.
    for (const auto& r : st.queued) {
        for (std::size_t i = 0; i + 1 < r.path.size(); ++i) {
            const ImVec2 A = G(r.path[i]);
            const ImVec2 B = G(r.path[i + 1]);
            const float l = length(B - A);
            if (l <= 0.0f) continue;
            ImVec2 n{(B.y - A.y) / l, -(B.x - A.x) / l};
            if (n.y < 0 || (std::abs(n.y) < 1e-6f && n.x < 0)) n = n * -1.0f;
            const float off = std::max(7.0f, U * 0.38f);
            dashed(list, {A + n * off, B + n * off}, named("queued"), 2.0f, 4.0f, 4.0f);
        }
    }
    for (const auto& r : st.preview) {
        std::vector<ImVec2> pts;
        for (const auto& p : r.path) pts.push_back(G(p));
        dashed(list, pts, named("preview"), LW * 0.62f, std::max(8.0f, U * 0.5f), std::max(5.0f, U * 0.3f));
    }

    // Joints: a short stroke across the track (turned with it on a crossover,
    // the dispatcher 2026-12-14); buffers.
    for (const auto& j : joints) {
        const Point dir = layout.track_direction(j);
        const ImVec2 a = G(j);
        const ImVec2 b = G({j.x + dir.x * 0.01, j.y + dir.y * 0.01});
        const float l = std::max(1e-6f, length(b - a));
        const ImVec2 n{-(b.y - a.y) / l, (b.x - a.x) / l};
        const float k = LW * 1.35f;
        list->AddLine(a - n * k, a + n * k, is_foul(j) ? named("joint_foul") : named("joint"), 1.6f);
    }
    for (const auto& b : layout.buffers) {
        const ImVec2 p = G(b);
        list->AddLine({p.x + 2, p.y - LW * 2}, {p.x + 2, p.y + LW * 2}, named("track"), LW * 0.9f);
    }

    // Switches: the normal position's stroke along the plus way (constant),
    // the number at it, the signs of the state on the point. The stroke stands
    // right at the switch (the dispatcher, 2026-12-14: «Номера стрелок с чертой
    // нормального положения должны быть прямо над ней (рядом)») and slides
    // further along only while its number would overlap one already placed.
    std::vector<ImRect> placed_numbers;
    for (const auto& s : layout.switches) {
        const auto& state = sw[s.number];
        const ImVec2 at = G(s.at);
        bool nd = nodata_all;
        for (const auto& t : layout.tracks)
            if ((distance(t.a, s.at) < 1e-6 || distance(t.b, s.at) < 1e-6) && st.nodata.contains(t.section)) nd = true;
        ImU32 col = named("switch_number");
        if (nd) col = named("nodata");
        if (state.local) col = named("local");
        const ImVec2 plus = G(s.plus);
        const ImVec2 minus = G(s.minus);
        const float lp = std::max(1e-6f, length(plus - at));
        const ImVec2 u = (plus - at) * (1.0f / lp);
        ImVec2 n{-u.y, u.x};
        if (n.x * (minus.x - at.x) + n.y * (minus.y - at.y) > 0) n = n * -1.0f;
        const float off = std::max(5.0f, U * 0.26f);
        const ImVec2 size = f_sw.font->CalcTextSizeA(f_sw.size, FLT_MAX, 0.0f, s.number.c_str());
        const float cap = f_sw.size * 0.62f;
        const float reach = std::abs(n.x) * size.x / 2 + std::abs(n.y) * cap / 2 + 3.0f;
        float from = s.stroke_from, to = s.stroke_to;
        const float side = s.other_side ? -1.0f : 1.0f; // the number mirrored through the point (the builder)
        for (int attempt = 0; attempt < 3; ++attempt) {
            const ImVec2 ctr = at + (u * (U * (from + to) * 0.5f) + n * (off + reach)) * side;
            const ImRect nb{{ctr.x - size.x / 2 - 2, ctr.y - cap / 2 - 2}, {ctr.x + size.x / 2 + 2, ctr.y + cap / 2 + 2}};
            bool clash = false;
            for (const auto& b : placed_numbers) clash = clash || b.Overlaps(nb);
            if (!clash) break;
            from += 0.75f;
            to += 0.75f;
        }
        const ImVec2 sa = at + u * (U * from) + n * off;
        const ImVec2 sb = at + u * (U * to) + n * off;
        list->AddLine(sa, sb, named("stroke"), 2.2f);
        const ImVec2 mid = (sa + sb) * 0.5f;
        const ImRect tb = text(list, f_sw, at + (mid - at + n * reach) * side, "mm", col, s.number);
        backing(tb);
        placed_numbers.push_back(tb);
        ImRect box = tb;
        if (state.local) {
            const float ksz = std::max(13.0f, U * 0.62f);
            const ImVec2 ic{tb.Min.x - ksz / 2 - 5, (tb.Min.y + tb.Max.y) / 2};
            draw_icon(list, "key", ic, ksz, named("local"), bg);
            box.Min.x = ic.x - ksz / 2;
        }
        if (state.shared) {
            const ImVec2 ic{tb.Max.x + 10, (tb.Min.y + tb.Max.y) / 2};
            draw_icon(list, "shared", ic, std::max(12.0f, U * 0.5f), named("info"), bg);
            box.Max.x = ic.x + 6;
        }
        const float k = LW * 1.7f;
        if (state.blocked) {  // directive ИЗ: the frame over the point, the position seen under it
            list->AddRect(at - ImVec2{k, k}, at + ImVec2{k, k}, named("sw_lock"), 0.0f, 0, 1.8f);
        }
        if (state.position == SwitchPosition::no_control || state.position == SwitchPosition::trailed) {
            // A red circle with «!» in it (the dispatcher, 2026-12-14: «в кружке
            // должен быть еще нарисован красный восклицательный знак»); a trailed
            // switch the same («Взрез имеет такое же обозначение как и потеря
            // контроля»): the protocol and the object panel tell them apart.
            const float r = LW * 1.6f;
            const ImU32 red = named("nocontrol");
            list->AddCircleFilled(at, r, bg, 24);
            list->AddCircle(at, r, red, 24, 2.0f);
            list->AddLine({at.x, at.y - r * 0.55f}, {at.x, at.y + r * 0.12f}, red, std::max(1.6f, r * 0.24f));
            list->AddCircleFilled({at.x, at.y + r * 0.45f}, std::max(1.0f, r * 0.14f), red, 12);
        }
        g.switch_boxes[s.number] = box;
    }

    // Signals: every lens of the signal, the lit ones in their colours (the
    // dispatcher, 2026-12-14: «Розжиг настоящий»); the mast at the joint,
    // the head pointing the way its trains go, the name behind the mast
    // («поверни как было», the same dispatcher).
    const float r_l = std::clamp(U * 0.22f, 4.0f, 7.0f);
    for (const auto& s : layout.signals) {
        if (options.stretch_arrows && s.kind == SignalKind::block) continue; // the ДСП's console: no block signals
        SignalState state;
        if (const auto it = st.signals.find(s.name); it != st.signals.end()) state = it->second;
        Aspect aspect = state.aspect.value_or(s.kind == SignalKind::shunt ? Aspect::blue : s.kind == SignalKind::block ? Aspect::green : Aspect::red);
        bool nd = nodata_all;
        for (const auto& t : layout.tracks)
            if ((distance(t.a, s.at) < 1e-6 || distance(t.b, s.at) < 1e-6) && st.nodata.contains(t.section)) nd = true;
        if (nd && !nodata_all) aspect = Aspect::unknown;
        const ImVec2 base = G(s.at);
        int side = s.dir > 0 ? 1 : -1;
        if (s.wrong_track) side = -side; // left of the way its trains run
        if (s.other_side) side = -side;  // away from a platform's bar (the builder)
        const float d = static_cast<float>(s.dir);
        const float r = r_l * (s.kind == SignalKind::shunt ? 0.9f : 1.0f);
        const float sy = base.y + side * (LW / 2 + U * 0.62f);
        const ImU32 mast = nodata_all ? mix(named("mast"), bg, 0.5f) : named("mast");
        list->AddLine({base.x, base.y + side * (LW / 2 + 1)}, {base.x, sy}, mast, 1.6f);
        const float arm = U * 0.2f;
        list->AddLine({base.x, sy}, {base.x + d * arm, sy}, mast, 1.6f);
        const auto lens = letters(s.lenses);
        std::set<int> lit;
        std::set<int> flashing;
        aspect_lenses(aspect, s.lenses, lit, flashing);
        const float step = 2 * r + 1.2f;
        const int n_l = static_cast<int>(lens.size());
        float lens_x0 = FLT_MAX;
        float lens_x1 = -FLT_MAX;
        std::vector<float> centres;
        for (int i = 0; i < n_l; ++i) {
            const float cx = base.x + d * (arm + r + static_cast<float>(n_l - 1 - i) * step); // the bottom lens next to the mast
            centres.push_back(cx);
            ImU32 colr = lens_colour(lens[static_cast<std::size_t>(i)]);
            if (aspect == Aspect::unknown) {
                list->AddCircleFilled({cx, sy}, r, bg, 20);
                list->AddCircle({cx, sy}, r, named("nodata"), 20, 1.2f);
            } else if (lit.contains(i) && (!flashing.contains(i) || still_lit(options))) {
                if (nodata_all) colr = mix(colr, bg, 0.5f);
                list->AddCircleFilled({cx, sy}, r, colr, 20);
                list->AddCircle({cx, sy}, r, nodata_all ? mix(rgb(206, 210, 218), bg, 0.5f) : rgb(206, 210, 218), 20, 1.0f);
                if (flashing.contains(i) && options.still) ring(list, {cx, sy}, r + 3.5f, colr);
            } else { // dark, a trace of its colour so the lens can be told
                list->AddCircleFilled({cx, sy}, r, mix(colr, rgb(22, 24, 28), 0.84f), 20);
                list->AddCircle({cx, sy}, r, mix(colr, rgb(22, 24, 28), 0.62f), 20, 1.0f);
            }
            lens_x0 = std::min(lens_x0, cx);
            lens_x1 = std::max(lens_x1, cx);
        }
        if (aspect == Aspect::unknown && !centres.empty())
            text(list, pick(sans_bold_sizes(), std::max(10.0f, r * 1.5f) * arial), {centres[centres.size() / 2], sy + 0.5f}, "mm",
                 named("nodata"), "?");
        const float ringw = flashing.empty() ? 0.0f : 4.0f;
        lens_x0 -= r + ringw;
        lens_x1 += r + ringw;
        ImU32 name_col = nd ? named("nodata") : named("label");
        if (st.candidate_signals.contains(s.name)) name_col = named("candidate");
        ImRect nb;
        if (s.name_ahead) { // past the head
            const float beyond = d > 0 ? lens_x1 : lens_x0;
            nb = text(list, f_sig, {beyond + d * 4, sy}, d > 0 ? "lm" : "rm", name_col, s.name);
        } else {
            nb = text(list, f_sig, {base.x - d * 4, sy}, d > 0 ? "rm" : "lm", name_col, s.name);
        }
        const float bx0 = std::min({nb.Min.x, lens_x0, base.x});
        const float bx1 = std::max({nb.Max.x, lens_x1, base.x});
        const ImRect box{{bx0 - 3, sy - r - 4}, {bx1 + 3, sy + r + 4}};
        backing({{std::min(bx0, base.x - 1.0f), std::min(nb.Min.y, sy - r)}, {std::max(bx1, base.x + 1.0f), std::max(nb.Max.y, sy + r)}});
        if (state.blocked) {
            draw_icon(list, "lock", {d > 0 ? lens_x1 + 10 : lens_x0 - 10, sy - side * (r + 6)}, std::max(13.0f, U * 0.6f), named("blocked"), bg);
            list->AddLine({lens_x0, sy - r - 1}, {lens_x1, sy + r + 1}, named("blocked"), 2.0f);
        }
        if (st.candidate_signals.contains(s.name)) // a dashed light-blue frame, as an МПЦ's АРМ hints the ends
            dashed(list, {box.Min, {box.Max.x, box.Min.y}, box.Max, {box.Min.x, box.Max.y}, box.Min}, named("candidate"), 2.0f, 5.0f,
                   3.5f);
        g.signal_boxes[s.name] = box;
    }

    // Track numbers, section names, release timers, the neighbours, the
    // stretches' direction lamps.
    if (options.track_numbers) {
        for (const auto& l : layout.track_labels) {
            const ImU32 colr = st.candidate_tracks.contains(l.section) ? named("candidate")
                                                                          : (l.small ? rgb(210, 216, 226) : rgb(226, 230, 238));
            const Sized f = l.small ? pick(sans_bold_sizes(), std::clamp(U * 0.58f, 13.0f, 17.0f) * arial) : f_track;
            const ImVec2 p = G(l.at);
            if (l.below) backing(text(list, f, {p.x, p.y + LW / 2 + 3}, "mt", colr, l.text)); // a platform's bar over its line
            else backing(text(list, f, {p.x, p.y - LW / 2 - 3}, "mb", colr, l.text));
        }
    }
    if (options.section_names) {
        for (const auto& l : layout.section_labels) {
            // A release timer in the section's middle stands where its name is.
            if (const auto r = st.release.find(l.section); r != st.release.end() && r->second.timer && !r->second.at) continue;
            backing(text(list, f_sec, G(l.at), "mm", st.nodata.contains(l.section) ? named("nodata") : named("section_label"), l.text));
        }
    }
    for (const auto& [section, rv] : st.release) {
        if (!rv.timer) continue;
        const auto mid = rv.at ? rv.at : layout.section_middle(section);
        if (!mid) continue;
        const ImVec2 p = G(*mid);
        const Sized f = pick(mono_bold_sizes(), 13.0f);
        const float rr = 6.5f;
        const float tw = f.font->CalcTextSizeA(f.size, FLT_MAX, 0.0f, rv.left.c_str()).x;
        const float pw = 6 + 2 * rr + 4 + tw + 6;
        const float ph = 19.0f;
        const ImRect box{{p.x - pw / 2, p.y - ph / 2}, {p.x + pw / 2, p.y + ph / 2}};
        list->AddRectFilled(box.Min, box.Max, rgb(14, 14, 16), ph / 2);
        list->AddRect(box.Min, box.Max, named("release"), ph / 2, 0, 1.5f);
        const ImVec2 c{box.Min.x + 6 + rr, p.y};
        list->AddCircleFilled(c, rr, mix(named("release"), rgb(14, 14, 16), 0.8f), 20);
        if (rv.fraction > 0.0f) {
            list->PathLineTo(c);
            const float a0 = -std::numbers::pi_v<float> / 2;
            list->PathArcTo(c, rr - 1.5f, a0, a0 + 2 * std::numbers::pi_v<float> * std::min(1.0f, rv.fraction), 24);
            list->PathFillConvex(named("release"));
        }
        list->AddCircleFilled(c, rr * 0.42f, rgb(14, 14, 16), 12);
        text(list, f, {box.Min.x + 6 + 2 * rr + 4, p.y}, "lm", named("release"), rv.left);
    }
    if (options.stretches) {
        const Sized f_st = pick(sans_bold_sizes(), std::clamp(U * 0.75f, 15.0f, 21.0f) * arial);
        for (const auto& e : layout.stretch_ends) {
            const ImVec2 a = G(e.at);
            const ImRect nb = text(list, f_st, a, e.right ? "rb" : "lb", rgb(226, 232, 240), e.name);
            text(list, f_sec, {a.x, nb.Max.y + 4}, e.right ? "rt" : "lt", rgb(140, 148, 160), e.info);
        }
    }
    for (const auto& m : layout.direction_marks) {
        int d = m.normal_dir;
        if (const auto side = st.stretch_dir.find(m.stretch); side != st.stretch_dir.end())
            if (const auto it = side->second.find(m.track); it != side->second.end()) d = it->second;
        const ImU32 colr = d == m.normal_dir ? rgb(170, 178, 190) : named("warn");
        const ImVec2 pa = G(m.at);
        const float yy = pa.y - LW / 2 - U * 0.42f;
        const float k = std::max(5.0f, U * 0.24f);
        triangle(list, {pa.x - k * d, yy - k * 0.8f}, {pa.x + k * d, yy}, {pa.x - k * d, yy + k * 0.8f}, colr);
    }

    // Trains. In a switch section the number stands on the way the switch is
    // set to, where the train is: the middle of the longest piece of that
    // way, the level ones first (Layout::section_middle's rule). The testers,
    // 2026-12-18: a train received onto track 6 had its number on the
    // section's branch to track 4, beside the train that stood there. A
    // section with no branch off its way (or a switch without control): its
    // middle as ever.
    const auto train_place = [&](const std::string& section) -> std::optional<Point> {
        bool branch_off = false;
        std::optional<std::pair<double, Point>> best;
        for (const auto& piece : pieces) {
            if (piece.section != section) continue;
            if (unlit.contains(&piece)) {
                branch_off = true;
                continue;
            }
            const double l = distance(piece.a, piece.b) * (piece.a.y == piece.b.y ? 1.0 : 0.5);
            if (!best || l > best->first + 1e-6) best = std::pair{l, Point{(piece.a.x + piece.b.x) / 2, (piece.a.y + piece.b.y) / 2}};
        }
        if (!branch_off || !best) return layout.section_middle(section);
        return best->second;
    };
    if (options.train_numbers) {
        for (const auto& t : st.trains) {
            Point at{0.0, 0.0};
            // A scene's own x is along the row of the section's middle, as it was drawn for.
            const auto mid = t.section.empty() ? std::optional<Point>{} : t.x ? layout.section_middle(t.section) : train_place(t.section);
            if (mid) at = *mid;
            if (t.x) at.x = *t.x;
            ImVec2 p = G(at);
            if (t.side < 0) p.y -= LW / 2 + U * 0.62f;
            else if (t.side > 0) p.y += LW / 2 + U * 0.62f;
            // Several trains in one section (a train and the cars it left, a move at cars): their plates
            // side by side in the order given, the row centred on the section's place.
            if (!t.x && !t.section.empty()) {
                const float gap = 4.0f;
                float before = 0.0f, total = 0.0f;
                int count = 0;
                for (const auto& o : st.trains) {
                    if (o.x || o.section != t.section || o.side != t.side) continue;
                    const float w = train_badge_size(o, badge_size).x;
                    if (&o < &t) before += w + gap;
                    total += w + (count > 0 ? gap : 0.0f);
                    ++count;
                }
                if (count > 1) p.x += before + train_badge_size(t, badge_size).x / 2 - total / 2;
            }
            g.train_boxes[t.number] = draw_train_badge(list, p, t, options.fonts, badge_size, rgb(12, 13, 16), nodata_all);
        }
    }

    // Picks under the mouse: trains, signals, switches, then sections.
    std::optional<Pick> hovered;
    if (interaction) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        if (rect.Contains(mouse)) {
            for (const auto& [k, b] : g.train_boxes)
                if (!hovered && b.Contains(mouse)) hovered = Pick{PickKind::train, k};
            for (const auto& [k, b] : g.signal_boxes)
                if (!hovered && b.Contains(mouse)) hovered = Pick{PickKind::signal, k};
            for (const auto& s : layout.switches) {
                const ImVec2 p = G(s.at);
                const ImRect b{p - ImVec2{LW * 2.4f, LW * 2.4f}, p + ImVec2{LW * 2.4f, LW * 2.4f}};
                if (!hovered && (b.Contains(mouse) || g.switch_boxes[s.number].Contains(mouse))) hovered = Pick{PickKind::switch_, s.number};
            }
            if (!hovered) {
                float best = LW * 1.8f;
                for (const auto& piece : layout.pieces) {
                    const ImVec2 a = G(piece.a);
                    const ImVec2 b = G(piece.b);
                    const ImVec2 ab = b - a;
                    const float l2 = ab.x * ab.x + ab.y * ab.y;
                    const float t = l2 > 0 ? std::clamp(((mouse.x - a.x) * ab.x + (mouse.y - a.y) * ab.y) / l2, 0.0f, 1.0f) : 0.0f;
                    const float dist = length(a + ab * t - mouse);
                    if (dist < best) {
                        best = dist;
                        hovered = Pick{PickKind::section, piece.section};
                    }
                }
            }
            interaction->hovered = hovered;
            if (hovered && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) interaction->clicked = hovered;
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) interaction->right_clicked = hovered;
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) interaction->middle_clicked = hovered;
            }
        }
    }

    // Frames: the chosen objects, and the one under the mouse.
    const auto frame_of = [&](const Pick& pick) { return object_box(layout, g, pick); };
    for (const auto& pick : st.selected)
        if (const auto b = frame_of(pick)) list->AddRect(b->Min - ImVec2{2, 2}, b->Max + ImVec2{2, 2}, named("selected"), 3.0f, 0, 2.0f);
    if (hovered && std::find(st.selected.begin(), st.selected.end(), *hovered) == st.selected.end())
        if (const auto b = frame_of(*hovered))
            list->AddRect(b->Min - ImVec2{2, 2}, b->Max + ImVec2{2, 2}, mix(named("selected"), bg, 0.45f), 3.0f, 0, 1.5f);

    layers.Merge(list);
    list->PopClipRect();
    return g;
}

} // namespace openrts::diagram
