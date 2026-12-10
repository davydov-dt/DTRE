// The described types' labels and units in Russian (reflect::Meta: the
// editor's inspector, later MCP's and the mods' descriptions). Their
// describe() functions: scene/src/scene.cpp (the scene's components),
// simulation/src/car_reflect.cpp (the cars'). openrts.scene checks every
// label and unit of them has its text here or in text.cpp's table.

#include "text_tables.hpp"

#include <iterator>

namespace openrts::ui {
namespace {

constexpr TextPair texts[] = {
    // The scene's components (scene/src/scene.cpp)
    {"Rotation", "Поворот"},
    {"Scale", "Масштаб"},
    {"Model file", "Файл модели"},
    {"Colour", "Цвет"},
    {"Intensity", "Яркость"},
    {"Reach", "Дальность"},
    {"Half angle", "Половина угла конуса"},
    {"Tile X", "Тайл X"},
    {"Tile Z", "Тайл Z"},
    {"UiD", "UiD"},
    {"Hidden in the editor", "Скрыт в редакторе"},
    {"Locked", "Закреплён"},
    {"Note", "Заметка"},
    {"Index among the model's lamps", "Номер среди ламп модели"},
    {"Alpha", "Альфа"},
    {"Flags", "Флаги"},
    {"Aimed at, this far", "Направлена на точку на расстоянии"},
    {"Radius there", "Радиус пятна там"},
    {"Lit within", "Горит ближе, чем"},
    {"Attenuation", "Затухание"},
    {"Attenuation: start, length (shares), kind", "Затухание: начало, длина (доли), вид"},
    {"Spot exponent", "Показатель пятна"},
    {"Source radius", "Радиус источника"},
    {"Lit when the world is at most this lit", "Горит, когда мир освещён не больше"},
    {"Fade", "Разгорание"},
    {"Lamps in a row", "Ламп в ряду"},
    {"Step of the row", "Шаг ряда"},
    {"Candela", "Кандел"},
    {"Lumens", "Люмен"},
    {"Colour temperature, K", "Цветовая температура, K"},
    {"Shadow priority", "Приоритет тени"},
    // The cars' components (simulation/src/car_reflect.cpp)
    {"Index in the shape's doors", "Номер среди дверей модели"},
    {"Side (GlobalID)", "Сторона (GlobalID)"},
    {"Opening time", "Время открытия"},
    {"How far open", "Насколько открыта"},
    {"Wanted from outside", "Задано снаружи"},
    {"Doors", "Двери"},
    {"Sides of all doors (GlobalID)", "Стороны всех дверей (GlobalID)"},
    {"Sides sent open", "Стороны, присланные открытыми"},
    {"Level", "Яркость сейчас"},
    {"Time in its states", "Время в его состояниях"},
    {"State shown", "Показанное состояние"},
    {"Wanted on", "Заданы включёнными"},
    {"Sent on", "Присланы включёнными"},
    {"Wanted up", "Заданы поднятыми"},
    {"Up as the sounds knew them", "Подняты по звукам"},
    {"Sent up", "Присланы поднятыми"},
    {"Risen", "Насколько подняты"},
    {"Pantographs", "Токоприёмники"},
    {"Cargo code", "Код груза"},
    {"Cargo object", "Грузовой объект"},
    {"Loading area", "Площадка погрузки"},
    {"Volume", "Объём"},
    {"Count", "Количество"},
    {"Size of one", "Размер одного"},
    {"Loads", "Грузы"},
    {"Loadable", "Можно грузить"},
    {"Filled", "Заполнен"},
    {"Load mass", "Масса груза"},
    {"Mass limit", "Предел массы"},
    // Units
    {"m", "м"},
    {"s", "с"},
    {"kg", "кг"},
    {"m³", "м³"},
};

} // namespace

std::span<const TextPair> fields_texts() {
    return {texts, std::size(texts)};
}

} // namespace openrts::ui
