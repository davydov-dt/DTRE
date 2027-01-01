// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The dispatchers' consoles' texts (diagram/, dispatch/, arm/): the АРМ ДСП's
// windows and the legends (docs/native-signalling-implementation.md).

#include "text_dispatch_parts.hpp"

#include <iterator>
#include <vector>

namespace openrts::ui {

std::span<const TextPair> dispatch_texts() {
    static constexpr TextPair own[] = {
        // The object panel: a track's length and what fits in it.
        {"%.0f m, %d conventional cars", "%.0f м, %d усл. ваг."},
        // The menu bar.
        {"Connect to a server...", "Подключиться к серверу..."},
        {"Log out", "Выйти из роли"},
        {"DSP layout", "Раскладка ДСП"},
        {"DNC layout", "Раскладка ДНЦ"},
        {"Compact", "Компактно"},
        {"Console", "Пульт"},
        {"Train route", "Поездной маршрут"},
        {"Shunting route", "Маневровый маршрут"},
        {"Cancel a route", "Отмена маршрута"},
        {"Take control", "Взять управление"},
        {"Hand over control", "Передать управление"},
        {"Symbols", "Условные обозначения"},
        // The windows' names.
        {"Commands", "Команды"},
        {"Stretch", "Перегон"},
        {"Route queue (%d)", "Очередь маршрутов %d"},
        {"Automation", "Автоматика"},
        {"Protocol", "Протокол"},
        {"Trains on the line (a panel)", "Поезда на участке"},
        {"The station's protocol (a panel)", "Протокол станции"},
        {"The legend under a diagram", "Условные обозначения под схемой"},
        {"The line's mini-diagram (a window)", "Мини-схема участка"},
        {"Responsible commands (%d)", "Ответственные %d"},
        {"Legend: a switch", "Условные обозначения: стрелка"},
        {"Signal heads", "Светофоры"},
        {"Sections and routes", "Секции и маршруты"},
        {"Mode: %s", "Режим: %s"},
        {"This view is not drawn in ImGui yet.", "Этот вид в ImGui ещё не нарисован."},
        {"This view is not drawn in ImGui yet: see the plan's picture %s (docs/images/signalling).",
         "Этот вид в ImGui ещё не нарисован: он на картинке плана %s (docs/images/signalling)."},
        {"ImGui mock-up · openRTS", "макет на ImGui · openRTS"},
        // The station window.
        {"off (a toggle)", "выкл"},
        {"Train numbers", "Номера поездов"},
        {"Section names", "Имена секций"},
        {"Stretches: fold", "Перегоны: свернуть"},
        {"Stretches: unfold", "Перегоны: развернуть"},
        {"fit the window", "по окну"},
        {"Scale: %s", "Масштаб: %s"},
        {"Signal head %s", "Светофор %s"},
        {"Switch %s", "Стрелка %s"},
        {"Section %s", "Секция %s"},
        {"Train %s", "Поезд %s"},
        {"Variant button %s", "Вариантная кнопка %s"},
        {"The mock-up has no data of this object.", "В макете нет данных этого объекта."},
        {"receiving", "приём"},
        {"sending", "отправление"},
        {"waits for consent", "ждёт согласия"},
        {"Change the stretch's direction", "Смена направления"},
        {"Give consent", "Дача согласия"},
        {"free", "свободно"},
        {"train route", "поездной маршрут"},
        {"shunting route", "маневровый"},
        {"occupied", "занято"},
        {"route in the queue", "маршрут в очереди"},
        {"switch being thrown", "стрелка переводится"},
        {"lights as on site", "огни как на месте"},
        {"variant of the way", "вариант пути"},
        {"no overhead wire", "неэлектрифицированный путь"},
        {"the whole line: no overhead wire", "вся линия неэлектрифицирована"},
        {"LEVEL CROSSING", "ПЕРЕЕЗД"}, // over its road on a station's diagram, as on site
        {"level crossing, red: closed, flashing: closing", "переезд, красное: закрыт, мигает: закрывается"},
        // A level crossing chosen on the diagram, and its directives.
        {"Level crossing", "Переезд"},
        {"Level crossing %s", "Переезд %s"},
        {"open (a level crossing)", "открыт"},
        {"closing (a level crossing)", "закрывается"},
        {"closed (a level crossing)", "закрыт"},
        {"Closes", "Закрывается"},
        {"by itself, as a train comes near", "сам, с приближением поезда"},
        {"by a route with a train near, by the directive ЗП", "маршрутом при поезде, директивой ЗП"},
        {"Closed in", "Закроется через"},
        {"Directive", "Директива"},
        {"ЗП: closed until ОП", "ЗП: закрыт до ОП"},
        {"Routes over it", "Маршруты через него"},
        {"Commands for the level crossing", "Команды для переезда"},
        {"Close the level crossing (ЗП)", "Закрыть переезд (ЗП)"},
        {"Open the level crossing (ОП)", "Открыть переезд (ОП)"},
        {"station %s closes it", "его закрывает станция %s"},
        {"the directive ЗП stands already", "директива ЗП уже дана"},
        {"it is open", "переезд открыт"},
        {"closed for a train: it opens behind it", "закрыт для поезда: откроется за ним"},
        {"cancel route %s", "отмените маршрут %s"},
        {"ЗП is given at once; ОП is confirmed by a second press on it or by RMB on the diagram.",
         "ЗП даётся сразу; ОП подтверждается вторым нажатием или ПКМ на схеме."},
        // The object's panel.
        {"Lights on site", "Огни на месте"},
        {"Commands for %s", "Команды для %s"},
        {"History of %s", "История %s"},
        {"Event", "Событие"},
        // The route queue.
        {"Mine", "Мои"},
        {"Waiting only", "Только ждущие"},
        {"the list's order is the queue's", "порядок в списке — очерёдность"},
        {"Route state", "Состояние"},
        {"What is done / why it waits", "Что делается / почему ждёт"},
        {"Set by", "Поставил"},
        {"automation", "автоматика"},
        {"Chosen: %d. %s", "Выбран: %d. %s"},
        {"Nothing chosen", "Ничего не выбрано"},
        {"Up", "Выше"},
        {"Down", "Ниже"},
        {"Hold", "Держать"},
        {"Remove from the queue", "Убрать из очереди"},
        // The journal.
        {"all", "все"},
        {"commands", "команды"},
        {"the DNC", "ДНЦ"},
        {"DSP", "ДСП"},
        {"DNC", "ДНЦ"},
        {"Messages: %s", "Сообщения: %s"},
        {"search the protocol...", "поиск по протоколу..."},
        {"Date and time", "Дата и время"},
        {"Message", "Сообщение"},
        // The switch's legend (screen 17).
        {"Switch 9 at the Н throat. Strokes across the tracks are insulated joints; the stroke along the track at the switch is its "
         "normal (plus) position.",
         "Стрелка 9 у горловины Н. Поперечные черточки на путях — изостыки; черточка вдоль пути у стрелки — нормальное (плюсовое) "
         "положение."},
        {"Switch straight (plus)", "Стрелка прямо (плюс)"},
        {"Switch to the branch (minus)", "Стрелка на ответвление (минус)"},
        {"Being thrown", "Переводится"},
        {"No control", "Нет контроля"},
        {"Locked by a route", "Замкнута маршрутом"},
        {"Locked by the DSP (ИЗ)", "Заблокирована (ИЗ)"},
        {"Occupied", "Занята"},
        {"Local control", "Местное управление"},
        {"Trailed", "Взрез"},
        {"plus", "плюс"},
        {"minus", "минус"},
        {"being thrown", "переводится"},
        {"no control", "нет контроля"},
        {"in a route", "в маршруте"},
        {"blocked by the DSP", "заблокирована"},
        {"local", "местное"},
        {"trailed", "взрез"},
        {"the straight way joined, a gap on the branch", "прямой путь соединён, на ответвлении разрыв"},
        {"the branch joined, a gap on the straight way", "ответвление соединено, на прямом разрыв"},
        {"a gap on both ways", "разрыв на обеих ветвях"},
        {"a red circle with «!»; occupied: both branches red", "красный кружок с «!»; занята — красные обе ветви"},
        {"the route's band runs over the switch", "по стрелке идёт полоса маршрута"},
        {"the position as usual, a red frame over it", "положение как обычно, поверх красная рамка"},
        {"red the way the switch stands, the other branch grey", "красная по положению стрелки, другая ветвь серая"},
        {"a key by the number", "ключ у номера"},
        {"as «No control»; the protocol says it is trailed", "как «Нет контроля»; что это взрез — в протоколе"},
        // The blocks.
        {"direction changing", "смена направления"},
        {"This menu is not drawn in ImGui yet.", "Это меню в ImGui ещё не нарисовано."},
        // The console's train menu: its category, its state reset (testers
        // 2026-12-21; the words both share are in text_server.cpp).
        {"Reset its state (take it back from its player first)", "Сбросить состояние (сначала забрать у игрока)"},
        {"asked the server to reset its state", "сервер получил сброс состояния"},
        {"Take it back from its player first to reset its state.", "Чтобы сбросить состояние, сначала заберите поезд у игрока."},
        {"What was kept of it (air, devices, the DLLs' memory) is dropped; its number and place stay; its next driver gets it as "
         "chosen.",
         "Сохранённое состояние (воздух, аппараты, память DLL) сбрасывается; номер и место остаются; следующий машинист получит поезд "
         "таким, как выбрано."},
        // The console's radio zone: rectangles beside the circles (2026-12-21;
        // the circles' words are in text.cpp).
        {"Now: %zu circles and %zu rectangles, only players in them hear you and are heard",
         "Сейчас: кругов — %zu, прямоугольников — %zu; вас слышат и вы слышите только игроков в них"},
        {"This server is an older version: it takes each rectangle as a few circles round it, a little larger than the rectangle.",
         "Этот сервер старой версии: каждый прямоугольник он принимает как несколько кругов вокруг него, чуть больше самого "
         "прямоугольника."},
        {"length of a new rectangle, km", "длина нового прямоугольника, км"},
        {"width of a new rectangle, km", "ширина нового прямоугольника, км"},
        {"Add a rectangle of %.1f x %.1f km here, along the track", "Добавить прямоугольник %.1f × %.1f км здесь, вдоль пути"},
        {"Add a rectangle of %.1f x %.1f km here", "Добавить прямоугольник %.1f × %.1f км здесь"},
        {"At most %zu circles and rectangles together.", "Не больше %zu кругов и прямоугольников вместе."},
        {"Remove the rectangle of %.1f x %.1f km this point is in", "Убрать прямоугольник %.1f × %.1f км, в котором эта точка"},
        {"Edit the rectangle (%.1f x %.1f km)", "Редактировать прямоугольник (%.1f × %.1f км)"},
        {"Finish editing the rectangle", "Закончить редактирование прямоугольника"},
        {"editing the radio zone rectangle: drag it by any point inside to move it, by an end (a square in the middle) to change its "
         "length, by a side to change its width, by the round handle to turn it; Enter, Escape or a click outside it: done",
         "редактирование прямоугольника зоны радиосвязи: тяните его за любое место внутри, чтобы перенести, за торец (квадратик "
         "посередине) — чтобы изменить длину, за бок — чтобы изменить ширину, за круглую ручку — чтобы повернуть; Enter, Esc или "
         "клик вне прямоугольника — готово"},
        {"editing the rectangle, %.2f x %.2f km, %.0f degrees", "редактирование прямоугольника, %.2f × %.2f км, %.0f°"},
        {"radio zone rectangle: moved", "прямоугольник зоны радиосвязи: перенос"},
        {"radio zone rectangle: angle %.0f degrees", "прямоугольник зоны радиосвязи: поворот %.0f°"},
        {"radio zone rectangle: %.2f x %.2f km", "прямоугольник зоны радиосвязи: %.2f × %.2f км"},
        {"radio zone rectangle: editing done", "прямоугольник зоны радиосвязи: редактирование закончено"},
        {"radio zone: %zu circles, %zu rectangles, sent to the server", "зона радиосвязи: кругов — %zu, прямоугольников — %zu, отправлено на сервер"},
        {"To change a circle or a rectangle: a right click inside it, \"Edit the circle\" or \"Edit the rectangle\", then drag it on the map.",
         "Чтобы изменить круг или прямоугольник: правый клик внутри него, «Редактировать круг» или «Редактировать прямоугольник», "
         "затем тяните его на карте."},
        // The station radio's zone, a second set of shapes (2026-12-31).
        {"Station radio zone", "Зона станционной радиосвязи"},
        {"Station radio zone: this server has none", "Зона станционной радиосвязи: на этом сервере нет"},
        {"Now: as the train radio's zone", "Сейчас: как зона поездной радиосвязи"},
        {"Clear the zone: as the train radio's", "Очистить зону: как у поездной"},
        {"Edit the station zone's circle (%.2f km)", "Редактировать круг станционной зоны (%.2f км)"},
        {"Edit the station zone's rectangle (%.1f x %.1f km)", "Редактировать прямоугольник станционной зоны (%.1f × %.1f км)"},
        {"my station radio zone", "моя зона станционной радиосвязи"},
        {"%s (station radio)", "%s (станционная)"},
        {"station radio zone: as the train radio's, sent to the server", "зона станционной радиосвязи: как у поездной, отправлено на сервер"},
        {"station radio zone: %zu circles, %zu rectangles, sent to the server",
         "зона станционной радиосвязи: кругов — %zu, прямоугольников — %zu, отправлено на сервер"},
        {"Your radio zone (green circles and rectangles; the station radio's, blue): a right click inside one, \"Edit\", then drag it by any point inside to "
         "move it; a circle by its edge to change its radius; a rectangle by an end or a side to change its length or width, by its "
         "round handle to turn it; a new one: a right click, Radio zone or Station radio zone.",
         "Ваша зона радиосвязи (зелёные круги и прямоугольники; станционной — синие): правый клик внутри фигуры — «Редактировать…», затем тяните её за "
         "любое место внутри, чтобы перенести; круг за край — чтобы изменить радиус; прямоугольник за торец или бок — чтобы изменить "
         "длину или ширину, за круглую ручку — чтобы повернуть; новая фигура: правый клик — «Зона радиосвязи» или «Зона станционной радиосвязи»."},
    };
    // With the texts of the groups of screens (text_dispatch_*.cpp).
    static const std::vector<TextPair> all = [] {
        std::vector<TextPair> joined(std::begin(own), std::end(own));
        for (const auto part : {dispatch_dsp_texts(), dispatch_queue_texts(), dispatch_auto_texts(), dispatch_author_texts(), dispatch_line_texts(), dispatch_graph_texts(),
                                signalling_texts(), diagram_texts(), timetables_texts(), hump_texts()})
            joined.insert(joined.end(), part.begin(), part.end());
        return joined;
    }();
    return all;
}

} // namespace openrts::ui
