// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The Russian of the map editor's train paths (editor/src/train_path_tools.cpp,
// track/train_paths.hpp, project/train_paths.hpp).

#include "text_tables.hpp"

#include <iterator>

namespace openrts::ui {
namespace {

constexpr TextPair texts[] = {
    {"a train path", "путь поезда"},
    // Its window.
    {"Train paths", "Пути поездов"},
    {"Click the track where the path starts, then where it ends.", "Щёлкните рельсы в начале пути поезда, потом в конце."},
    {"no way", "нет дороги"},
    {"The chosen path", "Выбранный путь"},
    {"The start", "Начало"},
    {"The end", "Конец"},
    {"No way: %s", "Нет дороги: %s"},
    {"Show the place", "Показать место"},
    {"The way back too", "Создать обратный"},
    {"Point %zu", "Точка %zu"},
    {"runs through", "проезжает"},
    {"waits", "ждёт"},
    {"turns back", "разворачивается"},
    {"Waits, s", "Ждёт, с"},
    {"Its file in PATHS", "Файл в PATHS"},
    {"%zu more", "ещё %zu"},
    {"The project's own .pat files: %s", "Готовые .pat проекта: %s"},
    {"A file cannot have that name.", "Файл так назвать нельзя."},
    {"%s.pat is another path's.", "%s.pat уже занят другим путём."},
    {"Not a train path.", "Это не путь поезда."},
    {"The track is not built: %s", "Путь не собран: %s"},
    // A way's length and switches.
    {"%.2f km", "%.2f км"},
    {"switches: %zu, %zu of them diverging", "стрелок: %zu, на отклонение: %zu"},
    {"switches: %zu, all straight", "стрелок: %zu, все прямо"},
    {"turns back: %zu", "разворотов: %zu"},
    // By the cursor.
    {"Click: the path's start.", "Щелчок: начало пути."},
    {"Click: the end. Shift+click: a point on the way.", "Щелчок: конец. Shift+щелчок: точка по дороге."},
    {"A click further on ends the path.", "Щёлкните дальше по пути: там конец."},
    {"The path's start", "Начало пути"},
    {"The path's end", "Конец пути"},
    {"A point on the way", "Точка по дороге"},
    {"Drag it along the track.", "Тяните по рельсам."},
    {"Drag the path or its points onto another track; F turns it round", "Тяните путь или его точки на другие рельсы; F разворачивает"},
    {"Drag the path onto another track.", "Тяните путь на другие рельсы."},
    // Names made for it, the steps' names.
    {"Train path %zu", "Путь поезда %zu"},
    {"%s, back", "%s, обратно"},
    {"Draw a train path", "Путь поезда"},
    {"The way back", "Обратный путь поезда"},
    {"Turn a train path round", "Развернуть путь поезда"},
    {"Move a train path's point", "Передвинуть точку пути поезда"},
    {"A point put into a train path", "Точка в пути поезда"},
    {"Change a train path's point", "Изменить точку пути поезда"},
    {"Change a train path's names", "Переименовать путь поезда"},
    {"Change a train path's file", "Файл пути поезда"},
    // Why there is no way (project::TrainPathProblem).
    {"Train path \"%s\"", "Путь поезда «%s»"},
    {"it has no points", "в нём нет точек"},
    {"it has no end yet", "у него ещё нет конца"},
    {"it ends where it starts", "он кончается там же, где начинается"},
    {"no rails under its start any more", "под его началом больше нет рельсов"},
    {"no rails under its end any more", "под его концом больше нет рельсов"},
    {"no rails under its point %s any more", "под его точкой %s больше нет рельсов"},
    {"the track under its start is not built", "рельсы под его началом не собрались"},
    {"the track under its end is not built", "рельсы под его концом не собрались"},
    {"the track under its point %s is not built", "рельсы под его точкой %s не собрались"},
    {"the rails on its way lie end to end but are not joined", "рельсы по дороге лежат встык, но не соединены"},
    {"the rails do not join on its way: a gap of %s m", "рельсы по дороге не сходятся: разрыв %s м"},
    {"no way in one run: the train has to pass a switch and come back", "в один ход не проехать: поезд должен зайти за стрелку и вернуться"},
    {"the way on from its point %s goes back: the train must turn there", "от точки %s дорога идёт назад: поезд должен там развернуться"},
    {"no way back from its point %s: the way on goes ahead", "назад от точки %s дороги нет: она идёт вперёд"},
    {"no way: the train has to turn back more than once", "дороги нет: поезду пришлось бы разворачиваться не один раз"},
    {"the track is not built: %s", "путь не собран: %s"},
    // Play (play_start.cpp, the viewer's side).
    {"Play from here", "Играть отсюда"},
    {"No track within %.0f m of the view.", "Ближе %.0f м от вида рельсов нет."},
    {"the track is not built", "путь не собран"},
    {"The new track: built now, then the route opens again and plays", "Новый путь: сейчас соберётся, маршрут откроется заново и начнётся игра"},
    {"The route did not build: no Play (the Log says why)", "Маршрут не собрался, игра не начата: почему — в «Журнале»"},
    {"Playing with no train: %s", "Игра без поезда: %s"},
    {"this scene has no track", "здесь нет рельсов"},
    {"the route has no track: lay it (Track, Y) and build the route", "у маршрута нет рельсов: уложите путь (Y) и соберите маршрут"},
    {"no consist chosen yet: Shift+Esc, Train, Consist", "состав ещё не выбран: Shift+Esc, «Поезд», «Состав»"},
    {"the route has no track", "у маршрута нет рельсов"},
    {"no room for the train on the track there", "поезд на рельсы там не поместился"},
    // The ground to the track (track_ground_tools.cpp), a drawn track's profile.
    {"The ground to the track", "Земля к пути"},
    {"Bed's width, m", "Ширина полотна, м"},
    {"Slopes, 1 to", "Откос, 1 к"},
    {"Bed under the track, m", "Полотно ниже подошвы пути, м"},
    {"Along it from, m", "Участок от, м"},
    {"to, m (0: its end)", "до, м (0 — до конца)"},
    {"Choose track in the picture (Q) or a train path.", "Выберите рельсы в картинке (Q) или путь поезда."},
    {"Chosen: %zu, %.0f m of track.", "Выбрано: %zu, пути %.0f м."},
    {"The ground is at the track already.", "Земля уже у пути."},
    {"Embankment: %.0f m³, up to %.1f m high.", "Насыпь: %.0f м³, высота до %.1f м."},
    {"Cutting: %.0f m³, up to %.1f m deep.", "Выемка: %.0f м³, глубина до %.1f м."},
    {"Left for a bridge or a tunnel: %.0f m.", "Оставлено под мост или тоннель: %.0f м."},
    {"No ground there: %.0f m.", "Без земли: %.0f м."},
    {"Bring the ground to the track", "Подвести землю к пути"},
    {"Done. Objects moved with the ground: %zu.", "Готово. Вместе с землёй сдвинуто предметов: %zu."},
    {"Done.", "Готово."},
    {"the stretch ends before it starts", "участок кончается раньше, чем начинается"},
    {"%s has no way on the track", "%s: дороги по рельсам нет"},
    {"no track chosen", "рельсы не выбраны"},
    {"the track is too far from the ground everywhere: a bridge's or a tunnel's", "путь везде далеко от земли: здесь мост или тоннель"},
    {"no ground under the track", "под путём нет земли"},
    {"Profile along the ground", "Профиль по земле"},
    {"Grades no steeper than, ‰", "Уклон не круче, ‰"},
    {"grade to %.1f‰; cutting to %.1f m, embankment to %.1f m", "уклон до %.1f‰; выемка до %.1f м, насыпь до %.1f м"},
    {"the ends are too far apart in height for a gentler grade", "концы слишком разные по высоте: положе не выйдет"},
    // The components' fields.
    {"Where it was last (the route's metres)", "Где была в последний раз (метры маршрута)"},
    {"What the train does there", "Что там делает поезд"},
    {"Waits", "Ждёт"},
    {"File in PATHS, without .pat", "Файл в PATHS, без .pat"},
    {"The start in words", "Начало словами"},
    {"The end in words", "Конец словами"},
    {"Points: the start, those between, the end", "Точки: начало, промежуточные, конец"},
};

} // namespace

std::span<const TextPair> train_path_texts() {
    return texts;
}

} // namespace openrts::ui
