// The dispatchers' consoles' texts (diagram/, dispatch/, arm/): the АРМ ДСП's
// windows and the legends (docs/native-signalling-implementation.md).

#include "text_dispatch_parts.hpp"

#include <iterator>
#include <vector>

namespace openrts::ui {

std::span<const TextPair> dispatch_texts() {
    static constexpr TextPair own[] = {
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
        {"fit the window", "по окну"},
        {"Scale: %s", "Масштаб: %s"},
        {"Signal head %s", "Светофор %s"},
        {"Switch %s", "Стрелка %s"},
        {"Section %s", "Секция %s"},
        {"Train %s", "Поезд %s"},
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
    };
    // With the texts of the groups of screens (text_dispatch_*.cpp).
    static const std::vector<TextPair> all = [] {
        std::vector<TextPair> joined(std::begin(own), std::end(own));
        for (const auto part : {dispatch_dsp_texts(), dispatch_queue_texts(), dispatch_auto_texts(), dispatch_author_texts(), dispatch_line_texts(), dispatch_graph_texts(),
                                signalling_texts(), diagram_texts(), timetables_texts()})
            joined.insert(joined.end(), part.begin(), part.end());
        return joined;
    }();
    return all;
}

} // namespace openrts::ui
