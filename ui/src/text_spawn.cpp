// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The points where freight trains appear (docs/server.md, "Points where
// trains appear"): the server's window, its console and journal.

#include "text_tables.hpp"

#include <iterator>

namespace openrts::ui {
namespace {

constexpr TextPair texts[] = {
    // The window.
    {"Train points", "Появление поездов"},
    {"Point where trains appear", "Точка появления поездов"},
    {"Move \"%s\" here", "Перенести сюда «%s»"},
    {"Put a train now", "Поставить поезд сейчас"},
    {"Trains come by themselves", "Поезда появляются сами"},
    {"Remove the point", "Убрать точку"},
    {"No points. Right-click a track on the map: \"Point where trains appear\".",
     "Точек нет. Правый щелчок по пути на карте: «Точка появления поездов»."},
    {"Trains from the points: %u", "Поездов от точек: %u"},
    {"at most, all the points together", "не больше, все точки вместе"},
    {"trains kept on the track", "держать поездов"},
    {"looks every, s", "проверять раз в, с"},
    {"word of the consist's name", "слово из имени состава"},
    {"cars for the place", "вагоны для места"},
    {"any place", "любое"},
    {"Show on the map", "Показать на карте"},
    {"point %u is put", "точка %u поставлена"},
    // A point and what holds it.
    {"Point %u", "Точка %u"},
    {"has %u of %u", "держит %u из %u"},
    {"switched off, its trains: %u", "отключена, её поездов: %u"},
    {"; looks in %.0f s", "; проверка через %.0f с"},
    {"the consists are still being read", "составы ещё читаются"},
    {"a train is being made up", "подбирается состав"},
    {"the route has no industries for cars", "на маршруте нет предприятий для вагонов"},
    {"no freight consists are installed", "грузовых составов не установлено"},
    {"no freight consist has \"%s\" in its name or folder", "нет грузового состава с «%s» в имени или папке"},
    {"no installed cars suit the industries the track leads to", "ни один установленный вагон не подходит предприятиям, куда ведёт путь"},
    {"no installed cars suit its industry, or no track leads there", "ни один установленный вагон не подходит этому предприятию, или пути туда нет"},
    {"no installed engine suits: by the line's current, by its power", "нет подходящего локомотива: по роду тока, по мощности"},
    {"the track is too short for a train", "путь короток для поезда"},
    {"the train could not be made: %s", "состав не собрался: %s"},
    {"the game is paused", "игра на паузе"},
    {"the server does not keep up, no trains are put", "сервер не успевает, поездов не ставит"},
    {"the limit of all the points: %u", "предел всех точек: %u"},
    {"the track is shorter than the train", "путь короче поезда"},
    {"junction %u by the train is in use or lies the other way", "стрелка %u у поезда занята или лежит в другую сторону"},
    {"the track is taken: train No. %u", "путь занят: поезд № %u"},
    {"the track is on the route of train No. %u", "путь в маршруте поезда № %u"},
    {"the track is on a route", "путь в маршруте"},
    // The journal.
    {"points where trains appear: %zu", "точек появления поездов: %zu"},
    {"left out, not on this route's track: %zu", "пропущено, не на путях этого маршрута: %zu"},
    {"not a list of points", "это не список точек"},
    {"made by a newer openRTS", "записан более новой openRTS"},
    {"the points where trains appear were not read (%s): %s", "точки появления поездов не прочитаны (%s): %s"},
    {"the points where trains appear were not read (%s), the file is kept as %s", "точки появления поездов не прочитаны (%s), файл сохранён как %s"},
    {"the train is not put: %s", "поезд не поставлен: %s"},
    {"train No. %u stands, waiting for a driver: %s and %s, cars: %zu, %.0f t, %.0f m",
     "поезд № %u стоит и ждёт машиниста: %s и %s, вагонов: %zu, %.0f т, %.0f м"},
    // The console.
    {"no point %u", "нет точки %u"},
    {"a train is being made up, what comes of it is in the journal", "подбирается состав, итог будет в журнале"},
    {"node %u at %.0f m, %s; %s; every %.0f s", "узел %u, %.0f м, %s; %s; раз в %.0f с"},
    {"; consists: %s", "; составы: %s"},
    {"; place: %s", "; место: %s"},
    {"trains of the points: %u, at most %u", "поездов от точек: %u, не больше %u"},
    {"no points where trains appear: spawn add <node> <offset> <forward|back>, or on the window's map",
     "точек появления поездов нет: spawn add <узел> <смещение> <forward|back> или на карте в окне сервера"},
    {"point %u is put: its first train in %.0f s", "точка %u поставлена: первый поезд через %.0f с"},
    {"point %u is removed, its trains stay", "точка %u убрана, её поезда остались"},
    {"no such place (see: destination)", "нет такого места (список: destination)"},
    {"the points where trains appear are the server's host's: not from a dispatcher's console",
     "точками появления поездов распоряжается держатель сервера, с пульта диспетчера их не изменить"},
    {"  spawn                          the points where freight trains appear: how many of each's trains are there, what holds it\n"
     "  spawn add <node> <offset> <forward|back> [name]  a point put: the trains' front there; the cars suit the route's industries,\n"
     "                                 the engine the line; each comes on a free track, stands and waits for a driver\n"
     "  spawn <point> now              one train more, by the host's word\n"
     "  spawn <point> on|off|remove    trains by themselves or not; the point removed (its trains stay)\n"
     "  spawn <point> keep <trains>    so many of its trains on the track; every <s>: how often it looks\n"
     "  spawn <point> consists <text>|any  cars only of the consists with the text in their name or folder\n"
     "  spawn <point> place <industry>|any  cars only for one place (its number: destination)\n"
     "  spawn <point> name <text> | move <node> <offset> <forward|back>\n"
     "  spawn limit <trains>           the most trains of all the points together",
     "  spawn                          точки появления грузовых поездов: сколько поездов у каждой, что ей мешает\n"
     "  spawn add <узел> <смещение> <forward|back> [название]  поставить точку: там встанет голова поезда; вагоны подходят\n"
     "                                 предприятиям маршрута, локомотив линии; поезд ставится на свободный путь и ждёт машиниста\n"
     "  spawn <точка> now              ещё один поезд сейчас\n"
     "  spawn <точка> on|off|remove    появляются ли поезда сами; убрать точку (её поезда останутся)\n"
     "  spawn <точка> keep <поездов>   сколько её поездов держать; every <с>: как часто проверять\n"
     "  spawn <точка> consists <слово>|any  вагоны только из составов с этим словом в имени или папке\n"
     "  spawn <точка> place <предприятие>|any  вагоны только для одного места (номер: destination)\n"
     "  spawn <точка> name <название> | move <узел> <смещение> <forward|back>\n"
     "  spawn limit <поездов>          предел поездов всех точек вместе"},
    // The points where they leave the map (docs/server.md, "Points where
    // trains leave").
    {"Where trains leave the map", "Выход поездов с карты"},
    {"Point where trains leave", "Точка выхода поездов"},
    {"Trains leave here", "Поезда здесь уходят с карты"},
    {"Cars' destinations at random", "Случайные назначения вагонов"},
    {"No points. Right-click a track on the map: \"Point where trains leave\".",
     "Точек нет. Правый щелчок по пути на карте: «Точка выхода поездов»."},
    {"Exit %u", "Выход %u"},
    {"exit %u is put", "выход %u поставлен"},
    {"exit %u is removed", "выход %u убран"},
    {"no exit %u", "нет выхода %u"},
    {"off (an exit)", "отключён"},
    {"gone: trains %u, cars %u; cars going: %u", "ушло поездов: %u, вагонов: %u; вагонов едет сюда: %u"},
    {"the route's own: %s", "из карты: %s"},
    {"the route's own exit: its name and place are its label's", "этот выход из самой карты: название и место задаёт её метка"},
    {"the route's own exit: it can be switched off, not removed", "этот выход из самой карты: его можно отключить, но не убрать"},
    {"not a list of exits", "это не список выходов"},
    {"points where trains leave: %zu", "точек выхода поездов: %zu"},
    {"the points where trains leave were not read (%s): %s", "точки выхода поездов не прочитаны (%s): %s"},
    {"the points where trains leave were not read (%s), the file is kept as %s", "точки выхода поездов не прочитаны (%s), файл сохранён как %s"},
    {"train %u (No. %u) has left the map: %s, cars: %zu", "поезд %u (№ %u) ушёл с карты: %s, вагонов: %zu"},
    {"node %u at %.0f m, the way out %s", "узел %u, %.0f м, выход %s"},
    {"no points where trains leave: despawn add <node> <offset> [forward|back] [name], or on the window's map",
     "точек выхода поездов нет: despawn add <узел> <смещение> [forward|back] [название] или на карте в окне сервера"},
    {"the points where trains leave are the server's host's: not from a dispatcher's console",
     "точками выхода поездов распоряжается держатель сервера, с пульта диспетчера их не изменить"},
    {"whether destinations are chosen at random is the server's host's: not from a dispatcher's console",
     "случайные назначения включает держатель сервера, с пульта диспетчера их не изменить"},
    {"the cars' destinations are chosen at random", "назначения вагонов случайные"},
    {"the cars' destinations: the nearest place that suits", "назначения вагонов: ближайшее подходящее место"},
    {"Off the map: %s", "Выход с карты: %s"},
    {"a way off the map", "выход с карты"},
    {"  despawn                        the points where TRAFFIC trains leave the map: which trains have gone, how many cars are sent there\n"
     "  despawn add <node> <offset> [forward|back] [name]  a point put; no way given: to the nearer end of the track\n"
     "  despawn <exit> on|off|turn|remove  trains leave there or not; its way out turned; the point removed\n"
     "  despawn <exit> name <text> | move <node> <offset> [forward|back]\n"
     "  destination random [on|off]    a car just loaded or unloaded goes to any place that suits it or off the map, or to the nearest",
     "  despawn                        точки, где поезда TRAFFIC уходят с карты: сколько поездов ушло, сколько вагонов туда едет\n"
     "  despawn add <узел> <смещение> [forward|back] [название]  поставить точку; без направления: к ближнему концу пути\n"
     "  despawn <выход> on|off|turn|remove  уходят ли там поезда; развернуть выход; убрать точку\n"
     "  despawn <выход> name <название> | move <узел> <смещение> [forward|back]\n"
     "  destination random [on|off]    вагон после погрузки или выгрузки едет в любое подходящее место или с карты, либо в ближайшее"},
};

} // namespace

std::span<const TextPair> spawn_texts() {
    return {texts, std::size(texts)};
}

} // namespace openrts::ui
