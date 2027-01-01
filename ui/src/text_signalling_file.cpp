// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The Russian of a map's signalling file and of the zones whose signals openRTS lights
// (signalling/src/signalling_file.cpp, server/src/signalling_lights.cpp, docs/ru/signalling-file.md).

#include "text_tables.hpp"

#include <iterator>

namespace openrts::ui {
namespace {

constexpr TextPair texts[] = {
    // The file read.
    {"line %d: %s", "строка %d: %s"},
    {"the file", "файл"},
    {"the file is not an object { … }", "файл — не объект { … }"},
    {"format: «%s» is expected", "format: ожидается «%s»"},
    {"version: this openRTS reads version %d", "version: этот openRTS читает версию %d"},
    {"«%s» is missing", "нет «%s»"},
    {"%s: «%s» is missing", "%s: нет «%s»"},
    {"%s: «%s» is written twice", "%s: «%s» записано дважды"},
    {"%s: «%s» is not known and is passed over; there are: %s", "%s: «%s» не известно и пропущено; бывает: %s"},
    {"%s: an object { … } is expected", "%s: ожидается объект { … }"},
    {"%s: true, false or a list of tracks' numbers is expected", "%s: ожидается true, false или список номеров путей"},
    {"%s: a list [ … ] is expected", "%s: ожидается список [ … ]"},
    {"%s: a text in quotes is expected", "%s: ожидается текст в кавычках"},
    {"%s: true or false is expected", "%s: ожидается true или false"},
    {"%s: a whole number from %d to %d is expected", "%s: ожидается целое число от %d до %d"},
    {"%s: one of these is expected: %s", "%s: ожидается одно из: %s"},
    {"%s: «sha1:» and 40 digits 0-9, a-f are expected (the server's console gives them: signalling base)",
     "%s: ожидается «sha1:» и 40 цифр 0-9, a-f (их даёт консоль сервера: signalling base)"},
    {"%s: a value is expected", "%s: ожидается значение"},
    {"bans, %d", "bans, %d"},
    {"%s: either «signal» or «route» is expected", "%s: ожидается «signal» или «route», одно из двух"},
    {"%s: from 1 to %d conditions are expected", "%s: ожидается от 1 до %d условий"},
    {"%s: one line of %d letters at most is expected", "%s: ожидается одна строка, не длиннее %d букв"},
    {"aspects: there is no file %s", "aspects: нет файла %s"},
    {"aspects, %s: %s", "aspects, %s: %s"},
    {"the table is right; other lights than openRTS's in %d situations of %d. It is not used: every program of a network game has to have the same one",
     "таблица верна; другие огни, чем у openRTS, в %d положениях из %d. Она не используется: в сетевой игре таблица должна быть у всех одна"},
    // The author's routes, tracks and bans found on the map (signalling/src/author_rules.cpp).
    {"there is no such route any more", "такого маршрута больше нет"},
    {"it goes another way now: %s", "он идёт теперь иначе: %s"},
    {"%d km/h over %d, and now it is %d", "%d км/ч вместо %d, а теперь там %d"},
    {"%d km/h over %d, and now there is no limit", "%d км/ч вместо %d, а теперь ограничения нет"},
    {"there is no switch %s", "нет стрелки %s"},
    {"switch %s is thrown with the route's own one", "стрелка %s переводится вместе со стрелкой маршрута"},
    {"switch %s is on the route itself", "стрелка %s лежит в самом маршруте"},
    {"flank switch %s is found the other way", "охранная стрелка %s найдена в другом положении"},
    {"switch %s is no flank one of it any more", "стрелка %s для него больше не охранная"},
    {"you set it coded, and what openRTS finds has changed", "вы включили коды, а найденное с тех пор изменилось"},
    {"you set it not coded, and what openRTS finds has changed", "вы выключили коды, а найденное с тех пор изменилось"},
    {"station «%s» has no track «%s»", "на станции «%s» нет пути «%s»"},
    {"there is no section «%s»", "нет секции «%s»"},
    {"there is no switch «%s»", "нет стрелки «%s»"},
    {"there is no route «%s»", "нет маршрута «%s»"},
    {"there is no signal «%s»", "нет светофора «%s»"},
    {"route «%s» is from the same signal", "маршрут «%s» — от этого же светофора"},
    {"the stretch «%s» has no track «%s»", "у перегона «%s» нет пути «%s»"},
    {"the stretch «%s» does not lead to «%s»", "перегон «%s» не ведёт на «%s»"},
    {"signal «%s» is a block one: a train opens and closes it, not a route", "светофор «%s» проходной: его открывает и закрывает поезд, а не маршрут"},
    {"%s «%s»: %s; this edit is not taken", "%s «%s»: %s; правка не взята"},
    {"zone «%s»", "зона «%s»"},
    {"%s: another zone has this name", "%s: так уже названа другая зона"},
    {"%s: there is neither a station nor a stretch's track", "%s: нет ни станции, ни пути перегона"},
    {"%s: «%s» is in zone «%s» already", "%s: «%s» уже в зоне «%s»"},
    {"%s: a stretch's track is written «<station> — <station>:<track>», and here is «%s»", "%s: путь перегона пишется «<станция> — <станция>:<путь>», а здесь «%s»"},
    {"stations «%s»", "stations «%s»"},
    {"signals «%s»", "signals «%s»"},
    {"routes «%s»", "routes «%s»"},
    {"stretches «%s»", "stretches «%s»"},
    {"%s: a signal is named by its object in the world: «<tile x>,<tile z>#<number>»", "%s: светофор называется своим объектом на карте: «<плитка x>,<плитка z>#<номер>»"},
    {"%s: a route is written «<station>:<route>»", "%s: маршрут пишется «<станция>:<маршрут>»"},
    {"%s: a stretch is written «<station> — <station>»", "%s: перегон пишется «<станция> — <станция>»"},
    // On the map.
    {"the map's track database is not the one the file was made for", "база путей карты (.tdb) не та, для которой сделан файл"},
    {"the map's WORLD folder is not the one the file was made for", "папка WORLD карты не та, для которой сделан файл"},
    {"the map's sigcfg.dat is not the one the file was made for", "sigcfg.dat карты не тот, для которого сделан файл"},
    {"there is no station «%s» on this map", "на карте нет станции «%s»"},
    {"there is no stretch «%s» on this map", "на карте нет перегона «%s»"},
    {"the stretch «%s» has no track «%s»; there are: %s", "у перегона «%s» нет пути «%s»; есть: %s"},
    {"zone «%s»: %s; the signals of this zone stay the map's", "зона «%s»: %s; светофоры этой зоны остаются за картой"},
    // The server.
    {"signalling.json5: %s", "signalling.json5: %s"},
    {"signalling.json5 is not taken, the map's signalling lights every signal:", "signalling.json5 не принят, все светофоры зажигает сигнализация карты:"},
    {"signalling.json5: the route's signals are not the server's to run, the zones are left to the map", "signalling.json5: светофорами маршрута управляет не сервер, зоны остаются за картой"},
    {"for the map's signalling.json5: base: { tdb: \"%s\", world: \"%s\", sigcfg: \"%s\" },", "для signalling.json5 карты: base: { tdb: \"%s\", world: \"%s\", sigcfg: \"%s\" },"},
    {"the map's signalling", "сигнализация карты"},
    {"The lights in the map's zones", "Огни в зонах карты"},
    {"The zones are in the map's signalling.json5; without it the map lights every signal.", "Зоны — в файле карты signalling.json5; без него все огни зажигает карта."},
    {"zone «%s»: its lights are lit by: %s", "зона «%s»: огни — %s"},
    {"zone «%s»: its lights are lit by: %s, as before", "зона «%s»: огни — %s, как и было"},
    {"zone «%s»: the lights do not go over now: %s", "зона «%s»: огни сейчас не переключить: %s"},
    {"there is no zone %zu; there are %zu", "зоны %zu нет; всего зон: %zu"},
    {"the map has no zones of openRTS's signals (ROUTES/<route>/signalling.json5): its own signalling lights all of them",
     "у карты нет зон с огнями openRTS (ROUTES/<маршрут>/signalling.json5): все огни зажигает сигнализация карты"},
    {"the signals' lights: the map's signalling everywhere (the map has no file of zones, signalling.json5)",
     "огни светофоров: везде сигнализация карты (у карты нет файла зон signalling.json5)"},
    {"the signals' lights: zones %zu, lit by openRTS %zu; signals %zu, heads %zu; past the borders the map's signals looked at %zu, of them "
     "saying another thing than the interlocking now %zu, in all %zu times",
     "огни светофоров: зон %zu, зажигает openRTS %zu; светофоров %zu, головок %zu; за границами светофоров карты, на которые смотрят наши, %zu, из них "
     "сейчас расходятся с централизацией %zu, всего раз %zu"},
    {"lighting them takes %.3f ms a step (the longest %.2f ms, the first %.1f ms); memory about %.0f kB",
     "зажигание занимает %.3f мс за шаг (самое долгое %.2f мс, первое %.1f мс); память около %.0f КБ"},
    {"%zu. %s: %s (%s; %zu signals)", "%zu. %s: %s (%s; светофоров %zu)"},
    {"lights the zones' masts cannot show: %zu", "огни, которых нет на мачтах зон: %zu"},
    {"%s (%s): no %s, instead %s", "%s (%s): нет «%s», вместо них «%s»"},
    {"signal %s: its mast cannot show %s, it shows %s", "светофор %s: на мачте нет огней «%s», горит «%s»"},
    {"past the border of a zone, signal %s: the map shows %s, the interlocking has %s; the signals before it go by the stricter",
     "за границей зоны, светофор %s: на карте %s, у централизации %s; светофоры перед ним смотрят на более строгое"},
    {"%s is occupied", "%s занята"},
    {"%s is locked in a route", "%s замкнута в маршруте"},
    {"route %s of station %s is set", "задан маршрут %s станции %s"},
    {"%s, track %s: %s", "%s, путь %s: %s"},
    {"%s, track %s: its direction is being changed", "%s, путь %s: идёт смена направления"},
    {"this signal is lit by openRTS's signalling (a zone of the map): it opens with its route", "этот светофор зажигает сигнализация openRTS (зона карты): он откроется маршрутом"},
    // Read past a border (the history of the line).
    {" · by the lamps the map lights: %s", " · по лампам карты: %s"},
    {"The route's script does not run: openRTS lights this signal (a zone of the map)",
     "Скрипт карты не выполняется: огни зажигает openRTS (зона карты)"},
    {"closed (a signal seen)", "закрыт"},
    {"open, a reduced speed past it (a signal seen)", "открыт со снижением скорости"},
    {"open (a signal seen)", "открыт"},
    {"%s, a signal the map lights, is seen: %s", "%s, светофор карты за границей зоны: %s"},
    // What is coded in the rails (`coding`, `stations`).
    {"stations: there is no station «%s» on this map", "stations: на этой карте нет станции «%s»"},
    {"stations: station «%s» has no track «%s»", "stations: на станции «%s» нет пути «%s»"},
};

} // namespace

std::span<const TextPair> signalling_file_texts() {
    return {texts, std::size(texts)};
}

} // namespace openrts::ui
