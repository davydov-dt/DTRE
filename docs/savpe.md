# openRTS's САВПЭ

The САВПЭ (the electric trains' automatic announcer and driving aid) of the
installed content is MaDaDev's `Usavp.dll` with its sound script
`Usavp.sms`. openRTS is making its own in its place, as it did the КЛУБ and
САУТ in place of `Brakes.dll` (docs/brakes-dll-replacement.md). The real
device keeps a base of stops and the distances between them, counts the way
by its path sensor, and the "Пуск" key before leaving clears what it has
gathered; it does not know the train's coordinate.

## Stages

1. **The data** (done 2026-11-28): the stops on the train's route and their
   voices (below).
2. **The device** (done 2026-12-10, below), by the train's place on its route all along (testers
   2026-11-28: no odometer, no "Пуск" clearing it, in a simulator): "Платформа
   А, следующая Б" some 200 m before the platform's end, "Следующая Б, двери
   закрываются" some 15 s after stopping, the welcome, "со всеми
   остановками", "конечная". No keyed route nor hidden key presses: the
   stops come from the train's path, the number from its timetable. A
   setting as the КЛУБ's: openRTS's, or the installed one.
3. **The screen and keys** (done 2026-12-14, below): the screen
   (`USAVP_DISP`), lamp and keys on the ЭД4М and ЭД2Т as the installed
   САВПЭ shows them, nothing added. openRTS's САВПЭ is the default since.
4. **The timetable maker** (done 2026-12-14, below), at the spawn and in
   the Train window: the running times by the limits with speeding up and
   slowing down ("strict" Vmax − 10 km/h, "easy" Vmax − 20), stops by
   ticks, standing times in steps of 30 s, the start time, the train's
   number (four digits from 6 or 7, even or odd by the direction). Made in
   the game, run at once (no restart); kept by openRTS, single player for
   now. One speeding up and slowing down for every train.
5. **Tests and documentation** (done 2026-12-14, below); checked on the
   lines with voices.

## Stage 1: the stops and their voices

`simulation/savpe.hpp`:

- `savpe_stops`: the platforms the route passes, in order, each once (a
  station's platforms in a row on one track count once): the station's
  name, station or halt (a name with "пл.", "о.п.", "км"), the far end's
  distance and the platform's length, its milepost
  (`simulation/milepost.hpp`); a stop with no post within 5 km (a path's
  start) takes its neighbour's less the metres between them.
- `savpe_voice_lines`: the installed script's timetables
  (`MDD_INFO_R<line>_<train>_S<n>_SOUND / _POS`, `_WEL_SOUND`): each line's
  stops at their km (POS in hundreds of metres) with what is said leaving
  the stop before (S odd, POS 0) and arriving (S even). Two kinds:
  - made of parts (line 20, Moscow): leaving "следующая" + the name +
    "двери закрываются", arriving the name + "следующая" + the next one's,
    or "конечная"; the name's file alone and the common phrases are kept,
    so any timetable can be voiced. Different trains of the line have
    different voices (`sled.wav` / `next.wav`): stage 2 takes the phrases of
    the name's voice;
  - whole phrases a stop (line 33, Kuzbass: `слЗеньково.wav`,
    `Зеньково.wav`; line 37 numbered): the phrases as they are.
- `match_savpe_voices`: the line whose points are near most of the stops
  (within 0.3 km; km repeat between lines), each stop its voice.

The installed script has six lines: 2 (Pavlovsk), 14, 20 (Moscow), 29, 33
(Western Siberia), 37. Elsewhere the stops have no voice until name files
are given.

`openrts-path-check <root> <route> x [path...] --savpe` prints the lines
and each path's stops with their voices. Novokuznetsk "Прокопьевск п.3
(пасс)": 14 stops, all voiced from line 33 (`о.п. 343 км` →
`сл343км.wav` / `343км.wav`, `Зеньково`, `Калачёво` → `Калачево.wav`, ...).

Tests: `openrts.savpe` (a script of both kinds, the matching),
`openrts.content.savpe_novokuznetsk`.

## Stage 2: the device and its voice

`simulation::SavpeDevice` (`simulation/savpe.hpp`) works on metres along
the train's route (each stop's far end from `savpe_stops`):

- at the start it marks done what lies behind the train;
- standing (below 0.3 m/s) in a stop's zone (from the far end less the
  platform's length, at least 50 m, and 20 m more, to 50 m beyond it): at
  the first stop the welcome after 3 s ("добро пожаловать" + the last
  stop + "со всеми остановками"), at any stop "следующая Б, двери
  закрываются" after 15 s;
- moving, within 200 m before a stop's far end: "А, следующая Б", or "А,
  конечная" at the last one;
- a stop passed by more than 50 m without standing: "следующая" for the
  one after it.

A line of whole phrases says the stop's own files as they are. A stop
without a voice says nothing (the screen of stage 3 still counts the way
to it).

Off the route (the train put elsewhere) the place is taken from its
coordinate, as the installed САВПЭ goes on by the picket: the КЛУБ's
milepost of the leading end against the stops' pickets
(`SavpeDevice::along_by_km`).

In the game (`viewer/src/savpe_voice.*`, TrainView): the Train window's
setting "САВПЭ: openRTS / installed (Usavp.dll)" (remembered as
`own_savpe`; openRTS's by default since stage 3, see below).
With openRTS's the next train's `Usavp.dll` (an AuxLibrary, not the
locomotives' `Usavpl.dll`) is not loaded, and the driven train's route
gives the stops. A train whose `Usavp.dll` also runs an ИТП (its `ITP_*`
keys: ЭД4М, ЭД9М, ЭР9, some ЭР2) keeps the installed САВПЭ, since openRTS
has no ИТП yet and the route indicator would go dark with it
(`LegacyConsist::savpe_runs_itp`; the log says
`САВПЭ: у поезда есть ИТП, работает установленная (Usavp.dll)`). The
stops come from the dispatcher's (an activity, a timetable, Track
control's path), else the path the player was put on. The voice files are
the installed `Usavp.sms`'s (the AuxLibrarySound of the car with
`Usavp.dll`), relative to its folder; an announcement's files play one
after another in the cab. The log has each one:
`САВПЭ (о.п. 343 км): savpe_tch33_z_sib/belovo_nkz/сл343км.wav`.

Checked on Novokuznetsk (before the ИТП exception), ЭД9М-0032 on "Прокопьевск п.3(приг)": 6 stops, 5
voiced from line 33; standing at the start, "следующая о.п. 343 км" after
15 s.

Tests: `openrts.savpe` (`device_checks`: welcome and departure at the
start, arrival, departure, the terminus, a stop passed without standing, a
stop without a voice, the way by km).

## Stage 3: the screen and keys

What the installed device shows was watched by running it: its screen's
texts and states, key by key, on the ЭД4М and the ЭД2Т.
`simulation::SavpePanel` (`simulation/savpe_panel.hpp`) shows the same by
the same parameters of the car's САВПЭ: `USAVP_SW` (power), `USAVP_LAMP`,
`USAVP_DISP` (the screen), `USAVP_STB` (ПУСК), `USAVP_F1B` ... `USAVP_0B`
(the keys), `USAVP_TRAIN` (the series it shows). The screen is the cab's own
(the `.sd`'s SCREEN display, its labels 0–14, the cab's font).

- **Power** (`USAVP_SW`). Off: the screen dark, the lamp off, no
  announcements (the device goes on counting). On: "савпэ мвпс" on line
  11, a block blinking on line 14 (0.5 s), the run screen after 9.5 s. The
  installed one's "нет файла параметров" after starting is not shown: the
  parameters are openRTS's. The lamp (`USAVP_LAMP`) is lit with power; the
  ЭД4М's and ЭД2Т's cabs have no display of its number.
- **The run screen without a train**: the time (label 0), the speed (2),
  "0" (4), "     *" (9).
- **F1** opens the entries, **ДОП** takes each and goes to the next:
  таб.номер (5 places), дата / базы, время (the offset from the timetable,
  hh:mm), маршрут (the line, 2 places), поезд (4 places, the series
  beside), перегон, the menu "1-настройка / 2-режим"; ДОП again: the run
  screen. A digit fills the first empty place ("Х").
- **The run screen with a train** (its number entered on the "поезд" page,
  or a timetable made in the game):
  - 0 the time, 2 the speed;
  - 1 the limit, km/h (without the +3 km/h tolerance);
  - 3 a star; ТЕСТ turns it off and on;
  - 4 the way to the next stop in hundreds of metres, counted from ПУСК at
    a stop (or between two, to the one ahead); 0 before ПУСК and once that
    stop is passed by 50 m;
  - 5 "0.0";
  - 6 the cab signal's letter: "з" green, "ж" yellow, "б" white or none,
    "к" red-yellow or red;
  - 7 the metres to the next signal;
  - 8 a star when late; 9 the time left (mm:ss) to the departure from the
    stop it stands at, else to the arrival at the next one; 10 the speed
    it takes to be there in time, at most the limit. Without a timetable
    8 "*", 9 "00:00*" and 10 the limit, as the installed one shows them.
- **Other keys** (F2, ОГР, РЕГ, ПАУЗА, "−", the digits on the run screen):
  nothing, as on the installed one.

In the game (TrainView): with openRTS's САВПЭ the cab's screen and lamp
are drawn from it, and its keys (pressed as any cab key) are read from
the cab. The train number entered on the "поезд" page takes the route's
saved timetable of that number (stage 4); a number not saved: the path's
stops, no times. The Train window's setting is openRTS's by default now:
a player who had the installed one is switched once (`savpe_default`) and
can choose it again.

## Stage 4: the timetable maker

`simulation/savpe_timetable.hpp`; the window `viewer/src/savpe_maker.*`.

- **Where**: the Train window's "САВПЭ" section, "Make a САВПЭ
  timetable..."; or the start menu's "САВПЭ: timetable window"
  (`savpe_maker_on_spawn`), which opens it once the train stands on its
  path. Single player for now: in a network game neither.
- **The window**: the path, the voices' line, the number, the start (the
  departure from the first stop, hh:mm), strict or easy, the stops (tick,
  platform, km, standing −/+, arrives, leaves). The times follow every
  change. "Make" saves it, and the САВПЭ goes by it at once: an unticked
  stop is passed (not announced, not counted to), the screen shows the
  times.
- **Running times**: the path's speed posts for the train's category and
  its switches off the straight (by the sharpest radius on the switch's
  path: 40 / 80 / 120 km/h), both without the +3 km/h tolerance; in steps
  of 5 m. The speed aimed at: the limit less 10 km/h (strict) or 20
  (easy), at least half the limit, at most the train's top speed (the
  lowest of its engines', 120 km/h when none says). A higher limit only
  once the whole train is past its post. Speeding up and slowing down 0.6
  m/s² (strict) or 0.45 (easy), the same for every train (testers' figures).
- **Standing**: 30 s at a halt and 60 s at a station by default, 0 to
  10 min in steps of 30 s. Arrival rounded to a second, departure =
  arrival + standing; the last stop has no departure.
- **The number**: four digits, the first 6 or 7; odd when the path's
  kilometres rise, even when they fall. The window says what does not fit;
  "Make" waits for a number that fits, a start that reads and two ticked
  stops. A number already saved: replace it, or keep the saved one.
- **The file**: `<user data>/savpe/<route folder>.txt` (user data:
  `%LOCALAPPDATA%\openRTS`, or the program's folder with `portable.txt`);
  the route's own files are untouched. Lines of tab-separated fields:
  `train <number>`, `path <name>`, `driving strict|easy`, `start hh:mm:ss`,
  `stop <1 stops, 0 passed> <standing, s> <km> <s station, h halt>
  <arrival> <departure> <name>` (a time "-": none), `end`.
- **Taken back** by its number on the "поезд" page: the stops matched by
  name in order (km within 1); the path's stops not in it are passed, its
  stops not on the path are told in the log.

`openrts-path-check <root> <route> x [path...] --savpe` prints the maker's
times for each path too (a 130 m train at most 120 km/h, every stop,
strict and easy).

## Stage 5: checks

Tests: `openrts.savpe`: `panel_checks` (the start, the entry pages, the
number given to the game, the run screen with a train, the signal letters,
ТЕСТ, ПУСК and the way, standing and late, power off) and
`timetable_checks` (a run at one limit, the top speed, a lower limit on
the way, the train's length, a switch, strict against easy, the times with
and without a stop, the number's rules, the file written and read back, a
saved timetable on a changed path, the clock).

In the game, on Kievskij_hod "Москва - Калуга-2 (приг)" (line 20, 39 stops),
ЭД4М-0004 and ЭД2Т-0003: power on, the start, F1 through the pages, route
20 and train 7161 from the keys, the screen in train mode; ПУСК at
Москва-Пасс-Киевская: 32 (3.2 km to Москва-Сорт-Киевская). A saved
timetable of 7161 with three stops was taken by its number (the other
stops passed). The maker opened at the spawn: Москва-Сорт-Киевская 3 min
37 s from the start, strict.

The maker's times, every stop, strict / easy: "Москва - Калуга-2 (приг)"
136.8 / 153.4 min; Pavlovsk (line 2) "Павловск-Ильичёвск (ПРИГ)" (17 stops)
64.3 / 73.2 min, "Сеченово-Немцово (ПРИГ)" (34 stops) 143.0 / 161.8 min;
Novokuznetsk (line 33) "Прокопьевск п.3(приг)" (6 stops) 23.6 / 27.9 min.

Not done: a voice file of its own for a stop without one; the stretch
("перегон") entered is kept but changes nothing; the installed one's
second start line is left empty.
