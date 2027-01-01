// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openrts-menu-mockups: the menus' mockups drawn with the game's own ImGui
// look and fonts, for players to choose from before the real menus are
// written. They come in generations: three variants, the players pick one,
// the next generation grows from the pick. Russian only: the pictures go to
// the players as they are. Not shipped.
//
//   openrts-menu-mockups [--screen <name>] [--capture <file.png>] [--size <w>x<h>]
//
// Screens: launcher (the start menu's Graphics tab); the game's Esc menu,
// generation 1: esc-a-main, esc-a-graphics (A: a list, a page each),
// esc-b-graphics, esc-b-saves (B: the sections at the left), esc-c-main,
// esc-c-saves (C: tiles). Without --capture the window stays and the menus
// can be clicked through.
//
// The Esc menu is drawn over the game: here the space round it is pure
// magenta, the key a game picture is laid under afterwards.

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <imgui.h>

#include "menu_style.hpp"
#include "ui_fonts.hpp"
#include "viewer_scene.hpp"
#include "window_viewer.hpp"

namespace {

using namespace openrts;

constexpr ImVec4 rgb(const int r, const int g, const int b) {
    return {static_cast<float>(r) / 255.0f, static_cast<float>(g) / 255.0f, static_cast<float>(b) / 255.0f, 1.0f};
}

constexpr ImVec4 green = rgb(41, 133, 80), green_hovered = rgb(51, 158, 96), green_active = rgb(36, 115, 69);
constexpr ImVec4 plain = rgb(34, 50, 74), plain_hovered = rgb(44, 64, 94), plain_active = rgb(52, 76, 110);
constexpr ImVec4 dim = rgb(154, 161, 171), bright = rgb(240, 242, 246), warn = rgb(255, 112, 100), amber = rgb(232, 172, 92);
constexpr ImVec4 blue = rgb(63, 143, 232), track = rgb(38, 48, 61);
constexpr ImVec4 menu_bg = rgb(19, 22, 27), row_bg = rgb(25, 29, 36), row_focus = rgb(31, 46, 70);
constexpr ImVec4 tile_bg = rgb(29, 34, 43), tile_hovered = rgb(38, 46, 58), chosen_bg = rgb(32, 62, 104);

[[nodiscard]] ImU32 colour(const ImVec4& c) { return ImGui::GetColorU32(c); }

void push_buttons(const ImVec4& base, const ImVec4& hovered, const ImVec4& active) {
    ImGui::PushStyleColor(ImGuiCol_Button, base);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hovered);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, active);
}

void dim_text(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, dim);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

void large_text(const char* text, const ImVec4& tint = bright) {
    auto* large = viewer::large_font();
    if (large) ImGui::PushFont(large);
    ImGui::TextColored(tint, "%s", text);
    if (large) ImGui::PopFont();
}

// The middle of a font's capitals below its line's top. The fonts' boxes
// differ (Segoe UI's capitals sit lower in theirs than Consolas's), so text
// of two fonts on one row is put by its capitals' middle, not by its box.
float caps_middle(ImFont* font, const float size) {
    const ImFontGlyph* glyph = font->FindGlyph(static_cast<ImWchar>(u'Н'));
    if (glyph == nullptr || glyph->Y1 <= glyph->Y0) return size * 0.5f;
    return (glyph->Y0 + glyph->Y1) * 0.5f * size / font->FontSize;
}

float font_size(ImFont* font) { return font == ImGui::GetFont() ? ImGui::GetFontSize() : font->FontSize; }

ImFont* large_or_default() { return viewer::large_font() ? viewer::large_font() : ImGui::GetFont(); }

// `text` drawn with its capitals' middle at `at.y`.
void text_on_middle(ImDrawList* list, ImFont* font, const ImVec2 at, const ImU32 tint, const char* text) {
    const float size = font_size(font);
    list->AddText(font, size, {std::round(at.x), std::round(at.y - caps_middle(font, size))}, tint, text);
}

// Text in `font` right after a framed widget (a button) on its line, its
// capitals on the middle of the widget's text.
void text_beside_frame(ImFont* font, const char* text, const ImVec4& tint) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float middle = at.y + ImGui::GetStyle().FramePadding.y + caps_middle(ImGui::GetFont(), ImGui::GetFontSize());
    text_on_middle(ImGui::GetWindowDrawList(), font, {at.x, middle}, colour(tint), text);
    ImGui::Dummy({font->CalcTextSizeA(font_size(font), FLT_MAX, 0.0f, text).x, ImGui::GetFrameHeight()});
}

// Choices side by side, the chosen one green: the one clicked, else -1.
// `warn_at`: the choice written red (the heaviest preset).
int choices(const char* id, const std::initializer_list<const char*> labels, const int chosen, const bool greyed = false,
            const int warn_at = -1) {
    int clicked = -1;
    int i = 0;
    ImGui::PushID(id);
    ImGui::BeginDisabled(greyed);
    for (const char* label : labels) {
        if (i > 0) ImGui::SameLine(0.0f, 2.0f);
        const bool on = i == chosen && !greyed;
        if (on) {
            push_buttons(green, green_hovered, green_active);
        } else {
            push_buttons(plain, plain_hovered, plain_active);
        }
        const bool red = i == warn_at && !on;
        if (red) ImGui::PushStyleColor(ImGuiCol_Text, warn);
        ImGui::PushID(i);
        if (ImGui::Button(label)) clicked = i;
        ImGui::PopID();
        if (red) ImGui::PopStyleColor();
        ImGui::PopStyleColor(3);
        ++i;
    }
    ImGui::EndDisabled();
    ImGui::PopID();
    return clicked;
}

// A short setting with its levels: the launcher's label, the game's longer
// one, each level's name, a few words beside it and a sentence under the list.
struct Quick {
    const char* label;
    const char* long_label;
    std::vector<const char*> levels;
    std::vector<const char*> notes;
    std::vector<const char*> about;
    int level = 0;
    bool fine = true;          // in the launcher's "Fine tuning" (else in "Main")
    bool new_renderer = false; // works with openRTS's renderer only
};

enum Row { render, textures, shadows, shaders, occlusion, lamps, effects, distance, grass, rays };

std::vector<Quick> make_rows() {
    return {
        {"Рендер", "Рендер", {"Как в RTS", "openRTS"}, {"картинка как в RTS, быстрее всего", "тени, затенение, фонари, лучи"},
         {"Картинка, как рисует RTS. Быстрее всего; тени, затенение и фонари openRTS не работают.",
          "Свет openRTS: тени от солнца, мягкая тень в углах, фонари, трассировка лучей."},
         1, false, false},
        {"Текстуры", "Качество текстур", {"Низкие", "Средние", "Высокие", "Макс."},
         {"256 точек, мало видеопамяти", "512 точек", "1024 точки", "как в файлах"},
         {"Текстуры до 256 точек по стороне: меньше всего видеопамяти, вблизи мыльно.", "Текстуры до 512 точек по стороне.",
          "Текстуры до 1024 точек по стороне.", "Как в файлах маршрута и поездов: чётче всего, больше всего видеопамяти."},
         3},
        {"Тени", "Качество теней", {"Выкл.", "Низкие", "Средние", "Высокие", "Ультра"},
         {"нет теней от солнца", "до 150 м, не в кабине", "до 250 м, и в кабине", "до 500 м, чётче", "до 1000 м"},
         {"Без теней от солнца.", "Тени до 150 м, грубые; в кабине теней нет.", "Тени до 250 м, и в кабине.", "Тени до 500 м, чётче вдали.",
          "Тени до 1000 м: самое тяжёлое для видеокарты."},
         2, true, true},
        {"Шейдеры", "Качество шейдеров", {"Низкие", "Средние", "Высокие", "Ультра", "Макс."},
         {"стены и камни плоские", "объёмный кирпич до 20 м", "объёмный до 30 м", "объёмный до 50 м", "объёмный до 80 м"},
         {"Стены, камни и шпалы плоские, как в RTS.", "Кирпич, камень и шпалы объёмные до 20 м.", "Объёмные до 30 м.", "Объёмные до 50 м.",
          "Объёмные до 80 м."},
         2},
        {"Затенение", "Затенение (AO)", {"Выкл.", "Низкое", "Высокое"}, {"нет тени в углах", "тень в углах, грубее", "тень в углах и щелях"},
         {"Без мягкой тени в углах и щелях.", "Мягкая тень в углах и щелях, грубее, зато быстрее.", "Мягкая тень в углах, щелях, под вагонами."},
         2, true, true},
        {"Фонари", "Фонари", {"Низкие", "Средние", "Высокие", "Ультра", "Макс."},
         {"до 8 рядом, без теней", "до 16, тень от 1", "до 24, тени от 3", "до 32, тени от 8", "до 64, тени от 8"},
         {"До 8 фонарей светят в одном месте, теней не дают.", "До 16 фонарей, тень от ближнего.", "До 24 фонарей, тени от 3 ближних.",
          "До 32 фонарей, тени от 8.", "До 64 фонарей, тени от 8: большие станции ночью."},
         2, true, true},
        {"Эффекты", "Эффекты", {"Низкие", "Средние", "Высокие"}, {"без теней от облаков", "тени облаков", "+ лучи солнца"},
         {"Без теней от облаков.", "Тени облаков бегут по земле.", "И лучи солнца сквозь облака."}, 2, true, true},
        {"Дальность прорисовки", "Дальность прорисовки", {"1200 м", "1500 м", "1800 м", "2500 м", "4000 м"},
         {"", "", "", "", "тяжело для процессора"},
         {"Мир виден до 1200 м: легче всего для процессора.", "Мир виден до 1500 м.", "Мир виден до 1800 м.", "Мир виден до 2500 м.",
          "Мир виден до 4000 м: тяжело для процессора."},
         2, false, false},
        {"Трава", "Трава", {"Выкл.", "Мало", "Средне", "Много", "Оч. много", "Макс."},
         {"нет травы", "редкая, до 30 м", "гуще, до 40 м", "вся, до 45 м", "гуще, до 70 м", "вдвое гуще, до 120 м"},
         {"Без травы.", "Редкая трава до 30 м.", "Гуще, до 40 м.", "Вся трава до 45 м.", "Гуще, до 70 м.", "Вдвое гуще, до 120 м."}, 3},
        {"Трассировка лучей", "Трассировка лучей", {"Выкл.", "Тени", "Тени и свет", "Всё"},
         {"нет", "точные тени · RTX, RX 6000+", "+ свет неба и отскок", "+ отражения · тяжело"},
         {"Без трассировки лучей.", "Точные тени солнца лучами. Нужна NVIDIA RTX или Radeon RX 6000 и новее.",
          "И свет неба, и свет, отражённый от земли и стен.", "И отражения в блестящем. Очень тяжело."},
         0, true, true},
    };
}

// A setting of the other pages: its levels between arrows, or (no levels) a
// slider of percent up to `max`. `about`: a sentence a level, or one for all.
// A `group` heading starts a group of rows.
struct Option {
    const char* label;
    std::vector<const char*> levels;
    std::vector<const char*> about;
    int level = 0;
    int max = 100;
    const char* group = nullptr;
};

std::vector<Option> make_screen_options() {
    return {
        {"Режим окна", {"Окно", "Без рамки", "Полный экран"},
         {"Обычное окно: его можно двигать и менять размер. Alt+Enter — окно / полный экран.",
          "Окно без рамки на весь экран: Alt+Tab быстрее. Alt+Enter — окно / полный экран.",
          "Монитор в своём режиме. Alt+Enter — окно / полный экран."},
         1},
        {"Вертикальная синхронизация", {"Выкл.", "Вкл."},
         {"Кадры не ждут монитор: быстрее, но картинка может рваться.", "Кадр ждёт монитор: без разрывов, не чаще частоты монитора."}, 0},
        {"Ограничение кадров", {"нет", "30 кадров/с", "60 кадров/с", "120 кадров/с", "144 кадра/с", "240 кадров/с"},
         {"Не больше стольких кадров в секунду: меньше греется видеокарта. В фоне — не больше 30."}, 0},
        {"Сглаживание (MSAA)", {"Выкл.", "2x", "4x", "8x"},
         {"Лесенки на краях; у стекла и тонких проводов RTS пропадает прозрачность.", "Ровнее края. Где видеокарта не умеет 2x — 4x.",
          "Как в RTS: он рисует с 4x.", "Ровнее всего. Где видеокарта не умеет 8x — 4x."},
         3},
        {"Сглаживание поверх", {"Нет", "TAA", "DLAA"},
         {"Только MSAA.", "Провода и листва не мерцают, картинка мягче. Любая видеокарта.", "Не мерцает и чётко. Нужна NVIDIA RTX."}, 2},
        {"Разрешение рендера", {"100 %", "DLSS 67 %", "DLSS 58 %", "DLSS 50 %", "DLSS 33 %", "TAAU 77 %", "TAAU 67 %", "TAAU 58 %", "TAAU 50 %"},
         {"Кадр в полный размер окна.", "Рисует 67 % и дорисовывает до окна: быстрее. Сглаживает сам. Нужна NVIDIA RTX.",
          "Рисует 58 % и дорисовывает: ещё быстрее. Нужна NVIDIA RTX.", "Рисует 50 %: для 4K. Нужна NVIDIA RTX.",
          "Рисует 33 %: для 8K или очень слабой видеокарты. Нужна NVIDIA RTX.", "Рисует 77 % и дорисовывает. Любая видеокарта, мягче.",
          "Рисует 67 % и дорисовывает. Любая видеокарта, мягче.", "Рисует 58 % и дорисовывает. Любая видеокарта.",
          "Рисует 50 % и дорисовывает. Любая видеокарта, заметно мягче."},
         0},
        {"Поле зрения", {"45°", "50°", "55°", "60°", "70°", "80°", "90°"},
         {"Как в RTS, из его config.ini, пока не поменяете здесь или в игре: Num+ / Num−."}, 2},
        {"VR-шлем (OpenXR)", {"Выкл.", "Вкл."},
         {"Без шлема.", "Сидя в кабине, с клавиатурой и мышью. Сначала запустите SteamVR или приложение шлема. Взгляд по центру — Insert."},
         0},
        {"Графический API", {"Автоматически", "Vulkan", "DirectX 12", "OpenGL"},
         {"Vulkan, иначе DirectX 12, иначе OpenGL. Меняется со следующего запуска.", "Меняется со следующего запуска.",
          "Если игра не запускается или экран чёрный. Со следующего запуска.",
          "Для старых видеокарт; новый рендер там может не работать. Со следующего запуска."},
         0},
    };
}

std::vector<Option> make_sound_options() {
    return {
        {"Звук", {"Выкл.", "Вкл."}, {"Игра без звука.", "Звук включён."}, 1},
        {"Общая громкость", {}, {"Громкость всего звука игры."}, 80},
        {"В фоне", {"как в окне", "тише", "без звука"},
         {"Окно свёрнуто или позади другого: звук как обычно.", "Окно свёрнуто или позади другого: звук тише.",
          "Окно свёрнуто или позади другого: без звука."},
         1},
        {"Свой поезд", {}, {"Двигатель, вагоны, кабина своего поезда."}, 100, 100, "Громкость по видам"},
        {"Другие поезда", {}, {"Чужие поезда: и игроков, и сервера."}, 100},
        {"Погода", {}, {"Дождь, снег, гром."}, 100},
        {"Окружение", {}, {"Звуки мира, переезды, погрузка."}, 100},
        {"По радио", {}, {"Голоса по радио. До 400 %: тихий микрофон можно сделать громче."}, 100, 400, "Голосовой чат"},
        {"Диспетчер", {}, {"Голос диспетчера (ДСП). До 400 %: тихий микрофон можно сделать громче."}, 150, 400},
        {"Рядом", {}, {"Вслух рядом и в одной кабине. До 400 %."}, 100, 400},
        {"Остальное, пока говорят", {}, {"Пока кто-то говорит, поезд, погода и мир тише: до этой громкости. 100 % — не тише."}, 40},
        {"Стыки рельсов", {"как в RTS", "openRTS"},
         {"Стык каждые 50 м; на перегонах длиннее 2 км — четыре стыка через 12,5 м каждые 600 м.",
          "Рельсы по 25 м; на перегонах от 1 км — плети около 800 м, между ними 3–4 стыка через 12,5 м."},
         1, 100, "Свои звуки openRTS"},
    };
}

std::vector<Option> make_game_options() {
    return {
        {"Раскладка клавиш", {"RTS (Num0 / Num1)", "openRTS (без цифр. блока)"},
         {"Как в RTS: окно — Num0, высунуться — Num1, меню вагона — Num3.",
          "Для клавиатур без цифрового блока: окно — «-», высунуться — «=», меню вагона — E."},
         0},
        {"Подсказки клавиш внизу", {"Выкл.", "Вкл."}, {"Без подсказок.", "Внизу экрана — что можно нажать рядом: дверь, окно, кресло."}, 1},
        {"Чувствительность мыши", {}, {"Как быстро взгляд поворачивается за мышью."}, 100, 200},
        {"Сглаживание мыши", {"0 мс", "10 мс", "20 мс", "40 мс", "80 мс"},
         {"0: взгляд поворачивается сразу за мышью; больше — плавнее, чуть позади."}, 2},
        {"Захват мыши (клик колеса)", {"Выкл.", "Вкл."},
         {"Курсор свободен; осматриваться — с правой кнопкой.",
          "Взгляд всегда за мышью, курсор спрятан; точка в середине нажимает органы кабины. В меню курсор свободен."},
         0},
        {"Покачивание головы", {}, {"Голова кивает при разгоне, торможении и на стыках, наклоняется в кривых. 0 — как в RTS."}, 100},
        {"Движение кузова", {"как в RTS", "openRTS"},
         {"Одно раскачивание, растёт со скоростью: вбок, вверх и вниз.",
          "Каждый кузов на своих рессорах: неровности пути, стыки и стрелки, виляние, кривые."},
         1},
        {"Пауза, пока открыто меню", {"Выкл.", "Вкл."},
         {"Мир идёт и с открытым меню.", "В одиночной игре мир стоит, пока открыто меню. В сетевой игре мир не останавливается."}, 1},
        {"Игра в профиле Discord", {"Выкл.", "Вкл."},
         {"Discord ничего не знает об игре.", "Другие видят «Играет в openRTS»: какой локомотив, маршрут и сколько времени."}, 1},
    };
}

std::vector<Option> make_brake_options() {
    return {
        {"Набор настроек", {"openRTS (рекомендуется)", "как в RTS", "свой"},
         {"Тормоза и сцепки openRTS: воздух, краны и приборы как на самом деле.", "Всё как в RTS: его модель воздуха и сцепки из файлов.",
          "То, что поменяно ниже или в подробных настройках."},
         0},
        {"Сцепки", {"openRTS (СА-3, Ш-1-ТМ)", "стандартные (RTS)"},
         {"Автосцепка СА-3 и поглощающие аппараты Ш-1-ТМ.", "Сцепки из файлов, как в RTS."}, 0},
        {"Аппараты пасс. вагонов", {"как в файлах", "Р-2П (эксп.)", "Р-5П (эксп.)"},
         {"Пассажирские вагоны и электрички как в RTS.", "Поглощающий аппарат Р-2П, пока экспериментально.",
          "Поглощающий аппарат Р-5П, пока экспериментально."},
         0},
        {"Воздух openRTS", {"Выкл.", "Вкл."},
         {"Модель воздуха RTS; настройки, которым нужен воздух openRTS, скрыты.", "Воздух openRTS: магистраль, краны, воздухораспределители."}, 1},
        {"Поезда с DLL", {"кран openRTS", "кран из DLL", "воздух RTS"},
         {"Кран машиниста openRTS и у поездов с DLL.", "Кран, как его считает DLL поезда.", "У поездов с DLL — воздух RTS."}, 0},
    };
}

struct State {
    std::string screen = "esc-a-main";
    std::vector<Quick> rows = make_rows();
    int preset = 2;    // High, as the game starts
    int msaa = 3;      // 8x
    int over = 2;      // DLAA
    int scale = 0;     // 100 %
    int scale_part = 0;
    int focus = shadows;
    bool select_tab = true; // the first frame: the tab of the screen chosen
    std::array<char, 64> save_name{"Успенск, после обеда"};
    // Generation 2 (variant C's windows).
    std::vector<Option> screen_options = make_screen_options();
    std::vector<Option> sound_options = make_sound_options();
    std::vector<Option> game_options = make_game_options();
    std::vector<Option> brake_options = make_brake_options();
    int screen_focus = 3, sound_focus = 8, game_focus = 0, brake_focus = 0;
    int key_layout = 0, keys_section = 0;
    std::array<char, 64> find{};
};

// --- the start menu's Graphics tab (variant B, chosen) ----------------------

bool preset_card(const char* name, const char* what, const bool chosen, const bool warns, const float width) {
    constexpr float height = 40.0f;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(name, {width, height});
    const bool hovered = ImGui::IsItemHovered();
    auto* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(at, {at.x + width, at.y + height}, colour(chosen ? rgb(31, 61, 44) : hovered ? tile_hovered : rgb(24, 28, 35)), 5.0f);
    if (chosen) list->AddRect(at, {at.x + width, at.y + height}, colour(green), 5.0f, 0, 1.5f);
    const ImVec2 dot{at.x + 20.0f, at.y + height * 0.5f};
    list->AddCircle(dot, 7.0f, colour(chosen ? green_hovered : dim), 0, 1.5f);
    if (chosen) list->AddCircleFilled(dot, 4.0f, colour(green_hovered));
    const float size = ImGui::GetFontSize();
    ImFont* bold = viewer::bold_font() ? viewer::bold_font() : ImGui::GetFont();
    list->AddText(bold, size, {at.x + 40.0f, at.y + (height - size) * 0.5f}, colour(warns ? warn : bright), name);
    list->AddText({at.x + 200.0f, at.y + (height - size) * 0.5f}, colour(dim), what);
    return clicked;
}

// `off_first`: the first level is "off": it lights no segment.
void ladder(const char* id, int& level, const int count, const bool greyed, const bool off_first) {
    ImGui::PushID(id);
    ImGui::BeginDisabled(greyed);
    const float h = ImGui::GetFrameHeight();
    if (ImGui::ArrowButton("##less", ImGuiDir_Left) && level > 0) --level;
    ImGui::SameLine(0.0f, 6.0f);
    const float width = (std::max)(40.0f, ImGui::GetContentRegionAvail().x - h - 6.0f);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Dummy({width, h});
    auto* list = ImGui::GetWindowDrawList();
    constexpr float gap = 3.0f;
    const int segments = off_first ? count - 1 : count;
    const int lit = off_first ? level : level + 1;
    const float step = (width - gap * static_cast<float>(segments - 1)) / static_cast<float>(segments);
    const float top = std::floor(at.y + h * 0.5f - 5.0f);
    for (int i = 0; i < segments; ++i) {
        const float x = std::floor(at.x + static_cast<float>(i) * (step + gap));
        list->AddRectFilled({x, top}, {x + step, top + 10.0f}, colour(i < lit ? blue : track), 2.0f);
    }
    ImGui::SameLine(0.0f, 6.0f);
    if (ImGui::ArrowButton("##more", ImGuiDir_Right) && level < count - 1) ++level;
    ImGui::EndDisabled();
    ImGui::PopID();
}

const char* antialiasing_note(const State& s) {
    static std::string note;
    static const char* const msaa_names[] = {"", "MSAA 2x", "MSAA 4x", "MSAA 8x"};
    const std::string msaa = msaa_names[s.msaa];
    std::string over;
    if (s.scale == 1) {
        over = "сглаживает DLSS";
    } else if (s.scale == 2) {
        over = "TAA нужен для TAAU";
    } else if (s.over == 1) {
        over = "TAA: провода и листва не мерцают, мягче";
    } else if (s.over == 2) {
        over = "DLAA: не мерцает и чётко · NVIDIA RTX";
    }
    if (msaa.empty() && over.empty()) {
        note = "лесенки на краях";
    } else if (over.empty()) {
        note = msaa + ": ровные края, как в RTS";
    } else {
        note = msaa.empty() ? over : msaa + " + " + over;
    }
    return note.c_str();
}

void draw_launcher(State& s) {
    const auto& io = ImGui::GetIO();
    const viewer::menu::MenuStyle style;
    ImGui::SetNextWindowPos({0.0f, 0.0f});
    ImGui::SetNextWindowSize(io.DisplaySize);
    constexpr auto window_flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                  ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar;
    ImGui::Begin("##launcher", nullptr, window_flags);
    if (auto* title = viewer::title_font()) {
        ImGui::PushFont(title);
        ImGui::TextUnformatted("openRTS");
        ImGui::PopFont();
    } else {
        ImGui::TextUnformatted("openRTS");
    }
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {20.0f, 8.0f});
    if (auto* large = viewer::large_font()) ImGui::PushFont(large);
    if (ImGui::BeginTabBar("##tabs", ImGuiTabBarFlags_NoTooltip)) {
        const char* tabs[] = {"Одиночная игра", "Сетевая игра", "Настройки", "Графика", "Бенчмарк", "Информация"};
        for (int i = 0; i < 6; ++i) {
            const ImGuiTabItemFlags flags = s.select_tab && i == 3 ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
            if (ImGui::BeginTabItem(tabs[i], nullptr, flags)) ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    if (viewer::large_font()) ImGui::PopFont();
    ImGui::PopStyleVar();
    ImGui::Spacing();

    // One column in the middle (testers: the eyes ran left and right).
    constexpr float column = 740.0f;
    ImGui::SetCursorPosX(std::floor((ImGui::GetWindowWidth() - column) * 0.5f));
    ImGui::BeginChild("##graphics", {column, ImGui::GetContentRegionAvail().y}, ImGuiChildFlags_AlwaysUseWindowPadding);
    const float width = ImGui::GetContentRegionAvail().x;

    ImGui::SeparatorText("Пресет");
    const char* names[] = {"Низкие", "Средние", "Высокие", "Ультра", "Жжём ватты"};
    const char* what[] = {"тени 150 м, без затенения, 1200 м", "тени 250 м, мягкое затенение, 1500 м",
                          "полное затенение, тени от 3 фонарей, 1800 м", "тени 500 м, 32 фонаря, 2500 м", "тени 1000 м, трассировка лучей, 4000 м"};
    for (int i = 0; i < 5; ++i) {
        if (preset_card(names[i], what[i], s.preset == i, i == 4, width)) s.preset = i;
        ImGui::Dummy({0.0f, 1.0f});
    }

    ImGui::Spacing();
    ImGui::SeparatorText("Главное");
    if (ImGui::BeginTable("##main", 2)) {
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 190.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
        const auto label = [](const char* text) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(text);
            ImGui::TableSetColumnIndex(1);
        };
        {
            auto& r = s.rows[render];
            label("Рендер");
            if (const int c = choices("render", {"Как в RTS", "openRTS"}, r.level); c >= 0) r.level = c;
            dim_text(r.notes[static_cast<std::size_t>(r.level)]);
        }
        {
            label("Сглаживание");
            const float start = ImGui::GetCursorPosX();
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(dim, "MSAA");
            ImGui::SameLine();
            ImGui::SetCursorPosX(start + 72.0f);
            if (const int c = choices("msaa", {"Выкл.", "2x", "4x", "8x"}, s.msaa); c >= 0) s.msaa = c;
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(dim, "поверх");
            ImGui::SameLine();
            ImGui::SetCursorPosX(start + 72.0f);
            if (const int c = choices("over", {"Нет", "TAA", "DLAA"}, s.over, s.scale != 0); c >= 0) s.over = c;
            dim_text(antialiasing_note(s));
        }
        {
            label("Разрешение рендера");
            if (const int c = choices("scale", {"100 %", "DLSS", "TAAU"}, s.scale); c >= 0) {
                s.scale = c;
                s.scale_part = 0;
            }
            static const char* const dlss[] = {"67 %", "58 %", "50 %", "33 %"};
            static const char* const taau[] = {"77 %", "67 %", "58 %", "50 %"};
            if (s.scale == 1) {
                if (const int c = choices("part", {dlss[0], dlss[1], dlss[2], dlss[3]}, s.scale_part); c >= 0) s.scale_part = c;
                std::string text = std::string("рисует ") + dlss[s.scale_part] + " и дорисует до окна · NVIDIA RTX";
                dim_text(text.c_str());
            } else if (s.scale == 2) {
                if (const int c = choices("part", {taau[0], taau[1], taau[2], taau[3]}, s.scale_part); c >= 0) s.scale_part = c;
                std::string text = std::string("рисует ") + taau[s.scale_part] + " и дорисует · любая видеокарта, мягче";
                dim_text(text.c_str());
            } else {
                dim_text("кадр в полный размер окна");
            }
        }
        {
            auto& r = s.rows[distance];
            label("Дальность прорисовки");
            if (const int c = choices("distance", {"1200 м", "1500 м", "1800 м", "2500 м", "4000 м"}, r.level); c >= 0) r.level = c;
            dim_text(r.level == 4 ? "тяжело для процессора" : "дальше — больше объектов в кадре");
        }
        ImGui::EndTable();
    }

    ImGui::Spacing();
    if (ImGui::CollapsingHeader("Тонкая настройка", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (ImGui::BeginTable("##fine", 3)) {
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 160.0f);
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 300.0f);
            for (auto& r : s.rows) {
                if (!r.fine) continue;
                const bool greyed = r.new_renderer && s.rows[render].level == 0;
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(greyed ? dim : bright, "%s", r.label);
                ImGui::TableSetColumnIndex(1);
                ladder(r.label, r.level, static_cast<int>(r.levels.size()), greyed, std::string_view(r.levels[0]) == "Выкл.");
                ImGui::TableSetColumnIndex(2);
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(greyed ? dim : bright, "%s", r.levels[static_cast<std::size_t>(r.level)]);
                ImGui::SameLine();
                ImGui::TextColored(greyed ? amber : dim, "%s", greyed ? "только рендер openRTS" : r.notes[static_cast<std::size_t>(r.level)]);
            }
            ImGui::EndTable();
        }
    }
    if (ImGui::CollapsingHeader("Расширенные настройки"))
        dim_text("Здесь — нынешняя вкладка целиком: свои пресеты, экран и VR, изображение, тени, затенение и лучи, фонари, небо и вода, "
                 "мир, текстуры. Ничего не пропадает, просто свёрнуто.");
    ImGui::EndChild();
    ImGui::End();
}

// --- the game's Esc menu -----------------------------------------------------

constexpr auto menu_flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                            ImGuiWindowFlags_NoScrollWithMouse;

// What the picture shows, in its corner.
void caption(const char* text) {
    ImGui::SetNextWindowPos({16.0f, 16.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {12.0f, 8.0f});
    ImGui::PushStyleColor(ImGuiCol_WindowBg, rgb(10, 12, 15));
    ImGui::Begin("##caption", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                           ImGuiWindowFlags_NoInputs);
    ImGui::TextColored(amber, "%s", text);
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);
}

// The menu's window: in the middle, opaque and square (the key round it
// stays clean).
void begin_menu(const char* id, const ImVec2 size) {
    const auto& io = ImGui::GetIO();
    ImGui::SetNextWindowPos({std::floor((io.DisplaySize.x - size.x) * 0.5f), std::floor((io.DisplaySize.y - size.y) * 0.5f)});
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {26.0f, 22.0f});
    ImGui::PushStyleColor(ImGuiCol_WindowBg, menu_bg);
    ImGui::Begin(id, nullptr, menu_flags);
}

void end_menu() {
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);
}

enum class Item { normal, primary, quiet, danger };

// A wide button of the menu: its text large at the left, a hint (a key) dim
// at the right.
bool menu_item(const char* text, const char* hint, const float width, const Item kind = Item::normal, const bool chosen = false,
               const float height = 46.0f) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(text, {width, height});
    const bool hovered = ImGui::IsItemHovered();
    ImVec4 back = kind == Item::quiet ? rgb(24, 28, 34) : tile_bg;
    if (kind == Item::primary) back = hovered ? green_hovered : green;
    else if (chosen) back = chosen_bg;
    else if (hovered) back = tile_hovered;
    auto* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(at, {at.x + width, at.y + height}, colour(back), 4.0f);
    if (chosen) list->AddRectFilled(at, {at.x + 4.0f, at.y + height}, colour(blue), 4.0f, ImDrawFlags_RoundCornersLeft);
    ImFont* font = height >= 40.0f ? large_or_default() : ImGui::GetFont();
    const ImVec4 tint = kind == Item::danger ? warn : kind == Item::quiet ? rgb(200, 205, 212) : bright;
    const float middle = at.y + height * 0.5f;
    text_on_middle(list, font, {at.x + 16.0f, middle}, colour(tint), text);
    if (hint && *hint) {
        const float hint_width = ImGui::CalcTextSize(hint).x;
        text_on_middle(list, ImGui::GetFont(), {at.x + width - 16.0f - hint_width, middle},
                       colour(kind == Item::primary ? rgb(214, 240, 222) : dim), hint);
    }
    return clicked;
}

// "< Назад" and the page's title.
bool back_header(const char* title) {
    push_buttons(plain, plain_hovered, plain_active);
    const bool back = ImGui::Button("< Назад");
    ImGui::PopStyleColor(3);
    ImGui::SameLine(0.0f, 18.0f);
    text_beside_frame(large_or_default(), title, bright);
    ImGui::Spacing();
    return back;
}

// The setting's level between two arrows, the level's name in the middle.
bool arrows(const char* id, int& level, const std::vector<const char*>& names) {
    bool touched = false;
    ImGui::PushID(id);
    const float h = ImGui::GetFrameHeight();
    const float width = ImGui::GetContentRegionAvail().x;
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0.0f, 0.0f, 0.0f, 0.0f});
    ImGui::PushStyleColor(ImGuiCol_Text, blue);
    if (ImGui::ArrowButton("##less", ImGuiDir_Left) && level > 0) {
        --level;
        touched = true;
    }
    ImGui::SameLine(0.0f, 0.0f);
    const float middle = width - 2.0f * h;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Dummy({middle, h});
    const char* text = names[static_cast<std::size_t>(level)];
    const ImVec2 size = ImGui::CalcTextSize(text);
    ImGui::GetWindowDrawList()->AddText({std::floor(at.x + (middle - size.x) * 0.5f), std::floor(at.y + (h - size.y) * 0.5f)}, colour(bright),
                                        text);
    ImGui::SameLine(0.0f, 0.0f);
    if (ImGui::ArrowButton("##more", ImGuiDir_Right) && level < static_cast<int>(names.size()) - 1) {
        ++level;
        touched = true;
    }
    ImGui::PopStyleColor(2);
    ImGui::PopID();
    return touched;
}

// What the chosen row's level does, in a box under the rows.
void about_box(const char* label, const char* value, const char* about, const char* warning) {
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, rgb(14, 20, 30));
    ImGui::PushStyleColor(ImGuiCol_Border, rgb(44, 58, 79));
    ImGui::BeginChild("##about", {0.0f, 84.0f}, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
    if (viewer::bold_font()) ImGui::PushFont(viewer::bold_font());
    ImGui::Text("%s: %s", label, value);
    if (viewer::bold_font()) ImGui::PopFont();
    dim_text(about);
    if (warning) ImGui::TextColored(amber, "%s", warning);
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
}

// The graphics, as the players liked it: presets, a row each with its level
// between arrows, what the chosen row's level does in a box under them.
void draw_quality(State& s) {
    if (const int c = choices("presets", {"Низкие", "Средние", "Высокие", "Ультра", "Жжём ватты", "Свои"}, s.preset, false, 4); c >= 0)
        s.preset = c;
    ImGui::Spacing();
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {10.0f, 4.0f});
    ImGui::PushStyleColor(ImGuiCol_TableBorderLight, menu_bg);
    if (ImGui::BeginTable("##quality", 2, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_PadOuterX)) {
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 330.0f); // as the other sections': the arrows stay put
        for (int i = 0; i < static_cast<int>(s.rows.size()); ++i) {
            auto& r = s.rows[static_cast<std::size_t>(i)];
            ImGui::TableNextRow();
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, colour(i == s.focus ? row_focus : row_bg));
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            const bool greyed = r.new_renderer && s.rows[render].level == 0;
            ImGui::TextColored(greyed ? dim : bright, "%s", r.long_label);
            ImGui::TableSetColumnIndex(1);
            if (arrows(r.long_label, r.level, r.levels)) {
                s.focus = i;
                s.preset = 5;
            }
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();

    const auto& r = s.rows[static_cast<std::size_t>(s.focus)];
    about_box(r.long_label, r.levels[static_cast<std::size_t>(r.level)], r.about[static_cast<std::size_t>(r.level)],
              r.new_renderer && s.rows[render].level == 0 ? "Работает только с рендером openRTS." : nullptr);
}

void bottom_buttons(const char* left, const char* right) {
    constexpr float left_width = 220.0f, right_width = 150.0f, gap = 10.0f;
    ImGui::Spacing();
    ImGui::SetCursorPosX(std::floor((ImGui::GetWindowWidth() - left_width - right_width - gap) * 0.5f));
    push_buttons(plain, plain_hovered, plain_active);
    ImGui::Button(left, {left_width, 36.0f});
    ImGui::PopStyleColor(3);
    ImGui::SameLine(0.0f, gap);
    push_buttons(green, green_hovered, green_active);
    ImGui::Button(right, {right_width, 36.0f});
    ImGui::PopStyleColor(3);
}

struct Save {
    const char* name;
    const char* route;
    const char* when;
};

constexpr Save saves[] = {
    {"быстрое сохранение", "Кубань", "сегодня, 14:02"},
    {"Успенск, утренний пригородный", "Успенск", "сегодня, 09:15"},
    {"грузовой на Зеньково", "Успенск", "вчера, 22:40"},
    {"манёвры на горке", "Кубань", "12 декабря"},
    {"перед подъёмом", "Киевский ход", "10 декабря"},
};

void save_now(State& s) {
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 150.0f);
    ImGui::InputText("##save_name", s.save_name.data(), s.save_name.size());
    ImGui::SameLine();
    push_buttons(green, green_hovered, green_active);
    ImGui::Button("Сохранить", {140.0f, 0.0f});
    ImGui::PopStyleColor(3);
    dim_text("F2 в игре — быстрое сохранение, без меню. В сетевой игре сохраняется только свой поезд.");
}

// The saves in a table (variant B).
void draw_saves_table(State& s) {
    ImGui::SeparatorText("Сохранить сейчас");
    save_now(s);
    ImGui::Spacing();
    ImGui::SeparatorText("Загрузить");
    if (ImGui::BeginTable("##saves", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_PadOuterX)) {
        ImGui::TableSetupColumn("Название", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Маршрут", ImGuiTableColumnFlags_WidthFixed, 130.0f);
        ImGui::TableSetupColumn("Когда", ImGuiTableColumnFlags_WidthFixed, 140.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 100.0f);
        ImGui::TableHeadersRow();
        int i = 0;
        for (const auto& save : saves) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(save.name);
            ImGui::TableSetColumnIndex(1);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(dim, "%s", save.route);
            ImGui::TableSetColumnIndex(2);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(dim, "%s", save.when);
            ImGui::TableSetColumnIndex(3);
            ImGui::PushID(i++);
            push_buttons(plain, plain_hovered, plain_active);
            ImGui::Button("Загрузить", {-FLT_MIN, 0.0f});
            ImGui::PopStyleColor(3);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
}

// The saves as cards (variant C).
void draw_saves_cards(State& s) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, tile_bg);
    ImGui::BeginChild("##save_now", {0.0f, 128.0f}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
    large_text("Сохранить сейчас");
    save_now(s);
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::Spacing();
    large_text("Загрузить");
    const float width = ImGui::GetContentRegionAvail().x;
    int i = 0;
    for (const auto& save : saves) {
        constexpr float height = 58.0f;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::PushID(i++);
        auto* list = ImGui::GetWindowDrawList();
        list->AddRectFilled(at, {at.x + width, at.y + height}, colour(tile_bg), 6.0f);
        ImFont* font = viewer::large_font() ? viewer::large_font() : ImGui::GetFont();
        const float size = viewer::large_font() ? font->FontSize : ImGui::GetFontSize();
        list->AddText(font, size, {at.x + 16.0f, at.y + 7.0f}, colour(bright), save.name);
        const std::string where = std::string(save.route) + " · " + save.when;
        list->AddText({at.x + 16.0f, at.y + 9.0f + size}, colour(dim), where.c_str());
        ImGui::SetCursorScreenPos({at.x + width - 140.0f, at.y + (height - 34.0f) * 0.5f});
        push_buttons(plain, plain_hovered, plain_active);
        ImGui::Button("Загрузить", {124.0f, 34.0f});
        ImGui::PopStyleColor(3);
        ImGui::SetCursorScreenPos({at.x, at.y + height + 6.0f});
        ImGui::Dummy({0.0f, 0.0f});
        ImGui::PopID();
    }
}

void settings_tabs(State& s, const int chosen) {
    if (ImGui::BeginTabBar("##settings_tabs")) {
        const char* tabs[] = {"Графика", "Экран", "Звук", "Игра", "Управление"};
        for (int i = 0; i < 5; ++i) {
            const ImGuiTabItemFlags flags = s.select_tab && i == chosen ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
            if (ImGui::BeginTabItem(tabs[i], nullptr, flags)) ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
}

void pause_title() {
    large_text("Пауза");
    dim_text("Кубань · ВЛ80С · одиночная игра");
}

// A: a list, each item a page of its own.
void draw_esc_a_main(State& s) {
    caption("Макет · поколение 1 · вариант А «Список» · меню по Esc");
    begin_menu("##esc_a", {540.0f, 580.0f});
    pause_title();
    ImGui::Spacing();
    const float w = ImGui::GetContentRegionAvail().x;
    menu_item("Продолжить", "Esc", w, Item::primary);
    menu_item("Сохранить игру", "F2 — быстро", w);
    menu_item("Загрузить игру", "", w);
    menu_item("Карта путей", "Ctrl+Alt+F7", w);
    if (menu_item("Настройки", "графика, экран, звук", w)) {
        s.screen = "esc-a-graphics";
        s.select_tab = true;
    }
    menu_item("Управление", "все клавиши", w);
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    menu_item("Расширенная панель", "Shift+Esc", w, Item::quiet, false, 38.0f);
    menu_item("Выйти в главное меню", "", w, Item::quiet, false, 38.0f);
    menu_item("Выйти из игры", "", w, Item::danger, false, 38.0f);
    end_menu();
}

void draw_esc_a_graphics(State& s) {
    caption("Макет · поколение 1 · вариант А «Список» · Настройки → Графика");
    begin_menu("##esc_a_settings", {780.0f, 646.0f});
    if (back_header("Настройки")) s.screen = "esc-a-main";
    settings_tabs(s, 0);
    draw_quality(s);
    bottom_buttons("Сбросить к пресету", "Готово");
    end_menu();
}

// B: the sections at the left, the chosen one's content at the right.
void draw_esc_b(State& s, const int section) {
    caption(section == 0 ? "Макет · поколение 1 · вариант Б «Разделы слева» · Сохранения"
                         : "Макет · поколение 1 · вариант Б «Разделы слева» · Графика");
    begin_menu("##esc_b", {1110.0f, 760.0f});
    constexpr float pad = 14.0f;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {pad, pad});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, rgb(13, 15, 19)); // darker: the sections' tiles stand out
    ImGui::BeginChild("##sections", {300.0f, 0.0f}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    large_text("Пауза");
    dim_text("Кубань · одиночная игра");
    ImGui::Spacing();
    const float w = ImGui::GetContentRegionAvail().x;
    menu_item("Продолжить", "Esc", w, Item::primary, false, 44.0f);
    ImGui::Spacing();
    const char* names[] = {"Сохранения", "Карта путей", "Графика", "Экран", "Звук", "Игра", "Управление"};
    const char* hints[] = {"F2", "Ctrl+Alt+F7", "", "", "", "", ""};
    const int chosen = section == 0 ? 0 : 2;
    for (int i = 0; i < 7; ++i) {
        if (menu_item(names[i], hints[i], w, Item::normal, i == chosen, 40.0f)) {
            if (i == 0) s.screen = "esc-b-saves";
            if (i == 2) s.screen = "esc-b-graphics";
        }
        ImGui::Dummy({0.0f, 0.0f});
    }
    ImGui::SetCursorPosY(ImGui::GetWindowHeight() - pad - 3.0f * 34.0f - 2.0f * ImGui::GetStyle().ItemSpacing.y);
    menu_item("Расширенная панель", "Shift+Esc", w, Item::quiet, false, 34.0f);
    menu_item("Выйти в главное меню", "", w, Item::quiet, false, 34.0f);
    menu_item("Выйти из игры", "", w, Item::danger, false, 34.0f);
    ImGui::EndChild();
    ImGui::SameLine(0.0f, 0.0f);
    {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddLine({at.x + 14.0f, at.y}, {at.x + 14.0f, at.y + ImGui::GetContentRegionAvail().y}, colour(track));
        ImGui::SetCursorScreenPos({at.x + 30.0f, at.y});
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {20.0f, pad});
    ImGui::BeginChild("##content", {0.0f, 0.0f}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    if (section == 0) {
        large_text("Сохранения");
        ImGui::Spacing();
        draw_saves_table(s);
    } else {
        large_text("Графика");
        ImGui::Spacing();
        draw_quality(s);
        bottom_buttons("Сбросить к пресету", "Применить");
    }
    ImGui::EndChild();
    end_menu();
}

// C: tiles, a few words on each.
// The tiles' outline pictures (players asked for big pictures on the tiles),
// drawn with lines: no image files.
enum class Icon { none, play, save, track, gear, keys, power };

void draw_icon(ImDrawList* list, const Icon icon, const ImVec2 c, const float r, const ImU32 col) {
    constexpr float pi = 3.14159265f;
    constexpr float t = 2.5f;
    switch (icon) {
    case Icon::none: break;
    case Icon::play:
        list->AddTriangle({c.x - r * 0.55f, c.y - r * 0.75f}, {c.x - r * 0.55f, c.y + r * 0.75f}, {c.x + r * 0.8f, c.y}, col, t);
        break;
    case Icon::save: {
        const ImVec2 a{c.x - r * 0.8f, c.y - r * 0.8f}, b{c.x + r * 0.8f, c.y + r * 0.8f};
        list->AddRect(a, b, col, r * 0.15f, 0, t);
        list->AddRect({c.x - r * 0.45f, a.y}, {c.x + r * 0.4f, a.y + r * 0.55f}, col, 0.0f, 0, t);
        list->AddRect({c.x - r * 0.5f, c.y + r * 0.15f}, {c.x + r * 0.5f, b.y}, col, 0.0f, 0, t);
        break;
    }
    case Icon::track: {
        // A main track, a siding joining it by a switch, a signal.
        const float main = c.y + r * 0.45f, siding = c.y - r * 0.3f;
        list->AddLine({c.x - r, main}, {c.x + r, main}, col, t);
        list->AddLine({c.x - r, siding}, {c.x - r * 0.15f, siding}, col, t);
        list->AddLine({c.x - r * 0.15f, siding}, {c.x + r * 0.45f, main}, col, t);
        list->AddLine({c.x + r * 0.75f, main - r * 0.2f}, {c.x + r * 0.75f, c.y - r * 0.45f}, col, t);
        list->AddCircleFilled({c.x + r * 0.75f, c.y - r * 0.62f}, r * 0.2f, col);
        break;
    }
    case Icon::gear:
        for (int i = 0; i < 8; ++i) {
            const float a = static_cast<float>(i) * pi / 4.0f;
            list->AddLine({c.x + std::cos(a) * r * 0.6f, c.y + std::sin(a) * r * 0.6f}, {c.x + std::cos(a) * r * 0.95f, c.y + std::sin(a) * r * 0.95f},
                          col, r * 0.3f);
        }
        list->AddCircle(c, r * 0.62f, col, 32, t);
        list->AddCircle(c, r * 0.25f, col, 24, t);
        break;
    case Icon::keys: {
        const ImVec2 a{c.x - r, c.y - r * 0.62f}, b{c.x + r, c.y + r * 0.62f};
        list->AddRect(a, b, col, r * 0.15f, 0, t);
        for (int row = 0; row < 2; ++row) {
            for (int k = 0; k < 5; ++k) {
                const ImVec2 key{a.x + r * 0.24f + static_cast<float>(k) * r * 0.33f, a.y + r * 0.24f + static_cast<float>(row) * r * 0.33f};
                list->AddRectFilled(key, {key.x + r * 0.2f, key.y + r * 0.2f}, col, 1.0f);
            }
        }
        list->AddLine({c.x - r * 0.5f, b.y - r * 0.3f}, {c.x + r * 0.5f, b.y - r * 0.3f}, col, t);
        break;
    }
    case Icon::power:
        list->PathArcTo(c, r * 0.75f, -pi * 0.5f + 0.65f, pi * 1.5f - 0.65f, 32);
        list->PathStroke(col, 0, t);
        list->AddLine({c.x, c.y - r * 0.95f}, {c.x, c.y - r * 0.1f}, col, t);
        break;
    }
}

bool tile(const char* title, const char* what, const char* hint, const ImVec2 size, const bool primary, const Icon icon = Icon::none) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(title, size);
    const bool hovered = ImGui::IsItemHovered();
    auto* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(at, {at.x + size.x, at.y + size.y}, colour(primary ? (hovered ? green_hovered : green) : hovered ? tile_hovered : tile_bg),
                        8.0f);
    ImFont* font = viewer::large_font() ? viewer::large_font() : ImGui::GetFont();
    const float font_size = viewer::large_font() ? font->FontSize : ImGui::GetFontSize();
    float title_y = at.y + 16.0f;
    if (icon != Icon::none) {
        draw_icon(list, icon, {at.x + 42.0f, at.y + 42.0f}, 22.0f, colour(primary ? bright : rgb(190, 205, 226)));
        title_y = at.y + 80.0f;
    }
    list->AddText(font, font_size, {at.x + 18.0f, title_y}, colour(bright), title);
    list->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {at.x + 18.0f, title_y + 8.0f + font_size}, colour(primary ? rgb(214, 240, 222) : dim),
                  what, nullptr, size.x - 36.0f);
    if (hint && *hint) {
        const ImVec2 hint_size = ImGui::CalcTextSize(hint);
        list->AddText({at.x + size.x - 18.0f - hint_size.x, at.y + size.y - 14.0f - hint_size.y}, colour(primary ? rgb(214, 240, 222) : dim), hint);
    }
    return clicked;
}

void draw_esc_c_main(State& s, const int generation) {
    const bool second = generation == 2;
    caption(second ? "Макет · поколение 2 · вариант В «Плитки» · меню по Esc" : "Макет · поколение 1 · вариант В «Плитки» · меню по Esc");
    begin_menu("##esc_c", {920.0f, second ? 560.0f : 484.0f});
    pause_title();
    ImGui::Spacing();
    ImGui::Spacing();
    constexpr float gap = 14.0f;
    const float w = std::floor((ImGui::GetContentRegionAvail().x - 2.0f * gap) / 3.0f);
    const ImVec2 size{w, second ? 188.0f : 150.0f};
    const auto pic = [&](const Icon icon) { return second ? icon : Icon::none; };
    tile("Продолжить", "вернуться в кабину", "Esc", size, true, pic(Icon::play));
    ImGui::SameLine(0.0f, gap);
    if (tile("Сохранения", "сохранить игру или загрузить другую", "F2 — быстро", size, false, pic(Icon::save))) s.screen = second ? "c2-saves" : "esc-c-saves";
    ImGui::SameLine(0.0f, gap);
    tile("Карта путей", "стрелки, сигналы, поезда на участке", "Ctrl+Alt+F7", size, false, pic(Icon::track));
    ImGui::Dummy({0.0f, gap - ImGui::GetStyle().ItemSpacing.y});
    if (tile("Настройки", second ? "графика, экран, звук, игра, тормоза" : "графика, экран, звук, язык", "", size, false, pic(Icon::gear)) && second)
        s.screen = "c2-graphics";
    ImGui::SameLine(0.0f, gap);
    if (tile("Управление", "все клавиши кабины и камеры", "", size, false, pic(Icon::keys)) && second) s.screen = "c2-controls";
    ImGui::SameLine(0.0f, gap);
    if (tile("Выход", "в главное меню или из игры", "", size, false, pic(Icon::power)) && second) s.screen = "c2-exit";
    ImGui::Spacing();
    ImGui::Spacing();
    push_buttons(ImVec4{0.0f, 0.0f, 0.0f, 0.0f}, plain_hovered, plain_active);
    ImGui::PushStyleColor(ImGuiCol_Text, dim);
    ImGui::Button("Расширенная панель (Shift+Esc)");
    ImGui::PopStyleColor(4);
    end_menu();
}

void draw_esc_c_saves(State& s, const int generation) {
    caption(generation == 2 ? "Макет · поколение 2 · вариант В «Плитки» · Сохранения" : "Макет · поколение 1 · вариант В «Плитки» · Сохранения");
    begin_menu("##esc_c_saves", {820.0f, 610.0f});
    if (back_header("Сохранения")) s.screen = generation == 2 ? "c2-main" : "esc-c-main";
    draw_saves_cards(s);
    end_menu();
}

// --- generation 2: variant C's windows ---------------------------------------

// A window in the middle, its width given, its height its content's.
void begin_menu_fitted(const char* id, const float width) {
    const auto& io = ImGui::GetIO();
    ImGui::SetNextWindowPos({io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f}, ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSizeConstraints({width, 0.0f}, {width, io.DisplaySize.y - 40.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {26.0f, 22.0f});
    ImGui::PushStyleColor(ImGuiCol_WindowBg, menu_bg);
    ImGui::Begin(id, nullptr, menu_flags | ImGuiWindowFlags_AlwaysAutoResize);
}

// A percent between arrows: a bar, its knob and the number.
bool slider_arrows(const char* id, int& value, const int max) {
    const int step = max > 100 ? 25 : 10;
    bool touched = false;
    ImGui::PushID(id);
    const float h = ImGui::GetFrameHeight();
    const float width = ImGui::GetContentRegionAvail().x;
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0.0f, 0.0f, 0.0f, 0.0f});
    ImGui::PushStyleColor(ImGuiCol_Text, blue);
    if (ImGui::ArrowButton("##less", ImGuiDir_Left) && value > 0) {
        value = (std::max)(0, value - step);
        touched = true;
    }
    ImGui::SameLine(0.0f, 0.0f);
    const float middle = width - 2.0f * h;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Dummy({middle, h});
    auto* list = ImGui::GetWindowDrawList();
    constexpr float number = 60.0f;
    const float x0 = at.x + 10.0f;
    const float bar = middle - number - 20.0f;
    const float y = std::floor(at.y + h * 0.5f);
    const float part = std::clamp(static_cast<float>(value) / static_cast<float>(max), 0.0f, 1.0f);
    list->AddRectFilled({x0, y - 3.0f}, {x0 + bar, y + 3.0f}, colour(track), 3.0f);
    if (part > 0.0f) list->AddRectFilled({x0, y - 3.0f}, {x0 + bar * part, y + 3.0f}, colour(blue), 3.0f);
    list->AddCircleFilled({x0 + bar * part, y}, 6.5f, colour(bright));
    const std::string text = std::to_string(value) + " %";
    const ImVec2 size = ImGui::CalcTextSize(text.c_str());
    list->AddText({std::floor(at.x + middle - 4.0f - size.x), std::floor(at.y + (h - size.y) * 0.5f)}, colour(bright), text.c_str());
    ImGui::SameLine(0.0f, 0.0f);
    if (ImGui::ArrowButton("##more", ImGuiDir_Right) && value < max) {
        value = (std::min)(max, value + step);
        touched = true;
    }
    ImGui::PopStyleColor(2);
    ImGui::PopID();
    return touched;
}

// A page of options: a row each, groups under amber headings, what the
// chosen row does in the box under them.
void draw_options(std::vector<Option>& options, int& focus, const float value_width) {
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {10.0f, 4.0f});
    ImGui::PushStyleColor(ImGuiCol_TableBorderLight, menu_bg);
    if (ImGui::BeginTable("##options", 2, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_PadOuterX)) {
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, value_width);
        for (int i = 0; i < static_cast<int>(options.size()); ++i) {
            auto& o = options[static_cast<std::size_t>(i)];
            if (o.group) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::Dummy({0.0f, 6.0f});
                ImGui::TextColored(amber, "%s", o.group);
            }
            ImGui::TableNextRow();
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, colour(i == focus ? row_focus : row_bg));
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(o.label);
            ImGui::TableSetColumnIndex(1);
            ImGui::PushID(i);
            const bool touched = o.levels.empty() ? slider_arrows("##slider", o.level, o.max) : arrows("##arrows", o.level, o.levels);
            ImGui::PopID();
            if (touched) focus = i;
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    const auto& o = options[static_cast<std::size_t>(focus)];
    const std::string value = o.levels.empty() ? std::to_string(o.level) + " %" : o.levels[static_cast<std::size_t>(o.level)];
    const std::size_t which = o.about.size() > 1 ? static_cast<std::size_t>(o.level) : 0;
    about_box(o.label, value.c_str(), o.about[which], nullptr);
}

// Big tabs of a window's sections: the one clicked, else -1.
int section_tabs(const std::initializer_list<const char*> names, const int chosen) {
    int clicked = -1;
    int i = 0;
    ImFont* font = large_or_default();
    const float size = font_size(font);
    auto* list = ImGui::GetWindowDrawList();
    for (const char* name : names) {
        if (i > 0) ImGui::SameLine(0.0f, 6.0f);
        const ImVec2 text = font->CalcTextSizeA(size, FLT_MAX, 0.0f, name);
        const ImVec2 box{std::floor(text.x + 36.0f), 42.0f};
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##section", box)) clicked = i;
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        const bool on = i == chosen;
        list->AddRectFilled(at, {at.x + box.x, at.y + box.y}, colour(on ? chosen_bg : hovered ? tile_hovered : tile_bg), 6.0f);
        if (on) list->AddRectFilled({at.x + 10.0f, at.y + box.y - 3.0f}, {at.x + box.x - 10.0f, at.y + box.y}, colour(blue), 1.5f);
        text_on_middle(list, font, {at.x + 18.0f, at.y + box.y * 0.5f}, colour(on ? bright : rgb(200, 205, 212)), name);
        ++i;
    }
    return clicked;
}

void draw_c2_settings(State& s, const int section) {
    static const char* const names[] = {"Графика", "Экран", "Звук", "Игра", "Тормоза"};
    static const char* const screens[] = {"c2-graphics", "c2-screen", "c2-sound", "c2-game", "c2-brakes"};
    const std::string text = std::string("Макет · поколение 2 · вариант В «Плитки» · Настройки → ") + names[section];
    caption(text.c_str());
    // One size for all sections: the tabs stay put when switched.
    begin_menu("##c2_settings", {900.0f, 820.0f});
    if (back_header("Настройки")) s.screen = "c2-main";
    if (const int c = section_tabs({names[0], names[1], names[2], names[3], names[4]}, section); c >= 0) s.screen = screens[c];
    ImGui::Spacing();
    ImGui::Spacing();
    switch (section) {
    case 0: draw_quality(s); break;
    case 1: draw_options(s.screen_options, s.screen_focus, 330.0f); break;
    case 2: draw_options(s.sound_options, s.sound_focus, 330.0f); break;
    case 3: draw_options(s.game_options, s.game_focus, 330.0f); break;
    default:
        draw_options(s.brake_options, s.brake_focus, 330.0f);
        ImGui::Spacing();
        push_buttons(plain, plain_hovered, plain_active);
        ImGui::Button("Все настройки тормозов — подробно", {-FLT_MIN, 0.0f});
        ImGui::PopStyleColor(3);
        break;
    }
    // The buttons at the bottom, wherever a section ends.
    ImGui::SetCursorPosY((std::max)(ImGui::GetCursorPosY(), ImGui::GetWindowHeight() - ImGui::GetStyle().WindowPadding.y - 36.0f -
                                                                2.0f * ImGui::GetStyle().ItemSpacing.y));
    bottom_buttons(section == 0 ? "Сбросить к пресету" : "Как было по умолчанию", "Готово");
    end_menu();
}

// Keys as keycaps: "Home / End" is [Home] / [End].
void keycaps(const char* text) {
    std::string_view rest(text);
    auto* list = ImGui::GetWindowDrawList();
    const float h = ImGui::GetFrameHeight();
    bool first = true;
    while (!rest.empty()) {
        const auto cut = rest.find(" / ");
        const std::string key(rest.substr(0, cut));
        rest = cut == std::string_view::npos ? std::string_view{} : rest.substr(cut + 3);
        if (!first) {
            ImGui::SameLine(0.0f, 6.0f);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(dim, "/");
            ImGui::SameLine(0.0f, 6.0f);
        }
        first = false;
        const ImVec2 size = ImGui::CalcTextSize(key.c_str());
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const ImVec2 box{std::floor(size.x + 18.0f), h};
        ImGui::Dummy(box);
        list->AddRectFilled(at, {at.x + box.x, at.y + box.y}, colour(rgb(38, 44, 56)), 4.0f);
        list->AddRect(at, {at.x + box.x, at.y + box.y}, colour(rgb(74, 84, 102)), 4.0f);
        list->AddText({at.x + 9.0f, std::floor(at.y + (h - size.y) * 0.5f)}, colour(bright), key.c_str());
    }
}

struct Key {
    const char* what;
    const char* rts;     // the keys with RTS's layout
    const char* openrts; // with openRTS's (no numeric keypad), when other
};

void draw_c2_controls(State& s) {
    caption("Макет · поколение 2 · вариант В «Плитки» · Управление");
    begin_menu_fitted("##c2_controls", 900.0f);
    if (back_header("Управление")) s.screen = "c2-main";
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(dim, "Раскладка");
    ImGui::SameLine(0.0f, 14.0f);
    if (const int c = choices("layout", {"RTS (Num0 / Num1)", "openRTS (без цифрового блока)"}, s.key_layout); c >= 0) s.key_layout = c;
    ImGui::Spacing();
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##find", "Найти: действие или клавиша", s.find.data(), s.find.size());
    ImGui::Spacing();
    if (const int c = section_tabs({"Вождение", "Пешком", "Камера", "Окна и карты", "Игра"}, s.keys_section); c >= 0) s.keys_section = c;
    ImGui::Spacing();
    static const std::vector<Key> driving = {
        {"Контроллер: тяга", "Home / End", nullptr},
        {"Реверсор", "Page Up / Page Down", nullptr},
        {"Кран машиниста (395)", "] / [", nullptr},
        {"Кран вспомогательного тормоза", ". / ,", nullptr},
        {"ЭПТ вкл. / выкл.", "K", nullptr},
        {"Тифон (держать)", "Space", nullptr},
        {"Свисток вкл. / выкл.", "B", nullptr},
        {"Песок (держать)", "X", nullptr},
        {"Токоприёмники опустить / поднять", "P", nullptr},
        {"Двери левые / правые (на стоянке)", "Y / U", nullptr},
        {"Подписи органов кабины", "Alt", nullptr},
        {"Открыть окно", "Num0", "-"},
        {"Высунуться из окна", "Num1", "="},
    };
    static const std::vector<Key> on_foot = {
        {"Идти / бежать / медленнее", "Стрелки / Shift / End", nullptr},
        {"Дверь, окно, кресло, стрелка рядом", "E / Enter", nullptr},
        {"Подняться, выйти, пройти, лестница", "Shift+E / Ctrl+Enter", nullptr},
        {"Меню вагона у сцепки или тележки", "Num3", "E"},
        {"Фонарик", "Num2", "Shift+`"},
        {"Сквозь объекты мира / снова сталкиваться", "Num/", "Shift+="},
    };
    static const std::vector<Key> camera = {
        {"Осмотреться", "ПКМ + мышь", nullptr},
        {"Захват мыши", "Боковая кнопка / Caps Lock", nullptr},
        {"Приблизить (плавно)", "Ctrl+колесо", nullptr},
        {"Поле зрения уже / шире", "Num+ / Num-", nullptr},
        {"Поле зрения как было", "Num* / Ctrl+0", nullptr},
        {"Свободная камера / обратно в кабину", "Ctrl+F", nullptr},
        {"Камера следует за поездом", "V", nullptr},
        {"Вид с первого / последнего вагона", "F3", nullptr},
    };
    static const std::vector<Key> windows = {
        {"Карта путей (Track control)", "Ctrl+Alt+F7", nullptr},
        {"Вагоны поезда", "F5", nullptr},
        {"Ограничения скорости и километр", "Ctrl+F5", nullptr},
        {"Карточка: время, скорость, сигнал", "F4", nullptr},
        {"Профиль пути", "Ctrl+F4", nullptr},
        {"Станции впереди, расписание", "F6", nullptr},
        {"Названия платформ и путей / сигналов", "F7 / Ctrl+F7", nullptr},
        {"Окно сценария", "F11", nullptr},
        {"Скоростемерная лента", "Ctrl+F9", nullptr},
    };
    static const std::vector<Key> game = {
        {"Меню", "Esc", nullptr},
        {"Расширенная панель", "Shift+Esc", nullptr},
        {"Пауза", "Pause / F1", nullptr},
        {"Быстрое сохранение", "F2", nullptr},
        {"Полный экран / окно", "Alt+Enter", nullptr},
        {"Рендер: RTS / openRTS", "F10", nullptr},
        {"Сохранить вид для отчёта об ошибке", "Ctrl+F6", nullptr},
        {"Настройки для разработчиков", "F12", nullptr},
    };
    const std::vector<Key>* sections[] = {&driving, &on_foot, &camera, &windows, &game};
    const auto& keys = *sections[s.keys_section];
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {10.0f, 4.0f});
    ImGui::PushStyleColor(ImGuiCol_TableBorderLight, menu_bg);
    if (ImGui::BeginTable("##keys", 2, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_PadOuterX)) {
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 330.0f);
        for (const auto& key : keys) {
            ImGui::TableNextRow();
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, colour(row_bg));
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(key.what);
            ImGui::TableSetColumnIndex(1);
            keycaps(s.key_layout == 1 && key.openrts ? key.openrts : key.rts);
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    ImGui::Spacing();
    dim_text("Клавиши органов кабины задаёт сам поезд (его DLL), их список — в описании поезда. Переназначить клавиши пока нельзя.");
    end_menu();
}

void draw_c2_exit(State& s) {
    caption("Макет · поколение 2 · вариант В «Плитки» · Выход");
    begin_menu_fitted("##c2_exit", 560.0f);
    large_text("Выход");
    dim_text("Последнее сохранение: сегодня, 14:02. Что было после него, без сохранения пропадёт.");
    ImGui::Spacing();
    ImGui::Spacing();
    const float w = ImGui::GetContentRegionAvail().x;
    menu_item("Сохранить и выйти в главное меню", "", w, Item::primary);
    menu_item("Выйти в главное меню", "без сохранения", w);
    menu_item("Выйти из игры", "на рабочий стол", w, Item::danger);
    ImGui::Spacing();
    if (menu_item("Отмена", "Esc", w, Item::quiet, false, 38.0f)) s.screen = "c2-main";
    end_menu();
}

class Mockups final : public viewer::ViewerScene {
public:
    explicit Mockups(State& state) : state_(state) {}

    [[nodiscard]] std::string_view title() const override { return "openRTS: макеты меню"; }
    [[nodiscard]] std::string attach(const viewer::SceneGpu&, viewer::ViewerCamera&) override { return {}; }
    void detach() override {}
    void update(renderer::ModelRenderer&, viewer::ViewerCamera&, const viewer::SceneClock&, const viewer::SceneInput&) override {}
    [[nodiscard]] viewer::SceneEnvironment environment() const override {
        viewer::SceneEnvironment environment;
        // Round the Esc menu: magenta, the key the game picture goes under.
        environment.clear_colour = state_.screen == "launcher" ? glm::vec4{0.10f, 0.11f, 0.13f, 1.0f} : glm::vec4{1.0f, 0.0f, 1.0f, 1.0f};
        return environment;
    }
    void submit(renderer::ModelRenderer&, const viewer::FrameView&) override {}
    void draw_overlay(const viewer::ViewerCamera&) const override {
        auto& s = state_;
        const std::string screen = s.screen;
        if (screen == "launcher") {
            draw_launcher(s);
        } else {
            const viewer::menu::MenuStyle style;
            if (screen == "esc-a-graphics") draw_esc_a_graphics(s);
            else if (screen == "esc-b-graphics") draw_esc_b(s, 2);
            else if (screen == "esc-b-saves") draw_esc_b(s, 0);
            else if (screen == "esc-c-main") draw_esc_c_main(s, 1);
            else if (screen == "esc-c-saves") draw_esc_c_saves(s, 1);
            else if (screen == "c2-main") draw_esc_c_main(s, 2);
            else if (screen == "c2-saves") draw_esc_c_saves(s, 2);
            else if (screen == "c2-graphics") draw_c2_settings(s, 0);
            else if (screen == "c2-screen") draw_c2_settings(s, 1);
            else if (screen == "c2-sound") draw_c2_settings(s, 2);
            else if (screen == "c2-game") draw_c2_settings(s, 3);
            else if (screen == "c2-brakes") draw_c2_settings(s, 4);
            else if (screen == "c2-controls") draw_c2_controls(s);
            else if (screen == "c2-exit") draw_c2_exit(s);
            else draw_esc_a_main(s);
        }
        s.select_tab = s.screen != screen; // a new screen chooses its tab once
    }

private:
    State& state_;
};

} // namespace

int main(int argc, char* argv[]) {
    State state;
    viewer::WindowOptions options;
    options.menu = true;
    options.title = "openRTS: макеты меню";
    options.sound = false;
    options.msaa = 1;
    const std::vector<std::string_view> args(argv + 1, argv + argc);
    for (std::size_t i = 0; i + 1 < args.size(); ++i) {
        if (args[i] == "--screen") {
            state.screen = std::string(args[++i]);
        } else if (args[i] == "--capture") {
            options.capture_path = std::string(args[++i]);
            options.capture_at = 1.5f;
            options.capture_ui = true;
        } else if (args[i] == "--size") {
            const std::string text(args[++i]);
            const auto x = text.find('x');
            if (x == std::string::npos) {
                std::cerr << "--size <w>x<h>\n";
                return 1;
            }
            options.capture_size = std::pair{std::atoi(text.substr(0, x).c_str()), std::atoi(text.substr(x + 1).c_str())};
        }
    }
    Mockups scene(state);
    return viewer::run_window_viewer(scene, options);
}
