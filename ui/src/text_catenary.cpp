// The Russian of the map editor's contact lines (editor/src/catenary_tools.cpp,
// track/catenary.hpp, track/catenary_lay.hpp).

#include "text_tables.hpp"

#include <iterator>

namespace openrts::ui {
namespace {

constexpr TextPair texts[] = {
    {"a contact line", "контактную сеть"},
    // Its window.
    {"Contact lines", "Контактная сеть"},
    {"Click the track where the line starts, then where it ends.", "Щёлкните рельсы там, где сеть начинается, потом где кончается."},
    {"A new line", "Новый участок"},
    {"The chosen line", "Выбранный участок"},
    {"%zu masts, %s", "Опор: %zu, %s"},
    {"The masts' model", "Модель опоры"},
    {"openRTS's own; drag a model here from the Assets window", "простая openRTS; своя — из окна «Ассеты»"},
    {"The masts stand", "Опоры стоят"},
    {"where there is room", "где есть место"},
    {"on the right", "справа"},
    {"on the left", "слева"},
    {"Spans by the curves' radius", "Пролёты по радиусу кривых"},
    {"The longest span, m", "Наибольший пролёт, м"},
    {"The wire over the rails, m", "Провод над рельсами, м"},
    {"The current", "Род тока"},
    {"alternating, 25 kV", "переменный, 25 кВ"},
    {"direct, 3 kV", "постоянный, 3 кВ"},
    {"no current", "без тока"},
    {"Contact wires", "Контактных проводов"},
    {"by the current", "по роду тока"},
    {"one", "один"},
    {"two", "два"},
    {"The messenger wire over the contact one, m", "Несущий трос над проводом, м"},
    {"From the track's axis to the masts, m", "От оси пути до опор, м"},
    {"The model turned, degrees", "Поворот модели, °"},
    {"openRTS's brackets on the model", "Консоли openRTS на модели"},
    {"Place the masts again", "Расставить опоры заново"},
    {"Mast %zu of %zu", "Опора %zu из %zu"},
    {"It stands", "Стоит"},
    {"From the track's axis, m", "От оси пути, м"},
    {"Back to its own place", "Вернуть на своё место"},
    // By the cursor.
    {"Click: the line's start.", "Щелчок: начало сети."},
    {"Click: the line's end.", "Щелчок: конец сети."},
    {"The line's end", "Конец сети"},
    {"The rails where the line started are gone: start again.", "Рельсов, где начиналась сеть, больше нет: начните заново."},
    {"Spans %.0f and %.0f m", "Пролёты %.0f и %.0f м"},
    {"%.0f m at most there", "здесь не больше %.0f м"},
    // Why it cannot be laid, what is not as it should be.
    {"No way along the rails between them without a turn back.", "Между ними нет дороги по рельсам без разворота."},
    {"Too short: %.0f m, %.0f m at least.", "Коротко: %.0f м, нужно хотя бы %.0f м."},
    {"Tracks on both sides: no room for masts. A gantry over the tracks is placed as a model for now.",
     "Пути с обеих сторон: опорам нет места. Поперечину над путями пока ставят моделью."},
    {"No room between the tracks along %.0f m: a gantry is placed as a model for now.", "Между путями нет места на %.0f м: поперечину пока ставят моделью."},
    {"Masts with nowhere to stand: %zu", "Опор без подходящего места: %zu"},
    {"Spans longer than the curves let them be: %zu", "Пролётов длиннее, чем можно в кривой: %zu"},
    {"No rails between its neighbours.", "Между соседними опорами нет рельсов."},
    {"Not a contact line.", "Это не контактная сеть."},
    // Names made for it, the steps' names.
    {"Contact line %zu", "Контактная сеть %zu"},
    {"Contact line %s", "Контактная сеть %s"},
    {"Draw a contact line", "Контактная сеть"},
    {"Move a contact line's end", "Передвинуть конец контактной сети"},
    {"Change a contact line's settings", "Настройки контактной сети"},
    {"Rename a contact line", "Переименовать контактную сеть"},
    {"Place a contact line's masts again", "Расставить опоры заново"},
    {"Move a contact line's mast", "Передвинуть опору контактной сети"},
    // The Problems list.
    {"Contact line \"%s\"", "Контактная сеть «%s»"},
    {"no rails under its mast %s", "под опорой %s нет рельсов"},
    {"no rails between its masts %s and %s", "между опорами %s и %s нет рельсов"},
    {"its mast %s is %s m from a track, %s m at least", "опора %s в %s м от пути, нужно не меньше %s м"},
    {"the span from its mast %s to %s is %s m, %s m at most there", "пролёт между опорами %s и %s — %s м, здесь можно не больше %s м"},
    {"it has no masts", "у неё нет опор"},
    // The components' fields.
    {"The model turned", "Поворот модели"},
    {"The masts' side", "Сторона опор"},
    {"Longest span (0: by the radius)", "Наибольший пролёт (0 — по радиусу)"},
    {"The wire over the rails", "Провод над рельсами"},
    {"Masts from the track's axis", "Опоры от оси пути"},
    {"The messenger over the wire", "Несущий трос над проводом"},
    {"Contact wires (0: by the current)", "Контактных проводов (0 — по роду тока)"},
    {"Masts in order: the first and the last anchor the wires", "Опоры по порядку: первая и последняя держат натяжение"},
    {"Side of the way", "Сторона по ходу"},
    {"From the track's axis", "От оси пути"},
    {"Put by hand", "Поставлена вручную"},
    {"automatic", "сама"},
    {"alternating", "переменный"},
    {"direct", "постоянный"},
};

} // namespace

std::span<const TextPair> catenary_texts() {
    return texts;
}

} // namespace openrts::ui
