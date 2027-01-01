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
   А, следующая Б" on arriving, "Следующая Б, двери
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
   the game, run at once (no restart); kept by openRTS, made in single
   player, taken by its number in a network game too (2026-12-22). One
   speeding up and slowing down for every multiple unit; a loco-hauled
   passenger train by its locomotives' traction, its resistance and the
   grades (2026-12-23, below).
5. **Tests and documentation** (done 2026-12-14, below); checked on the
   lines with voices.
6. **Testers' fixes** (2026-12-17, below): openRTS's САВПЭ beside a
   `Usavp.dll` kept for its ИТП (the way to the next stop shown there), the
   voices matched by the stops' names, own voices for any route.

## Stage 1: the stops and their voices

`simulation/savpe.hpp`:

- `savpe_stops`: the platforms the route passes, in order, each once (a
  station's platforms in a row on one track, less than 200 m apart, are one
  stop, from the first one's beginning to the last one's far end): the station's
  name, station or halt (a name with "пл.", "о.п.", "км"), the far end's
  distance and the platform's length, its milepost
  (by the kilometre posts on the route itself; until 2026-12-31 by
  `simulation/milepost.hpp`, which looks along the switches as they lie, so
  a stop's kilometre changed once the route was set: a timetable made
  before lost its first station, and with it the welcome and the time to
  the departure, a tester); a stop with no post within 5 km (a path's
  start) takes its neighbour's less the metres between them. A station
  the path stops at twice, on two platforms far apart (2026-12-21,
  testers: Pavlovsk's airport path, Ильичёвск-II's parks Взлётная and
  Аэропорт), has each stop by its platform's own name (TDB `PlatformName`,
  "Ильичёвск-II (парк Взлётная) п. IВ"); `station_name` keeps the
  station's for station or halt. A timetable made before matches them
  by the station's name and takes the new names (`savpe_take_names`). A
  timetable's stop whose kilometre has moved is found by its name between
  its neighbours in the timetable (`savpe_match_stops`).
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
  else those within 0.3 km of the platform's far end, else of the platform
  anywhere, else (2026-12-31) the next stop, within 1 km, of a train that
  calls at the route's stop before; none of them named as another stop of
  the route (in a line of parts the named ones first); of those the ones of trains going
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
  platform's length, at least 50 m, and 20 m more, to 200 m beyond it,
  no further than the next stop's zone, at least 50 m (2026-12-22,
  testers: another track's platform ends elsewhere); the
  first stop's from 1 km more before it, the starting station: a train at
  its platform short of the stop's mark is there, one from a depot further
  off not, testers 2026-12-21): at
  the first stop the welcome after 3 s ("добро пожаловать" + the last
  stop + "со всеми остановками"), at any stop "следующая Б, двери
  закрываются" by its timer (below);
- moving, as the leading end comes to a stop's platform, 200 m before its
  far end at the latest, once the stop before is behind: "А, следующая Б"
  (2026-12-26, testers: on platforms of
  310-580 m a short train stands at the beginning and never came within
  200 m of the far end, so nothing was said; 100 m before the platform was
  too soon for a slow train). By the place alone, whatever the signals
  show. A train held right
  before the platform is not at the stop: its arrival is said once it goes
  on;
- the last stop by a table of its own, below;
- a stop passed beyond its zone without standing (200 m, nearer by the
  next stop): "следующая" for the one after it.

**The last stop** (2026-12-28, a tester) goes by its platform's edge, the end the
train comes to first (`SavpeDevice::platform_begin`; its length not known:
200 m before its far end), each once a trip:

| | the tick on | the tick off |
|---|---|---|
| 200 m before the edge | "перед конечной", its name, "вещи" | nothing |
| at the edge | nothing | its name, "конечная" |
| after the stop | its name, "конечная" | its name, "конечная", "вещи" |

Stopped is past the edge and slower than 1 km/h: a train held short of the
platform has not stopped at it, one that draws up and stops again is told
of no more, one that begins its trip standing there not at all (nor one
whose «Сеть» came on there). The stop before nearer than 200 m to the edge:
ahead right past it, after "следующая". The tick is the train's (stage 4,
`terminus_ahead`; without a timetable on). A phrase that is not there is
left out, the log names it. A last stop with a whole recording alone, no
voice of its name: on arriving, once, as recorded. Until then ahead was
1000 m before the platform (2026-12-25; its far end till 2026-12-26), with
the name and "конечная" at the edge and nothing after the stop.

The timer of "следующая Б, двери закрываются" (2026-12-21, testers: the
old САВПЭ's logic): said once, standing at a stop, when all three hold:

1. under 15 s to the stop's departure by the timetable, or past it (no
   timetable: no condition);
2. over 15 s since the train stopped there;
3. no pause: ТЕСТ, the star on the run screen.

So it comes 15 s before the departure, or, late, 15 s after the stop,
with or without ПУСК there. The star is lit at power on: at the first
stop the driver takes the pause off with ТЕСТ to let "следующая" come
(a cab without ТЕСТ: no pause). A
stop left before it (or paused) gives nothing on leaving; a stop passed
without standing gives "следующая" past it. `SavpeDevice::set_departures`,
`set_clock`, `set_paused`.

Driven by its ПУСК (2026-12-20, testers: "it worked before ПУСК"; as the
real one and the installed one): a cab with the key (`USAVP_STB` or
`USAVP_START`) says and counts nothing before the first ПУСК since its
power came; the first ПУСК gives the welcome (none at the last stop) and at
once starts the screen's count of the time and the way to the next stop;
any other ПУСК starts that count anew and says nothing. Until 2026-12-28
the first one gave the welcome alone and the count took a second press (a
tester: one press must do both). From 2026-12-19 to 2026-12-21 ПУСК said
"следующая" itself and the timer was off with the key: not the old one's
logic (testers). A cab
without the key: the welcome after 3 s standing at the first stop, the
same timer (every installed cab with a САВПЭ has the key; a cab without
a САВПЭ has no voice at all, below). `SavpeDevice::set_keyed`, `go`.

The welcome on choosing the train (2026-12-21, testers: the old one says
it right after the train is chosen): in a cab with ПУСК, the train's
number entered on the keys or a timetable made for it, with the «Сеть» on
and the train standing at a stop before its last, gives the welcome at
once, without ПУСК; its timer runs from then, as after the first ПУСК,
which then is as any. The screen shows the time to the departure from
then on too (2026-12-31, a tester; from 2026-12-20 it waited for ПУСК).
ПУСК shows the way to the next stop at once; the time to its arrival comes
once the train has left, the time to the departure going on till then. Chosen
elsewhere (moving, between stops): no welcome
then, the first ПУСК gives it. `SavpeDevice::chosen`.

Its power (`SavpeDevice::set_power`, the cab's «Сеть»): off, nothing is
said and the train's place is followed silently (what it passes is
passed); on again, a device with ПУСК waits for its first ПУСК, one
without starts its timers over. Before 2026-12-20 it went on all the same
and threw away what it would have said: the welcome was gone when the
«Сеть» came on late (testers: "it does not see when it is switched on").
Checked again 2026-12-21 (testers: «Сеть» shown off while the САВПЭ
works): in every cab with a САВПЭ in the installed trains (ЭД4М, ЭД2Т,
ЭД9М, ЭР2, ЭР2Т, ЭР9, ЭР9П) «Сеть» (`USAVP_SW` in the .eng) is a plain
two-way switch, 0 off and 1 on, with no other control over it, and openRTS
reads it as the cab shows it. A log of 2026-12-19 (v0.74.3) shows the old
fault: the welcome thrown away 3 s after the start with «Сеть» off, and
nothing when it came on; making a timetable made the device anew, so it
spoke then. Each change is in the log (`САВПЭ: выключена …`, `САВПЭ:
включена; ждёт ПУСК …`); switching «Сеть» on brings the welcome at the
first ПУСК (run checked: ЭР2Т on Kievskij_hod_RTS, «Сеть» on at 8 s).

What is said (2026-12-17): leaving for a stop, its whole phrase when it
has one (the line's, or an own `сл<stop>` file), else "следующая" + its
name + "двери закрываются" (for the last stop "следующая" + its name +
"конечная" + "двери закрываются", 2026-12-25, testers); arriving, its name + "следующая" + the next
one's name (the last stop by the table above), else its whole phrase. "Следующая" and "двери
закрываются" in the voice that says the name where its train has them
(the Moscow line has two speakers). A stop without a voice says nothing
(the screen of stage 3 still counts the way to it); the log and the Train
window name such stops and the file they would need.

The train's place, in this order (2026-12-18, testers: an ЭД2Т run off
its path's track showed no way, no target speed and said nothing):
1. on its path: where the dispatcher finds it (a path from the start menu
   is the dispatcher's too since 2026-12-18, `paths.md`);
2. off its path's own track (another track of a station, a junction set
   otherwise; 2026-12-22, testers: a track 100–150 m from the
   timetable's): counted on from its last place on the path by the way it
   goes, as the real one by its wheel (`SavpeReckoning`); a place of the
   route beside its leading end, up to 200 m (`route_crossings`, twice a
   second), is taken when it is within 200 m of that count, else left
   (another line near has other metres). Never on its path yet: a place
   of the route within 20 m of either end, the farther one. Over 5 km off
   its path with nothing agreeing: not counted on. While its rear is still
   on the path and its head has left it, the head is the train's length
   past the rear (`savpe_leading_end`; 2026-12-26, testers: the rear's
   place was taken, the way left grew by the train's length, and on tracks
   5 and 7 of Тимашевская-1 the last stop was not announced along the
   whole platform);
3. away from it (the train put elsewhere): by its coordinate, as the
   installed САВПЭ goes by the picket: the leading end's milepost against
   the stops' pickets (`SavpeDevice::along_by_km`). The DLLs' (the КЛУБ's)
   where they have one, else the САВПЭ's own, worked out the same way
   (`update_milepost`) for any train.

The stops and their order are the path's; where a near stop's platform is,
the switches ahead tell (2026-12-26, testers: a train taken on another
track had the way to the path's platform, ending 200 m farther). Twice a
second the way ahead of the leading end is walked through the switches as
they lie, 2.8 km (`savpe_platforms_ahead`): a stop within 2 km of its
path's platform takes the platform of the same station found there, its far
end no farther than 800 m from the path's (`SavpeDevice::set_platforms`).
The way shown, the arrival and the standing at it go by that platform.
Whichever switches lead to the track does not matter. Till the route is set
the switches may lie for another track: the way shown is then to that
one's platform, and changes with them. No platform of that station there:
the path's. Of two platforms in a row there ("Павловск п. 8А" and "8Б") the
one whose far end is nearer the path's. A station where the path itself has no platform is not a stop,
on whatever track the train is taken. The log tells when a stop's platform
changes.
The log says when the place is lost and found again.

In the game (`viewer/src/savpe_voice.*`, TrainView): the Train window's
setting "САВПЭ: openRTS / installed (Usavp.dll)" (remembered as
`own_savpe`; openRTS's by default since stage 3, see below).
With openRTS's the next train's `Usavp.dll` (an AuxLibrary, not the
locomotives' `Usavpl.dll`) is not loaded, and the driven train's route
gives the stops. A train whose САВПЭ `Usavp.dll` also runs other devices
(a key not of the САВПЭ's `USAVP_*`: an ИТП's `ITP_*`, ЭД4М, ЭД9М, ЭР9,
some ЭР2; the roller route board's `PMU_*`, the ЭР9П's drawn with a
САВПЭ) keeps that `Usavp.dll` for them
(`LegacyConsist::savpe_runs_other_devices`), and since 2026-12-17 openRTS's
САВПЭ works beside it (`LegacyConsist::savpe_beside`): its screen (the labels'
texts, the screen's objects as the cab file starts them), lamp, keys and
voice are openRTS's, the ИТП's or route board's screens and keys the DLL's;
the DLL's own stop announcements, if it makes any, are not played
(`savpe_announcement_codes`). The log says `САВПЭ: Usavp.dll поезда ведёт и
его ИТП или маршрутоуказатель — она оставлена, САВПЭ openRTS работает рядом
с ней`. Until 2026-12-24 only the ИТП's keys counted: on the ЭР9П with a
САВПЭ (31 `.eng`) that `Usavp.dll` was not loaded, and the route board's
rollers stood still on «Рулон вверх» / «Рулон вниз» (testers; the DLL
turns them, writing the route into the cab's SCREEN displays `PMU_DISP1`,
`PMU_DISP2` and lighting the car's route lights). Before,
such a train had the installed САВПЭ alone, and under openRTS that one
(run by train-check on the ЭД4М and ЭД2Т, the route and train entered by
its keys) stops at «ошибка / нет файла / параметров» till a key is
pressed, shows 0 for the way all along, ПУСК or not, and announces no
stop: the testers' "no distance, no announcements".
A train has a САВПЭ where its cab's `Usavp.dll` names the САВПЭ's
«Сеть» or screen (`USAVP_SW`, `USAVP_DISP`; `LegacyConsist::is_savpe_library`),
as every cab drawn with one does (the ЭД4М, ЭД2Т, ЭД9М, ЭР2Р, ЭР2Т,
ЭР9М, ЭР9Т, the ЭР9П's drawn with one: 377 `.eng` of the installed
content). The same `Usavp.dll` and its script also come in cabs without
one, for other devices alone (46 `.eng`): the ЭР9 and ЭР9П cabs with the
ПМУ alone (`PMU_*`: ЭР9-03, ЭР9П-195, -218, -336 and others), the ЭП2Д
(`USAVP_MODE` alone). There openRTS's САВПЭ neither speaks nor shows
anything nor takes the DLL's place: that `Usavp.dll` runs as installed
(train-check: it plays nothing there), and the log says `САВПЭ: у поезда
её нет (в кабинах нет ни её «Сети», ни экрана) — его Usavp.dll работает
как установлена, САВПЭ openRTS молчит`. With the DLLs the voice is the
driven cab's, as its screen and keys. Until 2026-12-24 any train with
that `Usavp.dll` had openRTS's САВПЭ: in a cab without its screen and
ПУСК it was not driven by ПУСК, so the welcome came 3 s after the start
at the first stop (testers: "the welcome plays as if I had entered the
train, on any electric train without a САВПЭ"), and the ПМУ's
`Usavp.dll` was not loaded.
The stops come from the dispatcher's (an activity, a timetable, Track
control's path), else the path the player was put on. The voices: the
installed `Usavp.sms`'s (the AuxLibrarySound of the car with `Usavp.dll`,
its files relative to its folder) and the route's own (below), matched to
the stops when the train takes its route (`savpe_voice_stops`); an
announcement's files play one after another in the cab, flat, at full
volume in the mixer's "own train" category (`audio::Announcer`). Until
2026-12-20 they were started and never given a volume: the engine starts
every voice silent until `AudioEngine::set`, so every announcement the log
named was played at 0 (testers: "nothing heard all the way"); the keys'
beep the same, and the ДСП console's approach bell. The log has each
one: `САВПЭ (о.п. 343 км): сл343км.wav`; a file not found:
`САВПЭ: нет звукового файла ...`; a file that cannot be played, once a
file, with why: `САВПЭ: файл ... не звучит: WAV формата 0x0031 не читается:
сохраните его как PCM 16 бит (или OGG, MP3, FLAC)`, `... беззвучен: все его
отсчёты равны 0`, `... в звуке игры нет свободного голоса`; the power:
`САВПЭ: выключена (её «Сеть» в кабине): ничего не объявляет`, `САВПЭ:
включена; ждёт ПУСК: ...`; the first ПУСК: `САВПЭ: первый ПУСК: приветствие
(поезд следует до ...)`, and each ПУСК the way it counts or why none (the
first too since 2026-12-28); an informer's button: `САВПЭ: нажата кнопка
«ИНФОРМАТОР» (её ПУСК)`; a train with no path, once: `САВПЭ: у поезда нет
пути (...) — объявлять нечего`.

With `OPENRTS_SOUND_TRACE` and `--sound-offline` (no device, nothing
heard; the mix is made all the same, docs/sound.md) each file is traced as
the mixer takes it and while it plays: `[savpe-sound] <file>: <frames>,
<Hz>, <channels>, file peak, rms; voice, its volume in the mixer (own
train), master; output before: rms`, then `played to its end (<frames>),
output while it played: rms, peak`; the keys' beep: `[savpe-sound] key
beep (...): voice, its volume in the mixer`.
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
  `MODS_OPENRTS/<mod>/SOUND/OPENRTS/SAVPE/<route>/`, the mod named in
  `openrts.ini`'s `[Mods]` (`vfs.md`): a mod not named there is not read
  (the log names such mods at the start: `MODS_OPENRTS: не записаны в
  [Mods] …`).

The files (`.wav`, `.ogg`, `.mp3` or `.flac`). A WAV of any kind an
editor saves (`audio::decode_clip`, 2026-12-20): PCM 8, 16, 24 or 32 bits,
float 32 or 64, A-law, µ-law, IMA or MS ADPCM, an MP3 inside a WAV (format
0x0055), mono or stereo, any rate; the chunks in any order (a `LIST`
before `fmt `, the data before the format), a data size never filled in.
Another kind is told in the log with its format's number and "save it as
PCM 16 bits".

- `<stop>.wav` — the stop's name alone ("Нара"). Its name as the route
  has it; "о.п.", "пл.", "ст." in front, case, ё/е, spaces, dashes and dots
  do not matter (`Калачево.wav` for "о.п. Калачёво", `343км.wav` for "о.п.
  343 км", `зип.wav` for "о.п. ЗИП"); a file named by the first words of a
  name, 4 letters at least, serves it too (`Москва-Сорт.wav` for
  "Москва-Сорт-Киевская");
- `сл<stop>.wav` — optional, a whole "Следующая остановка — Нара, двери
  закрываются" said leaving the stop before; without it the three parts;
- `следующая.wav`, `двери закрываются.wav`, `конечная.wav`, `добро
  пожаловать.wav` (said with the last stop's name at the start), `со всеми
  остановками.wav` (after it), `кроме.wav`, `без остановок.wav`, `с
  остановками.wav` (below); or in Latin `next`, `doors`, `terminus`,
  `welcome`, `all_stops`, `except`, `no_stops`, `with_stops`; or in
  Ukrainian `наступна`, `двері зачиняються`, `кінцева`, `ласкаво просимо`,
  `з усіма зупинками`, `крім`, `без зупинок`, `із зупинками`;
- the last stop (2026-12-21, testers): `перед конечной.wav` before its
  name ("Уважаемые пассажиры, наш поезд прибывает на конечную станцию"),
  `вещи.wav` after it all ("При выходе из поезда не забывайте свои
  вещи"), each optional; or `before_terminus`, `belongings`; or `перед
  кінцевою`, `речі`. When each is said, with the tick «Объявление перед
  конечной, за 200 м» and without it: the table above. One that is not there
  is left out: `САВПЭ: конечная объявляется без того, чего нет: файла перед
  конечной.wav ...`.

"Со всеми остановками, кроме" (2026-12-20, testers): when the train's
timetable leaves stops of its path out (unticked in the maker, between its
first and its last stop; those before the start and after the end are not
left out), the welcome says `со всеми остановками.wav`, then `кроме.wav`
and each left-out stop by its voice (`<stop>.wav`, or the installed one),
in order (`savpe_left_out`, `savpe_all_stops_files`). With no `кроме.wav`,
or a left-out stop without a voice, it says «со всеми остановками» alone
and the log tells, once, what is missing: `САВПЭ: поезд 7161 проследует
остановки (2): Матвеевская, Очаково; приветствие скажет просто «со всеми
остановками», нет: файла кроме.wav (или except.wav, крім.wav) в
SOUND/OPENRTS/SAVPE/Kievskij_hod_RTS`; with them: `... приветствие скажет
«со всеми остановками, кроме» них`.

"Без остановок, кроме" and the express (2026-12-22, testers): of the
stops between the first and the last (those two not counted), when the
train passes more than it makes, the welcome says `без остановок.wav`,
then `кроме.wav` and each stop it makes by its voice; none made: `без
остановок` alone. Such a train may be made an express in the maker (the
"Express" tick under the number, open only then): its welcome says `с
остановками.wav` and the stops it makes. As many made as passed or more:
«со всеми остановками, кроме» as above, an express or not
(`savpe_stops_files`). A file missing falls back a step, the log telling
what is missing: no `с остановками.wav`, «без остановок, кроме»; no `без
остановок.wav`, `кроме.wav` or a stop's voice, «со всеми остановками,
кроме» the stops passed. The installed lines have neither phrase: own
files in the route's folder, as the other phrases.

An installed line's welcomes give these phrases (2026-12-22, testers): of
three files (`welcome`, the last stop, `welcomeAll`) the third is «со всеми
остановками»; of more, the third is said before the stops after it, and
when the train stops at none of them it is «со всеми остановками, кроме»
in one recording (Pavlovsk's `welcomeExcept.wav`). It is said in place of
the two files when there is no `кроме.wav`; an own file of it: `со всеми
остановками кроме.wav` (or `all_stops_except`, `з усіма зупинками крім`).
Before, Pavlovsk's first train (6061: `welcome`, Немцово, `welcomeExcept`,
726 км, Остров) gave its last file, Остров, for «со всеми остановками».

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
start, arrival, departure, the last stop with the tick and without it (the
places, once each, held before the platform, slower than 1 km/h, begun
there, a phrase not there, the stop before right in front), a stop passed
without standing, a stop without a voice, the way by km, the zone to the next stop;
`reckoning_checks`: the count off its path, a place beside taken or left;
`fitted_checks`: a САВПЭ by its «Сеть» or screen, none for the ПМУ or
`USAVP_MODE` alone, an informer without a screen and the number it takes;
`itp_checks`: its `Usavp.dll` kept for an ИТП or a route board).

### Another voice, and the doors first

(2026-12-27, testers.) A route may have several voices, and a train is
given one in the timetable maker (stage 4).

- **A voice** is a folder right inside the route's own-voice folders:
  `SOUND/OPENRTS/SAVPE/<route>/<voice>/` or
  `ROUTES/<route>/SOUND/SAVPE/<voice>/`, in the installation or a mod, by
  whatever name (Cyrillic too): `SOUND/OPENRTS/SAVPE/Kuban_RTS/voice1/`.
  The same name in several places is one voice, in any case of its
  letters. Not inside `SOUND/OPENRTS/SAVPE/`: the folders there are the
  routes'. A folder counts when a sound file right in it is named by a
  word: a folder of texts, or of `1.wav`, `2.wav` alone, is not offered
  (`savpe_other_voices`).
- **Its files** are named as the main voice's. It lies over the main one
  file by file (`savpe_apply_voice`): what it has is said by it, what it
  lacks (a stop, "следующая", the welcome) by the main one, and what that
  lacks by the installed САВПЭ. A stop it names is announced of parts where
  there are "следующая" and "двери закрываются", not by the main voice's
  `сл<stop>.wav`; a main file that names a stop more fully than the
  voice's stays.
- With such a voice the train's own recordings (below) are not played,
  when it says at least one stop of the path.
- **No such folder** (another computer, a folder renamed): the main voice,
  and the log and the САВПЭ timetable window say so: `Голоса «voice1» для
  этого маршрута здесь нет: играет основной.`

"Двери закрываются" may come first: leaving a stop, "двери закрываются" +
"следующая" + the next stop's name (`SavpeDevice::set_doors_first`).
Leaving for the last stop too, with "конечная" after its name and no doors
at the end (testers, 2026-12-29). Only the departures: the welcome, the
arrivals and the last stop's other announcements stay as they are. With the
three parts there, they are said instead of `сл<stop>.wav` (the last
stop's: with `конечная.wav` there too, as the whole recording may say it); a
stop that has a whole recording alone, own or installed, keeps its order
(`doors_can_lead`). The log: `САВПЭ: поезд 6101: «двери закрываются» до
следующей остановки — отправлений 13 из 14`.

Arriving, the stop's name may be said alone (2026-12-28, testers;
`SavpeDevice::set_arrival_alone`, off): without "следующая" and the next
one's name. Leaving is as ever, and so are the last stop's and an arrival
that is one recording whole, which the next name cannot be cut out of. The
log: `САВПЭ: поезд 6101: при прибытии следующая остановка не объявляется —
прибытий 13 из 14`.

Announcements are played in the driver's own cab alone, so nothing of this
goes over the network.

`openrts-path-check ... --savpe --savpe-voice <folder> --savpe-doors-first
--savpe-arrival-alone` prints a path's announcements with them, and always the route's voices.

### An informer without a screen of its own

(2026-12-26, testers.) The ЭП2Д has no САВПЭ screen with keys: the train's
number is entered on the КЛУБ, and the train's own screen (the УПУ) only
shows it. openRTS knows such an informer by the `.eng`: `Usavp.dll` with
`USAVP_MODE` and none of the САВПЭ's «Сеть», screen and keys
(`simulation::savpe_informer`, `LegacyConsist::has_informer`). It is silent
till a train's number is entered on openRTS's КЛУБ (the key of the train's
data, «Р» on the ЭП2Д, «Л» on the ЭД9М; the driver's number, «Ввод», the
train's number, «Ввод») under which this route has a
saved САВПЭ timetable (stage 4). It then takes that timetable and announces
the stops with the voices of its `Usavp.sms`, from its button on (below); in
a cab without the button by itself: the welcome and the departures by the
standing, as a САВПЭ without ПУСК. No timetable of
that number: silent, and the log says so. A number is taken once, as it is
entered (`InformerNumber`): the other cab's empty КЛУБ changes nothing, and a
loaded game goes by its own timetable till another number is entered. A
timetable can be made on this train too ("Train", "Make a САВПЭ
timetable..."), and is taken at once. openRTS writes nothing on the train's
screen. With `Brakes.dll`'s КЛУБ (the КЛУБ setting) openRTS does not see the
number; a timetable made there still works.

The cab's «ИНФОРМАТОР» button is wired to nothing in RTS: no `.eng` names its
number and no library reads it. openRTS finds it by its label in the cab's
`.sd` (`simulation::informer_button`), and it works as the САВПЭ's ПУСК
(2026-12-28, a tester; `simulation::savpe_keyed`): with the train's number
entered the informer waits for it and says nothing; the first press gives the
welcome (if the voice has one; none at the last stop), from it on "следующая"
comes by its timer and the arrivals by the distance; any other press says
nothing. The count of the way that ПУСК starts has no screen here: nothing of
openRTS's is shown on the УПУ yet. The number itself does not give the welcome
(on a САВПЭ's own keys it does, above): it is entered for the КЛУБ. A line on
the screen says that the train is taken and the button is waited for, the Train
window and the timetable's window say so too; without a timetable the button
tells where to get one. A cab with ПУСК goes by ПУСК, a button of that label
there does nothing. For some hours on 2026-12-28 the button said at once what
the stop had not heard yet, else the last announcement again (INFERRED from its
name). How the real button works is not known.

### A train's own recordings

(2026-12-21, testers.) Several lines of the installed САВПЭ also have whole
recordings for single trains: a folder for a train, named by its number and
its ends (`6452_Nara_Aprelevka`), numbered files in it (`1.wav … 17.wav`).
The script's timetable of that train (stage 1: `_S<n>_SOUND / _POS`,
`_WEL_SOUND`) names them in order, one file an entry:

- `_WEL_SOUND`, where there is one, is the welcome; without it the first
  entry is (6452: `1.wav`);
- an entry at POS 0 is said leaving a stop (6452: `2.wav`, leaving Нара);
- an entry with a POS (km × 10, 0.2–0.5 km before the stop's far end) is
  said arriving (6452: `3.wav`, POS 557: Засимова пустынь, 55.43 km). Two
  in a row (a word on the way, then the stop's) are said one after the
  other at the second one's stop; the last two of 6753 are so.

`simulation::savpe_train_recordings` reads them. A train whose entries are
one file each is "whole"; the Moscow line's trains made of parts
(`sled.wav` + a name + …) are not, and keep stage 1's phrases.

They voice a train when its number is the САВПЭ timetable's (stage 4), or
the one entered on its keys (stage 3) where it has no timetable; no other
voice is chosen for it (above); every file
is in the installed content; and they fit its way (`savpe_fit_recording`):
each recorded stop goes to the path's platform nearest its km (within 1 km,
in order), the first after the timetable's first stop, the last at its last
stop, and the timetable stops where they stop, nowhere else. A recorded
stop with no platform on the path is let be (nothing is said there). The
folders' names are not compared (Latin, spelled as each author liked:
"Moscow" for Москва); the km are.

Then each announcement is played whole, as recorded
(`savpe_apply_recording` puts them on the stops,
`SavpePhrases::welcome_whole` is the welcome); "со всеми остановками,
кроме" is not added. The files are played where they lie in the installed
content, as they are: never cut, changed, copied or shipped (their licence
allows no more).

Otherwise the route's voices, as before, and why: in the Train window, the
САВПЭ timetable window and the log.

```
САВПЭ: поезд 6452 — по собственным записям установленной САВПЭ (savpe_tch20_msk/6452_nara_aprelevka), остановок 8
САВПЭ: Голоса поезда 6452: его собственные записи из установленной САВПЭ (…), каждое объявление целиком, как записано.
САВПЭ: Записи поезда 6409 установленной САВПЭ (savpe_tch20_msk/6409_6410_moscow_nara) сделаны для другого пути: … Вместо них — голоса маршрута.
САВПЭ: Озвучить поезд 6213 нечем: записей этого поезда для этого пути в установленной САВПЭ нет, а у его остановок нет голосов (…). САВПЭ ничего не объявит.
```

The installed content (2026-12-21): 25 trains of the Moscow line (line
20: 6452, 6409 and others; its other 38 are made of parts), 2 of
Краснодар–Тимашевская (29: 6703, 6704), 2 of Лозовая (14: 6317, 6326), 3
of the Нижневолжск lines (37: 6753, 6754, 7036) and 43 of Новокузнецк's
(33: named whole phrases, stage 1, in each train's own order). Their way is
taken by most of their steps, as a line's km count can change on the way
(Новокузнецк's go from 386.5 km of one line to 11.4 km of the next).
Folders no timetable in the script names (`6001_6002`, `7191_7192` and
others) have no km and are not used.

Checked on Kievskij_hod_RTS, ЭР2Т on "Калуга-2 - Москва п.15 (приг)", the
number entered on the keys: 6452 Нара–Апрелевка took its 8 recorded stops,
the first ПУСК said `6452_Nara_Aprelevka/1.wav`; 6409 (from Moscow) told
"another way". Tests: `openrts.savpe` (`recording_checks`).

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

**Its colour** (2026-12-28, a tester with a photo of the real one: a vacuum
fluorescent display, 5 × 7 dots, blue-green letters with a halo; the installed
font is a plain green, 54 172 39). openRTS draws the texts of that display
alone (`USAVP_DISP` of the `.eng`, `TrainView::savpe_display`) with the dots of
the same font in the phosphor's colour (96 254 222, off the photo) and a soft
halo about them (`viewer/src/screen_glow`, `CabScreens::set_glow`): the font's
image once more in that colour, and an image with each glyph's halo, laid under
the text on quads reaching 0.9 of a character past it, cut at the screen's
edge. Both are made once, when the cab first shows the screen, from the
installed font; no file is changed, no pass is added, the same in the RTS look
and in the new renderer (its frame is in linear light: the halo's alpha taken
to the 2.2). The dots not lit are the cab's own texture, not touched. It is so
whichever drives the screen, openRTS or the installed `Usavp.dll`. The Train
window's and the start menu's "САВПЭ's screen" tick turns it off: the font's
own colour, as in RTS (`savpe_glow`, on by default; no part of a preset; takes
effect at once).

- **Power** (`USAVP_SW`, the switch as the cab sets it). Off: the screen
  dark, the lamp off, no announcements (the device follows the train
  silently, stage 2). On: "савпэ мвпс" on line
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
  - 3 a star, lit at power on; ТЕСТ turns it off and on: the pause,
    "следующая" waits while it is lit;
  - 4 the way to the next stop in hundreds of metres, counted from ПУСК at
    a stop (or between two, to the one ahead); 0 before ПУСК and once that
    stop is passed beyond its zone (200 m). The first ПУСК since the power
    came counts too, with its welcome (since 2026-12-28); before it 8 and 9
    show no times between stops ("*", "00:00*"), as without a timetable. As the real device: it knows its stops by the
    train's number, so without one "0" (testers 2026-12-18; for a day the
    draft counted it all along, with no number and no ПУСК, taking the
    testers' "no distance" for that, while its cause was the installed
    САВПЭ of the trains with an ИТП, below);
  - 5 the grade under the train in ‰, from its rear to its leading end:
    uphill without a sign, downhill with a minus (2026-12-26, testers; "0.0"
    before that);
  - 6 the cab signal's letter: "з" green, "ж" yellow, "б" white or none,
    "к" red-yellow or red;
  - 7 the metres to the next signal;
  - 8 a star when late; 9 the time left (mm:ss) to the departure from the
    stop it stands at (ПУСК or not), else to the arrival at the next one;
    10 the speed
    it takes to be there in time, at most the limit. Without a timetable
    8 "*", 9 "00:00*" and 10 the limit, as the installed one shows them.
- **Other keys** (F2, ОГР, РЕГ, ПАУЗА, "−", the digits on the run screen):
  nothing, as on the installed one.
- **The keys' beep**: every key beeps while it has power (the cab's
  `SAVPE_PICK.wav` beside its script, else a made one), as the testers
  asked (2026-12-20: on the ЭД9М only ПУСК, ТЕСТ, Ф1, Ф2 and ДОП beeped).
  The installed one, watched with train-check, beeps on ПУСК, F1, F2, ДОП
  and ТЕСТ on every page, on the digits only on its entry pages, never on
  ОГР, РЕГ, ПАУЗА and "−". Beside a `Usavp.dll` kept for an ИТП, that one's
  beep (the script's codes that play `SAVPE_PICK.wav`,
  `savpe_key_beep_codes`) is not played: not heard twice.

In the game (TrainView): with openRTS's САВПЭ the cab's screen and lamp
are drawn from it, and its keys (pressed as any cab key) are read from
the cab. The train number entered on the "поезд" page takes the route's
saved timetable of that number (stage 4); a number not saved: the path's
stops, no times. The Train window's setting is openRTS's by default now:
a player who had the installed one is switched once (`savpe_default`) and
can choose it again.

## Stage 4: the timetable maker

`simulation/savpe_timetable.hpp`; the window `viewer/src/savpe_maker.*`.

- **Where**: an electric train's in the Train window's "САВПЭ" section,
  "Make a САВПЭ timetable..."; a passenger train's (coaches behind a
  locomotive, `tape::hauled_passenger`) in a section of its own,
  "Passenger train's timetable..." (2026-12-25, testers: the САВПЭ is the
  electric trains'), and it needs no САВПЭ in the cab: without one nothing
  is said, the times are in the timetable's window (Ctrl+F11). Or the
  start menu's "САВПЭ: timetable window"
  (`savpe_maker_on_spawn`), which opens it once the train stands on its
  path. Single player only: in a network game neither. There a saved
  timetable is taken by its number on the "поезд" page (2026-12-22,
  testers): the server sends no path, so the САВПЭ builds the route of the
  path the timetable was made on (`path`) and finds the train on it by its
  place, as on a path from the start menu; a path not on the route: the
  log says so, nothing announced.
- **The window**: the path, the voices' line, the number (and the express
  tick, above), the start (the
  departure from the first stop, hh:mm), a passenger train's locomotive
  and traction (below), strict or easy, the stops (tick,
  platform, km, standing −/+, arrives, leaves; above them «Выбрать все»
  ticks every stop, «Убрать все» all but the first and the last, for an
  express, 2026-12-24, testers). The times follow every
  change. Under the express tick: «Двери закрываются» before the next stop,
  «Не объявлять следующую при прибытии» (2026-12-28; off),
  the last stop announced 200 m ahead (2026-12-28; on), and, on a route with
  more than one voice, the voice («Основной», then the folders by name),
  with how many of the train's stops it says (2026-12-27, testers; "Another
  voice, and the doors first" above). All of them belong to the train.
  Chosen once, they stay for the next timetables made, and since 2026-12-28
  (testers) are in the settings (`savpe_maker_voice`,
  `savpe_maker_doors_first`, `savpe_maker_arrival_alone`, `savpe_maker_terminus_ahead`,
  `savpe_maker_strict`, `savpe_maker_express` in `viewer_state.ini`); not
  chosen yet, a timetable the train goes by gives its own, a new one the
  main voice and the usual order. Strict or easy and the express tick are
  always its own in a timetable the train goes by, in a new one as chosen
  last.
  "Make" saves it, and the САВПЭ goes by it at once: an unticked
  stop is passed (not announced, not counted to), the screen shows the
  times.
- **Running times**: the path's speed posts for the train's category and
  its switches off the straight (by the sharpest radius on the switch's
  path: 40 / 80 / 120 km/h), both without the +3 km/h tolerance; in steps
  of 5 m. The allowed speed: the limit, or the train's top speed when that
  is lower (the lowest of its engines', 120 km/h when none says); a
  multiple unit's never over 120 km/h, a suburban train is not let faster.
  The speed aimed at is 10 km/h under it (strict) or 20 (easy), at least
  half of it: a train built for 120 runs at 110 where the post allows 140
  (testers, 2026-12-25). A higher limit only
  once the whole train is past its post. A multiple unit speeds up and
  slows down at 0.6 m/s² (strict) or 0.45 (easy), the same for every one
  (testers' figures).
- **Switches** (2026-12-26, testers: a train taking a side track at
  Ведмидивка): a switch's speed holds from the train signal before it
  (at most 1500 m before), as two yellows mean it, till the whole train is
  over the switch; without such a signal, at the switch itself.
- **A minute more** (2026-12-26, testers) on the way to the first stop
  after the start, for the brakes tried on the move, and another on the way
  to the last one, for arriving at a red signal; with only two stops, both.
  A hand-set arrival is called too early by the limits alone, without them.
- **The passing time** (2026-12-28, testers) of a platform not ticked
  between two stops is when the train's head reaches its far end: by the
  same run, the minute for the brakes before it, the one for the red signal
  after it, what else there is to spare (the rounding to 30 s, an arrival
  set by hand) spread over the run evenly (`savpe_running_times`,
  `SavpeTimetableStop::passing`). Shown in the Ctrl+F11 window.
- **A passenger train** (2026-12-23, testers: a loco-hauled one speeds up
  far slower than a multiple unit). «Поезд: ЭП2К-025 + 16 ваг., 1063 т»
  in the window: the driven train. A locomotive with no coaches, or a
  timetable saved as a passenger train's, has the choice of the two
  («Электропоезд» or «Пассажирский», the default behind a locomotive); a
  multiple unit (as the brake journal tells it, `tape::multiple_unit`)
  has nothing to choose. Cell by cell (5 m) it speeds up at the timetable's rate, 0.15
  m/s² strict and 0.1 easy (testers' runs, 2026-12-24,
  `savpe_passenger_acceleration_*`), but no quicker than its traction
  allows, a = (F(v) − W(v) − G) / (m (1 + γ)):
  - F(v), the traction: each engine that pulls (MaxPower 10 kW and more)
    gives min(MaxForce, MaxPower / v) (v at least 0.5 m/s, 300 kN without
    MaxForce: the keyboard controller's rule), summed; no adhesion limit
    (testers: an ЭП2К seldom goes past half of its adhesion). A DLL
    engine's MaxForce is often far
    above what its DLL pulls (3880 kN in the ЭП2К's .eng, 6600 kN in a
    ЧС2's), so the window shows the summed force as «Сила тяги, кН» to be
    typed over (MaxPower beside it); the typed force is saved and kept
    for the same locomotive.
  - W(v): every car's running resistance, its Friction as the train's
    step takes it (`running_resistance`, rts1.exe's law), tabled every 10
    km/h up to 200 (beyond: along the last step). Curves are not counted.
  - G: the grade's force on the whole train, m g × (the height at its
    front − at its rear) / its length; the heights are the track's at
    every joint of its sections along the path (`SavpeLimits::heights`,
    a section is of one grade). A multiple unit's times take no grades.
  - γ = 0.06, the rotating masses' usual share for a passenger train (the
    game's own train has none: a small margin).
  - Slowing down at one rate: 0.4 m/s² strict, 0.25 easy (testers' runs)
    (`savpe_passenger_braking_*`). The speed aimed at as above (10 or 20
    km/h under the limit).
  - A train too weak for a grade is taken to crawl at 5 km/h there, not
    to stall.

  Worked out so for 16 cars of 58 t (a coach's Friction of the installed
  content, 785 N/m/s, −0.1, 5, 10.6, 1.55), 0 to 100 km/h on the flat,
  strict / easy: at the rate alone 185 s, 2.57 km / 278 s, 3.86 km; an
  ЭП2К by its .eng (135 t, 3880 kN, 3200 kW) 223 s, 3.50 km / 289 s,
  4.15 km (its traction below 0.15 m/s² above about 60 km/h); a ЧС2
  (126 t, 6600 kN, 4180 kW) 196 s, 2.86 km / 278 s, 3.86 km. The ЭП2К
  with 120 kN typed in (about what F5 shows while it speeds up, testers)
  323 s, 4.68 km either way: its traction is below both rates. A
  passenger train without a locomotive's figures runs at the rates
  alone.
- **Stations and halts** (2026-12-20, testers: every platform came out a
  station): a stop whose name is one of the route's station base's
  stations (the `.rtsdb`'s route points, `savpe_mark_halts`; a name one
  letter off, or with ё for е, the same) is a station, every other
  platform a halt (о.п.); a name marked "о.п.", "пл." or "... км" is a halt
  all the same. A route without a base: by the marks alone. On
  Kievskij_hod "Москва-Пасс. - Сухиничи-Гл. (пасс)" Матвеевская,
  Востряково, Переделкино, Мичуринец, Кокошкино, Победа, Дачная and others
  are halts now; Солнечная stays a station (it is one in the base: its
  tracks and signals).
- **Standing**: 30 s at a halt and 60 s at a station by default, in steps
  of 30 s, with no limit of 10 min (2026-12-25, testers; under a day); the
  − and + buttons may be held. A worked-out arrival on 30 s (2026-12-21,
  testers): down when less than 5 s past one, else up (14:05:03 is
  14:05:00, 14:05:12 is 14:05:30); departure = arrival + standing; the
  last stop has no departure.
- **An arrival by hand** (2026-12-20): typed in its row (hh:mm or
  hh:mm:ss, then Enter), as the start is; the departure follows by the
  standing, the times after it go on from there. «By the limits» gives the
  worked-out one back. One earlier than the train can be there by the
  limits is kept and named under the table ("not before hh:mm:ss"). Past
  midnight: the day nearest the worked-out arrival.
- **The number**: four digits, the first 6 or 7 (a passenger train's: 1
  to 998, or such a one); odd or even by the way
  the line's own trains run (2026-12-21, testers with MDD's наряд: on
  Pavlovsk's line 6001 runs Павловск-1 - Ильичёвск-2, the kilometres
  falling). The installed САВПЭ's timetables tell it
  (`SavpeVoiceLine::odd_direction`: each train with a way votes, an odd
  one for its way, an even one for the other; a third of them agreeing
  over the rest); `openrts-path-check --savpe` prints it per line. A line
  whose trains do not tell, or no line: odd and even both taken (testers
  2026-12-21: the kilometres rising or falling say nothing of it; on
  Kuban the odd trains run from Krasnodar to Titarovka, the kilometres
  falling, as its line 29's trains tell). The window says what does not fit; "Make"
  waits for a number that fits (by the line's trains), a start that reads
  and two ticked stops. A number already saved: replace it, or keep the saved one.
- **The file**: `<user data>/savpe/<route folder>.txt` (user data:
  `%LOCALAPPDATA%\openRTS`, or the program's folder with `portable.txt`);
  the route's own files are untouched. Lines of tab-separated fields:
  `train <number>`, `path <name>`, `driving strict|easy`, `start hh:mm:ss`,
  `stop <1 stops, 0 passed> <standing, s> <km> <s station, h halt>
  <arrival> <departure> <name>` (a time "-": none), after a stop
  `arrive hh:mm:ss` for its arrival set by hand (older openRTS skips the
  line), `end`. A passenger train's (2026-12-23; older openRTS skips
  them): `kind passenger`, `hauled <cars> <mass, t> <force, kN> <power,
  kW> <locomotive>` and `resistance <N at 0 km/h> <at 10> ... <at 200>`,
  what its times were worked out with. A train with another voice or the doors
  first (2026-12-27; older openRTS skips them, and loses them when it saves
  a timetable of this route): `voice <folder>`, `doors first`. Since
  2026-12-28 so are `arrival alone` (arriving, no next stop), `terminus
  arrival` (the last stop not told of ahead)
  and, after a stop not ticked, `pass hh:mm:ss`, its passing time; a
  timetable saved before has none till it is made again.
- **A saved game** (2026-12-21, testers) keeps the number the train goes
  by (`savpe_train=` in its `[engineer]` part); loading it takes that
  timetable again from the file, its voice and order with it. A save without it, or of a network game,
  takes none.
- **Taken back** by its number on the "поезд" page (an informer without a
  screen: by the number on the КЛУБ): the stops matched by name in order (km within 1); the path's stops not in it are passed, its
  stops not on the path are told in the log.

`openrts-path-check <root> <route> x [path...] --savpe` prints the maker's
times for each path too (a 130 m train at most 120 km/h, every stop,
strict and easy).

### The path changed on the way

The path edited in Track control, point by point or saved over the same
name: the САВПЭ takes its stops anew and goes on from where the train is
(2026-12-25, testers: it kept the path's first version). ПУСК stays
pressed, the welcome is not said again, the time stood and what was said of
a stop that stays are kept; a stop put in before the next one is the next
now. Each route made has its number (`TrainRoute::made`): the new one often
lies in memory where the old one lay, and was taken for it. In a network
game the dispatcher's routes and switches change nothing here: the САВПЭ
goes by the path of the timetable taken.

### The timetable while driving

Ctrl+F11, or the Train window's "САВПЭ" section ("Show the САВПЭ
timetable"; a passenger train's: "Passenger train's timetable", "Show the
timetable"): a window with the train's number and path, the stops the
САВПЭ goes by (station or о.п. by the base), each with its arrival and
departure, when the train came and left (or passed), late or early at
each; between them the platforms it goes through without stopping,
"passed" and the time worked out (2026-12-28, testers), for the driver
alone: the САВПЭ says nothing there, such a platform is no next stop, and
the train's lateness is not by it; above them where the train is ("Next: Б, 1.8 km on; arrives at
12:05:07", or standing at a stop, the time to its departure) and how late
or early it runs (on time within 30 s). A stop of the timetable gone
through without standing counts by its departure, as if the train had
left there, and the window says "Went through Б without stopping" till
the next stop (2026-12-21). The next stop's row is marked;
the stops behind are grey. Without a timetable: the path's stops and how
to get one; with the САВПЭ off or waiting for ПУСК, that. The names wrap,
the table scrolls sideways in a narrow window. Remembered open or shut
(`savpe_timetable_window`). F11 alone stays the scenario's window.

## Stage 5: checks

Tests: `openrts.savpe`: `panel_checks` (the start, the entry pages, the
number given to the game, the run screen with a train, the signal letters,
ТЕСТ, ПУСК and the way, standing and late, power off, no way without a
train), `own_voice_checks` (the phrases and
names of a folder, a later folder's file, a name beginning with "сл", a
name's first words, what the device says with them), 2026-12-27
`doors_first_checks` (an ordinary departure turned, the welcome, the
arrivals and the last stop's not, a whole recording, a phrase missing),
2026-12-28 `arrival_alone_checks` (the name alone on arriving, all else as
it was, one recording whole) and
`other_voice_checks` (which folders are voices, a mod's and the route's as
one, any case, one over the main one, a voice not there), and
`timetable_checks` (a run at one limit, the top speed, a lower limit on
the way, the train's length, a switch, strict against easy, the times with
and without a stop, the number's rules, the file written and read back, a
saved timetable on a changed path, the clock, the `voice` and `doors`
lines); 2026-12-20 `pusk_checks`
(nothing before the first ПУСК, the welcome, arriving by the distance,
ПУСК between two stops; 2026-12-21 the timer: 15 s before the departure,
late 15 s after the stop, the pause, no timetable, without the key, a
stop left before its time; the power off and on with and without the key, the screen before
and after the first ПУСК; 2026-12-28 the way counted from the first ПУСК, also
between two stops, after the power and another train, none at the last stop or
with the place not known; the informer's button as ПУСК, which key drives a
cab's device), `station_base_checks` (halts by the base, the
marks, a letter off, the standing), `hand_arrival_checks` (kept, too
early, past midnight, the `arrive` line), 2026-12-23 `hauled_checks` (an
ЭП2К with 16 cars from their definitions: the cars, mass, traction and
resistance; the flat strict and easy against the worked-out figures,
slower than a multiple unit; 10 ‰ up and down; too weak for 30 ‰: a
crawl; the times by the traction, none without it; the `kind`, `hauled`
and `resistance` lines), `key_beep_checks`, `except_checks`
(«кроме» by its names; 0, 1 and several stops left out; no `кроме`
file; a stop without a voice; left out only between the start and the
end; the welcome at the first ПУСК; «без остановок, кроме» and the
express, their names, fallbacks and the `express` line).
`openrts.screen_glow`: the screen's colour (the dots and the halo made of a
font, the halo's fall and edges, a frame in linear light; on the asked
display's texts alone, the light under the dots, cut at the screen's edge, the
other displays and the setting off as the cab has it).
`openrts.savpe_route`: a timetable's voice and order along a path, a voice
not there; the last stop by the platform of the track the train is on. `openrts.savpe_maker`: the maker's window by the mouse (the
tick, the voices' list, the choice kept for the next trains, the file) and
nothing past its edge from 1000 down to 360 px. `openrts.sound`:
`test_wav_kinds` (every WAV kind above decodes to its tone, the odd
layouts, what is not read says why), `test_announcer` (a voice not given
its volume is silent; the announcer's file reaches the mixer at full
volume and is in its output; a broken, a silent and a missing file told
once each).

In the game (2026-12-20), ЭР2Т-7232 on Kievskij_hod "Москва-Пасс. -
Сухиничи-Гл. (пасс)" with 11 own voices in a mod, each a different WAV kind
(PCM 8 to 32, float, A-law, µ-law, IMA and MS ADPCM, MP3 inside WAV, `LIST`
first, data size 0), the keys pressed by `OPENRTS_TEST_SWITCHES` and the
sound mixed with `--sound-offline`: nothing before ПУСК; every key beeped
(volume 1); train 7161 entered with the keys; the first ПУСК: welcome +
Солнечная + all stops; ПУСК at the stop: next Москва-Сорт + doors closing.
Each file went to the mixer at volume 1 (own train 1, master 0.5) and the
output while it played had the file's level times the master (rms 0.354 ×
0.5 ≈ 0.177, against 0.004 before). A GSM WAV (0x0031) and an all-zero WAV
put in their place were each named once in the log. The timetable window
and the maker were captured with `--capture-ui`.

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
