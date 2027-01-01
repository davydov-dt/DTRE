// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The map editor's look in Russian (ui/look.hpp; editor/src/host.cpp: the
// tabs' titles, the interface's scale): the key is the English text as the
// code writes it (tr, trf), printf conversions kept in their order.

#include "text_tables.hpp"

#include <iterator>

namespace openrts::ui {
namespace {

constexpr TextPair texts[] = {
    // The tabs round the game's picture.
    {"Edit##tab", "Мир##tab"},
    {"Play##tab", "Игра##tab"},
    {"Map##tab", "Карта##tab"},
    // View > Interface scale.
    {"Interface scale", "Масштаб интерфейса"},
    {"As the system's (%d %%)", "Как в системе (%d %%)"},
    // The toolbar.
    {"Update the track", "Обновить путь"},
    {"%.2f x %.2f x %.2f m", "%.2f x %.2f x %.2f м"},
    {"Track: building...", "Путь: сборка..."},
    {"Snapping##snap", "Привязка##snap"},
    {"Steps##snap_menu", "Шаги##snap_menu"},
    {"View##view_menu", "Вид##view_menu"},
    {"Show##show_menu", "Показать##show_menu"},
    {"Camera##camera_menu", "Камера##camera_menu"},
    // The Inspector.
    {"Click an object in the Edit picture (a drag draws a box) or in the Hierarchy.",
     "Щёлкните объект в картинке «Мира» (протяжка рисует рамку) или в иерархии."},
    // The start screen (editor/src/start_screen.cpp).
    {"Getting started", "Начало работы"},
    {"Look at the route", "Смотреть маршрут"},
    {"An RTS route is only looked at here. To edit it, convert it into a project.",
     "Маршрут RTS здесь только смотрят. Чтобы править, конвертируйте его в проект."},
    {"A built route is only looked at here. To edit it, open its project.",
     "Собранный маршрут здесь только смотрят. Чтобы править, откройте его проект."},
    {"An empty route in a folder of its own", "Пустой маршрут в своей папке"},
    {"A folder with project.json5", "Папка с project.json5"},
    {"From a route in ROUTES", "Из маршрута в ROUTES"},
    {"Route id", "id маршрута"},
    {"letters, digits, _ -", "латинские буквы, цифры, _ -"},
    {"this route is installed: choose another id", "такой маршрут установлен: выберите другой id"},
    {"a project is there already", "проект здесь уже есть"},
    {"The folder for the project", "Папка для проекта"},
    {"The project's folder", "Папка проекта"},
    {"The ground here has no cover (grey): the \"Paint a layer\" brush lays a material.",
     "Земля здесь без покрытия (серая): кисть «Покрытие» кладёт материал."},
    {"the folder is not found", "папка не найдена"},
    {"project.json5 does not read", "project.json5 не читается"},
    {"just now", "только что"},
    {"%d min ago", "%d мин назад"},
    {"%d h ago", "%d ч назад"},
    {"yesterday", "вчера"},
    {"%d days ago", "%d дн. назад"},
    // Over the Edit picture: the compass, the chosen tool's line, the messages that fade.
    {"N##compass", "С##compass"},
    {"E##compass", "В##compass"},
    {"S##compass", "Ю##compass"},
    {"W##compass", "З##compass"},
    {"A click chooses, Shift adds, Ctrl toggles, a drag draws a box", "Щелчок выбирает, Shift добавляет, Ctrl переключает, протяжка рисует рамку"},
    {"Drag an arrow or a square; Shift copies, Ctrl flips the snapping", "Тяните стрелку или квадрат; Shift копирует, Ctrl меняет привязку"},
    {"Drag a ring; Shift copies, Ctrl flips the snapping", "Тяните кольцо; Shift копирует, Ctrl меняет привязку"},
    {"Drag a handle; Shift copies, Ctrl flips the snapping", "Тяните ручку; Shift копирует, Ctrl меняет привязку"},
    {"The left button works the ground; the brushes are in the Ground window", "Левая кнопка правит землю; кисти в окне «Земля»"},
    {"The pieces and the settings are in the Track window", "Части и настройки в окне «Путь»"},
    {"A click on the track places what the Track objects window has chosen", "Щелчок по пути ставит выбранное в окне «Объекты пути»"},
    {"The left button plants, lays rows, roads, platforms, fences: the Fill window",
     "Левая кнопка сажает, ведёт ряды, дороги, платформы и заборы: окно «Наполнение»"},
    {"Camera speed x%.2f", "Скорость камеры x%.2f"},
    {"Not saved: %s", "Не сохранено: %s"},
    // The status bar.
    {"MCP: port %u", "MCP: порт %u"},
};

} // namespace

std::span<const TextPair> look_texts() {
    return {texts, std::size(texts)};
}

} // namespace openrts::ui
