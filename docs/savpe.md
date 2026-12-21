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
6. **Testers' fixes** (2026-12-17, below): openRTS's САВПЭ beside a
   `Usavp.dll` kept for its ИТП (the way to the next stop shown there), the
   voices matched by the stops' names, own voices for any route.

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
- `match_savpe_voices` (2026-12-17): names first, km second. A stop's
  name and a voice file's are compared by a key (`savpe_name_key`: lower
  case, ё as е, Russian and Ukrainian letters in Latin ones, "о.п.",
  "пл.", "ст." in front dropped, letters and digits only: "о.п.
  Калачёво" and `Калачево.wav` are both `kalachevo`, "Пл.140км." and
  `pl_140_km.wav` `140km`); two keys agree when equal or sharing 4 first
  letters (all of a shorter one's, 3 at least: the script's `matveev` for
  Матвеевская), their digits the same. The line: the one with most stops
  agreeing by name within 1 km of its points; a line whose phrases are only
  numbered fits when 3 stops lie within 0.3 km of its points (2 if the
  route has no more). Each stop: the points agreeing by name within 1 km,
  else those within 0.3 km not named as another stop of the route (in a
  line of parts the named ones first); of those the ones of trains going
  the route's way (the km rising or falling; with none of them, in a
  numbered line no phrase of another way's train but a file named by the
  stop: each says its own way's next stop, 2026-12-17, testers on
  Chernyshevsk), then the phrase most trains
  have (`SavpeVoicePoint::weight`), then the nearest. Before, the nearest
  point within 0.3 km won: on the Moscow line a train whose timetable is a
  stop out (6102) named Нара "Латышская" and Сляднево "Родинка", numbered
  phrases left stops silent, and routes of other lines got two stops voiced
  by chance (Зерново by Kuzbass's line 33, Брянск by line 14).
- An arrival phrase that says more than the stop's name names its train's
  next stop ("Переделкино, следующая Лесной Городок"). Such phrases are
  made of parts, or numbered: the Moscow line's numbered ones run about
  4 s, the name with the next stop. A stop takes one only from a train
  whose next stop (`SavpeVoicePoint::then_km`) is the route's next stop:
  the route's stop nearest to that km, within 1 km. At the route's last
  stop it takes only a train that ends there. With no such train the stop
  has no arrival phrase. A stop with a name file still says its own: its
  name, "следующая" and the next stop's name. One file named by the stop
  (line 33's `Зеньково.wav`, about 1 s) is the name alone and is taken as
  it is.
- Only files that are there (`savpe_keep_existing`, in
  `savpe_voice_stops`). A phrase with a file missing is dropped: a point's
  name, its leaving or arriving phrase, a common phrase. A point left with
  nothing is dropped too. The installation the tests run on (2026-12-17)
  has none of the Moscow line's name files (`savpe_tch20_msk/sled.wav`,
  `nara.wav`, ...), only the trains' numbered phrases in their folders
  (`6159_6102_Moscow_Kaluga/1.wav`, ...). There the Moscow line is voiced
  by the numbered phrases. Before, it chose the names, and every
  announcement was a file missing.

The installed script has six lines: 2 (Pavlovsk), 14, 20 (Moscow), 29, 33
(Western Siberia), 37. Elsewhere the stops have no voice until name files
are given.

`openrts-path-check <root> <route> x [path...] --savpe` prints the lines
and each path's stops with their voices. Novokuznetsk "Прокопьевск п.3
(пасс)": 14 stops, all voiced from line 33 (`о.п. 343 км` →
`сл343км.wav` / `343км.wav`, `Зеньково`, `Калачёво` → `Калачево.wav`, ...).

Tests: `openrts.savpe` (a script of both kinds, the matching;
`voice_checks`: the keys, a train a stop out outvoted, a stop of numbered
phrases, the trains of the route's way, an arrival phrase only from a
train whose next stop is the route's, files not installed dropped, no line
by chance), `openrts.content.savpe_novokuznetsk`, `savpe_novokuznetsk_heard`
(the device along the path, every file there), `savpe_moscow_installed`
(Москва — Калуга-2: line 20 from the files installed, none missing),
`savpe_moscow_heard` (the device along it, every file there),
`savpe_moscow_nara` (Нара with both phrases), `savpe_no_chance_line`
(Зерново: no voice).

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

What is said (2026-12-17): leaving for a stop, its whole phrase when it
has one (the line's, or an own `сл<stop>` file), else "следующая" + its
name + "двери закрываются"; arriving, its name + "следующая" + the next
one's name (or "конечная"), else its whole phrase. "Следующая" and "двери
закрываются" in the voice that says the name where its train has them
(the Moscow line has two speakers). A stop without a voice says nothing
(the screen of stage 3 still counts the way to it); the log and the Train
window name such stops and the file they would need.

The train's place, in this order (2026-12-18, testers: an ЭД2Т run off
its path's track showed no way, no target speed and said nothing):
1. on its path: where the dispatcher finds it (a path from the start menu
   is the dispatcher's too since 2026-12-18, `paths.md`);
2. off its path's own track (another track of a station, a junction set
   otherwise): beside it, the nearest place of the route within 20 m of
   either end, the farther one (`route_crossings`, twice a second);
3. away from it (the train put elsewhere): by its coordinate, as the
   installed САВПЭ goes by the picket: the leading end's milepost against
   the stops' pickets (`SavpeDevice::along_by_km`). The DLLs' (the КЛУБ's)
   where they have one, else the САВПЭ's own, worked out the same way
   (`update_milepost`) for any train.
The log says when the place is lost and found again.

In the game (`viewer/src/savpe_voice.*`, TrainView): the Train window's
setting "САВПЭ: openRTS / installed (Usavp.dll)" (remembered as
`own_savpe`; openRTS's by default since stage 3, see below).
With openRTS's the next train's `Usavp.dll` (an AuxLibrary, not the
locomotives' `Usavpl.dll`) is not loaded, and the driven train's route
gives the stops. A train whose `Usavp.dll` also runs an ИТП (its `ITP_*`
keys: ЭД4М, ЭД9М, ЭР9, some ЭР2) keeps that `Usavp.dll` for the ИТП
(`LegacyConsist::savpe_runs_itp`), and since 2026-12-17 openRTS's САВПЭ
works beside it (`LegacyConsist::savpe_beside`): its screen (the labels'
texts, the screen's objects as the cab file starts them), lamp, keys and
voice are openRTS's, the ИТП's screen and keys the DLL's; the DLL's own
stop announcements, if it makes any, are not played
(`savpe_announcement_codes`). The log says `САВПЭ: у поезда есть ИТП — его
ведёт установленная Usavp.dll, САВПЭ openRTS работает рядом с ней`. Before,
such a train had the installed САВПЭ alone, and under openRTS that one
(run by train-check on the ЭД4М and ЭД2Т, the route and train entered by
its keys) stops at «ошибка / нет файла / параметров» till a key is
pressed, shows 0 for the way all along, ПУСК or not, and announces no
stop: the testers' "no distance, no announcements".
The stops come from the dispatcher's (an activity, a timetable, Track
control's path), else the path the player was put on. The voices: the
installed `Usavp.sms`'s (the AuxLibrarySound of the car with `Usavp.dll`,
its files relative to its folder) and the route's own (below), matched to
the stops when the train takes its route (`savpe_voice_stops`); an
announcement's files play one after another in the cab. The log has each
one: `САВПЭ (о.п. 343 км): сл343км.wav`; a file not found:
`САВПЭ: нет звукового файла ...`; with the САВПЭ switched off (its «Сеть»)
once: `САВПЭ: ... не объявлена — САВПЭ выключена (её «Сеть» в кабине)`;
a train with no path, once: `САВПЭ: у поезда нет пути (...) — объявлять
нечего`.
When the train takes its route the log says how many stops have a voice
and from where, and names those without one with the folder for own
voices; the Train window's САВПЭ section and the timetable maker say the
same.

A timetable made in the game (stage 4) keeps the times alone: the voices
are found for its stops as for the path's, by name and place.

### Own voices

Any route's stops can be given voices by sound files named by the stops
(`savpe_own_voice_folders`, `savpe_add_own_voices`,
`savpe_apply_own_voices`). The folders, in order, a later one's file of
the same name winning:

- `SOUND/OPENRTS/SAVPE/` — common phrases for every route;
- `ROUTES/<route>/SOUND/SAVPE/` — beside the route (its author's);
- `SOUND/OPENRTS/SAVPE/<route>/` — the players' (`<route>` the route's
  folder's name, as in `ROUTES`); in a mod as
  `MODS_OPENRTS/<mod>/SOUND/OPENRTS/SAVPE/<route>/`.

The files (`.wav`, `.ogg`, `.mp3` or `.flac`):

- `<stop>.wav` — the stop's name alone ("Нара"). Its name as the route
  has it; "о.п.", "пл.", "ст." in front, case, ё/е, spaces, dashes and dots
  do not matter (`Калачево.wav` for "о.п. Калачёво", `343км.wav` for "о.п.
  343 км"); a file named by the first words of a name serves it too
  (`Москва-Сорт.wav` for "Москва-Сорт-Киевская");
- `сл<stop>.wav` — optional, a whole "Следующая остановка — Нара, двери
  закрываются" said leaving the stop before; without it the three parts;
- `следующая.wav`, `двери закрываются.wav`, `конечная.wav`, `добро
  пожаловать.wav` (said with the last stop's name at the start), `со всеми
  остановками.wav` (after it); or in Latin `next`, `doors`, `terminus`,
  `welcome`, `all_stops`; or in Ukrainian `наступна`, `двері
  зачиняються`, `кінцева`, `ласкаво просимо`, `з усіма зупинками`.

A stop with an own file takes it over the installed voice; the rest keep
theirs. Example, Kievskij_hod_RTS in a mod:

```
MODS_OPENRTS/my_voices/SOUND/OPENRTS/SAVPE/Kievskij_hod_RTS/
    следующая.wav
    двери закрываются.wav
    конечная.wav
    Нара.wav
    слНара.wav
    Латышская.wav
    Бакшино.wav
```

The log, when the train takes its route: `САВПЭ: свои голоса — файлов для
маршрута 7, озвучено ими остановок 3`. `openrts-path-check <root> <route>
x [path...] --savpe [--mount <mod folder>]` lists each stop's voice ("own"
after an own one) and runs the device along each path (standing 20 s at
each stop, 15 m/s between): `САВПЭ heard: N announcements, M silent, K
files missing`.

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
(the keys), `USAVP_START` ("САВПЭ Пуск" on the desk, the same ПУСК;
before 2026-12-18 not read; testers on the ЭД2Т: ПУСК pressed, no way
counted), `USAVP_TRAIN` (the series it shows). The screen is the cab's own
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
    stop is passed by 50 m. As the real device: it knows its stops by the
    train's number, so without one "0" (testers 2026-12-18; for a day the
    draft counted it all along, with no number and no ПУСК, taking the
    testers' "no distance" for that, while its cause was the installed
    САВПЭ of the trains with an ИТП, below);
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
ТЕСТ, ПУСК and the way, standing and late, power off, no way without a
train), `own_voice_checks` (the phrases and
names of a folder, a later folder's file, a name beginning with "сл", a
name's first words, what the device says with them) and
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

Not done: the stretch ("перегон") entered is kept but changes nothing;
the installed one's second start line is left empty; openRTS's own ИТП.
