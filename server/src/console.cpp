// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/server/console.hpp>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <random>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include <openrts/core/core.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/ui/cargo_text.hpp>
#include <openrts/ui/station_route_text.hpp>
#include <openrts/ui/text.hpp>
#include <openrts/formats/signal_config.hpp>
#include <openrts/net/placement.hpp>
#include <openrts/net/wire.hpp>
#include <openrts/server/packet_dump.hpp>
#ifdef OPENRTS_SERVER_SIGNALLING
#include <openrts/server/signalling_route_host.hpp>
#include <openrts/signalling/explain.hpp>
#endif
#include <openrts/simulation/electrification.hpp>
#include <openrts/simulation/electronic_map.hpp>
#include <openrts/simulation/signal_reading.hpp>

namespace openrts::server {

// The answers in the interface language (ui/src/text_console.cpp has their
// Russian; the commands and their words stay as they are typed).
using ui::tr;
using ui::trf;

namespace {

[[nodiscard]] std::optional<std::uint32_t> number_of(const std::string_view text) {
    std::uint32_t value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size()) return std::nullopt;
    return value;
}

[[nodiscard]] std::string lower(const std::string_view text) { return core::fold_case(text); }

const char* kind_name(const std::uint16_t kind) {
    switch (kind) {
    case 0: return "STATIC";
    case 1: return "PLAYER";
    case 2: return "TRAFFIC";
    case 3: return "LOOSE";
    default: return "?";
    }
}

constexpr const char* help_text =
    "commands:\n"
    "  status                         the game: route, time, players, trains\n"
    "  users                          the players\n"
    "  trains                         the trains\n"
    "  paths [text]                   the route's paths (.pat)\n"
    "  consists [text]                the consists\n"
    "  add \"<consist>\" <path> [number] a train standing at the path's start (STATIC)\n"
    "  place \"<consist>\" <node> <offset> <forward|back> [number]  a train (STATIC) with its front at a place of the track\n"
    "  assign <train> <nick>          give a player a train (they drive it)\n"
    "  unassign <train>               take it back (it stands, STATIC)\n"
    "  kind <train> static|player|traffic|loose  its kind changed where it stands (TRAFFIC: the server drives it)\n"
    "  traffic <train> go|stop|turn  a TRAFFIC train goes or stops (the way the junctions lie, by the signals), or goes the other way next\n"
    "  traffic <train> speed <km/h> [<up m/s2> [<down m/s2>]]  its top speed and rates (0: its own)\n"
    "  traffic <train> couple on|off  it couples to cars standing on its way, or stops short of them\n"
    "  head <train> first|last|cab   its head at its first or last car's end, or as its driver's cab says\n"
    "  way <train> ahead|back|auto   standing: it goes head first or backs away from its head, or head first\n"
    "  remove <train>                 delete a train\n"
    "  weather [clear|snow|rain|storm|dynamic [seed]]  the weather while the game runs (openRTS players)\n"
    "  precipitation [weather|drizzle|rain|downpour|blizzard|<0.1..3>]  how hard the rain and snow fall (openRTS players)\n"
    "  wind [env | <m/s> [<from: degrees or n ne e se s sw w nw>]]  the wind near the ground: the route's or set (openRTS players)\n"
    "  placement save <name>          every train on the track saved (its cars, place, number, name, kind, state, chocks)\n"
    "  placement load <name> [add]    the saved trains put back, with those of the placements it includes (the ones on the track removed first, unless add)\n"
    "  placement list | delete <name> the placements saved; get [name] one's file (none: the trains now); clear: every train removed\n"
    "  placement include|exclude <name> <other>  another placement put with it, or no more\n"
    "  move <train> <node> <offset> <0|1>  a standing train put again there (its front, facing along the node with 1)\n"
    "  chocks <train> none|head|tail|both  chocks under a standing train's ends (it is put again)\n"
    "  resetstate <train> cold|on|running  its kept state dropped (air, devices, DLLs' memory): its next driver gets it\n"
    "                                 cold, switched on or running; number and place kept; not a player's (take it back first)\n"
    "  category <train> passenger|freight|other|auto  the speed limits it obeys, set by hand; auto: by its number\n"
    "                                 (2001-2998 freight, 301-698 and 6001-6998 passenger), else by its cars\n"
    "  lift <train>                   take a train off the track, kept with its state (its player's, its cargo) to be put again\n"
    "  lifted                         the trains lifted off the track: key, number, name, cars, whose, when and by whom\n"
    "  lifted put <key> [<node> <offset> <0|1>]  a lifted train put again: where it stood, or there; its player gets it back\n"
    "  lifted forget <key>            a lifted train deleted for good\n"
    "  packets [on [<name>] | off]    the packet dump: every package in and out, for taking a game apart (<data>/packet_dumps)\n"
    "  number <train> <number>        its train number (RTS numbers its cars by it; not another train's)\n"
    "  name <train> [text]            its name (the map shows it); notes <train> [text] its notes; none clears\n"
    "  couple <train> <train>         the second joins the first where they stand end to end\n"
    "  cut <train> <car>              cut before car <car> (from 0): its own train, the same owner\n"
    "  runby <train> server|client    who runs it: the server (its physics and DLLs here) or its player's client\n"
    "  hand <train> <switch> <state>  a switch of the cab of a train the server runs\n"
    "  say <nick|*> <text>            a message to a player or everyone\n"
    "  generate [n] [any|passenger|freight|engines] [mass A-B] [length A-B] [at <station>] [nodepots] [anyline] [noengine] [seed N]\n"
    "                                 put n trains made from the consists by the rules on the station tracks and named\n"
    "                                 sidings, one a track, at random; on depot tracks (\"депо\", \"ТЧ\", \"ПТОЛ\") the engines\n"
    "                                 alone, on stabling ones (\"отстой\") engines or multiple units (nodepots: as any); an electric\n"
    "                                 engine only under its line (anyline: anywhere); a rake of cars on a station track an\n"
    "                                 engine at its head (noengine: left alone); then placement save <name>\n"
    "  power [text]                   the line: substations (on or off, voltage, what the trains draw: MW and A by phase),\n"
    "                                 electrosections (each one's source and supply type; text: those whose name has it)\n"
    "  substation <id> on|off|voltage <V|file>  switch a substation, or set its voltage\n"
    "  section <id> source <n|own|off>  feed an electrosection from its source n (power lists them), as the route has it, or none:\n"
    "                                 at a station of two kinds of current the section's kind\n"
    "  industry [reset]               what each player loaded and unloaded at the pickups, the loaded cars his trains moved,\n"
    "                                 their tonne-km, by cargo; reset: count anew (the old ones kept in a file)\n"
    "  stores [<n> <percent>]         the open stores and how full they are; with a number: store n filled so far\n"
    "  works [<n> <cargo> <t>]        the works, what they make and have in stock; with numbers: so many tonnes of its cargo\n"
    "  works places                   the route's places by the names a works' file calls them\n"
    "  destination [<train>]          where the cars go to be loaded and unloaded: the route's places by number, or a train's\n"
    "                                 cars and the places that suit them\n"
    "  destination <train> [car <n>] <place>|none|auto  send the train's cars (or one, from 1) to a place by its number,\n"
    "                                 nowhere, or where the server chooses\n"
    "  retarders [text]               the hump's track retarders: each one's points, setting (%) and force (kN); text: those\n"
    "                                 whose name has it\n"
    "  retarder <id> <point|all> <percent>  set a track retarder's point (or all its points): 0 % its least force,\n"
    "                                 100 % its greatest (the dispatchers' consoles see it)\n"
    "  pause | resume                 stop or start the game\n"
    "  time [HH:MM[:SS]]              show or set the time of day\n"
    "  speed [1|60|600|3600]          show or set how fast the clock runs (openRTS players follow)\n"
    "  season [spring|summer|autumn|winter]  show or set the season (openRTS players at once)\n"
    "  route <train> <signal> [signal...]  set and hold the junctions from the train to a signal\n"
    "                                 (its name, \"литера\", from the route database), through the others in turn;\n"
    "                                 the track it ends on free of other trains\n"
    "  route <train> shunt <signal> [signal...]   a shunting order: onto cars there, 5 m short of them\n"
    "  route <train> invite <signal> [signal...]  a reception by the invitation signal onto an occupied track\n"
    "                                 (refused past a train signal that has no white lamp for it)\n"
    "  route <train> cancel           free the route's junctions\n"
    "  route from [shunt|invite] <start> <signal> [signal...]  a route without a train from a signal: the first\n"
    "                                 train onto it takes it\n"
    "  route free [<n> cancel]        the routes without a train; cancel one\n"
    "  signals [text]                 the signals' names and how many of each\n"
    "  stations [text]                the stations of the route database's station routes, with how many\n"
    "  routes <station> [text]        a station's routes: ID, name, from, to, flags, whether its way is laid\n"
    "  heads                          every signal head as the players get it: item, aspect, draw state, mode\n"
    "  next <train> [back]            the station routes the train can take next (\"Собрать маршрут\"): from its last\n"
    "                                 segment's end, else its head (back: the other way); then segment <train> <ID> ...\n"
    "  segment <train> <route ID> [back] [hold] [rear] [priority N]  a segment of the train's route: the\n"
    "                                 station route (back: from its end; hold: the train's next segment waits;\n"
    "                                 rear: the train runs it rear first), set when its turn comes\n"
    "  segment cancel <id>            a segment cancelled (the train's route back to its previous one's end)\n"
    "  segments                       the queue: id, train, station route, state, junctions set\n"
    "  junction <node> [branch] [lock|unlock]  throw or lock a junction (TDB node)\n"
    "  signal <item|name> [what]      a signal (TDB item, or its name if only one has it): its mode and aspect,\n"
    "                                 or: <aspect> hold it there (manual, a route leaves it so), open (until a\n"
    "                                 train passes it), auto (automatic block), close (manual), default,\n"
    "                                 why: what is known of what its script goes by\n"
    "                                 aspects: stop, stop_and_proceed, restricting, approach_1..3, clear_1, clear_2\n"
    "  signal type <type> <manual|open|auto>  every signal with a head of that sigcfg type\n"
    "  signal type <type> normal on|off  the type shown as normal (its heads count for their signal's aspect)\n"
    "  signal defaults                every signal back to its defaults from the route database\n"
    "  signal set-defaults            every signal's defaults become its mode and aspect now\n"
    "  signal save                    the defaults and the types shown as normal into the server's copy of\n"
    "                                 the route database (its data folder; the installation is not touched)\n"
    "  helper <nick> <train|off>      make a player the helper (помощник машиниста) on a train's cab, or not\n"
    "  owner <train> <nick> [off]     make a player one more owner of a train (at its controls with its engineer), or not\n"
    "  assistant <nick> [on|off]      make a player an assistant host (the host's dispatcher powers), or not\n"
    "  kick <nick>                    drop a player\n"
    "  admit on|off                   take new players or not\n"
    "  oldversions on|off             let in openRTS and the АРМ older than this server or not (those who log in from now on)\n"
    "  fastpos on|off                 openRTS players send their trains' motion 10 times a second, or as RTS every 1.5 s\n"
    "  lean on|off                    the server's sending without what repeats unchanged (on from the start); off: as before 2026-12-25\n"
    "  serverruns on|off              the server runs the trains it gives openRTS players (experimental), or their clients\n"
    "  physair on|off                 the trains the server runs: the pneumatics of parts (not ready, for checks), or the realistic air\n"
    "  derail on|off                  cars of the trains the server runs come off the rails (on by default), or never\n"
    "  threads [<n>|auto]             how many threads step the trains the server runs (1 by default; auto: the cores less one)\n"
    "  ticks [reset]                  how long the steps of the trains the server runs take\n"
    "  udppos on|off                  experimental: that motion by UDP where it gets through, else TCP\n"
    "  chat <text>                    a line in the openRTS players' and dispatchers' chat, from the server\n"
    "  voice on|off                   the voice between openRTS players and dispatchers (on by default)\n"
    "  quit                          stop the server\n";

// The help in Russian (the interface language's, 2026-12-03): the commands as
// they are typed, what they do in Russian.
constexpr const char* help_text_ru =
    "команды:\n"
    "  status                         игра: маршрут, время, игроки, поезда\n"
    "  users                          игроки\n"
    "  trains                         поезда\n"
    "  paths [text]                   маршруты поездов (.pat) на этом маршруте\n"
    "  consists [text]                составы\n"
    "  add \"<consist>\" <path> [number] поезд, стоящий в начале маршрута (STATIC)\n"
    "  place \"<consist>\" <node> <offset> <forward|back> [number]  поезд (STATIC) головой в указанном месте пути\n"
    "  assign <train> <nick>          выдать поезд игроку (поезд ведёт игрок)\n"
    "  unassign <train>               забрать поезд обратно (он стоит, STATIC)\n"
    "  kind <train> static|player|traffic|loose  сменить тип поезда там, где он стоит (TRAFFIC ведёт сервер)\n"
    "  traffic <train> go|stop|turn  поезд TRAFFIC едет или останавливается (по стрелкам, как они лежат, по сигналам) либо следующим едет в другую сторону\n"
    "  traffic <train> speed <км/ч> [<разгон м/с2> [<торможение м/с2>]]  его наибольшая скорость и ускорения (0: свои)\n"
    "  traffic <train> couple on|off  прицепляется к вагонам, стоящим на пути, или останавливается перед ними\n"
    "  head <train> first|last|cab   голова поезда: у его первого или последнего вагона или по кабине машиниста\n"
    "  way <train> ahead|back|auto   стоящий поезд едет головой вперёд или назад, от головы, или головой вперёд\n"
    "  remove <train>                 удалить поезд\n"
    "  weather [clear|snow|rain|storm|dynamic [seed]]  погода, пока идёт игра (у игроков openRTS)\n"
    "  precipitation [weather|drizzle|rain|downpour|blizzard|<0.1..3>]  сила дождя и снега (у игроков openRTS)\n"
    "  wind [env | <м/с> [<откуда: градусы или n ne e se s sw w nw>]]  ветер у земли: по маршруту или заданный\n"
    "                                 (у игроков openRTS)\n"
    "  placement save <name>          сохранить все поезда на путях (вагоны, место, номер, название, тип, состояние,\n"
    "                                 тормозные башмаки)\n"
    "  placement load <name> [add]    вернуть сохранённые поезда вместе с поездами включённых в неё расстановок\n"
    "                                 (поезда на путях сначала убираются, если не указано add)\n"
    "  placement list | delete <name> сохранённые расстановки; get [name] — файл расстановки (без имени: поезда сейчас);\n"
    "                                 clear — убрать все поезда\n"
    "  placement include|exclude <name> <other>  включить в расстановку другую или убрать её оттуда\n"
    "  move <train> <node> <offset> <0|1>  переставить стоящий поезд туда (его голову; с 1 — по направлению узла)\n"
    "  chocks <train> none|head|tail|both  тормозные башмаки под концами стоящего поезда (он ставится заново)\n"
    "  resetstate <train> cold|on|running  сбросить сохранённое состояние поезда (воздух, аппараты, память DLL):\n"
    "                                 следующий машинист получит его холодным, включённым или на ходу; номер и место\n"
    "                                 те же; не у игрока (сначала забрать)\n"
    "  category <train> passenger|freight|other|auto  категория поезда (какие ограничения скорости он соблюдает)\n"
    "                                 вручную; auto — по номеру (2001–2998 грузовой, 301–698 и 6001–6998\n"
    "                                 пассажирский), иначе по вагонам\n"
    "  lift <train>                   снять поезд с путей, сохранив состояние (игрока, груз), чтобы поставить снова\n"
    "  lifted                         снятые с путей поезда: ключ, номер, название, вагоны, чей, когда и кем снят\n"
    "  lifted put <key> [<node> <offset> <0|1>]  поставить снятый поезд: где стоял или туда; игрок получает его обратно\n"
    "  lifted forget <key>            удалить снятый поезд навсегда\n"
    "  packets [on [<name>] | off]    дамп пакетов: все пакеты туда и обратно, для разбора игры (<data>/packet_dumps)\n"
    "  number <train> <number>        номер поезда (RTS нумерует по нему вагоны; не номер другого поезда)\n"
    "  name <train> [text]            название поезда (видно на карте); notes <train> [text] — заметки; без текста очищает\n"
    "  couple <train> <train>         второй поезд сцепляется с первым, если они стоят торец к торцу\n"
    "  cut <train> <car>              расцепить перед вагоном <car> (считая с 0): отдельный поезд того же владельца\n"
    "  runby <train> server|client    кто ведёт поезд: сервер (его физика и DLL здесь) или клиент игрока\n"
    "  hand <train> <switch> <state>  переключатель в кабине поезда, который ведёт сервер\n"
    "  say <nick|*> <text>            сообщение игроку или всем\n"
    "  generate [n] [any|passenger|freight|engines] [mass A-B] [length A-B] [at <station>] [nodepots] [anyline] [noengine] [seed N]\n"
    "                                 поставить n поездов из составов по правилам на станционные пути и именованные\n"
    "                                 тупики, по одному на путь, случайно; на деповских путях («депо», «ТЧ», «ПТОЛ») —\n"
    "                                 одни локомотивы, на путях отстоя («отстой») — локомотивы или МВПС (nodepots: как\n"
    "                                 на любых); электрический локомотив — только под своей сетью (anyline: где угодно);\n"
    "                                 к составу из вагонов на станционном пути — локомотив в голову (noengine: без него);\n"
    "                                 потом placement save <name>\n"
    "  power [text]                   контактная сеть: подстанции (включена или отключена, напряжение, сколько берут поезда:\n"
    "                                 МВт и А по фазам), электросекции (источник и род тока каждой; text: те, в названии\n"
    "                                 которых он есть)\n"
    "  substation <id> on|off|voltage <V|file>  включить или отключить подстанцию или задать её напряжение\n"
    "  section <id> source <n|own|off>  питать электросекцию от её источника n (их показывает power), как на маршруте,\n"
    "                                 или ни от какого: на станции стыкования — род тока секции\n"
    "  industry [reset]               сколько каждый игрок погрузил и выгрузил на пунктах погрузки, сколько гружёных\n"
    "                                 вагонов перевезли его поезда и их тонно-километры, по грузам; reset: считать\n"
    "                                 заново (прежнее остаётся в файле)\n"
    "  stores [<n> <percent>]         открытые склады и сколько в них груза; с числом: заполнить склад n настолько\n"
    "  works [<n> <груз> <т>]         заводы: что из чего делают и что у них есть; с числами: столько тонн этого груза\n"
    "  works places                   места маршрута под теми именами, какими их называют в файле заводов\n"
    "  destination [<train>]          куда идут вагоны на погрузку и выгрузку: места маршрута по номерам или вагоны поезда\n"
    "                                 и места, которые им подходят\n"
    "  destination <train> [car <n>] <place>|none|auto  послать вагоны поезда (или один, с 1) на место по его номеру,\n"
    "                                 никуда или куда выберет сервер\n"
    "  retarders [text]               вагонные замедлители горки: точки каждого, ступень (%) и сила (кН); text: те,\n"
    "                                 в названии которых он есть\n"
    "  retarder <id> <point|all> <percent>  задать ступень точки замедлителя (или всех его точек): 0 % — наименьшая\n"
    "                                 сила, 100 % — наибольшая (консоли ДСП видят это)\n"
    "  pause | resume                 остановить или продолжить игру\n"
    "  time [HH:MM[:SS]]              показать или задать время суток\n"
    "  speed [1|60|600|3600]          показать или задать скорость часов (игроки openRTS идут по ним)\n"
    "  season [spring|summer|autumn|winter]  показать или задать время года (у игроков openRTS сразу)\n"
    "  route <train> <signal> [signal...]  задать и держать стрелки от поезда до светофора\n"
    "                                 (его имя, «литера», из базы маршрута), через остальные по очереди;\n"
    "                                 путь, на котором он кончается, свободен от других поездов\n"
    "  route <train> shunt <signal> [signal...]   маневровый: на вагоны там, за 5 м до них\n"
    "  route <train> invite <signal> [signal...]  приём по пригласительному на занятый путь\n"
    "                                 (отказ, если на пути поездной светофор без белого огня)\n"
    "  route <train> cancel           освободить стрелки маршрута\n"
    "  route from [shunt|invite] <start> <signal> [signal...]  маршрут без поезда от светофора: его берёт\n"
    "                                 первый поезд, вошедший на него\n"
    "  route free [<n> cancel]        маршруты без поезда; отменить один\n"
    "  signals [text]                 имена светофоров и сколько светофоров с каждым\n"
    "  stations [text]                станции станционных маршрутов базы маршрута и сколько у каждой маршрутов\n"
    "  routes <station> [text]        маршруты станции: ID, название, откуда, куда, флаги, проложен ли путь\n"
    "  heads                          все головы светофоров так, как их получают игроки: объект, показание,\n"
    "                                 состояние отрисовки, режим\n"
    "  next <train> [back]            станционные маршруты, на которые поезд может пойти дальше («Собрать маршрут»): от\n"
    "                                 конца его последнего участка, иначе от головы (back: в другую сторону); потом\n"
    "                                 segment <train> <ID> ...\n"
    "  segment <train> <route ID> [back] [hold] [rear] [priority N]  участок маршрута поезда:\n"
    "                                 станционный маршрут (back: от его конца; hold: следующий участок поезда ждёт;\n"
    "                                 rear: поезд идёт по нему хвостом вперёд), задаётся, когда подходит его очередь\n"
    "  segment cancel <id>            отменить участок (маршрут поезда — обратно до конца предыдущего участка)\n"
    "  segments                       очередь: id, поезд, станционный маршрут, состояние, сколько стрелок переведено\n"
    "  junction <node> [branch] [lock|unlock]  перевести или запереть стрелку (узел TDB)\n"
    "  signal <item|name> [what]      светофор (объект TDB или его имя, если оно только у одного): его режим и показание,\n"
    "                                 или: <aspect> — держать это показание (ручной режим, маршрут его так и оставляет),\n"
    "                                 open (до прохода поезда), auto (автоблокировка), close (ручной), default (умолчания),\n"
    "                                 why — почему он такой: что известно о том, по чему решает скрипт карты\n"
    "                                 показания: stop, stop_and_proceed, restricting, approach_1..3, clear_1, clear_2\n"
    "  signal type <type> <manual|open|auto>  все светофоры, у которых есть голова этого типа sigcfg\n"
    "  signal type <type> normal on|off  тип показывается как нормальный (его головы влияют на показание светофора)\n"
    "  signal defaults                все светофоры — обратно к умолчаниям из базы маршрута\n"
    "  signal set-defaults            текущие режим и показание каждого светофора становятся его умолчаниями\n"
    "  signal save                    умолчания и типы, показываемые как нормальные, — в копию базы маршрута на сервере\n"
    "                                 (в его папке данных; установленная игра не меняется)\n"
    "  helper <nick> <train|off>      сделать игрока помощником машиниста в кабине поезда или снять\n"
    "  owner <train> <nick> [off]     сделать игрока ещё одним владельцем поезда (за управлением вместе с машинистом)\n"
    "                                 или снять\n"
    "  assistant <nick> [on|off]      сделать игрока помощником хоста (с правами диспетчера, как у хоста) или снять\n"
    "  kick <nick>                    отключить игрока\n"
    "  admit on|off                   принимать новых игроков или нет\n"
    "  oldversions on|off             пускать openRTS и АРМ старее сервера или нет (для тех, кто входит с этой минуты)\n"
    "  fastpos on|off                 игроки openRTS шлют движение своих поездов 10 раз в секунду или, как в RTS, раз в 1,5 с\n"
    "  lean on|off                    отправка сервера без повторов неизменного (включена с запуска); off — как до 2026-12-25\n"
    "  serverruns on|off              поезда, которые сервер выдаёт игрокам openRTS, ведёт сервер (экспериментально)\n"
    "                                 или их клиенты\n"
    "  physair on|off                 поезда, которые ведёт сервер: пневматика из деталей (не готова, для проверки)\n"
    "                                 или реалистичный воздух\n"
    "  derail on|off                  вагоны поездов, которые ведёт сервер, сходят с рельсов (по умолчанию)\n"
    "                                 или не сходят никогда\n"
    "  threads [<n>|auto]             на скольких потоках идёт шаг поездов, которые ведёт сервер (по умолчанию 1;\n"
    "                                 auto: ядра без одного)\n"
    "  ticks [reset]                  сколько времени занимают шаги поездов, которые ведёт сервер\n"
    "  udppos on|off                  экспериментально: это движение по UDP, где он проходит, иначе по TCP\n"
    "  chat <текст>                   строка в чате игроков openRTS и диспетчеров от имени сервера\n"
    "  voice on|off                   голосовая связь игроков openRTS и диспетчеров (по умолчанию включена)\n"
    "  quit                          остановить сервер\n";

std::string time_text(const double seconds) {
    const auto s = static_cast<int>(seconds);
    char text[16];
    std::snprintf(text, sizeof text, "%02d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    return text;
}

} // namespace

NewTrain made_train(ConsistTrain made, const std::uint32_t number) {
    bool passenger = false, freight = false;
    for (const auto& car : made.cars) {
        passenger = passenger || formats::carries_passengers(*car.definition);
        freight = freight || car.definition->kind == formats::WagonKind::freight;
    }
    NewTrain train;
    train.cars = std::move(made.cars);
    train.records = std::move(made.records);
    train.cargo = std::move(made.cargo);
    train.top_speed = made.top_speed;
    train.number = number;
    train.subtype = category_by_number(number).value_or(category_by_cars(passenger, freight));
    return train;
}

std::optional<NewTrain> train_at(ServerRoute& route, const std::string_view consist, const simulation::TrackLocation& front,
                                 const std::uint32_t number, std::string& error) {
    auto made = route.consist(consist, number);
    if (!made.ok()) {
        error = made.error.empty() ? trf("consist %s has no cars", std::string(consist).c_str()) : made.error;
        return std::nullopt;
    }
    const auto* node = route.network().node(front.node);
    if (!node || node->kind != formats::TrackNodeKind::vector || front.offset < 0.0 || front.offset > node->length) {
        error = trf("no track at node %u, %s m", static_cast<unsigned>(front.node), std::to_string(front.offset).c_str());
        return std::nullopt;
    }
    auto train = made_train(std::move(made), number);
    train.node = front.node;
    train.offset = front.offset;
    train.forward = front.forward;
    return train;
}

std::string generate_placement(GameServer& server, ServerRoute& route, const GenerateRules& rules) {
    std::ostringstream out;
    // The consists: each one's kind, mass, length and electric engines.
    // The consists, as read at the server's start (ServerRoute's summaries).
    route.start_consist_summaries();
    const auto* all = route.consist_summaries();
    if (!all) {
        const auto [read, total] = route.consist_summaries_read();
        return trf("the consists are still being read (%zu of %zu): try again in a few seconds", read, total);
    }
    using Info = ServerRoute::ConsistSummary;
    std::vector<Info> consists;
    for (const auto& info : *all) {
        if (rules.mass_min > 0.0f && info.mass < rules.mass_min) continue;
        if (rules.mass_max > 0.0f && info.mass > rules.mass_max) continue;
        if (rules.length_min > 0.0f && info.length < rules.length_min) continue;
        if (rules.length_max > 0.0f && info.length > rules.length_max) continue;
        consists.push_back(info);
    }
    // The places: each station track's longest stretch (the route
    // database's, as the ЭК's), and the named sidings of the TDB whose two
    // ends lie on one node ("Павловск-I ТЧэ п.52", "Коромыслово ДМВ п.4
    // (отстой)"; not САУТ's "%…" labels). What a track is for, by its name:
    // a depot ("депо", "ТЧ…", "ПТОЛ") or a stabling one ("отстой").
    enum class Use : std::uint8_t { station, depot, stabling };
    struct Place {
        std::string station, track; // a siding: its name, no track
        std::uint32_t node{};
        double from{}, to{};
        Use use = Use::station;
        bool no_wire = false;  // "[Н/Э]" in its name: not electrified, whatever the line's data say
        bool engines = false;  // "отстой лок": engines alone
        bool units = false;    // "отстой МВПС" / "ДМВ": multiple units
    };
    const auto use_of = [](const std::string& folded) {
        // Word by word: "тч" only as a word's start ("ТЧэ", "ТЧ-1"), not inside one.
        std::string word;
        bool depot = false, stabling = false;
        const auto check = [&] {
            if (word.rfind(core::fold_case("тч"), 0) == 0 && word.size() <= 8) depot = true;
            if (word.find(core::fold_case("депо")) != std::string::npos || word == core::fold_case("птол")) depot = true;
            if (word.find(core::fold_case("отстой")) != std::string::npos) stabling = true;
            word.clear();
        };
        for (const char c : folded) {
            if (c == ' ' || c == '.' || c == ',' || c == '(' || c == ')' || c == '[' || c == ']' || c == '-' || c == '/')
                check();
            else
                word.push_back(c);
        }
        check();
        return depot ? Use::depot : stabling ? Use::stabling : Use::station;
    };
    const auto folded_at = core::fold_case(rules.at);
    const auto wanted = [&](const std::string& folded) { return folded_at.empty() || folded.find(folded_at) != std::string::npos; };
    const simulation::ElectronicMap map(route.network(), route.route_database(), {});
    std::vector<Place> places;
    for (const auto& t : map.tracks()) {
        const auto station = core::fold_case(t.station);
        if (!wanted(station)) continue;
        const simulation::MapTrack::Span* longest = nullptr;
        for (const auto& span : t.spans)
            if (!longest || span.to - span.from > longest->to - longest->from) longest = &span;
        if (!longest || longest->to - longest->from < 20.0) continue;
        places.push_back({t.station, t.name, longest->node, longest->from, longest->to, use_of(station + " " + core::fold_case(t.name))});
    }
    const auto& items = route.network().database().items;
    for (std::uint32_t n = 0; n <= route.network().node_count(); ++n) {
        const auto* node = route.network().node(n);
        if (!node || node->kind != formats::TrackNodeKind::vector) continue;
        for (const auto& entry : node->items) {
            if (entry.item >= items.size()) continue;
            const auto& item = items[entry.item];
            if (item.kind != formats::TrackItemKind::siding || item.name.empty() || item.name[0] == '%') continue;
            if (item.linked <= entry.item || item.linked >= items.size()) continue; // each pair once
            const simulation::NetworkItem* other = nullptr;
            for (const auto& e : node->items)
                if (e.item == item.linked) other = &e;
            if (!other) continue; // its other end on another node
            const double from = (std::min)(entry.offset, other->offset), to = (std::max)(entry.offset, other->offset);
            const auto folded = core::fold_case(item.name);
            if (to - from < 20.0 || !wanted(folded)) continue;
            places.push_back({item.name, {}, node->index, from, to, use_of(folded), folded.find(core::fold_case("н/э")) != std::string::npos,
                              folded.find(core::fold_case("отстой лок")) != std::string::npos,
                              folded.find(core::fold_case("мвпс")) != std::string::npos || folded.find(core::fold_case("дмв")) != std::string::npos});
        }
    }
    // The line over a place's middle: none (no wire, a dead stretch, or a
    // route without its electrification), else its supply.
    const auto* electro = server.electrification();
    const auto line_at = [&](const Place& p) -> std::optional<simulation::LineSupply> {
        if (!electro || p.no_wire) return std::nullopt;
        const double middle = 0.5 * (p.from + p.to);
        for (const auto& s : electro->stretches(p.node)) {
            if (middle < s.from || middle > s.to) continue;
            if (s.state != simulation::LineState::live) return std::nullopt;
            // The current it carries (a piece a route switched its own).
            if (s.type) return simulation::LineSupply{s.type->voltage, s.type->frequency};
            return std::nullopt;
        }
        return std::nullopt;
    };
    const auto runs_here = [&](const Info& c, const Place& p) {
        if (!rules.by_line || c.electric.empty() || !electro) return true;
        const auto line = line_at(p);
        if (!line) return false;
        return std::all_of(c.electric.begin(), c.electric.end(),
                           [&](const std::vector<formats::LineVoltageRange>& e) { return simulation::Electrification::works_on(e, *line); });
    };
    // A depot's track the engines alone; a stabling one the engines or a
    // passenger train (the multiple units stand there), never freight.
    const auto kind_fits = [&](const Info& c, const Place& p) {
        if (rules.depots && p.engines) return c.locomotive;
        if (rules.depots && p.units) return c.multiple_unit;
        if (p.use == Use::depot && rules.depots) return c.locomotive;
        if (p.use == Use::stabling && rules.depots) return c.locomotive || c.multiple_unit || (c.passenger && !c.freight);
        switch (rules.kind) {
        case GenerateRules::Kind::passenger: return c.multiple_unit || c.passenger;
        case GenerateRules::Kind::freight: return c.freight && !c.passenger;
        case GenerateRules::Kind::engines: return c.locomotive;
        case GenerateRules::Kind::any: return true;
        }
        return true;
    };
    std::mt19937 random(rules.seed ? rules.seed
                                   : static_cast<std::uint32_t>(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::shuffle(places.begin(), places.end(), random);
    std::uint32_t put = 0;
    std::vector<std::string> lines;
    for (const auto& place : places) {
        if (put >= rules.trains) break;
        const double room = place.to - place.from - 10.0;
        std::vector<const Info*> fit;
        for (const auto& c : consists)
            if (c.length <= room && kind_fits(c, place) && runs_here(c, place)) fit.push_back(&c);
        if (fit.empty()) continue;
        const auto& chosen = *fit[std::uniform_int_distribution<std::size_t>(0, fit.size() - 1)(random)];
        const auto number = server.free_number();
        // A rake on a station track: an engine at its head that works under
        // the line there and leaves the train room on the track.
        const Info* engine = nullptr;
        if (rules.engine && chosen.rake && place.use == Use::station) {
            std::vector<const Info*> engines;
            for (const auto& c : consists)
                if (c.locomotive && c.mass >= 50.0f && c.length + chosen.length <= room && runs_here(c, place)) engines.push_back(&c); // not a draisine
            if (!engines.empty()) engine = engines[std::uniform_int_distribution<std::size_t>(0, engines.size() - 1)(random)];
        }
        const double length = chosen.length + (engine ? engine->length : 0.0);
        auto made = engine ? route.consist_of({engine->path, chosen.path}, number) : route.consist(chosen.path, number);
        if (!made.ok()) continue;
        // Its rear 5 m into the track, its front along the node.
        auto train = made_train(std::move(made), number);
        train.node = place.node;
        train.offset = place.from + 5.0 + length;
        train.forward = true;
        std::string error;
        const auto id = server.add_train(std::move(train), error);
        if (!id) continue; // taken
        ++put;
        // What hangs over it: the line's kind (a check that each electric
        // engine went under its own), none on a route without the line.
        std::string over = tr("no line");
        if (!electro) {
            over = tr("no electrification data");
        } else if (const auto line = line_at(place)) {
            const double kv = static_cast<double>(line->voltage) / 1000.0;
            over = line->frequency > 0.0f ? trf("%.0f kV AC", kv) : trf("%.0f kV DC", kv);
        }
        const auto where = place.track.empty() ? trf("siding \"%s\"", place.station.c_str()) : trf("%s, track %s", place.station.c_str(), place.track.c_str());
        const auto what = engine ? engine->name + " + " + chosen.name : chosen.name;
        const bool electric = !chosen.electric.empty() || (engine && !engine->electric.empty());
        lines.push_back(trf("train %u (No.%u) %s: %s (%.0f t, %.0f m, %s%s%s)", static_cast<unsigned>(*id), static_cast<unsigned>(number),
                            what.c_str(), where.c_str(), static_cast<double>(chosen.mass + (engine ? engine->mass : 0.0f)), length,
                            electric ? tr("electric, ") : "", over.c_str(),
                            place.use == Use::depot ? tr(", depot") : place.use == Use::stabling ? tr(", stabling") : ""));
    }
    const auto depots = std::count_if(places.begin(), places.end(), [](const Place& p) { return p.use == Use::depot; });
    const auto stabling = std::count_if(places.begin(), places.end(), [](const Place& p) { return p.use == Use::stabling; });
    const Place station_place{};
    const auto of_kind = std::count_if(consists.begin(), consists.end(), [&](const Info& c) { return kind_fits(c, station_place); });
    double longest_place = 0.0, shortest_of_kind = 0.0;
    for (const auto& p : places) longest_place = (std::max)(longest_place, p.to - p.from);
    for (const auto& c : consists)
        if (kind_fits(c, station_place) && (shortest_of_kind == 0.0 || c.length < shortest_of_kind)) shortest_of_kind = c.length;
    // One literal a key (tests/ui_text_test finds the keys in the code).
    out << trf("generated: %u of %u trains (%zu consists in the bounds, %zu of the kind, the shortest %d m; the longest track %d m; %zu tracks and sidings%s: %zu depot, %zu stabling)\n",
               static_cast<unsigned>(put), static_cast<unsigned>(rules.trains), consists.size(), static_cast<std::size_t>(of_kind),
               static_cast<int>(shortest_of_kind), static_cast<int>(longest_place), places.size(),
               rules.at.empty() ? "" : trf(" at \"%s\"", rules.at.c_str()).c_str(), static_cast<std::size_t>(depots),
               static_cast<std::size_t>(stabling));
    for (const auto& line : lines) out << "  " << line << '\n';
    if (put > 0) out << tr("save it: placement save <name>");
    return out.str();
}

std::optional<NewTrain> train_on_path(ServerRoute& route, const std::string_view consist, const std::string_view path_name,
                                      const std::uint32_t number, std::string& error, const std::uint32_t slot) {
    const auto* path = route.path(path_name);
    if (!path) {
        error = trf("no path %s (see: paths)", std::string(path_name).c_str());
        return std::nullopt;
    }
    auto made = route.consist(consist, number);
    if (!made.ok()) {
        error = made.error.empty() ? trf("consist %s has no cars", std::string(consist).c_str()) : made.error;
        return std::nullopt;
    }
    double length = 0.0;
    for (const auto& car : made.cars) length += car.definition->length;
    const auto front = route.path_front(*path, length, slot * (length + 30.0));
    if (!front) {
        error = trf("no track at the start of path %s", path->file.c_str());
        return std::nullopt;
    }
    auto train = made_train(std::move(made), number);
    train.node = front->node();
    train.offset = front->offset();
    train.forward = front->forward();
    return train;
}

std::string place_cars(GameServer& server, ServerRoute& route, const net::ConsolePlace& place, std::uint32_t* placed) {
    std::vector<formats::ConsistEntry> entries;
    for (const auto& car : place.cars) {
        formats::ConsistEntry entry;
        entry.folder = net::to_utf8(car.folder);
        entry.name = net::to_utf8(car.name);
        entry.engine = car.engine;
        entry.flipped = car.flipped;
        entry.cold = car.cold;
        entry.place_drag = car.chocks;
        if (car.handbrake >= 0.0f) entry.handbrake = car.handbrake;
        // Its consist's cargo (2026-12-25; a console of revision 5): the
        // server makes the car's load of it as of a consist of its own
        // (ServerRoute::cars, docs/cargo.md "Loaded from the start").
        for (const auto& f : car.freight) {
            entry.freight.push_back({.position = f.position,
                                     .placed = f.placed,
                                     .mass = f.mass,
                                     .volume = f.volume,
                                     .cargo_type = f.cargo_type,
                                     .cargo_object = f.cargo_object,
                                     .area = f.area});
        }
        entries.push_back(std::move(entry));
    }
    const auto number = place.number ? place.number : server.free_number();
    auto made = route.cars(entries, place.max_velocity, number);
    const auto name = net::to_utf8(place.consist);
    if (!made.ok()) return std::string(tr("error: ")) + name + ": " + made.error;
    std::string error;
    std::optional<NewTrain> train;
    if (!place.path.empty()) {
        const auto* path = route.path(net::to_utf8(place.path));
        if (!path) return std::string(tr("error: ")) + trf("no path %s", net::to_utf8(place.path).c_str());
        double length = 0.0;
        for (const auto& car : made.cars) length += car.definition->length;
        const auto front = route.path_front(*path, length);
        if (!front) return std::string(tr("error: ")) + trf("no track at the start of path %s", path->file.c_str());
        train = made_train(std::move(made), number);
        train->node = front->node();
        train->offset = front->offset();
        train->forward = front->forward();
    } else {
        const auto* node = route.network().node(place.node);
        if (!node || node->kind != formats::TrackNodeKind::vector || place.offset < 0.0 || place.offset > node->length) {
            return std::string(tr("error: ")) + trf("no track at node %u", static_cast<unsigned>(place.node));
        }
        train = made_train(std::move(made), number);
        train->node = place.node;
        train->offset = place.offset;
        train->forward = place.forward;
    }
    // The cars' lasting numbers a placement kept (add_train gives new ones
    // where another car has them).
    for (std::size_t i = 0; i < train->records.size() && i < place.cars.size(); ++i) train->records[i].lasting = place.cars[i].lasting;
    // What the placement kept set for a car alone (its "data" line).
    for (std::size_t i = 0; i < train->records.size() && i < place.cars.size(); ++i) {
        if (place.cars[i].data.empty()) continue;
        train->data.resize(train->records.size());
        train->data[i] = place.cars[i].data;
    }
    // Where the placement kept a car going (its "destination" line).
    for (std::size_t i = 0; i < train->records.size() && i < place.cars.size(); ++i) {
        if (place.cars[i].destination.empty()) continue;
        train->destinations.resize(train->records.size());
        train->destinations[i] = place.cars[i].destination;
    }
    // The loads a placement kept for a car: as they were saved, whatever its
    // consist said (a car emptied since stays empty: such a place names no
    // consist's cargo).
    for (std::size_t i = 0; i < train->records.size() && i < place.cars.size(); ++i) {
        if (place.cars[i].cargo.empty()) continue;
        train->cargo.resize(train->records.size());
        train->cargo[i] = place.cars[i].cargo;
    }
    train->name = place.name;
    train->kind = place.kind <= 3 ? place.kind : 0;
    train->state = place.state <= 2 ? place.state : 0;
    const auto id = server.add_train(std::move(*train), error);
    if (!id) return std::string(tr("error: ")) + name + ": " + error;
    if (placed) *placed = *id;
    if (!place.notes.empty()) server.set_names(*id, place.name, place.notes, error);
    return trf("train %u (№%u, %s, %zu cars) stands there; give it to a player: assign %u <nick>", static_cast<unsigned>(*id),
               static_cast<unsigned>(number), name.c_str(), place.cars.size(), static_cast<unsigned>(*id));
}

namespace {

std::filesystem::path placement_file(ServerRoute& route, const std::string& name) {
    return route.placements_folder() / std::filesystem::path(std::u8string(name.begin(), name.end()) + u8".placement");
}

} // namespace

namespace {

net::PlacementTrain placement_of(const StandingTrain& t) {
    net::PlacementTrain p{.number = t.number, .name = t.name, .notes = t.notes, .kind = t.kind, .subtype = t.subtype, .state = t.state,
                          .top_speed = t.top_speed, .node = t.node, .offset = t.offset, .forward = t.forward};
    // The records' flags as they go (flipped, cold, the chocks 0x100 / 0x200).
    for (std::size_t i = 0; i < t.cars.size(); ++i) {
        const auto& car = t.cars[i];
        p.cars.push_back({.flags = car.flags & 0x303u, .handbrake = car.handbrake, .file = car.file, .id = car.lasting});
        // Its loads (2026-12-12): a train put again, saved or lifted keeps them.
        if (i < t.cargo.size()) p.cars.back().cargo = t.cargo[i];
        if (i < t.data.size()) p.cars.back().data = t.data[i];
        if (i < t.destinations.size()) p.cars.back().destination = t.destinations[i];
    }
    p.owner = net::to_utf8(t.owner);
    p.own_state = t.own_state;
    return p;
}

// A placement's train on the track again: its owner waited for, its state kept.
std::string place_back(GameServer& server, ServerRoute& route, const net::PlacementTrain& t, std::uint32_t* placed) {
    std::uint32_t id = 0;
    // Its cars' loads go with the place (ConsoleCar::cargo), in the train's
    // record from the first.
    auto answer = place_cars(server, route, net::place_of(t), &id);
    if (id != 0) {
        if (!t.own_state.empty()) server.set_train_state(id, t.own_state);
        if (!t.owner.empty()) server.give_when_back(id, net::from_utf8(t.owner));
    }
    if (placed) *placed = id;
    return answer;
}

} // namespace

std::vector<net::PlacementTrain> standing_placement(const GameServer& server) {
    std::vector<net::PlacementTrain> out;
    for (const auto& t : server.standing_trains()) out.push_back(placement_of(t));
    return out;
}

std::uint8_t train_chocks(const GameServer& server, const std::uint32_t train) {
    for (const auto& t : server.standing_trains()) {
        if (t.id != train || t.cars.empty()) continue;
        return static_cast<std::uint8_t>(((t.cars.front().flags & 0x100u) ? 1u : 0u) | ((t.cars.back().flags & 0x200u) ? 2u : 0u));
    }
    return 0;
}

std::string replace_train(GameServer& server, ServerRoute& route, const std::uint32_t train, const std::optional<simulation::TrackLocation>& at,
                          const std::optional<std::uint8_t> chocks, std::uint32_t* placed) {
    std::optional<std::uint16_t> by_hand; // a category set by hand goes with it (testers 2026-12-21)
    for (const auto& t : server.trains()) {
        if (t.id == train && !t.owner.empty())
            return std::string(tr("error: ")) + trf("train %u is %s's: take it back first", static_cast<unsigned>(train), t.owner.c_str());
        if (t.id == train && t.category_by_hand) by_hand = t.subtype;
    }
    const auto standing = server.standing_trains();
    const auto it = std::find_if(standing.begin(), standing.end(), [&](const StandingTrain& t) { return t.id == train; });
    if (it == standing.end()) return std::string(tr("error: ")) + trf("no train %u on the track", static_cast<unsigned>(train));
    const auto before = placement_of(*it);
    auto after = before;
    if (at) {
        after.node = at->node;
        after.offset = at->offset;
        after.forward = at->forward;
    }
    if (chocks && !after.cars.empty()) {
        for (auto& car : after.cars) car.flags &= ~0x300u;
        if (*chocks & 1u) after.cars.front().flags |= 0x100u;
        if (*chocks & 2u) after.cars.back().flags |= 0x200u;
    }
    std::string error;
    if (!server.remove_train(train, error)) return std::string(tr("error: ")) + error;
    std::uint32_t id = 0;
    const auto answer = place_back(server, route, after, &id);
    if (is_error_answer(answer)) {
        std::uint32_t back = 0;
        (void)place_back(server, route, before, &back);
        if (placed) *placed = back;
        return answer + (back ? trf(" (left where it was: now train %u)", static_cast<unsigned>(back)) : std::string(tr(" (left where it was)")));
    }
    if (placed) *placed = id;
    if (by_hand) (void)server.set_category(id, by_hand, error);
    return trf("train %u put again: now train %u", static_cast<unsigned>(train), static_cast<unsigned>(id));
}

std::string reset_train_state(GameServer& server, ServerRoute& route, const std::uint32_t train, const std::uint8_t state,
                              std::uint32_t* placed) {
    static constexpr const char* states[] = {"cold, everything off", "switched on, standing", "running"};
    if (state > 2) return std::string(tr("error: ")) + tr("the state is cold, on or running");
    const auto all = server.trains();
    const auto it = std::find_if(all.begin(), all.end(), [&](const TrainSummary& t) { return t.id == train; });
    if (it == all.end()) return std::string(tr("error: ")) + trf("no train %u", static_cast<unsigned>(train));
    std::string error;
    if (!server.reset_state(train, state, error)) return std::string(tr("error: ")) + error;
    if (placed) *placed = train;
    if (!it->by_server)
        return trf("train %u: its kept state dropped; its next driver gets it %s (its number and place stay)", static_cast<unsigned>(train),
                   tr(states[state]));
    // A train the server runs: its run (its physics, its DLLs' memory) made
    // anew, the train put again where it stands, then run by the server
    // again with its players back at its controls.
    const auto at_controls = it->owners;
    std::uint32_t id = 0;
    const auto answer = replace_train(server, route, train, std::nullopt, std::nullopt, &id);
    if (is_error_answer(answer)) return answer;
    if (placed) *placed = id;
    std::string line = trf("train %u: its kept state dropped, it starts anew %s; the server runs it again as train %u", static_cast<unsigned>(train),
                           tr(states[state]), static_cast<unsigned>(id));
    if (!server.run_by_server(id, true, error, true)) return line + "; " + std::string(tr("error: ")) + error;
    for (std::size_t i = 0; i < at_controls.size(); ++i) {
        const bool done = i == 0 ? server.assign(id, at_controls[i], error) : server.add_owner(id, at_controls[i], true, error);
        if (!done) line += "; " + at_controls[i] + ": " + error;
    }
    return line;
}

namespace {

std::filesystem::path lifted_file(ServerRoute& route) { return route.placements_folder() / u8"lifted" / u8"lifted.placement"; }

std::string write_lifted(ServerRoute& route, const std::vector<net::PlacementTrain>& trains) {
    const auto path = lifted_file(route);
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    auto temporary = path;
    temporary += u8".new";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out << net::write_placement(trains);
        if (!out) return trf("could not write %s", core::path_text(path).c_str());
    }
    std::filesystem::rename(temporary, path, error);
    if (error) return trf("could not write %s: %s", core::path_text(path).c_str(), error.message().c_str());
    return {};
}

std::string lifted_label(const net::PlacementTrain& t) {
    auto name = net::to_utf8(t.name);
    std::string label = t.number ? "№" + std::to_string(t.number) : std::string(tr("no number"));
    if (!name.empty()) label += " " + name;
    return label;
}

// The dispatchers' consoles told the list anew (their Track control and
// window show it).
void tell_lifted(GameServer& server, ServerRoute& route) { server.tell_consoles(lifted_for_console(route)); }

std::string lift_now(GameServer& server, ServerRoute& route, const std::uint32_t train, const std::string& by) {
    const auto standing = server.standing_trains();
    const auto it = std::find_if(standing.begin(), standing.end(), [&](const StandingTrain& t) { return t.id == train; });
    if (it == standing.end()) return std::string(tr("error: ")) + trf("no train %u on the track", static_cast<unsigned>(train));
    auto kept = placement_of(*it);
    auto all = lifted_trains(route);
    std::uint32_t key = 1;
    for (const auto& t : all) key = (std::max)(key, t.lifted_key + 1);
    kept.lifted_key = key;
    kept.lifted_at = static_cast<std::int64_t>(std::time(nullptr));
    kept.lifted_by = by.empty() ? std::string(tr("the server")) : by;
    all.push_back(kept);
    if (const auto problem = write_lifted(route, all); !problem.empty()) return std::string(tr("error: ")) + problem;
    std::string error;
    if (!server.remove_train(train, error)) {
        all.pop_back();
        (void)write_lifted(route, all);
        return std::string(tr("error: ")) + error;
    }
    const auto loaded = static_cast<std::size_t>(std::count_if(kept.cars.begin(), kept.cars.end(), [](const net::PlacementCar& c) { return !c.cargo.empty(); }));
    std::string what = trf("%zu cars", kept.cars.size());
    if (!kept.owner.empty()) what += trf(", %s's", kept.owner.c_str());
    if (!kept.own_state.empty()) what += tr(", its state kept");
    if (loaded > 0) what += trf(", loads of %zu cars kept", loaded);
    const auto told = trf("train %u (%s, %s) lifted off the track: kept as %u", static_cast<unsigned>(train), lifted_label(kept).c_str(), what.c_str(),
                          static_cast<unsigned>(key));
    server.log_line(told);
    tell_lifted(server, route);
    return told;
}

} // namespace

std::vector<net::PlacementTrain> lifted_trains(ServerRoute& route) {
    std::ifstream in(lifted_file(route), std::ios::binary);
    if (!in) return {};
    std::ostringstream text;
    text << in.rdbuf();
    std::string error;
    auto trains = net::read_placement(text.str(), error);
    if (!error.empty()) return {};
    return trains;
}

std::string lift_train(GameServer& server, ServerRoute& route, const std::uint32_t train) {
    if (server.state_asked(train)) return trf("train %u is being lifted: its state is on the way", static_cast<unsigned>(train));
    const auto standing = server.standing_trains();
    const auto it = std::find_if(standing.begin(), standing.end(), [&](const StandingTrain& t) { return t.id == train; });
    if (it == standing.end()) return std::string(tr("error: ")) + trf("no train %u on the track", static_cast<unsigned>(train));
    const auto by = server.command_by();
    // A player's openRTS sends its state every 30 s: asked for it now, the
    // train is lifted as it comes (finish_lifts).
    if (server.ask_train_state(train, by)) {
        return trf("train %u: %s's openRTS asked for its state; lifted once it comes (in a few seconds)", static_cast<unsigned>(train),
                   net::to_utf8(it->owner).c_str());
    }
    return lift_now(server, route, train, by);
}

std::vector<std::string> finish_lifts(GameServer& server, ServerRoute& route) {
    std::vector<std::string> told;
    for (const auto& [train, by] : server.take_state_answers(5.0)) {
        auto line = lift_now(server, route, train, by);
        if (is_error_answer(line)) {
            server.log_line(line);
            server.tell_consoles(line);
        } else {
            server.tell_consoles(line);
        }
        told.push_back(std::move(line));
    }
    return told;
}

std::string lifted_list(ServerRoute& route) {
    const auto all = lifted_trains(route);
    if (all.empty()) return tr("no trains lifted off the track");
    std::string out = trf("trains lifted off the track: %zu", all.size());
    for (const auto& t : all) {
        char when[32] = "?";
        const std::time_t at = static_cast<std::time_t>(t.lifted_at);
        std::tm local{};
#ifdef _WIN32
        const bool known = localtime_s(&local, &at) == 0;
#else
        const bool known = localtime_r(&at, &local) != nullptr;
#endif
        if (known) std::strftime(when, sizeof when, "%Y-%m-%d %H:%M", &local);
        const auto loaded = static_cast<std::size_t>(std::count_if(t.cars.begin(), t.cars.end(), [](const net::PlacementCar& c) { return !c.cargo.empty(); }));
        std::string what = trf("%zu cars", t.cars.size());
        if (!t.owner.empty()) what += trf(", %s's", t.owner.c_str());
        if (!t.own_state.empty()) what += tr(", its state kept");
        if (loaded > 0) what += trf(", loads of %zu cars kept", loaded);
        out += "\n" + trf("  %u: %s, %s; lifted %s by %s; stood at node %u, %.1f m", static_cast<unsigned>(t.lifted_key), lifted_label(t).c_str(),
                          what.c_str(), when, t.lifted_by.c_str(), static_cast<unsigned>(t.node), t.offset);
    }
    return out;
}

std::string lifted_for_console(ServerRoute& route) { return "lifted:\n" + net::write_placement(lifted_trains(route)); }

std::string put_lifted(GameServer& server, ServerRoute& route, const std::uint32_t key, const std::optional<simulation::TrackLocation>& at,
                       std::uint32_t* placed) {
    auto all = lifted_trains(route);
    const auto it = std::find_if(all.begin(), all.end(), [&](const net::PlacementTrain& t) { return t.lifted_key == key; });
    if (it == all.end()) return std::string(tr("error: ")) + trf("no lifted train %u", static_cast<unsigned>(key));
    auto t = *it;
    if (at) {
        t.node = at->node;
        t.offset = at->offset;
        t.forward = at->forward;
    }
    std::uint32_t id = 0;
    const auto answer = place_back(server, route, t, &id);
    if (is_error_answer(answer) || id == 0) return answer + tr(" (it stays lifted)");
    all.erase(it);
    if (const auto problem = write_lifted(route, all); !problem.empty()) server.log_line(problem);
    if (placed) *placed = id;
    auto told = trf("lifted train %u (%s) put again: now train %u", static_cast<unsigned>(key), lifted_label(t).c_str(), static_cast<unsigned>(id));
    if (!t.owner.empty()) told += trf(", %s's again", t.owner.c_str());
    server.log_line(told);
    tell_lifted(server, route);
    return told;
}

std::string forget_lifted(GameServer& server, ServerRoute& route, const std::uint32_t key) {
    auto all = lifted_trains(route);
    const auto it = std::find_if(all.begin(), all.end(), [&](const net::PlacementTrain& t) { return t.lifted_key == key; });
    if (it == all.end()) return std::string(tr("error: ")) + trf("no lifted train %u", static_cast<unsigned>(key));
    const auto label = lifted_label(*it);
    all.erase(it);
    if (const auto problem = write_lifted(route, all); !problem.empty()) return std::string(tr("error: ")) + problem;
    const auto told = trf("lifted train %u (%s) deleted for good", static_cast<unsigned>(key), label.c_str());
    server.log_line(told);
    tell_lifted(server, route);
    return told;
}

std::optional<net::Placement> placement_file_read(ServerRoute& route, const std::string& name, std::string& error) {
    const auto text = placement_text(route, name);
    if (!text) {
        error = trf("no placement %s", name.c_str());
        return std::nullopt;
    }
    auto placement = net::parse_placement(*text, error);
    if (!error.empty()) {
        error = name + ": " + error;
        return std::nullopt;
    }
    return placement;
}

std::string placement_file_write(ServerRoute& route, const std::string& name, const net::Placement& placement) {
    if (!net::placement_name_ok(name)) return std::string(tr("error: ")) + tr("a placement's name: letters, digits, spaces");
    std::error_code error;
    std::filesystem::create_directories(route.placements_folder(), error);
    const auto path = placement_file(route, name);
    auto temporary = path;
    temporary += u8".new";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out << net::write_placement(placement);
        if (!out) return std::string(tr("error: ")) + trf("could not write %s", core::path_text(path).c_str());
    }
    std::filesystem::rename(temporary, path, error);
    if (error) return std::string(tr("error: ")) + trf("could not write %s: %s", core::path_text(path).c_str(), error.message().c_str());
    return {};
}

std::vector<net::PlacementTrain> placement_resolved(ServerRoute& route, const net::Placement& placement, const std::string& name,
                                                    std::vector<std::string>& problems) {
    return net::resolve_placement(placement, name, [&](const std::string& other) { return placement_text(route, other); }, problems);
}

std::string placement_include(ServerRoute& route, const std::string& name, const std::string& other, const bool add) {
    std::string error;
    auto placement = placement_file_read(route, name, error);
    if (!placement) return std::string(tr("error: ")) + error;
    auto& includes = placement->includes;
    const auto it = std::find(includes.begin(), includes.end(), other);
    if (add) {
        if (other == name) return std::string(tr("error: ")) + tr("a placement cannot include itself");
        if (!placement_text(route, other)) return std::string(tr("error: ")) + trf("no placement %s", other.c_str());
        if (it != includes.end()) return trf("placement %s includes %s already", name.c_str(), other.c_str());
        includes.push_back(other);
    } else {
        if (it == includes.end()) return std::string(tr("error: ")) + trf("%s does not include %s", name.c_str(), other.c_str());
        includes.erase(it);
    }
    if (auto written = placement_file_write(route, name, *placement); !written.empty()) return written;
    return add ? trf("placement %s includes %s", name.c_str(), other.c_str()) : trf("placement %s no more includes %s", name.c_str(), other.c_str());
}

std::string save_placement(GameServer& server, ServerRoute& route, const std::string& name) {
    if (!net::placement_name_ok(name)) return std::string(tr("error: ")) + tr("a placement's name: letters, digits, spaces");
    const auto trains = standing_placement(server);
    if (auto written = placement_file_write(route, name, net::Placement{.route = route.folder(), .trains = trains}); !written.empty()) return written;
    std::size_t cars = 0;
    for (const auto& t : trains) cars += t.cars.size();
    return trf("placement %s: %zu trains, %zu cars saved", name.c_str(), trains.size(), cars);
}

std::string autosave_placement(GameServer& server, ServerRoute& route) {
    if (server.standing_trains().empty()) return {};
    return save_placement(server, route, autosave_name);
}

namespace {

// The local time as `format` writes it (strftime).
[[nodiscard]] std::string local_time_text(const char* format) {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char text[64];
    std::strftime(text, sizeof text, format, &local);
    return text;
}

[[nodiscard]] std::string shown_path(const std::filesystem::path& path) {
    const auto text = std::filesystem::path(path).make_preferred().u8string();
    return std::string(text.begin(), text.end());
}

// A whole file anew: written beside it, then put in its place.
[[nodiscard]] bool write_whole(const std::filesystem::path& path, const std::string& text) {
    auto temporary = path;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!out) return false;
    }
    std::error_code error;
    std::filesystem::rename(temporary, path, error);
    return !error;
}

// The statistics as `stem`.json and `stem`.csv in the route's industry folder.
[[nodiscard]] std::string write_industry(const GameServer& server, ServerRoute& route, const std::string& stem) {
    const auto folder = route.industry_folder();
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    const auto& stats = server.industry();
    const auto json = folder / (stem + ".json");
    if (!write_whole(json, stats.json())) return trf("could not write %s", shown_path(json).c_str());
    const auto csv = folder / (stem + ".csv");
    if (!write_whole(csv, stats.csv([&](const std::string& cargo) { return server.cargo_name(cargo); })))
        return trf("could not write %s", shown_path(csv).c_str());
    return {};
}

} // namespace

std::string load_industry(GameServer& server, ServerRoute& route) {
    auto& stats = server.industry();
    const auto file = route.industry_folder() / "statistics.json";
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        stats.clear(local_time_text("%Y-%m-%d %H:%M"));
        return {};
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string error;
    if (!stats.read_json(text, error)) {
        stats.clear(local_time_text("%Y-%m-%d %H:%M"));
        return trf("industry statistics: %s: %s; counted anew", shown_path(file).c_str(), error.c_str());
    }
    const auto sum = stats.total();
    return trf("industry statistics since %s go on: %zu players, %.1f t loaded, %.1f t unloaded", stats.since().c_str(),
               stats.players().size(), sum.loaded_kg / 1000.0, sum.unloaded_kg / 1000.0);
}

std::string save_industry(const GameServer& server, ServerRoute& route) {
    return write_industry(server, route, "statistics");
}

std::string load_stores_file(GameServer& server, ServerRoute& route) {
    if (server.stores().empty()) return {};
    const auto file = route.industry_folder() / "stores.json";
    std::ifstream in(file, std::ios::binary);
    if (!in) return {};
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string error;
    if (!server.read_stores(text, error)) return trf("open stores: %s: %s; all at their usual level", shown_path(file).c_str(), error.c_str());
    return {};
}

std::string save_stores_file(const GameServer& server, ServerRoute& route) {
    if (server.stores().empty()) return {};
    const auto folder = route.industry_folder();
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    const auto file = folder / "stores.json";
    return write_whole(file, server.stores().text() + "\n") ? std::string() : trf("could not write %s", shown_path(file).c_str());
}

std::string load_works_file(GameServer& server, ServerRoute& route) {
    if (server.works().empty()) return {};
    const auto file = route.industry_folder() / "works_stock.json";
    std::ifstream in(file, std::ios::binary);
    if (!in) return {};
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string error;
    if (!server.read_works(text, error)) return trf("works: %s: %s; all have what they began with", shown_path(file).c_str(), error.c_str());
    return {};
}

std::string save_works_file(const GameServer& server, ServerRoute& route) {
    if (server.works().empty()) return {};
    const auto folder = route.industry_folder();
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    const auto file = folder / "works_stock.json";
    return write_whole(file, server.works().text() + "\n") ? std::string() : trf("could not write %s", shown_path(file).c_str());
}

std::string works_cargo_text(const GameServer& server, const industry::Works::Cargo& cargo) {
    return cargo.name.empty() ? server.cargo_name(cargo.id) : cargo.name;
}

std::string recipe_text(const GameServer& server, const industry::Works& works, const industry::Works::Recipe& recipe) {
    const auto side = [&](const std::vector<industry::Works::Recipe::Part>& parts) {
        std::string out;
        for (const auto& part : parts) {
            char mass[32];
            std::snprintf(mass, sizeof mass, "%.4g", part.mass / 1000.0);
            out += (out.empty() ? "" : ", ") + trf("%s %s t", works_cargo_text(server, works.cargoes[part.cargo]).c_str(), mass);
        }
        return out.empty() ? std::string(tr("nothing")) : out;
    };
    char minutes[32];
    std::snprintf(minutes, sizeof minutes, "%.4g", recipe.seconds / 60.0);
    return side(recipe.takes) + " \xE2\x86\x92 " + side(recipe.gives) + trf(", %s min", minutes);
}

std::string store_text(const GameServer& server, const ServerRoute& route, const std::size_t store) {
    const auto& stores = server.stores().stores();
    if (store >= stores.size()) return {};
    const auto& s = stores[store];
    auto text = !s.name.empty() ? s.name : s.cargo.empty() ? s.place.cargo : server.cargo_name(s.cargo);
    if (store < route.store_places().size() && !route.store_places()[store].empty()) text += " (" + route.store_places()[store] + ")";
    return text;
}

namespace {

// stores | stores <n> <percent>
[[nodiscard]] std::string stores_command(GameServer& server, const ServerRoute& route, const std::vector<std::string>& words) {
    const auto& stocks = server.stores();
    if (stocks.empty()) return tr("no open stores on this route");
    const auto line = [&](const std::size_t i) {
        const auto& s = stocks.stores()[i];
        const double share = stocks.share(i);
        auto text = trf("  %zu  %s: %.0f %%", i + 1, store_text(server, route, i).c_str(), share * 100.0);
        if (s.capacity > 0.0) text += trf(", %.0f of %.0f t", share * s.capacity / 1000.0, s.capacity / 1000.0);
        return text + trf("; transfer %u, tile %d %d", s.place.uid, s.place.tile_x, s.place.tile_z) + '\n';
    };
    if (words.size() >= 3) {
        const auto n = std::strtoul(words[1].c_str(), nullptr, 10);
        char* end = nullptr;
        const double percent = std::strtod(words[2].c_str(), &end);
        if (n == 0 || n > stocks.stores().size() || end == words[2].c_str() || !(percent >= 0.0 && percent <= 100.0))
            return "usage: stores [<n> <percent>]";
        server.set_store(n - 1, percent / 100.0);
        return line(n - 1);
    }
    std::string text = std::string(tr("open stores:")) + '\n';
    for (std::size_t i = 0; i < stocks.stores().size(); ++i) text += line(i);
    return text;
}

// works | works places | works <n> <cargo> <t>
[[nodiscard]] std::string works_command(GameServer& server, const ServerRoute& route, const std::vector<std::string>& words) {
    if (words.size() == 2 && core::fold_case(words[1]) == "places") {
        std::string text;
        for (const auto& place : server.work_places())
            if (!place.exit) text += "  \"" + place.key + "\": " + ui::work_place_text(place.name, place.tracks) + (place.purpose.empty() ? "" : " (" + place.purpose + ")") + '\n';
        return text.empty() ? std::string(tr("the route has no places where cars are loaded or unloaded")) : text;
    }
    const auto& stocks = server.works();
    if (stocks.empty()) return tr("no works on this route");
    const auto& all = stocks.works();
    if (words.size() >= 4) {
        const auto n = std::strtoul(words[1].c_str(), nullptr, 10);
        char* end = nullptr;
        const double tonnes = std::strtod(words[3].c_str(), &end);
        if (n == 0 || n > all.size() || end == words[3].c_str() || !(tonnes >= 0.0 && tonnes <= 1.0e7)) return "usage: works [<n> <cargo> <t>]";
        const auto& cargoes = all[n - 1].cargoes;
        const auto wanted = core::fold_case(words[2]);
        const auto found = std::find_if(cargoes.begin(), cargoes.end(), [&](const auto& c) { return c.id == wanted; });
        const auto cargo = found != cargoes.end() ? std::optional(static_cast<std::size_t>(found - cargoes.begin())) : stocks.cargo(n - 1, wanted);
        if (!cargo) return trf("%s has no cargo \"%s\"", all[n - 1].name.c_str(), words[2].c_str());
        server.set_works_stock(n - 1, *cargo, tonnes * 1000.0);
        return trf("%s: %s: %.1f t", all[n - 1].name.c_str(), works_cargo_text(server, cargoes[*cargo]).c_str(), cargoes[*cargo].mass / 1000.0);
    }
    std::string text = std::string(route.works_by_host() ? tr("works, set by the server's host:") : tr("works, as the route has them:")) + '\n';
    for (std::size_t w = 0; w < all.size(); ++w) {
        text += "  " + std::to_string(w + 1) + "  " + all[w].name + '\n';
        for (const auto& recipe : all[w].recipes) text += "       " + recipe_text(server, all[w], recipe) + '\n';
        for (const auto& cargo : all[w].cargoes)
            text += "       " + trf("%s (%s): %.1f t", works_cargo_text(server, cargo).c_str(), cargo.id.c_str(), cargo.mass / 1000.0) + '\n';
    }
    return text;
}

} // namespace

std::string reset_industry(GameServer& server, ServerRoute& route) {
    auto& stats = server.industry();
    std::string kept;
    if (!stats.players().empty()) {
        const auto stem = "statistics-" + local_time_text("%Y-%m-%d_%H-%M-%S");
        if (const auto problem = write_industry(server, route, stem); !problem.empty()) return std::string(tr("error: ")) + problem;
        kept = shown_path(route.industry_folder() / (stem + ".csv"));
    }
    stats.clear(local_time_text("%Y-%m-%d %H:%M"));
    if (const auto problem = save_industry(server, route); !problem.empty()) return std::string(tr("error: ")) + problem;
    return kept.empty() ? std::string(tr("industry statistics: counted anew"))
                        : trf("industry statistics: counted anew; the old ones kept in %s", kept.c_str());
}

std::string industry_text(const GameServer& server) {
    const auto& stats = server.industry();
    std::ostringstream out;
    out << trf("industry since %s:", stats.since().c_str()) << '\n';
    if (stats.players().empty()) {
        out << tr("  nothing loaded, unloaded or run yet") << '\n';
        return out.str();
    }
    const auto line = [&](const std::string& who, const IndustryRecord& r) {
        out << trf("  %s: loaded %.1f t (%u cars), unloaded %.1f t (%u cars), loaded cars moved %u, %.1f tonne-km", who.c_str(),
                   r.loaded_kg / 1000.0, r.cars_loaded, r.unloaded_kg / 1000.0, r.cars_unloaded, r.cars_moved, r.tonne_km)
            << '\n';
    };
    for (const auto& [nick, r] : stats.players()) line(nick, r);
    const auto sum = stats.total();
    line(tr("Total"), sum);
    for (const auto& [cargo, mass] : sum.cargo) {
        out << trf("  %s: loaded %.1f t, unloaded %.1f t", server.cargo_name(cargo).c_str(), mass.loaded_kg / 1000.0, mass.unloaded_kg / 1000.0)
            << '\n';
    }
    return out.str();
}

// "destination …": where the cars go to be worked (docs/server.md).
static std::string destination_command(GameServer& server, const std::vector<std::string>& words) {
    using industry::Action;
    std::ostringstream out;
    const auto places = server.work_places();
    if (places.empty()) return tr("the route has no places where cars are loaded or unloaded");
    const auto with_purpose = [](std::string text, const std::string& purpose) { return purpose.empty() ? text : text + " (" + purpose + ")"; };
    if (words.size() < 2) {
        for (const auto& p : places) {
            out << "  " << p.number << ' ' << with_purpose(ui::work_place_text(p.name, p.tracks), p.purpose) << ": "
                << (p.exit ? tr("a way off the map") : p.loads && p.unloads ? tr("loads and unloads") : p.loads ? tr("loads") : tr("unloads"));
            if (p.going != 0) out << "; " << trf("cars going: %u", static_cast<unsigned>(p.going));
            out << '\n';
        }
        return out.str();
    }
    const auto train = number_of(words[1]);
    if (!train) return "usage: destination [<train> [car <n>] [<place>|none|auto]]";
    std::size_t at = 2;
    std::optional<std::uint32_t> car;
    if (words.size() > 3 && lower(words[2]) == "car") {
        const auto n = number_of(words[3]);
        if (!n || *n == 0) return "usage: destination <train> car <n> <place>|none|auto";
        car = *n - 1;
        at = 4;
    }
    const auto trains = server.trains();
    const auto its = std::find_if(trains.begin(), trains.end(), [&](const TrainSummary& t) { return t.id == *train; });
    if (its == trains.end()) return std::string(tr("error: ")) + trf("no train %u", static_cast<unsigned>(*train));
    if (car && *car >= its->cars)
        return std::string(tr("error: ")) + trf("train %u has no car %u", static_cast<unsigned>(*train), static_cast<unsigned>(*car + 1));
    const auto suiting = server.places_for_cars(*train, car);
    if (words.size() <= at) {
        const auto going = server.cars_going(*train, car);
        for (const auto& g : going)
            out << "  " << ui::cars_destination_text(static_cast<int>(g.action), g.name, g.tracks) << ": " << trf("cars: %u", static_cast<unsigned>(g.cars))
                << (g.by_hand ? tr(", by hand") : "") << '\n';
        if (going.empty()) out << "  " << tr("no destination") << '\n';
        if (!suiting.empty()) out << tr("the places that suit:") << '\n';
        for (const auto& p : suiting) {
            out << "  " << p.number << ' ' << with_purpose(ui::cars_destination_text(static_cast<int>(p.action), p.name, p.tracks), p.purpose)
                << trf(", %.1f km", p.distance / 1000.0) << ", " << trf("cars: %u", static_cast<unsigned>(p.cars))
                << (p.fit == industry::Fit::other ? tr(", named for another cargo") : "") << '\n';
        }
        return out.str();
    }
    const auto what = lower(words[at]);
    GameServer::DestinationOrder order{.car = car};
    if (what == "none") {
        order.what = GameServer::DestinationOrder::What::nowhere;
    } else if (what == "auto") {
        order.what = GameServer::DestinationOrder::What::by_itself;
    } else {
        const auto number = number_of(what);
        const auto named = std::find_if(places.begin(), places.end(), [&](const RoutePlace& p) { return number && p.number == *number; });
        if (named == places.end()) return std::string(tr("error: ")) + trf("no place \"%s\" on the route", words[at].c_str());
        // What the cars need there; one that does neither: told so by the order.
        const auto it = std::find_if(suiting.begin(), suiting.end(), [&](const PlaceForCars& p) { return p.number == *number; });
        order.place = named->key;
        order.action = it != suiting.end() ? it->action : named->exit ? Action::leave : named->loads ? Action::load : Action::unload;
    }
    std::string error;
    const auto done_to = server.order_destination(*train, order, tr("the server's console"), error);
    if (done_to == 0) return std::string(tr("error: ")) + error;
    return trf("train %u: the destination changed, cars: %u", static_cast<unsigned>(*train), static_cast<unsigned>(done_to));
}

void keep_previous_autosave(ServerRoute& route) {
    std::error_code error;
    const auto last = placement_file(route, autosave_name);
    if (!std::filesystem::exists(last, error)) return;
    std::filesystem::rename(last, placement_file(route, autosave_previous_name), error);
}

std::optional<std::string> placement_text(ServerRoute& route, const std::string& name) {
    if (!net::placement_name_ok(name)) return std::nullopt;
    std::ifstream in(placement_file(route, name), std::ios::binary);
    if (!in) return std::nullopt;
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::size_t clear_trains(GameServer& server) {
    std::string error;
    std::size_t removed = 0;
    for (const auto& t : server.trains()) removed += server.remove_train(t.id, error) ? 1 : 0;
    return removed;
}

std::string load_placement(GameServer& server, ServerRoute& route, const std::string& name, const bool add) {
    if (!net::placement_name_ok(name)) return std::string(tr("error: ")) + tr("a placement's name: letters, digits, spaces");
    const auto text = placement_text(route, name);
    if (!text) return std::string(tr("error: ")) + trf("no placement %s", name.c_str());
    std::string error;
    const auto placement = net::parse_placement(*text, error);
    if (!error.empty()) return std::string(tr("error: ")) + name + ": " + error;
    if (!net::placement_route_fits(placement.route, route.folder()))
        return std::string(tr("error: ")) + trf("%s is a placement of route %s", name.c_str(), placement.route.c_str());
    std::vector<std::string> missing;
    const auto saved = placement_resolved(route, placement, name, missing);
    const std::size_t removed = add ? 0 : clear_trains(server);
    std::size_t put = 0;
    std::string problems;
    for (const auto& m : missing) problems += "\n  " + m;
    for (const auto& t : saved) {
        const auto answer = place_back(server, route, t, nullptr);
        if (is_error_answer(answer)) problems += "\n  №" + std::to_string(t.number) + (t.from.empty() ? "" : " (" + t.from + ")") + ": " + answer;
        else ++put;
    }
    std::string result = trf("placement %s: %zu of %zu trains put", name.c_str(), put, saved.size());
    if (!add) result += trf(" (%zu removed first)", removed);
    return result + problems;
}

std::vector<std::string> placement_names(ServerRoute& route) {
    std::vector<std::string> names;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(route.placements_folder(), error)) {
        if (!entry.is_regular_file(error) || entry.path().extension() != ".placement") continue;
        const auto stem = entry.path().stem().u8string();
        names.emplace_back(stem.begin(), stem.end());
    }
    std::sort(names.begin(), names.end());
    return names;
}

std::vector<std::string> command_words(const std::string_view line) {
    std::vector<std::string> words;
    std::string word;
    bool quoted = false, any = false;
    for (const char c : line) {
        if (c == '"') {
            quoted = !quoted;
            any = true;
        } else if (!quoted && (c == ' ' || c == '\t' || c == '\r' || c == '\n')) {
            if (any) words.push_back(std::move(word));
            word.clear();
            any = false;
        } else {
            word.push_back(c);
            any = true;
        }
    }
    if (any) words.push_back(std::move(word));
    return words;
}

std::optional<double> parse_time_of_day(const std::string_view text) {
    std::uint32_t parts[3]{};
    std::size_t count = 0;
    std::size_t from = 0;
    while (count < 3) {
        const auto colon = text.find(':', from);
        const auto piece = text.substr(from, colon == std::string_view::npos ? std::string_view::npos : colon - from);
        const auto value = number_of(piece);
        if (!value) return std::nullopt;
        parts[count++] = *value;
        if (colon == std::string_view::npos) break;
        from = colon + 1;
    }
    if (count < 2 || parts[0] > 23 || parts[1] > 59 || parts[2] > 59) return std::nullopt;
    return parts[0] * 3600.0 + parts[1] * 60.0 + parts[2];
}

std::optional<std::uint8_t> parse_season(const std::string_view text) {
    const auto t = lower(text);
    if (t == "0" || t == "spring") return 0;
    if (t == "1" || t == "summer") return 1;
    if (t == "2" || t == "autumn") return 2;
    if (t == "3" || t == "winter") return 3;
    return std::nullopt;
}

std::optional<std::uint8_t> parse_weather(const std::string_view text) {
    const auto t = lower(text);
    if (t == "0" || t == "clear") return 0;
    if (t == "1" || t == "snow") return 1;
    if (t == "2" || t == "rain") return 2;
    if (t == "3" || t == "storm") return 3;
    return std::nullopt;
}

std::optional<std::pair<std::uint8_t, float>> parse_precipitation(const std::string_view text) {
    const auto t = lower(text);
    if (t == "weather" || t == "0") return std::pair{std::uint8_t{0}, 1.0f};
    if (t == "drizzle") return std::pair{std::uint8_t{1}, 1.0f};
    if (t == "rain") return std::pair{std::uint8_t{2}, 1.0f};
    if (t == "downpour") return std::pair{std::uint8_t{3}, 1.0f};
    if (t == "blizzard") return std::pair{std::uint8_t{5}, 1.0f};
    std::string number(t);
    std::replace(number.begin(), number.end(), ',', '.');
    char* end = nullptr;
    const float amount = std::strtof(number.c_str(), &end);
    if (number.empty() || end != number.c_str() + number.size() || !(amount >= 0.1f && amount <= 3.0f)) return std::nullopt;
    return std::pair{std::uint8_t{4}, amount};
}

std::optional<float> parse_bearing(const std::string_view text) {
    static constexpr const char* latin[] = {"n", "ne", "e", "se", "s", "sw", "w", "nw"};
    static constexpr const char* cyrillic[] = {"с", "св", "в", "юв", "ю", "юз", "з", "сз"};
    const auto t = lower(text);
    for (int i = 0; i < 8; ++i) {
        if (t == latin[i] || t == lower(cyrillic[i])) return 45.0f * static_cast<float>(i);
    }
    std::string number(t);
    std::replace(number.begin(), number.end(), ',', '.');
    char* end = nullptr;
    const float degrees = std::strtof(number.c_str(), &end);
    if (number.empty() || end != number.c_str() + number.size() || !std::isfinite(degrees)) return std::nullopt;
    return std::fmod(std::fmod(degrees, 360.0f) + 360.0f, 360.0f);
}

std::string weather_strength_text(const net::OpenrtsWeatherEffects& effects) {
    // The players' names of the strengths (their "Rain and snow strength").
    static constexpr const char* names[] = {"as the weather", "drizzle", "rain##strength", "downpour", "my own##strength", "blizzard"};
    if (effects.strength == 4) return trf("own, %.2f", effects.amount);
    std::string text = tr(names[effects.strength < 6 ? effects.strength : 0]);
    if (const auto id = text.find("##"); id != std::string::npos) text.resize(id);
    return text;
}

std::string wind_text(const net::OpenrtsWeatherEffects& effects) {
    if (!effects.wind) return tr("the route's environment's");
    if (effects.wind_speed < 0.5f) return tr("calm");
    // Where it blows from, of eight points.
    static constexpr const char* points[] = {"northerly (from the north)", "north-easterly (from the north-east)", "easterly (from the east)",
                                             "south-easterly (from the south-east)", "southerly (from the south)",
                                             "south-westerly (from the south-west)", "westerly (from the west)",
                                             "north-westerly (from the north-west)"};
    const int point = static_cast<int>(std::lround(effects.wind_from / 45.0f)) % 8;
    return trf("%s, %.0f m/s (from %.0f°)", tr(points[point < 0 ? point + 8 : point]), effects.wind_speed, effects.wind_from);
}

std::u16string game_description(const std::string_view route_id, const std::uint8_t season) {
    static const char16_t* const seasons[] = {u"Весна", u"Лето", u"Осень", u"Зима"};
    return u"Маршрут: " + net::from_utf8(route_id) + u"\r\nСезон: " + (season < 4 ? seasons[season] : u"Лето");
}

static std::string run_command_unchecked(GameServer& server, ServerRoute& route, const std::string_view line, bool& quit);

// A command that throws (a bad argument, a slip in the code) answers with an
// error instead of ending the server for every player: commands come from
// remote consoles too (review of 2026-11-29).
std::string route_cancelled_text(const GameServer& server, const std::uint32_t train) {
    const auto routes = server.releasing_routes();
    for (const auto& r : routes) {
        if (r.train != train || r.quick) continue;
        std::string junctions;
        for (const auto j : r.junctions) junctions += (junctions.empty() ? "" : ", ") + std::to_string(j);
        if (junctions.empty()) junctions = "-";
        return trf("train %u's route cancelled, its signals closed; the train approaches: junctions %s held %.0f s more",
                   static_cast<unsigned>(train), junctions.c_str(), r.left);
    }
    for (const auto& r : routes) {
        if (r.train == train && r.quick) return trf("train %u's route cancelled: its junctions free in %.0f s", static_cast<unsigned>(train), r.left);
    }
    return trf("train %u's route freed", static_cast<unsigned>(train));
}

bool is_error_answer(const std::string_view answer) {
    return answer.starts_with("error") || answer.starts_with(std::string_view(ui::tr("error: ")));
}

std::string run_command(GameServer& server, ServerRoute& route, const std::string_view line, bool& quit) {
    try {
        return run_command_unchecked(server, route, line, quit);
    } catch (const std::exception& e) {
        return std::string(tr("error: ")) + trf("the command failed: %s", e.what());
    } catch (...) {
        return std::string(tr("error: ")) + tr("the command failed");
    }
}

static std::string run_command_unchecked(GameServer& server, ServerRoute& route, const std::string_view line, bool& quit) {
    const auto words = command_words(line);
    if (words.empty()) return {};
    const auto command = lower(words[0]);
    const auto arg = [&](const std::size_t i) -> std::string_view { return i < words.size() ? std::string_view(words[i]) : std::string_view{}; };
    std::string error;
    const auto done = [&](const bool ok, const std::string& what) { return ok ? what : std::string(tr("error: ")) + error; };
    std::ostringstream out;

    if (command == "help" || command == "?") return ui::ui_language() == ui::UiLanguage::russian ? help_text_ru : help_text;
    if (command == "quit" || command == "exit") {
        quit = true;
        return tr("stopping");
    }
    if (command == "status") {
        std::size_t connected = 0, playing = 0;
        for (const auto& u : server.users()) {
            connected += u.connected ? 1 : 0;
            playing += u.playing ? 1 : 0;
        }
        out << trf("route %s (%s), time %s", route.folder().c_str(), route.route_id().c_str(), time_text(server.time_of_day()).c_str())
            << (server.paused() ? tr(", paused") : "") << (server.admits() ? "" : tr(", no new players"))
            << trf("; players: %zu connected, %zu playing; trains: %zu", connected, playing, server.trains().size());
        return out.str();
    }
    if (command == "users") {
        const auto users = server.users();
        if (users.empty()) return tr("no players yet");
        for (const auto& u : users) {
            out << u.id << " " << u.nick << (u.console ? tr(" (dispatcher)") : "")
                << (u.connected ? (u.playing ? tr(" playing") : tr(" in the menu")) : tr(" away")) << tr(" from ") << u.address;
            if (!u.trains.empty()) {
                out << tr("; trains");
                for (const auto t : u.trains) out << ' ' << t;
            }
            if (!u.owns.empty()) {
                out << tr("; owns with others");
                for (const auto t : u.owns) out << ' ' << t;
            }
            if (u.helping)
                out << (std::find(u.owns.begin(), u.owns.end(), u.helping) != u.owns.end() ? tr("; at the controls of train ") : tr("; helps on train "))
                    << u.helping;
            if (u.asking) out << tr("; asks to help on train ") << u.asking;
            if (u.openrts) out << "; openRTS";
            if (!u.where.empty()) out << "; " << u.where;
            out << '\n';
        }
        return out.str();
    }
    if (command == "trains") {
        const auto trains = server.trains();
        if (trains.empty()) return tr("no trains");
        for (const auto& t : trains) {
            out << t.id << " №" << t.number << ' ' << kind_name(t.kind) << trf(", %zu cars", t.cars);
            if (!t.owner.empty()) out << ", " << t.owner;
            if (t.by_server) out << tr(", run by the server");
            if (!t.owners.empty()) {
                out << tr(" (owners");
                for (const auto& o : t.owners) out << ' ' << o;
                out << ')';
            }
            out << (t.stands ? tr(", stands") : "") << (t.rear_first ? tr(", runs rear first") : "") << (t.placed ? "" : tr(", off the server's track"));
            if (const auto h = server.head_of(t.id)) {
                out << tr(", head ") << (h->head_at_rear ? (*h->head_at_rear ? tr("at its last car") : tr("at its first car")) : tr("unknown"))
                    << (h->head_by_dispatcher ? tr(" (set)") : "");
                if (h->backing_set) out << (*h->backing_set ? tr(", set to back") : tr(", set head first"));
                if (h->motion == 1) out << tr(", runs head first");
                if (h->motion == 2) out << tr(", backs");
            }
            if (t.route_junctions) out << trf(", route holds %zu junctions", t.route_junctions);
            if (!t.where.empty()) out << ", " << t.where << trf(", %.1f km/h", t.speed * 3.6);
            out << '\n';
        }
        return out.str();
    }
    if (command == "paths") {
        const auto filter = lower(arg(1));
        for (const auto& p : route.paths()) {
            if (!filter.empty() && lower(p.file).find(filter) == std::string::npos && lower(p.name).find(filter) == std::string::npos) continue;
            out << p.file << (p.name.empty() ? "" : "  (" + p.name + ")") << '\n';
        }
        return out.str().empty() ? tr("no paths") : out.str();
    }
    if (command == "consists") {
        const auto filter = lower(arg(1));
        for (const auto& name : route.consist_names()) {
            if (filter.empty() || lower(name).find(filter) != std::string::npos) out << name << '\n';
        }
        return out.str().empty() ? tr("no consists") : out.str();
    }
    if (command == "add") {
        if (words.size() < 3) return "usage: add \"<consist>\" <path> [number]";
        auto number = server.free_number();
        if (words.size() > 3) {
            const auto given = number_of(arg(3));
            if (!given) return std::string(tr("error: ")) + tr("the number is a whole number");
            number = *given;
        }
        auto train = train_on_path(route, arg(1), arg(2), number, error);
        if (!train) return std::string(tr("error: ")) + error;
        const auto id = server.add_train(std::move(*train), error);
        return done(id.has_value(), id ? trf("train %u (№%u) stands at the start of %s", static_cast<unsigned>(*id), static_cast<unsigned>(number),
                                             std::string(arg(2)).c_str())
                                       : std::string());
    }
    if (command == "place") {
        const auto node = number_of(arg(2));
        double offset = 0.0;
        const std::string offset_text(arg(3));
        char* end = nullptr;
        if (!offset_text.empty()) offset = std::strtod(offset_text.c_str(), &end);
        const auto way = lower(arg(4));
        if (words.size() < 5 || !node || !end || *end != 0 || (way != "forward" && way != "back")) {
            return "usage: place \"<consist>\" <node> <offset> <forward|back> [number]";
        }
        auto number = server.free_number();
        if (words.size() > 5) {
            const auto given = number_of(arg(5));
            if (!given) return std::string(tr("error: ")) + tr("the number is a whole number");
            number = *given;
        }
        auto train = train_at(route, arg(1), {.node = *node, .offset = offset, .forward = way == "forward"}, number, error);
        if (!train) return std::string(tr("error: ")) + error;
        const auto id = server.add_train(std::move(*train), error);
        return done(id.has_value(), id ? trf("train %u (№%u) placed at node %u; give it to a player: assign %u <nick>", static_cast<unsigned>(*id),
                                             static_cast<unsigned>(number), static_cast<unsigned>(*node), static_cast<unsigned>(*id))
                                       : std::string());
    }
    if (command == "assign" || command == "unassign" || command == "remove") {
        const auto train = number_of(arg(1));
        if (!train) return "usage: " + command + " <train>" + (command == "assign" ? " <nick>" : "");
        if (command == "assign") {
            if (words.size() < 3) return "usage: assign <train> <nick>";
            return done(server.assign(*train, arg(2), error), trf("train %u is %s's", static_cast<unsigned>(*train), std::string(arg(2)).c_str()));
        }
        if (command == "unassign") return done(server.unassign(*train, error), trf("train %u is nobody's", static_cast<unsigned>(*train)));
        return done(server.remove_train(*train, error), trf("train %u removed", static_cast<unsigned>(*train)));
    }
    if (command == "kind") {
        const auto train = number_of(arg(1));
        const auto which = lower(arg(2));
        const std::optional<std::uint16_t> kind = which == "static"    ? std::optional<std::uint16_t>{0}
                                                : which == "player"  ? std::optional<std::uint16_t>{1}
                                                : which == "traffic" ? std::optional<std::uint16_t>{2}
                                                : which == "loose"   ? std::optional<std::uint16_t>{3}
                                                                     : std::nullopt;
        if (!train || !kind) return "usage: kind <train> static|player|traffic|loose";
        return done(server.set_kind(*train, *kind, error), trf("train %u is %s now", static_cast<unsigned>(*train), std::string(arg(2)).c_str()));
    }
    // A TRAFFIC train the server drives (RTS's ДСП menu for it).
    if (command == "traffic") {
        const auto train = number_of(arg(1));
        const auto what = lower(arg(2));
        const auto n = static_cast<unsigned>(train.value_or(0));
        if (train && what == "go") return done(server.traffic_go(n, true, error), trf("train %u goes", n));
        if (train && what == "stop") return done(server.traffic_go(n, false, error), trf("train %u stops", n));
        if (train && what == "turn") return done(server.traffic_turn(n, error), trf("train %u goes the other way next", n));
        if (train && what == "couple" && (lower(arg(3)) == "on" || lower(arg(3)) == "off")) {
            const bool on = lower(arg(3)) == "on";
            return done(server.traffic_couple(n, on, error),
                        on ? trf("train %u couples to cars standing on its way", n) : trf("train %u stops short of cars on its way", n));
        }
        if (train && what == "speed" && words.size() >= 4) {
            const auto value = [&](const std::size_t i) -> std::optional<float> {
                if (words.size() <= i) return 0.0f;
                const std::string text(arg(i));
                char* end = nullptr;
                const float v = std::strtof(text.c_str(), &end);
                if (end == text.c_str() || *end != 0) return std::nullopt;
                return v;
            };
            const auto kmh = value(3), up = value(4), down = value(5);
            if (kmh && up && down)
                return done(server.traffic_speed(n, *kmh / 3.6f, *up, *down, error),
                            *kmh > 0.0f ? trf("train %u: top speed %.0f km/h", n, static_cast<double>(*kmh)) : trf("train %u: its own top speed", n));
        }
        return "usage: traffic <train> go|stop|turn | speed <km/h> [<up m/s2> [<down m/s2>]] | couple on|off";
    }
    // A train's head and its way, apart (2026-11-29; RTS's ТЧД "Голова сзади").
    if (command == "head") {
        const auto train = number_of(arg(1));
        const auto which = lower(arg(2));
        if (!train || (which != "first" && which != "last" && which != "cab")) return "usage: head <train> first|last|cab";
        const std::optional<bool> rear = which == "cab" ? std::nullopt : std::optional<bool>{which == "last"};
        return done(server.set_head(*train, rear, error), trf("train %u's head: %s", static_cast<unsigned>(*train), std::string(arg(2)).c_str()));
    }
    if (command == "way") {
        const auto train = number_of(arg(1));
        const auto which = lower(arg(2));
        if (!train || (which != "ahead" && which != "back" && which != "auto")) return "usage: way <train> ahead|back|auto";
        const std::optional<bool> backing = which == "auto" ? std::nullopt : std::optional<bool>{which == "back"};
        return done(server.set_way(*train, backing, error), trf("train %u's way: %s", static_cast<unsigned>(*train), std::string(arg(2)).c_str()));
    }
    // Placements: every train on the track saved, and put back.
    if (command == "placement") {
        const auto what = lower(arg(1));
        if (what == "save" && words.size() >= 3) return save_placement(server, route, std::string(arg(2)));
        if (what == "load" && words.size() >= 3) return load_placement(server, route, std::string(arg(2)), lower(arg(3)) == "add");
        // The list as "placements:" and a name a line (a console reads it).
        if (what == "list" || words.size() == 1) {
            out << "placements:\n";
            for (const auto& name : placement_names(route)) out << name << '\n';
            return out.str();
        }
        // A placement's file as it is (a console keeps it, puts its trains
        // it picks); none named: the trains on the track now.
        // With the trains of the placements it includes (`from` theirs),
        // its includes listed: what a console shows (it puts trains one by
        // one; a copy kept there is written without them).
        if (what == "get") {
            if (words.size() < 3) return net::write_placement(net::Placement{.route = route.folder(), .trains = standing_placement(server)});
            const auto name = std::string(arg(2));
            auto placement = placement_file_read(route, name, error);
            if (!placement) return std::string(tr("error: ")) + error;
            std::vector<std::string> problems;
            placement->trains = placement_resolved(route, *placement, name, problems);
            return net::write_placement(*placement);
        }
        if ((what == "include" || what == "exclude") && words.size() >= 4) {
            return placement_include(route, std::string(arg(2)), std::string(arg(3)), what == "include");
        }
        // A console's placement sent here in parts (placement_upload_commands),
        // written when the last part comes.
        if (what == "upload" && words.size() >= 5) {
            static std::map<std::string, std::vector<std::string>> parts_of;
            const auto name = std::string(arg(2));
            const auto part = number_of(arg(3));
            const auto parts = number_of(arg(4));
            if (!net::placement_name_ok(name)) return std::string(tr("error: ")) + tr("a placement's name: letters, digits, spaces");
            if (!part || !parts || *part == 0 || *part > *parts || *parts > 4096)
                return std::string(tr("error: ")) + trf("placement upload: a part %s of %s", std::string(arg(3)).c_str(), std::string(arg(4)).c_str());
            auto& got = parts_of[name];
            if (*part == 1) got.assign(*parts, {});
            if (got.size() != *parts) return std::string(tr("error: ")) + trf("placement upload %s: its first part did not come", name.c_str());
            got[*part - 1] = words.size() > 5 ? words[5] : std::string();
            if (*part != *parts) return {};
            std::string joined;
            for (const auto& p : got) joined += p;
            parts_of.erase(name);
            const auto text = net::placement_from_line(joined);
            auto placement = net::parse_placement(text, error);
            if (!error.empty()) return std::string(tr("error: ")) + name + ": " + error;
            if (!net::placement_route_fits(placement.route, route.folder()))
                return std::string(tr("error: ")) + trf("%s is a placement of route %s", name.c_str(), placement.route.c_str());
            if (placement.route.empty()) placement.route = route.folder();
            if (auto written = placement_file_write(route, name, placement); !written.empty()) return written;
            return trf("placement %s saved here: %zu trains, %zu included", name.c_str(), placement.trains.size(), placement.includes.size());
        }
        if (what == "clear") return trf("%zu trains removed", clear_trains(server));
        if (what == "delete" && words.size() >= 3) {
            const auto name = std::string(arg(2));
            if (!net::placement_name_ok(name)) return std::string(tr("error: ")) + tr("a placement's name: letters, digits, spaces");
            std::error_code fs_error;
            return std::filesystem::remove(placement_file(route, name), fs_error) ? trf("placement %s deleted", name.c_str())
                                                                                   : std::string(tr("error: ")) + trf("no placement %s", name.c_str());
        }
        return "usage: placement save|load|delete|get <name> | placement load <name> add | placement include|exclude <name> <other> | placement get | list | clear";
    }
    // A standing train put again: elsewhere, or with chocks (2026-11-21).
    if (command == "move") {
        const auto train = number_of(arg(1));
        const auto node = number_of(arg(2));
        char* end = nullptr;
        const auto offset_text = std::string(arg(3));
        const double offset = std::strtod(offset_text.c_str(), &end);
        if (!train || !node || offset_text.empty() || end == offset_text.c_str() || words.size() < 5) return "usage: move <train> <node> <offset> <0|1>";
        return replace_train(server, route, *train, simulation::TrackLocation{*node, offset, arg(4) != "0"}, std::nullopt);
    }
    // The packet dump (packet_dump.hpp, 2026-12-12): a name only, in the
    // dumps' folder (a dispatcher's console writes nowhere else).
    if (command == "packets") {
        auto* dump = server.packet_dump();
        if (!dump) return std::string(tr("error: ")) + tr("this server writes no packet dump");
        const auto what = lower(arg(1));
        const auto megabytes = [&] { return static_cast<double>(dump->bytes()) / (1024.0 * 1024.0); };
        if (what == "on") {
            std::filesystem::path file;
            if (!arg(2).empty()) {
                const auto name = core::utf8_path(arg(2)).filename();
                if (name.empty() || name == u8"." || name == u8"..") return "usage: packets on [<name>]";
                file = dump->folder() / name;
                if (!file.has_extension()) file += u8".mpdump";
            }
            std::string dump_error;
            if (!dump->start(file, dump_error)) return std::string(tr("error: ")) + dump_error;
            const auto told = trf("packet dump: writing %s", core::path_text(dump->file()).c_str());
            server.log_line(told);
            return told;
        }
        if (what == "off") {
            if (!dump->active()) return tr("no packet dump is being written");
            const double mb = megabytes();
            const auto frames = dump->frames();
            dump->stop(tr("stopped by a command"));
            const auto told = trf("packet dump stopped: %s, %.1f MB, %llu packages", core::path_text(dump->file()).c_str(), mb,
                                  static_cast<unsigned long long>(frames));
            server.log_line(told);
            return told;
        }
        if (what.empty()) {
            if (!dump->active()) return tr("no packet dump is being written (packets on)");
            return trf("packet dump: writing %s, %.1f MB, %llu packages", core::path_text(dump->file()).c_str(), megabytes(),
                       static_cast<unsigned long long>(dump->frames()));
        }
        return "usage: packets [on [<name>] | off]";
    }
    // A train lifted off the track and put again later (2026-12-12).
    if (command == "lift") {
        const auto train = number_of(arg(1));
        if (!train) return "usage: lift <train>";
        return lift_train(server, route, *train);
    }
    if (command == "lifted") {
        const auto what = lower(arg(1));
        if (what.empty()) return lifted_list(route);
        if (what == "get") return lifted_for_console(route);
        const auto key = number_of(arg(2));
        if (what == "forget" && key) return forget_lifted(server, route, *key);
        if (what == "put" && key) {
            if (words.size() < 4) return put_lifted(server, route, *key, std::nullopt);
            const auto node = number_of(arg(3));
            char* end = nullptr;
            const auto offset_text = std::string(arg(4));
            const double offset = std::strtod(offset_text.c_str(), &end);
            if (!node || offset_text.empty() || end == offset_text.c_str() || words.size() < 6) return "usage: lifted put <key> [<node> <offset> <0|1>]";
            return put_lifted(server, route, *key, simulation::TrackLocation{*node, offset, arg(5) != "0"});
        }
        return "usage: lifted | lifted get | lifted put <key> [<node> <offset> <0|1>] | lifted forget <key>";
    }
    if (command == "chocks") {
        const auto train = number_of(arg(1));
        const auto which = lower(arg(2));
        const std::optional<std::uint8_t> mask = which == "none" ? std::optional<std::uint8_t>{0}
                                               : which == "head" ? std::optional<std::uint8_t>{1}
                                               : which == "tail" ? std::optional<std::uint8_t>{2}
                                               : which == "both" ? std::optional<std::uint8_t>{3}
                                                                 : std::nullopt;
        if (!train || !mask) return "usage: chocks <train> none|head|tail|both";
        return replace_train(server, route, *train, std::nullopt, mask);
    }
    // A train's kept state dropped, started anew as chosen (testers
    // 2026-12-21): "resetstate", not "reset" ("industry reset" is another).
    if (command == "resetstate") {
        const auto train = number_of(arg(1));
        const auto which = lower(arg(2));
        const std::optional<std::uint8_t> state = which == "cold"      ? std::optional<std::uint8_t>{0}
                                                : which == "on"      ? std::optional<std::uint8_t>{1}
                                                : which == "running" ? std::optional<std::uint8_t>{2}
                                                                     : std::nullopt;
        if (!train || !state) return "usage: resetstate <train> cold|on|running";
        return reset_train_state(server, route, *train, *state);
    }
    // Its category, the speed limits it obeys (testers 2026-12-21): set by
    // hand, or "auto": by its number and cars again.
    if (command == "category") {
        const auto train = number_of(arg(1));
        const auto which = lower(arg(2));
        const bool automatic = which == "auto";
        const std::optional<std::uint16_t> subtype = which == "passenger" ? std::optional<std::uint16_t>{1}
                                                   : which == "freight" ? std::optional<std::uint16_t>{2}
                                                   : which == "other"   ? std::optional<std::uint16_t>{0}
                                                                        : std::nullopt;
        if (!train || (!subtype && !automatic)) return "usage: category <train> passenger|freight|other|auto";
        return done(server.set_category(*train, subtype, error),
                    automatic ? trf("train %u: category by its number and cars", static_cast<unsigned>(*train))
                              : trf("train %u: category %s (set by hand)", static_cast<unsigned>(*train), tr(which.c_str())));
    }
    // The train form: its number, its name and its notes (one line here;
    // the console's form takes several).
    if (command == "number") {
        const auto train = number_of(arg(1));
        const auto number = number_of(arg(2));
        if (!train || !number) return "usage: number <train> <number>";
        return done(server.set_number(*train, *number, error), trf("train %u is №%u", static_cast<unsigned>(*train), static_cast<unsigned>(*number)));
    }
    if (command == "name" || command == "notes") {
        const auto train = number_of(arg(1));
        if (!train) return "usage: " + command + " <train> [text]";
        std::string text;
        for (std::size_t i = 2; i < words.size(); ++i) text += (i > 2 ? " " : "") + words[i];
        auto [name, notes] = server.names(*train);
        (command == "name" ? name : notes) = net::from_utf8(text);
        const auto n = static_cast<unsigned>(*train);
        const auto told = command == "name" ? (text.empty() ? trf("train %u's name cleared", n) : trf("train %u's name set", n))
                                            : (text.empty() ? trf("train %u's notes cleared", n) : trf("train %u's notes set", n));
        return done(server.set_names(*train, std::move(name), std::move(notes), error), told);
    }
    if (command == "couple") {
        const auto a = number_of(arg(1));
        const auto b = number_of(arg(2));
        if (!a || !b) return "usage: couple <train> <train>";
        return done(server.couple(*a, *b, error), trf("train %u took in train %u", static_cast<unsigned>(*a), static_cast<unsigned>(*b)));
    }
    if (command == "cut") {
        const auto train = number_of(arg(1));
        const auto car = number_of(arg(2));
        if (!train || !car) return "usage: cut <train> <car>";
        return done(server.cut(*train, *car, error), trf("train %u cut before car %u", static_cast<unsigned>(*train), static_cast<unsigned>(*car)));
    }
    // Who runs a train: the server (its physics and DLLs here) or its
    // player's client (docs/car-architecture.md step 5 part 6).
    if (command == "runby") {
        const auto train = number_of(arg(1));
        const auto who = arg(2);
        if (!train || (who != "server" && who != "client")) return "usage: runby <train> server|client";
        return done(server.run_by_server(*train, who == "server", error),
                    who == "server" ? trf("train %u run by the server", static_cast<unsigned>(*train))
                                    : trf("train %u run by the client", static_cast<unsigned>(*train)));
    }
    // A hand on a train the server runs: a switch of its cab to a state.
    if (command == "hand") {
        const auto train = number_of(arg(1));
        const auto control = number_of(arg(2));
        const auto state = number_of(arg(3));
        if (!train || !control || !state) return "usage: hand <train> <switch> <state>";
        return done(server.server_hand(*train, *control, *state, error),
                    trf("train %u: switch %u to %u", static_cast<unsigned>(*train), static_cast<unsigned>(*control), static_cast<unsigned>(*state)));
    }
    if (command == "say") {
        if (words.size() < 3) return "usage: say <nick|*> <text>";
        std::string text;
        for (std::size_t i = 2; i < words.size(); ++i) text += (i > 2 ? " " : "") + words[i];
        return done(server.message(arg(1), net::from_utf8(text), error), tr("sent"));
    }
    // The weather while it runs: one that stands, or the dynamic one (its
    // name shown in the interface language: text.cpp has them).
    if (command == "weather") {
        auto w = server.weather();
        static constexpr const char* names[] = {"clear", "snow", "rain", "thunderstorm"};
        if (words.size() < 2) {
            return w.dynamic ? trf("weather: dynamic, seed %llu, %d min run", static_cast<unsigned long long>(w.seed), static_cast<int>(w.clock / 60.0))
                             : trf("weather: %s", tr(names[w.weather < 4 ? w.weather : 0]));
        }
        if (lower(arg(1)) == "dynamic") {
            w.dynamic = 1;
            if (words.size() > 2) {
                if (const auto seed = number_of(arg(2))) w.seed = *seed;
            }
            server.set_weather(w);
            return trf("weather: dynamic, seed %llu", static_cast<unsigned long long>(w.seed));
        }
        const auto kind = parse_weather(arg(1));
        if (!kind) return "usage: weather [clear|snow|rain|storm|dynamic [seed]]";
        w.dynamic = 0;
        w.weather = *kind;
        server.set_weather(w);
        return trf("weather: %s", tr(names[*kind]));
    }
    // How hard the rain and snow fall, and the wind near the ground: the
    // server's for every openRTS player (openrts_weather_effects).
    if (command == "precipitation") {
        auto e = server.weather_effects();
        if (words.size() < 2) return trf("rain and snow strength: %s", weather_strength_text(e).c_str());
        const auto chosen = parse_precipitation(arg(1));
        if (!chosen) return "usage: precipitation [weather|drizzle|rain|downpour|blizzard|<0.1..3>]";
        e.strength = chosen->first;
        if (e.strength == 4) e.amount = chosen->second;
        server.set_weather_effects(e);
        return trf("rain and snow strength: %s", weather_strength_text(server.weather_effects()).c_str());
    }
    if (command == "wind") {
        auto e = server.weather_effects();
        if (words.size() < 2) return trf("wind: %s", wind_text(e).c_str());
        const auto first = lower(arg(1));
        if (first == "env" || first == "environment" || first == "route") {
            e.wind = 0;
        } else {
            std::string number(first);
            std::replace(number.begin(), number.end(), ',', '.');
            char* end = nullptr;
            const float speed = std::strtof(number.c_str(), &end);
            const auto from = words.size() > 2 ? parse_bearing(arg(2)) : std::optional<float>(e.wind_from);
            if (number.empty() || end != number.c_str() + number.size() || !(speed >= 0.0f && speed <= 40.0f) || !from)
                return "usage: wind [env | <0..40 m/s> [<from: degrees or n ne e se s sw w nw>]]";
            e.wind = 1;
            e.wind_speed = speed;
            e.wind_from = *from;
        }
        server.set_weather_effects(e);
        return trf("wind: %s", wind_text(server.weather_effects()).c_str());
    }
    if (command == "generate") {
        // generate [count] [any|passenger|freight|engines] [mass A-B] [length A-B] [at <text>] [nodepots] [anyline] [seed N]
        GenerateRules rules;
        const auto range = [](const std::string_view text, float& low, float& high) {
            const auto dash = text.find('-');
            const std::string a(text.substr(0, dash)), b(dash == std::string_view::npos ? std::string_view{} : text.substr(dash + 1));
            low = a.empty() ? 0.0f : static_cast<float>(std::atof(a.c_str()));
            high = b.empty() ? 0.0f : static_cast<float>(std::atof(b.c_str()));
        };
        for (std::size_t w = 1; w < words.size(); ++w) {
            const auto word = lower(std::string(arg(w)));
            if (const auto n = number_of(word); n && w == 1) rules.trains = (std::min)(*n, 500u);
            else if (word == "any") rules.kind = GenerateRules::Kind::any;
            else if (word == "passenger") rules.kind = GenerateRules::Kind::passenger;
            else if (word == "freight") rules.kind = GenerateRules::Kind::freight;
            else if (word == "engines") rules.kind = GenerateRules::Kind::engines;
            else if (word == "nodepots") rules.depots = false;
            else if (word == "anyline") rules.by_line = false;
            else if (word == "noengine") rules.engine = false;
            else if (word == "mass" && w + 1 < words.size()) range(arg(++w), rules.mass_min, rules.mass_max);
            else if (word == "length" && w + 1 < words.size()) range(arg(++w), rules.length_min, rules.length_max);
            else if (word == "at" && w + 1 < words.size()) rules.at = std::string(arg(++w));
            else if (word == "seed" && w + 1 < words.size()) rules.seed = number_of(arg(++w)).value_or(0);
            else return "usage: generate [count] [any|passenger|freight|engines] [mass A-B] [length A-B] [at <station>] [nodepots] [anyline] [noengine] [seed N]";
        }
        return generate_placement(server, route, rules);
    }
    if (command == "power") {
        if (!server.electrification()) return tr("the route has no electrosections (.electrotype and .electrodb)");
        const auto filter = lower(std::string(arg(1)));
        // The numbers as the stream writes them (its precision kept between
        // lines, as before); the words in the interface language.
        out << tr("substations:\n");
        for (const auto& s : server.power_substations()) {
            out << "  " << s.id << " " << s.name << " (" << s.type << "): " << (s.off ? tr("OFF") : tr("on")) << ", " << static_cast<int>(s.voltage)
                << tr(" V");
            if (s.voltage != s.file_voltage) out << tr(" (the route's ") << static_cast<int>(s.file_voltage) << ")";
            for (const auto& [phase, w] : s.load) {
                out << tr("; phase ") << phase << ": " << std::fixed << std::setprecision(2) << w / 1e6f << tr(" MW");
                if (s.voltage > 0.0f) out << " " << static_cast<int>(w / s.voltage) << tr(" A");
                out << std::defaultfloat;
            }
            if (s.rating > 0.0f) out << tr(" (rating ") << s.rating << tr(" MW)");
            out << '\n';
        }
        out << tr("electrosections:\n");
        for (const auto& s : server.power_sections()) {
            if (!filter.empty() && lower(s.name).find(filter) == std::string::npos) continue;
            out << "  " << s.id << " " << s.name << ": "
                << (s.told == -2 ? std::string(tr("OFF")) : s.type.empty() ? std::string(tr("no voltage")) : s.type)
                << (s.told >= 0 ? trf(", source %d", s.told) : s.told == -1 ? std::string(tr(", as the route has it")) : std::string());
            if (s.sources.size() > 1) {
                out << tr("; sources:");
                for (std::size_t k = 0; k < s.sources.size(); ++k)
                    out << (k ? "," : "") << " " << k << " " << s.sources[k].name << " (" << s.sources[k].type << tr(", phase ") << s.sources[k].phase << ")"
                        << (static_cast<int>(k) == s.current ? " *" : "");
            }
            out << '\n';
        }
        return out.str();
    }
    if (command == "substation") {
        const auto id = number_of(arg(1));
        const auto what = lower(std::string(arg(2)));
        if (!id || (what != "on" && what != "off" && what != "voltage")) return "usage: substation <id> on|off|voltage <V|file>";
        const auto subs = server.power_substations();
        const auto it = std::find_if(subs.begin(), subs.end(), [&](const auto& s) { return s.id == *id; });
        if (it == subs.end()) return std::string(tr("error: ")) + trf("no substation %u", static_cast<unsigned>(*id));
        float voltage = it->voltage == it->file_voltage ? 0.0f : it->voltage;
        bool off = it->off;
        if (what == "voltage") {
            const std::string value(arg(3));
            if (lower(value) == "file") {
                voltage = 0.0f;
            } else {
                char* end = nullptr;
                const double v = std::strtod(value.c_str(), &end);
                if (value.empty() || !end || *end != 0 || v <= 0.0 || v > 50000.0) return "usage: substation <id> voltage <V|file>";
                voltage = static_cast<float>(v);
            }
        } else {
            off = what == "off";
        }
        const int volts = static_cast<int>(voltage > 0.0f ? voltage : it->file_voltage);
        return done(server.set_substation(*id, off, voltage, error),
                    off ? trf("substation %u %s: off, %d V", static_cast<unsigned>(*id), it->name.c_str(), volts)
                        : trf("substation %u %s: on, %d V", static_cast<unsigned>(*id), it->name.c_str(), volts));
    }
    if (command == "section") {
        const auto id = number_of(arg(1));
        const auto value = lower(std::string(arg(3)));
        if (!id || lower(std::string(arg(2))) != "source" || value.empty()) return "usage: section <id> source <n|own|off>";
        int source = 0;
        if (value == "own") {
            source = -1;
        } else if (value == "off") {
            source = -2;
        } else if (const auto n = number_of(value)) {
            source = static_cast<int>(*n);
        } else {
            return "usage: section <id> source <n|own|off>";
        }
        const auto section = static_cast<unsigned>(*id);
        return done(server.set_section_source(*id, source, error),
                    source >= 0    ? trf("electrosection %u: source %d", section, source)
                    : source == -1 ? trf("electrosection %u: its own source", section)
                                   : trf("electrosection %u: off", section));
    }
    if (command == "industry") {
        if (lower(std::string(arg(1))) == "reset") return reset_industry(server, route);
        return industry_text(server);
    }
    if (command == "stores") return stores_command(server, route, words);
    if (command == "works") return works_command(server, route, words);
    if (command == "destination") return destination_command(server, words);
    if (command == "retarders") {
        const auto* retarders = route.network().retarders();
        if (!retarders) return tr("the route has no track retarders (.objectindex)");
        const auto filter = lower(std::string(arg(1)));
        for (const auto& r : retarders->retarders()) {
            if (!filter.empty() && lower(r.name).find(filter) == std::string::npos) continue;
            out << trf("  %u %s: %.0f..%.0f kN", r.id, r.name.c_str(), static_cast<double>(r.min_force) / 1000.0,
                       static_cast<double>(r.max_force) / 1000.0);
            for (std::size_t k = 0; k < r.count; ++k) {
                const auto& p = retarders->points()[r.first + k];
                out << (p.placed ? trf("; point %zu: %.0f %% (%.1f kN)", k, static_cast<double>(p.setting), static_cast<double>(p.force) / 1000.0)
                                 : trf("; point %zu: not on the track", k));
            }
            out << '\n';
        }
        return out.str();
    }
    if (command == "retarder") {
        const auto id = number_of(arg(1));
        const auto which = lower(std::string(arg(2)));
        const std::string percent(arg(3));
        constexpr const char* usage = "usage: retarder <id> <point|all> <percent>";
        if (!id || which.empty() || percent.empty()) return usage;
        int point = -1;
        if (which != "all") {
            const auto n = number_of(which);
            if (!n) return usage;
            point = static_cast<int>(*n);
        }
        char* end = nullptr;
        const float value = std::strtof(percent.c_str(), &end);
        if (end == percent.c_str()) return usage;
        const double shown = std::clamp(static_cast<double>(value), 0.0, 100.0);
        const auto retarder = static_cast<unsigned>(*id);
        return done(server.set_retarder(*id, point, value, error),
                    point < 0 ? trf("track retarder %u: every point %.0f %%", retarder, shown)
                              : trf("track retarder %u, point %d: %.0f %%", retarder, point, shown));
    }
    if (command == "pause" || command == "resume") {
        server.set_paused(command == "pause");
        return command == "pause" ? tr("paused") : tr("running");
    }
    if (command == "time") {
        if (words.size() < 2) return time_text(server.time_of_day());
        const auto seconds = parse_time_of_day(arg(1));
        if (!seconds) return "usage: time HH:MM[:SS]";
        server.set_time(*seconds);
        return trf("time %s", time_text(*seconds).c_str());
    }
    if (command == "speed") {
        if (words.size() < 2) return trf("clock x%d", static_cast<int>(server.clock_speed()));
        const auto value = number_of(arg(1));
        if (!value || *value < 1 || *value > 3600) return "usage: speed 1..3600";
        server.set_clock(static_cast<float>(*value), server.season());
        return trf("clock x%d", static_cast<int>(server.clock_speed()));
    }
    // The season typed in English, shown in the interface language (text.cpp
    // has the names).
    if (command == "season") {
        static constexpr const char* seasons[] = {"spring", "summer", "autumn", "winter"};
        if (words.size() < 2) return tr(seasons[(std::min)(server.season(), std::uint8_t{3})]);
        const auto wanted = lower(arg(1));
        for (std::uint8_t i = 0; i < 4; ++i) {
            if (wanted == seasons[i]) {
                server.set_clock(server.clock_speed(), i);
                return trf("season %s", tr(seasons[i]));
            }
        }
        return "usage: season spring|summer|autumn|winter";
    }
    if (command == "route") {
        // A route without a train (2026-12-03): from a signal by its name.
        if (lower(arg(1)) == "from") {
            auto kind = GameServer::RouteKind::train;
            std::size_t first = 2;
            if (lower(arg(2)) == "shunt" || lower(arg(2)) == "invite") {
                kind = lower(arg(2)) == "shunt" ? GameServer::RouteKind::shunting : GameServer::RouteKind::invitation;
                first = 3;
            }
            if (words.size() < first + 2) return "usage: route from [shunt|invite] <start> <signal> [signal...]";
            std::vector<std::vector<std::uint32_t>> named;
            for (std::size_t i = first; i < words.size(); ++i) {
                auto items = route.signal_items(words[i]);
                if (items.empty()) {
                    if (const auto item = number_of(words[i])) items.push_back(*item);
                }
                if (items.empty()) return std::string(tr("error: ")) + trf("no signal named %s (see: signals)", words[i].c_str());
                named.push_back(std::move(items));
            }
            const auto start = named.front();
            named.erase(named.begin());
            std::string result;
            const GameServer::RouteOrigin origin(server, tr("the server's console"));
            const auto number = server.set_free_route(start, named, kind, result);
            return number ? result : std::string(tr("error: ")) + result;
        }
        // The routes without a train; one cancelled.
        if (lower(arg(1)) == "free") {
            if (words.size() >= 4 && lower(arg(3)) == "cancel") {
                const auto number = number_of(arg(2));
                if (!number) return "usage: route free [<n> cancel]";
                std::string result;
                const bool ok = server.cancel_free_route(*number, result);
                return ok ? result : std::string(tr("error: ")) + result;
            }
            for (const auto& f : server.free_routes()) {
                const char* kind = f.kind == GameServer::RouteKind::shunting     ? tr("shunting order")
                                   : f.kind == GameServer::RouteKind::invitation ? tr("by the invitation signal")
                                                                                 : tr("train order");
                out << (f.train ? trf("%u: %s, %s, %.0f m, taken by train %u", f.number, f.label.c_str(), kind, f.leg.length(), f.train)
                                : trf("%u: %s, %s, %.0f m, no train yet", f.number, f.label.c_str(), kind, f.leg.length()))
                    << "\n";
            }
            return out.str().empty() ? tr("no routes without a train") : out.str();
        }
        const auto train = number_of(arg(1));
        if (!train || words.size() < 3) return "usage: route <train> [shunt|invite] <signal> [signal...] | route <train> cancel";
        if (lower(arg(2)) == "cancel") {
            const bool ok = server.cancel_route(*train, error);
            return done(ok, ok ? route_cancelled_text(server, *train) : std::string());
        }
        // Its kind: a train route, a shunting order, a reception by the
        // invitation signal.
        auto kind = GameServer::RouteKind::train;
        std::size_t first = 2;
        if (lower(arg(2)) == "shunt" || lower(arg(2)) == "invite") {
            kind = lower(arg(2)) == "shunt" ? GameServer::RouteKind::shunting : GameServer::RouteKind::invitation;
            first = 3;
            if (words.size() < 4) return "usage: route <train> [shunt|invite] <signal> [signal...] | route <train> cancel";
        }
        std::vector<std::vector<std::uint32_t>> stops;
        for (std::size_t i = first; i < words.size(); ++i) {
            auto items = route.signal_items(words[i]);
            if (items.empty()) {
                // A TDB item number given as it is.
                if (const auto item = number_of(words[i])) items.push_back(*item);
            }
            if (items.empty()) return std::string(tr("error: ")) + trf("no signal named %s (see: signals)", words[i].c_str());
            stops.push_back(std::move(items));
        }
        std::string result;
        const GameServer::RouteOrigin origin(server, tr("the server's console"));
        const bool ok = server.set_route(*train, stops, result, kind);
        return ok ? result : std::string(tr("error: ")) + result;
    }
    if (command == "stations") {
        const auto filter = lower(arg(1));
        for (const auto& [station, count] : route.station_routes().stations()) {
            if (!filter.empty() && lower(station).find(filter) == std::string::npos) continue;
            out << station << " (" << count << ")\n";
        }
        return out.str().empty() ? tr("no station routes") : out.str();
    }
    if (command == "next") {
        if (words.size() < 2) return "usage: next <train> [back]";
        const auto parsed = number_of(arg(1));
        if (!parsed) return "usage: next <train> [back]";
        const auto train = *parsed;
        const bool back = words.size() > 2 && lower(arg(2)) == "back";
        const auto from = server.next_from(train, back);
        if (!from) return std::string(tr("error: ")) + trf("train %u is not on the server's track", static_cast<unsigned>(train));
        const auto& routes = route.station_routes();
        const auto choices = routes.available(route.network(), from->at, 60000.0, from->behind);
        for (const auto& c : choices) {
            const auto& r = routes.routes()[c.route];
            const auto last = c.reverse ? r.start : r.end;
            out << r.data->id << "  " << r.data->station << ": " << r.data->name << (c.reverse ? tr(" (back: segment ... back)") : "");
            if (last) {
                const auto& point = routes.points()[*last];
                if (point.data->flags & point_flag::platform) out << " [П]";
                if (point.length > 0.0) out << trf(" %d m", static_cast<int>(point.length));
                if (point.data->flags & point_flag::wrong_way) out << tr(" (onto a wrong track)");
            }
            if (r.data->flags & route_flag::main_track) out << tr(" (main track)");
            if (c.distance > 50.0) out << trf(", in %d m", static_cast<int>(c.distance));
            if (const auto* leg = routes.leg_of(r, c.reverse))
                if (const auto by = server.route_stands(train, *leg); by != GameServer::StandsBy::nobody) out << ", " << ui::standing_route_words(static_cast<unsigned>(by));
            out << '\n';
        }
        // Those that stand set one after another ahead of it, as `segment` takes them.
        std::string standing;
        for (const auto& s : server.standing_chain(train, *from).routes) {
            const auto& r = routes.routes()[s.route];
            standing += (standing.empty() ? "" : ", ") + std::to_string(r.data->id) + (s.reverse ? " back" : "") + " (" + r.data->station + ": " + r.data->name + ")";
        }
        if (!standing.empty()) out << trf("set already one after another: %s", standing.c_str()) << '\n';
        out << (from->after ? trf("from the end of segment %u", static_cast<unsigned>(*from->after)) : std::string(tr("from the train")))
            << (back ? tr(", back") : "") << (from->rear_first ? tr(" (rear first: segment ... rear)") : "") << '\n';
        return out.str();
    }
    if (command == "routes") {
        if (words.size() < 2) return "usage: routes <station> [text]";
        // The station: its name, else the only one containing the text.
        const auto wanted = lower(arg(1));
        std::vector<std::string> found;
        for (const auto& [station, _] : route.station_routes().stations()) {
            if (lower(station) == wanted) {
                found = {station};
                break;
            }
            if (lower(station).find(wanted) != std::string::npos) found.push_back(station);
        }
        if (found.empty()) return std::string(tr("error: ")) + trf("no station %s (see: stations)", std::string(arg(1)).c_str());
        if (found.size() > 1) {
            std::string list;
            for (const auto& s : found) list += (list.empty() ? "" : ", ") + s;
            return std::string(tr("error: ")) + trf("several stations: %s", list.c_str());
        }
        const auto filter = lower(arg(2));
        const auto& routes = route.station_routes();
        for (const auto& r : routes.routes()) {
            if (r.data->station != found.front()) continue;
            if (!filter.empty() && lower(r.data->name).find(filter) == std::string::npos) continue;
            char flags[16];
            std::snprintf(flags, sizeof flags, "%x", r.data->flags);
            const bool forward = routes.path_of(r, false) != nullptr;
            const bool backward = routes.path_of(r, true) != nullptr;
            out << r.data->id << "  " << r.data->name << ": " << r.data->start << " -> " << r.data->end << trf(" (flags %s)", flags)
                << (forward ? "" : backward ? tr(" (laid only from its end)") : tr(" (its way is not laid)")) << '\n';
        }
        return out.str().empty() ? tr("no routes") : out.str();
    }
    if (command == "segments") {
        // The states as the console's panel shows them (text.cpp has them).
        const auto state_name = [](const unsigned state) -> const char* {
            switch (state) {
            case 0: return tr("waiting");
            case 1: return tr("set");
            case 2: return tr("set part of the way");
            case 3: return tr("the train on it");
            case 4: return tr("left");
            default: return "?";
            }
        };
        for (const auto& s : server.segments()) {
            out << s.id << trf("  train %u: ", static_cast<unsigned>(s.train)) << s.route << " " << s.name << " (" << s.station << ")"
                << (s.reverse ? tr(" from its end") : "") << (s.hold ? tr(", holds the next") : "") << (s.reversed ? tr(", rear first") : "")
                << trf(", priority %u: ", static_cast<unsigned>(s.priority)) << state_name(s.state)
                << trf(", %u of %zu junctions set, %d m\n", static_cast<unsigned>(s.thrown), s.junctions, static_cast<int>(s.length));
            if ((s.state == 0 || s.state == 2) && s.waits_kind != 0 && !s.waits.empty()) out << "    " << trf("waits: %s", s.waits.c_str()) << '\n';
        }
        return out.str().empty() ? tr("no segments") : out.str();
    }
    if (command == "segment") {
        const std::string usage = "usage: segment <train> <route ID> [back] [hold] [rear] [priority N] | segment cancel <id>";
        if (lower(arg(1)) == "cancel") {
            const auto id = number_of(arg(2));
            if (!id) return usage;
            return done(server.cancel_segment(*id, error), trf("segment %u cancelled", static_cast<unsigned>(*id)));
        }
        const auto train = number_of(arg(1));
        const auto id = number_of(arg(2));
        if (!train || !id) return usage;
        GameServer::SegmentRequest request{.train = *train, .route = *id};
        for (std::size_t i = 3; i < words.size(); ++i) {
            const auto w = lower(words[i]);
            if (w == "back") request.reverse = true;
            else if (w == "hold") request.hold = true;
            else if (w == "rear") request.reversed = true;
            else if (w == "priority" && i + 1 < words.size() && number_of(words[i + 1])) request.priority = *number_of(words[++i]);
            else return usage;
        }
        const auto made = server.add_segment(request, error);
        return made ? trf("segment %u queued (see: segments)", static_cast<unsigned>(*made)) : std::string(tr("error: ")) + error;
    }
    if (command == "heads") {
        // Every head as the players get it (0x460C): its TDB item, aspect,
        // draw state, mode; what openrts-net-dump --heads prints of a snapshot.
        if (const auto* signals = route.signals()) {
            for (const auto& head : signals->heads()) {
                // The mode as 0x460C carries it: the head's `enabled`, its unit's mode.
                const auto shown = simulation::reading_of(head);
                out << "head " << head.track_item << ' ' << shown.number() << ' ' << static_cast<int>(shown.draw_state) << ' '
                    << static_cast<int>(signals->dispatched() ? head.enabled : head.mode) << '\n';
            }
        }
        return out.str().empty() ? tr("no signal heads") : out.str();
    }
    if (command == "signals") {
        const auto filter = lower(arg(1));
        std::string last;
        std::size_t count = 0;
        const auto flush = [&] {
            if (!last.empty()) out << last << (count > 1 ? " (" + std::to_string(count) + ")" : std::string()) << '\n';
        };
        for (const auto& [name, item] : route.signal_names()) {
            if (!filter.empty() && lower(name).find(filter) == std::string::npos) continue;
            if (name == last) {
                ++count;
                continue;
            }
            flush();
            last = name;
            count = 1;
        }
        flush();
        return out.str().empty() ? tr("no signal names") : out.str();
    }
    if (command == "junction") {
        const auto node = number_of(arg(1));
        if (!node) return "usage: junction <node> [branch] [lock|unlock]";
        std::optional<std::uint32_t> branch;
        std::optional<bool> lock;
        for (std::size_t i = 2; i < words.size(); ++i) {
            const auto w = lower(words[i]);
            if (w == "lock") lock = true;
            else if (w == "unlock") lock = false;
            else if (const auto b = number_of(w)) branch = *b;
            else return "usage: junction <node> [branch] [lock|unlock]";
        }
        return done(server.set_junction(*node, branch, lock, error), trf("junction %u set", static_cast<unsigned>(*node)));
    }
    if (command == "signal") {
        const std::string usage = "usage: signal <item|name> [aspect|open|auto|close|default] | signal type <type> <manual|open|auto> | "
                                  "signal type <type> normal on|off | signal defaults | signal set-defaults | signal save";
        if (words.size() < 2) return usage;
        if (lower(arg(1)) == "defaults" && words.size() == 2) {
            return done(server.restore_signal_defaults(error), tr("every signal back to its defaults"));
        }
        if (lower(arg(1)) == "set-defaults" && words.size() == 2) {
            return done(server.set_signal_defaults(error), tr("every signal's defaults are its mode and aspect now (signal save keeps them)"));
        }
        if (lower(arg(1)) == "save" && words.size() == 2) {
            std::string result;
            const bool ok = route.save_signal_defaults(result);
            return ok ? result : std::string(tr("error: ")) + result;
        }
        if (lower(arg(1)) == "type") {
            if (words.size() < 4) return usage;
            const auto what = lower(arg(3));
            const std::string type(arg(2));
            if (what == "normal") {
                const auto state = lower(arg(4));
                if (state != "on" && state != "off") return usage;
                std::size_t count = 0;
                const bool ok = server.set_signal_type_shown(arg(2), state == "on", count, error);
                return done(ok, state == "on" ? trf("type %s shown as normal (%zu signals)", type.c_str(), count)
                                              : trf("type %s not shown as normal (%zu signals)", type.c_str(), count));
            }
            simulation::UnitMode mode = simulation::UnitMode::manual;
            if (what == "open") mode = simulation::UnitMode::open;
            else if (what == "auto" || what == "automatic") mode = simulation::UnitMode::automatic;
            else if (what != "manual" && what != "close") return usage;
            std::size_t count = 0;
            const bool ok = server.set_signal_type_mode(arg(2), mode, count, error);
            return done(ok, trf("%zu signals of type %s: %s", count, type.c_str(), what.c_str()));
        }
        // The signal: a name only one signal has (names can be numbers, as
        // "1"), else a TDB item.
        std::uint32_t item = 0;
        const auto items = route.signal_items(arg(1));
        if (!items.empty()) {
            std::set<std::uint32_t> units;
            std::string list;
            for (const auto i : items) {
                const auto unit = route.signals() ? route.signals()->unit_of_item(i) : std::nullopt;
                if (unit && units.insert(*unit).second) list += (list.empty() ? "" : ", ") + std::to_string(i);
            }
            if (units.size() > 1) {
                return std::string(tr("error: ")) + trf("%zu signals are named %s: items %s", units.size(), std::string(arg(1)).c_str(), list.c_str());
            }
            item = items.front();
        } else if (const auto n = number_of(arg(1))) {
            item = *n;
        } else {
            return std::string(tr("error: ")) + trf("no signal named %s (see: signals)", std::string(arg(1)).c_str());
        }
        if (words.size() < 3) return server.signal_report(item);
        const auto what = lower(arg(2));
        // Done first, then told (two arguments of one call have no order: the answer was the state before it).
        const auto report = [&](const bool ok) { return done(ok, server.signal_report(item)); };
        const auto action = [&](const GameServer::SignalAction a) { return report(server.control_signal(item, a, error)); };
#ifdef OPENRTS_SERVER_SIGNALLING
        if (what == "why") {
            const auto why = route.signals() ? script_why(*route.signals(), item) : std::nullopt;
            return server.signal_report(item) + (why ? '\n' + signalling::explain_text(*why) : std::string());
        }
#endif
        if (what == "open") return action(GameServer::SignalAction::open);
        if (what == "auto" || what == "automatic") return action(GameServer::SignalAction::automatic);
        if (what == "close") return action(GameServer::SignalAction::close);
        if (what == "default") return action(GameServer::SignalAction::defaults);
        auto aspect = formats::signal_aspect_from_name(what);
        if (!aspect) {
            const auto n = number_of(what);
            if (!n || *n > 7) return std::string(tr("error: ")) + trf("unknown aspect %s", std::string(arg(2)).c_str());
            aspect = static_cast<formats::SignalAspect>(*n);
        }
        return report(server.set_signal(item, aspect, error));
    }
    if (command == "helper") {
        if (words.size() < 3) return "usage: helper <nick> <train|off>";
        const std::string nick(arg(1));
        if (lower(arg(2)) == "off") return done(server.set_helper(arg(1), std::nullopt, error), trf("%s helps no more", nick.c_str()));
        const auto train = number_of(arg(2));
        if (!train) return "usage: helper <nick> <train|off>";
        return done(server.set_helper(arg(1), *train, error), trf("%s helps on train %u", nick.c_str(), static_cast<unsigned>(*train)));
    }
    if (command == "owner") {
        if (words.size() < 3) return "usage: owner <train> <nick> [off]";
        const auto train = number_of(arg(1));
        if (!train) return "usage: owner <train> <nick> [off]";
        const bool add = lower(arg(3)) != "off";
        const std::string nick(arg(2));
        return done(server.add_owner(*train, arg(2), add, error),
                    add ? trf("%s owns train %u", nick.c_str(), static_cast<unsigned>(*train))
                        : trf("%s owns no more train %u", nick.c_str(), static_cast<unsigned>(*train)));
    }
    if (command == "assistant") {
        if (words.size() < 2) return "usage: assistant <nick> [on|off]";
        const auto w = words.size() >= 3 ? lower(arg(2)) : std::string("on");
        if (w != "on" && w != "off") return "usage: assistant <nick> [on|off]";
        const bool on = w == "on";
        const std::string nick(arg(1));
        return done(server.set_assistant(arg(1), on, error),
                    on ? trf("%s is an assistant host", nick.c_str()) : trf("%s is no longer an assistant host", nick.c_str()));
    }
    if (command == "kick") {
        if (words.size() < 2) return "usage: kick <nick>";
        return done(server.kick(arg(1), error), trf("%s dropped", std::string(arg(1)).c_str()));
    }
    if (command == "admit") {
        const auto w = lower(arg(1));
        if (w != "on" && w != "off") return "usage: admit on|off";
        server.set_admit(w == "on");
        return w == "on" ? tr("new players are taken") : tr("no new players");
    }
    if (command == "oldversions") {
        const auto w = lower(arg(1));
        if (w != "on" && w != "off") return std::string("usage: oldversions on|off (now ") + (server.oldest_program().empty() ? "on" : "off") + ")";
        server.set_oldest_program(w == "on" ? std::string() : std::string(core::version()));
        return w == "on" ? std::string(tr("versions: openRTS and the АРМ older than the server are let in"))
                         : trf("versions: openRTS and the АРМ from %s on are let in", server.oldest_program().c_str());
    }
    if (command == "serverruns") {
        const auto w = arg(1);
        if (w != "on" && w != "off") return std::string("usage: serverruns on|off (now ") + (server.server_runs_trains() ? "on" : "off") + ")";
        server.set_server_runs_trains(w == "on");
        return w == "on" ? tr("the server runs the trains it gives out: on") : tr("the server runs the trains it gives out: off");
    }
    if (command == "physair") {
        const auto w = lower(arg(1));
        if (w != "on" && w != "off") return std::string("usage: physair on|off (now ") + (server.physical_air() ? "on" : "off") + ")";
        server.set_physical_air(w == "on");
        return w == "on" ? tr("the pneumatics of parts in the server's trains: on") : tr("the pneumatics of parts in the server's trains: off");
    }
    if (command == "derail") {
        const auto w = lower(arg(1));
        if (w != "on" && w != "off") return std::string("usage: derail on|off (now ") + (server.derailment() ? "on" : "off") + ")";
        server.set_derailment(w == "on");
        return w == "on" ? tr("derailment in the server's trains: on") : tr("derailment in the server's trains: off");
    }
    if (command == "threads") {
        const auto w = lower(arg(1));
        if (!w.empty()) {
            const auto given = w == "auto" ? std::optional<std::uint32_t>(0) : number_of(w);
            if (!given || (w != "auto" && (*given < 1 || *given > 64))) return "usage: threads [<1..64>|auto]";
            server.set_tick_threads(*given);
        }
        const unsigned now = server.tick_threads();
        return now > 1 ? trf("the trains the server runs step on %u threads", now) : tr("the trains the server runs step on one thread");
    }
    if (command == "ticks") {
        const auto t = server.tick_times(lower(arg(1)) == "reset");
        if (t.steps == 0) return tr("the server has stepped no train yet");
        return trf("%llu steps, %zu trains, %u threads: %.3f ms a step, the longest %.3f ms (DLLs %.3f ms: told %.3f, exchanges %.3f; the world %.3f ms); late ticks: %llu",
                   static_cast<unsigned long long>(t.steps), t.trains, t.threads, t.mean_ms, t.worst_ms, t.dlls_ms, t.feed_ms, t.exchange_ms,
                   t.world_ms, static_cast<unsigned long long>(t.late));
    }
    if (command == "fastpos") {
        const auto w = lower(arg(1));
        if (w != "on" && w != "off") return std::string("usage: fastpos on|off (now ") + (server.fast_positions() ? "on" : "off") + ")";
        server.set_fast_positions(w == "on");
        return w == "on" ? tr("fast positions on") : tr("fast positions off");
    }
    if (command == "lean") {
        const auto w = lower(arg(1));
        if (w != "on" && w != "off") return std::string("usage: lean on|off (now ") + (server.lean_sending() ? "on" : "off") + ")";
        server.set_lean_sending(w == "on");
        return w == "on" ? tr("lean sending on") : tr("lean sending off");
    }
    if (command == "chat") {
        if (words.size() < 2) return "usage: chat <text>";
        std::string text;
        for (std::size_t i = 1; i < words.size(); ++i) text += (i > 1 ? " " : "") + words[i];
        server.chat(net::from_utf8(text));
        return tr("sent");
    }
    if (command == "voice") {
        const auto w = lower(arg(1));
        if (w != "on" && w != "off") return std::string("usage: voice on|off (now ") + (server.voice() ? "on" : "off") + ")";
        server.set_voice(w == "on");
        return w == "on" ? tr("voice on") : tr("voice off");
    }
    if (command == "udppos") {
        const auto w = lower(arg(1));
        if (w != "on" && w != "off") return std::string("usage: udppos on|off (now ") + (server.udp_positions() ? "on" : "off") + ")";
        server.set_udp_positions(w == "on");
        return w == "on" ? tr("UDP positions on (experimental)") : tr("UDP positions off");
    }
    return trf("unknown command %s (help)", words[0].c_str());
}

} // namespace openrts::server
