# The tape

RTS's "tape roll": while it rolls, the game writes a text line about one
locomotive every game second. RTS's `lenta.xls` (an Excel book with the
macro `ImportWRLenta`, shipped in `RTS\` of RTS 0.44.1) reads such a file
into a table: the distance, the speed, the signal ahead, the pressures, the
limit, and more. openRTS writes the same file in the same format, and draws it in a window
of its own as a speed recorder's paper (the tape window, below).

Source: `rts1.exe` (functions below), and the macro in `lenta.xls`.
openRTS: `simulation/tape.hpp` (the line, the file, reading it back),
`TrainView::tape_*` (the keys, what goes into a line), the DLL host
(`RTSGetInteger` / `RTSSetIntegerG` 7), `viewer/src/tape_view.cpp` (the
window).

## Keys

| RTS keys | openRTS keys | What |
|---|---|---|
| Ctrl+Num5 | Ctrl+`` ` `` | start the tape on the locomotive driven; stop it (on whichever locomotive) |
| Num5 | — | while it rolls: which locomotive it records |
| — | Ctrl+F9 | the tape window: the tapes drawn as a speed recorder's paper (openRTS's own, below) |

RTS (CONFIRMED, `0x402C88` key 0x65, `0x414B40`, `0x414C10`):
- Ctrl+Num5 stops a tape that rolls. Otherwise it starts one on the current
  locomotive, if that is a locomotive with an `Engine` (a DLL engine): the
  file opens, `LocoFlags |= 0x10000`, the message "Tape rolling". A file
  that cannot be opened starts nothing.
- Num5 alone, while the tape rolls: "Recording loco <LocomotiveSeries>[<number>]".
- The F5 car list marks the recorded car with ` [TAPE]` (`0x408574`).
- The tape stops when the game ends (`0x40521C`) and when the locomotive is
  taken out of the game (`0x503A90`).

openRTS:
- Any locomotive he drives can be recorded (with a DLL, a native plugin, or
  the keyboard driver). What only a DLL keeps (throttle, sand, ЭПТ, the
  equalising reservoir, the consumption) comes from the DLL's `Engine`; for
  the keyboard driver from its handles; otherwise 0.
- The tape follows its car through couplings and stays on it when he drives
  another one, as in RTS.
- The F5 list marks the car with ` [ЛЕНТА]` (` [TAPE]` in English).

## The file

RTS (CONFIRMED, `0x504FA8`): `<RTS>\RTS_TAPES\YYYY.MM.DD_hh_mm_ss_<series>_trainlog_rts.txt`,
the computer's date and time at the start, `<series>` the engine's
`LocomotiveSeries` (ENG `+386`). The folder is made when missing; the file is
created anew (`CREATE_ALWAYS`) and shared for reading.

openRTS: the same name in `RTS_TAPES` of its own data folder
(`%LOCALAPPDATA%\openRTS\RTS_TAPES`), not in the RTS install. A series with
characters Windows refuses in a name gets `_` for them; an engine without a
series gives its file name.

## When a line is written

RTS (CONFIRMED, `0x424488`): the frame time is added up; at 1 s or more a
line is written and the count goes back to 0.

openRTS: each game second, in the fixed simulation step; the second is taken
off the count instead of setting it to 0. RTS's lines come a frame late each
(a second and a frame apart), and `lenta.xls` takes each line for one
second when it adds the speeds up into the distance.

## The line

ASCII, fields separated by `#`, ending in CR LF (`0x5050B0`). Pressures are
in psi: RTS's atm × 14.69. 47 fields:

| # | Format | What (RTS) | `lenta.xls` column |
|---|---|---|---|
| 0 | `%0.3f` | `Wagon::Velocity`, m/s | Скорость (× 3.6); the sum of the lines: Ордината |
| 1–3 | `%i` | the game clock h, m, s (0 ≤ t ≤ 86400; negative wraps) | Время |
| 4 | `%i` | the train's signal aspect ahead (train `+0xA0`) | Сигнал |
| 5 | `0` | | |
| 6 | `%0.2f` | `TrainPipePressure` (`+0x64`) | ТЦ |
| 7 | `%0.2f` | `IndependentBrakePressure` (`+0x34`) | ТМ |
| 8 | ` %0.2f` | `BrakeCylinderPressure` (`+0x60`) | ЛТ |
| 9 | `  %0.3f` | the distance to that signal, m (train `+0x7C`) | До светофора |
| 10 | `%i` | the aspect again | |
| 11 | `%0.2f` | x in the tile (−`TrPos[0].X`, MSTS's axes) | |
| 12 | `  %0.2f` | y | Y |
| 13 | `%0.2f` | z | |
| 14, 15 | `%i` | tile x, z | |
| 16–18 | `0#0#8` | | |
| 19 | `%i` | `Engine::ThrottlePosition` | |
| 20 | `1.00` | | |
| 21, 22 | `%i` | pantograph 1, 2 up (`PantoRaised` bits 0, 1) | |
| 23–25 | `5#2#0.00` | | |
| 26 | `%0.3f` | the speed limit in force, m/s (`0x4FB630`) | |
| 27 | `0` | | |
| 28 | `   %0.2f` | `Engine::Sanding` | Песок |
| 29 | `  %0.2f` | electric: `PowerConsuming` / 1000; diesel: `FuelConsuming` | Расход энергии/топлива |
| 30–32 | `%i` | the computer's clock h, m, s | Время(реал) |
| 33 | ` %E` | the train's mass, kg (every car's `Wagon::Mass`) | Масса поезда |
| 34 | `%i` | cars | Вагонов |
| 35 | `%i` | locomotives not cold (`IsLocomotive` and not `LocoFlags & 8`) | Локомотивов |
| 36 | `1` | | |
| 37 | `  %E` | the train's length, m | Длина поезда |
| 38 | `%i` | 3 electric, 2 diesel, 0 other | |
| 39 | `%i` | the season (0 spring … 3 winter) | |
| 40 | `%i` | the weather (0 clear, 1 snow, 2 rain) | |
| 41 | `%i` | ЭПТ engaged (`BrakeSystemsEngaged & 2`) | ЭПТ |
| 42, 43 | ` 0.00#-4663` | | |
| 44 | `%0.3f` | the speed limit again | Ограничение (× 3.6) |
| 45 | `%0.3f` | `Engine::UR` (the equalising reservoir) | УР (when present) |
| 46 | `%0.3f` | the kilometre by the posts (train `+0x70`), −1 none | |

Notes (RTS, CONFIRMED unless marked):
- **The aspect** (4, 10) is the signal pass's (`0x508520`): the aspect of
  the nearest obeyed head ahead, 0 when there is none. The distance (9) is
  not cleared then and keeps the last one. RTS writes 8 instead of the
  aspect when the signal lies beyond what `0x47FE14` finds from the train's
  end (UNKNOWN what: PROBABLE the end of its path); openRTS does not.
- **The limit** (26, 44): the route's `SpeedLimit` (100 m/s without one),
  lowered by the train's track limit (`+0x68`), signal limit (`+0x6C`) and
  `+0x90`, each only when set.
- **The kilometre** (46): from the nearest kilometre post behind within
  5 km, counting up or down as the next one ahead tells (`0x508520`, the
  bit `0x800000` of the train's flags). openRTS: while its КЛУБ's ЭК keeps
  to a line the train is not on (past a fork, К1), that line's, as on the
  screen: a real КЛУБ writes the ЭК's (testers 2026-12-31).
- **The labels** of `lenta.xls`'s columns 6–8 read ТЦ, ТМ, ЛТ, while its
  macro names them `TM`, `LM`, `TZ`: field 6 is the brake pipe. Its signal
  names (1 КЖ, 2 Б, 3 Ж, 4 Ж-Ж, 5 Ж, 6 З, 7 З, 8 К, otherwise -) are the
  macro's reading of RTS's `SignalAspect` (0 STOP … 7 CLEAR_2).
- In RTS 0.44.1 the line ended at field 44; the macro reads 45 only when it
  is there.
- The constant fields are RTS's, written as they are.

## The DLLs

RTS (CONFIRMED):
- `RTSGetInteger(loco, 7)` (`0x43929C`): 0 no tape, 1 rolling on another
  locomotive, 3 rolling on this one.
- `RTSSetIntegerG(loco, 7, value)` (`0x43939C`):
  - `value` 0: stops the tape when it rolls on this locomotive (1), else 0;
  - otherwise, with the tape on this locomotive: 2 without bit 4, with it a
    new file; on another one: 0 without bit 2, with it that one stops;
    then the file opens (0 when it cannot) and the tape rolls on this
    locomotive (1).

openRTS: the DLL host answers the same from the car the game names, and the
game opens the file after the step; the host answers 1 without knowing
whether the file opens. `LocoFlags` 0x10000 marks the car the tape rolls on.

## The tape window (openRTS)

RTS has none: its tapes are read in `lenta.xls`. openRTS draws a tape as a
speed recorder's paper, in the manner of the 3СЛ-2М (its look, not its
scales): Ctrl+F9, or "Speed recorder tape" in the game panel, and without
the game in `openrts-tape.exe` (below). Both draw the same paper
(`tape/`: `openrts_tape_ui`'s `TapeViewer`; the game's window is
`viewer/src/tape_view.cpp`, a frame around it).

- **The tapes:** the files of `RTS_TAPES` in openRTS's folder and in the RTS
  installation's (marked "RTS"), the newest first. The one rolling is read
  as it grows and followed; a new tape is followed when the window showed
  the one rolling.
- **By the path or by the time.** By the path as the recorder's paper runs:
  each line a second at its speed (by its size, backing too), so a standing
  takes no paper. By the time: a line a second.
- **The lanes,** top to bottom:
  - the speed, 0–150 km/h (0–220 when the tape went above 145); the limit in
    force, in steps (not drawn above the scale, as RTS's 100 m/s without a
    limit); in red where the speed was more than 0.5 km/h above the limit;
    the stops of 10 s and more, with how long;
  - the time pen: across its lane in ten minutes of the game's clock, then
    back, the clock at each tooth; by the path a standing draws it up and
    down in place;
  - the cab signal: a ribbon in the lamps' colours, with `lenta.xls`'s names
    (З, Ж, Ж-Ж, КЖ, Б, К); `К/—` is 0, STOP or no signal (the line does not
    tell them apart);
  - the pressures, 0–7 kgf/cm²: the brake pipe (field 6), the brake
    cylinder (8), the independent brake's cylinder (7, where it was used:
    MaDaDev's multiple units brake their ЭПТ through it, Brakes.dll filling
    it in every car), the equalising reservoir (45, when the tape has it);
    the brake journal's events, when it lies beside the tape: a stroke and
    the event's first words ("кран V", "экстренное"), emergencies in red;
  - the profile (below): the grade of each element in per mille, rises
    above the line and falls below it, and the height;
  - under the paper: the path from the tape's start, or the game clock; the
    kilometre posts passed (field 46).
- **The findings** of the automatic analysis (below): a numbered flag at the
  top of the speed lane; the one chosen in the list shaded on the paper.
- **The values** of the line under the cursor (else the one chosen, else the
  last), below the paper: the game's and the computer's clock, the path, the
  kilometre, the speed, the limit, the signal and the distance to it, the
  throttle, sand, the pantographs, the pressures, ЭПТ, the consumption, the
  grade and the height, the driver's valve and the events from the journal,
  the findings there, the train.
- **The summary** above it: the path, the time, the top speed, the stops,
  how many times above the limit and the most above it. The 0.5 km/h and the
  10 s are openRTS's own, not a decoding standard's.
- The wheel scales, a drag scrolls (and stops following the end), a click
  chooses the line (and its row in the table), a double click shows the
  whole tape.
- **"Analysis, table, rules"** opens the panels under the paper (off at
  first in the game, on in `openrts-tape.exe`): the findings, the table and
  the rules (below).

Reading (`parse_tape_line`, as `ReadLenta`): fields 0..44 must be there and
be numbers (RTS 0.44.1's lines end at 44), 45 and 46 are read when there; a
line that is not a tape's is counted and left out. `TapeReader` reads the
whole lines added since the last time; the one being written waits.

## Handed in for decoding (2026-12-30)

In a network game (openRTS server and game, protocol revision 8) a driver
hands his tape in at the trip's end, and the server decodes it by itself
(testers).

- **The tape is kept by itself** in a network game while the player drives:
  it begins when he has an engine and ends 10 s after the train is no longer
  his, or when the game closes. A tape he or the cab's DLL stops is not
  begun again on that engine; one of less than 20 m is deleted. Off: Esc →
  "Game" → "A tape in a network game" (`network_tape=0`); then the key starts
  it as everywhere. The tapes stay in `RTS_TAPES`, sent or not.
- **The button.** The window "Tape for decoding" opens by itself when the
  trip is over (3 s without a train, or the tape stopped by the key): "Send
  for decoding", "Show the tape". The same on the way: Esc → "Exit" → "Send
  the tape for decoding" (from 100 m; the tape ends there and a new one
  begins), and in the tape window (Ctrl+F9) for any tape shown. **Nothing
  goes to the server without the button.**
- **What goes:** the tape and its brake journal, one zip
  `<tape>_trainlog.zip` (a four hours' tape about 1 MB), in pieces of 32 KB,
  one at a time, at most 0.25 MB/s: the trains' messages and the voice are
  not held up. The connection lost: sent again from the start after the
  player is back.
- **What comes back:** the figures of the run and the findings of the
  automatic analysis below (300 at most, the count of the rest said), by the
  server's rules: `tape-rules.json5` in the server's folder, or openRTS's
  own. The driver sees them in the same window, the server's owner in the
  panel "Tapes" (`tapes` in the console); "Show the tape" there opens the
  chosen one in `openrts-tape.exe`, by the same rules. The dispatchers are
  not told: the tape is the organiser's (testers).
- **On the server** the zip is kept in `<data>/tapes` as
  `<start>_<series>_<nick>_trainlog.zip`, its findings beside it
  (`.report.json5`); `openrts-tape.exe` and the game's tape window open the
  zip as it is. A server started within 24 h lists the last tapes again.
  Nothing there is deleted by the server; it takes no more when the folder
  has 4 GB, the disk less than 1 GB free, a player has sent 20 within an
  hour or 64 wait. The same tape sent twice is kept once.
- **Off:** "Take the drivers' tapes for decoding" in the start form and in
  the panel, `--no-tapes`, `tapes off`.

An older server or game: no button, all else as before. RTS's own client
and server have nothing of it.

The code: `openrts/tape/archive.hpp` (the zip), `report.hpp` (what was
found, as a text), `report_view.hpp` (its table), `server/tape_desk.hpp`,
`viewer/src/tape_handin.hpp`; the messages in net.md (42, 43).

## openrts-tape.exe

The tape window without the game (`tools/tape-view`, OpenGL; no wgpu, no
RTS installation needed): `tools\openrts-tape.exe` in a release.

- **Opening a tape:** drop a tape (`..._trainlog_rts.txt`), its brake
  journal (`..._openrts.csv`) or a handed in one (`..._trainlog.zip`, above)
  on the window; give it on the command line
  (`openrts-tape.exe tape.txt`, so Windows' "Open with" works); "Open a
  file..."; or choose it from the list: `RTS_TAPES` in openRTS's folder
  (`%LOCALAPPDATA%\openRTS`) and in the RTS installation (marked "RTS"),
  found as the game finds it (its `root=` in viewer_state.ini, else up the
  folders from the program, else the registry). With no RTS installation
  the list has openRTS's tapes only.
- **A tape being written** is read as it grows; the list is looked at again
  every 5 s, and a tape written in the last 15 s is followed.
- **The brake journal** beside the tape (`_openrts.csv`, below) is read with
  it: its events on the paper and in the table, the driver's valve, the
  emergency braking by its events.
- **The kind of traffic** (вид движения) the rules take the tape for: the
  brake journal's (below), or chosen in "kind of traffic" for a tape without
  it (an older one, RTS's): freight, passenger, a multiple unit (МВПС),
  other. A tape chosen anew is the journal's again.
- Its settings (the columns hidden, the panels shown) are in
  `openrts-tape.ini` in the user's folder; the language as the game's
  (viewer_state.ini's `language=`, read only).

The command line:

| | |
|---|---|
| `openrts-tape [file] [--rules file.json5]` | the window; the rules from that file (else `tape-rules.json5` in the user's folder) |
| `openrts-tape file --capture out.png [--size 1600x1000]` | a still picture after 10 frames, then out; with `--panel findings\|table\|rules`, `--no-panels`, `--line N` (the line N, from 1, chosen), `--by-time` |
| `openrts-tape file --findings` | the summary and the findings printed, no window |
| `openrts-tape file --export-csv out.csv` | the table, every column, as CSV, no window |
| `--kind freight\|passenger\|multiple_unit\|other` | the kind of traffic the rules take the tape for (else the journal's) |

## The profile

The tape holds the car's position every second: fields 11..15, x, y, z in
the tile (y the height) and the tile, to 0.01 m (RTS's tapes as openRTS's).
So the track's profile comes from the tape itself, with no route, TDB or
RTS installation (`tape_profile`, `tape/src/profile.cpp`):

- the path along the ground from the positions (the tile edges joined);
- the heights against the path simplified (Douglas–Peucker, 0.04 m), then
  neighbours within 0.3 ‰ joined and stretches under 60 m given to a
  neighbour: elements of a grade each, in ‰ (+ rising);
- a jump (a move by the map, a new train: more than twice the speed plus
  150 m in a second) starts a new piece.

A tape whose lines are all at 0 (none known) shows "no profile" and why;
one whose train never moved too. The profile is under the car the tape
rolls on, not the train's average.

## Automatic analysis

The findings list (`tape/src/analysis.cpp`): each with its time, the place
(the kilometre and picket by the posts, field 46, else the km from the
tape's start), its rule, the value and what it is; a click shows it on the
paper. Each rule is a check with its thresholds; the built-in ones:

| Rule | Check | Finds | Thresholds | Whose |
|---|---|---|---|---|
| `set_overspeed` | `set_overspeed` | the speed above the track's set speed (the journal's `установленная_кмч`), a violation, the gravest | `margin_kmh` 5 (the speedometer), `device_margin_kmh` 1 (the КЛУБ, САУТ, КПД), `min_seconds` 1 | the testers' |
| `overspeed` | `overspeed` | the speed above the limit in force (field 26); with the journal's set speed only where it is under it (a scenario's limit), the rest is `set_overspeed`'s | the same | the testers' |
| `cab_red` | `cab_red` | К on the cab signal (the journal's `огонь_АЛСН` 0, the ЭПК key on) with the train moving: a signal at stop passed. By the rules, a fact: the train stopped before it (since the cab last showed a code, Б .. З), with the КЛУБ the ВК pressed (the journal's `ВК`), at most `max_kmh` under К until the codes come. Else the gravest violation, the reasons said (no stop, no ВК, too fast). К lit on a standing (the frequency changed) is no passing; the ВК with the РБ (Б, shunting) is Б. Without the journal's `ВК` (an older journal, a DLL's own КЛУБ) the stop and the speed only, the finding says so | `min_speed_kmh` 1, `max_kmh` 20, `min_seconds` 1 | the testers' |
| `stop_signal` | `stop_signal` | a signal at stop (К) passed with the train moving: the distance to it falls to `reach_m`, then jumps to the next signal | `reach_m` 30, `min_speed_kmh` 0.5, `stop_and_proceed` 0 (1: КЖ too) | openRTS's |
| `red_approach` | `red_approach` | above `max_kmh` within `reach_m` of a signal at stop the train comes to (под красный): the aspect 0 (the journal's `STOP`) or 8, and STOP_AND_PROCEED (every signal; with the journal's cab signal, only while it shows КЖ or К) | `reach_m` 400, `max_kmh` 20, `stop_and_proceed` 1, `min_seconds` 1 | the testers' |
| `cab_kzh` | `cab_kzh` | above `max_kmh` under КЖ on the cab signal | `max_kmh` 60, `min_seconds` 1 | the testers' |
| `emergency` | `emergency` | emergency braking: the journal's events (`экстренное`, a car's front), one within `episode_s`; with no journal the pipe falling by `drop_atm` within `window_s` to below `below_atm`; the stopping distance; begun standing, left out. By the ЭПК or the КОН a violation; by the driver's valve alone (its cars' accelerators with it) a fact; the cause not known (an older journal, no journal), a violation | `episode_s` 10, `min_speed_kmh` 1 (0: standing too), `valve_fact` 1, `drop_atm` 1.5, `window_s` 3, `below_atm` 1.0 | the testers' |
| `stop` | `stop` | standings after the train moved, a note | `min_seconds` 10 | openRTS's |
| `epk_off` | `epk_off` | moving with the ЭПК key off (the journal's `АЛСН_вкл` 0) | `min_speed_kmh` 1, `min_seconds` 3 | openRTS's, waits for the testers' data |
| `klub_curve` | `klub_curve` | the speed above the КЛУБ's or the БЛОК's permitted (field 47: its curve to a signal or a limit, САУТ's), where it is not above the limit in force nor the set speed (by more than 1 km/h); a remark (`warning`), lighter than a violation; none where the journal's `ЭК` is 0 | `margin_kmh` 0, `min_seconds` 1 | the testers' |
| `no_map` | `no_map` | moving in the train mode with the КЛУБ or the БЛОК without its electronic map (the journal's `ЭК` 0) | `min_speed_kmh` 1, `min_seconds` 10 | openRTS's, waits |
| `k799` | `k799` | the КЛУБ's command К799 entered (the journal's `К799`), standing or moving: forbidden in RTS, with no exceptions (it is for an automatic block out of order, which RTS has not; not to get Б either); each time it is in force | none | the testers' |
| `wheel_slip` | `wheel_slip` | wheel slip (боксование): the journal's `осей_в_боксовании` | `min_axles` 1, `min_seconds` 2 | openRTS's, waits |
| `wheel_slide` | `wheel_slide` | wheel slide (юз): the journal's `тележек_в_юзе` | `min_bogies` 1, `min_seconds` 1 | openRTS's, waits |
| `standing_unbraked` | `standing_unbraked` | a departure more than `max_seconds` after the last brake release begun on the standing (with none, from the stop or the tape's start) with no brake test since: a braking and its release on the standing is the test (опробование) | `max_seconds` passenger 1200, freight 1800, multiple unit 1200 | the testers' |
| `moving_unbraked` | `moving_unbraked` | moving longer than `max_seconds` without a brake application (the pipe let down by `drop_atm` below its charged level) | per kind, none yet | waits |
| `brake_steps` | `brake_steps` | the first step of each service braking begun moving: the pipe let down (`first_min_atm` .. `first_max_atm`), the cylinders after it (`bc_min_atm` .. `bc_max_atm`); either pair, or one bound of it | per kind, none yet | waits |
| `brake_test` | `brake_test` | a departure without the brake test on the standing before it: the pipe let down by `discharge_min_atm` (not past `discharge_max_atm`), held `hold_min_s`, released; the tape's first departure, and those after standings of `standing_min_s` when given | per kind, none yet | waits |
| `brake_release` | `brake_release` | each release after a braking: the position (the journal's valve: I, and the seconds in I, or II; the handle passing II on its way to I in under a second is I; without the valve not known), the ER above the charged level (the ER, field 45, just before the braking; its most in I and for 10 s after), the time until the cylinders are under `released_bc_atm`; braked again first (the valve to V, VЭ, VI), said so. A fact (a note) each; a violation out of the kind's norms: `position` (1 I, 2 II), `first_min_s` .. `first_max_s`, `overcharge_min_atm` .. `overcharge_max_atm`, `release_max_s` | `released_bc_atm` 0.1 (openRTS's measure); the norms per kind, none yet | waits |
| `brake_efficiency` | `brake_efficiency` | the brake efficiency check (проверка на эффективность) after a brake test: the first service braking by the pipe (the journal's valve in V or VI, or not known) begun above `min_speed_kmh` after the departure and released moving. Its step by the ER (its least before the release; by the pipe without the ER on the tape) in `step_min_atm` .. `step_max_atm`, the speed down by `speed_drop_min_kmh` at least (more is no fault), released by I, the ER after it `overcharge_min_atm` .. `overcharge_max_atm` above the charged level; the pressures ± `tolerance_atm`. A fact within the norms | `min_speed_kmh` 30, `step_min_atm` 0.5, `step_max_atm` 0.7, `tolerance_atm` 0.1, `speed_drop_min_kmh` 10, `position` 1; passenger and multiple unit: `overcharge` 0 .. 0, `after_standing_s` 1200; freight: `overcharge` 0.5 .. 0.6, `after_standing_s` 1800 | the testers' |
| `brake_efficiency_due` | `brake_efficiency_due` | no efficiency check by the end of the first section (перегон) after the station left when the next station is further than `section_km`, else by the end of the second. The stations: the journal's `станция` (not written yet: silent). Freight (`favourable_wait` 1): with no good place by then (a descent or level stretch longer than `favourable_length_m`, no rise steeper than `rise_permille` and longer than `rise_length_m` within `before_rise_m` ahead) it waits to the end of the first one | `section_km` 20; freight `favourable_wait` 1; `level_permille` 1, `favourable_length_m` 1000, `rise_permille` 3, `rise_length_m` 1000, `before_rise_m` 1000; `after_standing_s` as above | the testers'; the freight's wait, openRTS's assumption |
| `brake_efficiency_profile` | `brake_efficiency_profile` | freight: the efficiency check made on a rise (steeper than `level_permille`) or within `before_rise_m` before a rise steeper than `rise_permille` and longer than `rise_length_m` (the tape's profile; silent without it) | as above | the testers' |
| `ep_check` | `ep_check` | passenger and multiple unit: the ЭПТ check in the way after the departure from the first station (the tape's first, begun standing; after a standing in the way the pneumatic check alone, no ЭПТ one), until the next standing of `after_standing_s`: the first electro-pneumatic braking (the valve in VЭ with the pipe not let down; no valve in the journal, the ЭПТ engaged and the cylinders filling alone) from `min_speed_kmh` at least, released moving: after the pneumatic check (first that, then the ЭПТ; before it, a violation), the cylinders `bc_min_atm` .. `bc_max_atm` ± `tolerance_atm`, the speed down by `speed_drop_min_kmh`, released by I for `first_min_s` .. `first_max_s`. A fact within the norms; none made, nothing for now | `min_speed_kmh` 30, `bc_min_atm` 1.0, `bc_max_atm` 1.5, `tolerance_atm` 0.1, `speed_drop_min_kmh` 10, `first_min_s` 1, `first_max_s` 2; `after_standing_s` passenger and multiple unit 1200 | the testers' |

The testers' norms (2026-12-19) are built in: the speed margins, the
КЛУБ's curve at 0, the cab signal, the signal at stop and passing one by
the rules, К799, the emergency by its cause, the standing without a brake
test, the checks of the brakes in the way. A multiple unit takes a passenger train's numbers for now; they may
yet change (`multiple_unit: { pending: true, ... }` in the file, shown "may
yet change" for that kind).

The speed margin is the device's: 1 km/h with openRTS's КЛУБ or БЛОК on
the car (the journal's `КЛУБ`, the tape's field 47), else the speedometer's
5. A DLL's own КЛУБ or САУТ is not known to the tape: its train gets the
speedometer's. The cab signal is the journal's `огонь_АЛСН` with the ЭПК key
on (`АЛСН_вкл`): 0 К, 1 КЖ, 2 Б, 3 .. 5 Ж, 6 .. 7 З, as the game's Train
window shows it; a train without a DLL's cab has none, and its cab rules
keep silent.

A signal at stop is passed by the rules (the testers): the train stops
before it, with the КЛУБ the driver presses the ВК (20 km/h allowed), it
passes at 20 at most, К lights on the cab (no fault) and it goes on at 20
at most until the codes come. To shunting: the same, then К changed to Б;
or К lit on the standing before the signal by changing the frequency (the
ЭК switched off: no fault standing), then Б. `cab_red` takes the passing
so: a fact by the rules, a violation out of them. Switching the ЭК off on a
standing is no finding (`no_map` and `klub_curve` take the train moving
only). К799 is forbidden in RTS altogether.

Three overspeeds, as the testers weigh them: above the track's set speed
(`set_overspeed`) the gravest; above the limit in force under it
(`overspeed`, a scenario's limit) a violation too, a finding of its own;
above the КЛУБ's curve within both (`klub_curve`) a remark only: the curve
can be wrong with a track entered wrong, and without the electronic map
there is none. In openRTS field 26 is the posts' limit with the
scenario's, not lowered by the signals: their lowering is the КЛУБ's curve.
Without the journal's set speed (older journals, RTS's tapes) `overspeed`
takes every line above field 26 (with the summary's 0.5 km/h it counts as
the summary does). `emergency` gives its cause (`причина_экстренного`).

Severities: `violation` (red), `warning`, a remark (amber; counted apart in
the summary), `note` (grey; a fact).

The `stop` rule counts as the summary does. The 0 aspect is STOP or no
signal; with the journal beside the tape its `сигнал` tells them apart.
`stop_signal` leaves STOP_AND_PROCEED out: RTS's routes show it on signals
passed at full speed. `red_approach` takes it (every signal, the testers),
but where the journal has the cab signal only while it shows КЖ or К (an
automatic block's red comes to the cab as КЖ; a train running reversed
among RTS's STOP_AND_PROCEED had Б on it). An emergency begun standing is
left out: a train often starts with its brakes vented until the cab is set
up.

**The checks of the brakes in the way.** After a brake test the train
checks its brakes on the move; the departures after one (the testers): the
tape's first (begun standing, the first station) and those after standings
of `after_standing_s` and more (a test due on them, as
`standing_unbraked`). The check is the first service braking by the pipe
begun above 30 km/h after the departure and released moving (a braking to a
stop is none; one where the pipe only crept down under VЭ, III or IV is an
electro-pneumatic one). `brake_efficiency` judges the check made,
`brake_efficiency_due` the one not made in time, `brake_efficiency_profile`
(freight) where it was made, `ep_check` (passenger, multiple unit) the
ЭПТ's after it (first the pneumatic check, then the ЭПТ), from the first
station only: after a standing in the way the pneumatic check alone.
openRTS's tapes do not mark the stations yet, so `brake_efficiency_due`
keeps silent; its reading of the journal's `станция` (the station's name
between its entry signals, empty between stations) is ready for when the
game writes it. The profile is the tape's own (below); a tape without
positions has none, and the freight's rules on it keep silent.

**The rules file** (`tape-rules.json5` in the user's folder, or `--rules`;
the Rules tab writes it): JSON5, a rule of the built-in ones changed by its
`id`, a new one with its `check`:

```json5
{
  rules: [
    { id: "overspeed", margin_kmh: 2 },          // a threshold changed
    { id: "stop", enabled: false },               // switched off
    {                                             // a new rule of a check
      id: "overspeed_3", check: "overspeed",
      title: "Превышение более 3 км/ч",
      source: "testers",                          // "openrts" or "testers"
      severity: "violation",                      // or "warning", "note"
      margin_kmh: 3, min_seconds: 2,
    },
  ],
}
```

`source: "testers"` marks a rule as the testers who drive for real told it
("by the testers' data"); `"openrts"` is openRTS's own measure, not a
decoding standard's. A new kind of finding is a new check: a function and
its row in `checks()`, its thresholds with their labels.

**By the kind of traffic.** The norms differ for freight trains, passenger
trains and multiple units (the testers). So a rule's thresholds may be given
per kind, an object named by the kind (`freight`, `passenger`,
`multiple_unit`, `other`) in its entry; `pending: true` in it marks that
kind's thresholds as ones that may yet change; `kinds: [...]` keeps a rule
to those kinds only:

```json5
{
  rules: [
    { id: "brake_steps", freight: { first_min_atm: 0.6, first_max_atm: 0.9 },
      passenger: { first_min_atm: 0.4 } },
    { id: "standing_unbraked", multiple_unit: { pending: true, max_seconds: 900 } },
    { id: "wheel_slip", kinds: ["freight"] },
  ],
}
```

`brake_release` and the checks of the brakes only read: the valves' logic
is the model's. `brake_release`'s findings are facts (marked, not counted as
violations) until the kind's norms are given, then a violation where a
release is out of them.

A rule whose threshold is not set for the tape's kind keeps silent, and so
does one on a tape whose kind is not known (the testers' rules by the kind
are for freight, passenger trains and multiple units). The file written by
the Rules tab has an empty place for each kind where a threshold has no
number (`freight: {}`). `pending: true` marks a rule whose thresholds wait
for the testers' data (shown "waits for the testers' data"):
`moving_unbraked`, `brake_steps`, `brake_test`, `brake_release`, and
`epk_off`, `no_map`, `wheel_slip`, `wheel_slide` with openRTS's
thresholds for now.

## The table

A row per tape line with every field: the clocks, the path and kilometre,
the speed and limit, the signal and its distance, the pressures, ЭПТ, the
valve (journal), the throttle, sand, the pantographs, the consumption, the
grade and height, the КЛУБ's permitted speed and why, the journal's
columns (the track's set speed, the КЛУБ or the БЛОК and its mode, the
electronic map, К799, the ВК, the ЭПК key, the cab signal, the emergency's cause, axles slipping,
bogies sliding, the train's number and kind; hidden at first), the journal's
events, the findings, the train, the position. Columns are hidden with "Columns..."
or a right click on the headers. A click on a row shows the line on the
paper; a click on the paper chooses its row. "Export to CSV..." writes the
columns shown (`--export-csv`: all of them): UTF-8 with a BOM, `;` between
the fields, a decimal point, `<tape>_таблица.csv` beside the tape by
default.

## The brake log (openRTS)

Next to each tape openRTS writes a file of its own: the tape's name with
`_openrts.csv` for `_rts.txt`
(`2026.11.13_10_53_24_ed9m_trainlog_openrts.csv`), started and stopped with
the tape (`TrainView::log_brakes`). It holds what the tape has not, so a
run can be read back without being told when which handle stood where:
twice a second, and a row more at every change of a handle, the change
named in `событие` ("кран V", "ЭПТ вкл", "вспом 1.5", "экстренное",
"контроллер 3", "реверс 1"). UTF-8 with a BOM, `;` between the fields, a
decimal point; a header again when the cars change (coupled, cut).

| Column | What |
|---|---|
| `время`, `с_начала` | the game clock; s since the tape started |
| `скорость_кмч`, `км`, `сигнал`, `до_сигнала_м` | the speed, the kilometre by the posts, the signal obeyed ahead and the distance to it |
| `воздух`, `поезда_с_DLL` | RTS's air or the realistic one; with DLLs: RTS's, the DLL's valve or openRTS's valve (docs/train.md) |
| `кран`, `кран_состояние` | the 395's position (I, II, III, IV, VЭ, V, VI): the keyboard's, or the cab's control under Brakes.dll (`BR_395ID1`) as openRTS's valve reads it (the cab's StateHints: the ВЛ80С numbers them VI..I); its raw state |
| `редуктор`, `КК`, `блокировка_367` | under Brakes.dll: the reducer's charging pressure (`BR_REDID1`), the combined valve усл. 114 (`BR_KKID1`: нормальное, двойная тяга, экстренное), the 367 on or off (`BR_367ID1`, `BR_367OPPOL`) |
| `АЛСН_вкл`, `огонь_АЛСН` | the DLL's Engine::ALSNOn (0: the cab's signal lights out) and the aspect its cab signal shows (Cabin::Signal.Aspect[0], an index into the cab's SignalAspects: 0 К, 1 КЖ, 2 Б, 3 .. 5 Ж, 6 .. 7 З as the Train window reads it; 8 none) |
| `вспом_цель` | the independent brake's target the controller asks, atm |
| `ЭПТ`, `цель_ЭПТ` | the ЭПТ engaged; its demand |
| `УР`, `экстренное`, `вагонов_в_экстренном` | the УР of the valve working the pipe; the emergency asked (the valve's VI, or the DLL's direct vent); cars in emergency (realistic air) |
| `ГР`, `подача_ГР` | the engine's main reservoir; the compressor's rate, atm/s |
| `тяга_кН`, `тормоз_кН`, `контроллер`, `реверс` | the train's traction and brake force; the throttle and reverser |
| `DLL_УР`, `DLL_темп_ТМ`, `DLL_ЭПТ`, `DLL_вспом`, `DLL_системы` | what the DLL gives: Engine::UR, TrainPipeRate, EPTvalue, IndependentBrakeValue, BrakeSystemsEngaged |
| `рельсы`, `тележек_в_юзе`, `колодки_влажность_ср`, `колодки_нагрев_макс`, `тележек_горит` | the rails' state (the Train window's "Rails"), the bogies sliding (юз), the shoes' mean wetness (0 .. 1) and most warmth (K above the air), the bogies whose wooden shoes are alight: docs/train.md |
| `ТЦ_мин`, `ТЦ_макс` | the least and the most cylinder in the train (each car's higher of the train and independent one) |
| `вN_ТМ`, `вN_ЗР`, `вN_РК`, `вN_ТЦ`, `вN_вспом` | car N's pipe, auxiliary reservoir, a 483's РК (realistic air), cylinder and independent cylinder: every car up to 16, else the first and the last 8 |

From 0.74.3 each row ends with the columns for the tape's analysis, after the
cars' (so an older reader takes them for more cars' and an older journal
reads with them not known). An empty cell is a value the game does not know
(a locomotive whose DLL has its own КЛУБ or ЭПК), never a guess:

| Column | What |
|---|---|
| `номер_поезда` | the train's number entered: the КЛУБ's (openRTS's), else САВПЭ's |
| `вид_движения`, `вид_по` | the kind of traffic: `МВПС` by the makeup (motor and trailer cars, no locomotive: every engine that pulls, MaxPower 10 kW and more, has seats, PassengerCapacity; or every car is an engine that pulls, more than an engine alone of up to 4 sections and 70 m, some with seats; locomotives sent coupled have none); else by the number (2001–2998 `грузовой`; 301–698 and the suburban 6001–6998 `пассажирский`; another `прочее`); else by the cars, when all are coaches or all wagons. `вид_по`: `состав`, `номер`, `вагоны` |
| `причина_экстренного` | what asks the emergency braking going on: `кран машиниста` (the valve in VI), `ЭПК`, `КОН` (openRTS's КЛУБ), and a car's front (`открытый конец ТМ`, `ускоритель экстренного`, `скрипт ВР`); a DLL's own vent, empty |
| `КЛУБ`, `режим_КЛУБ` | openRTS's КЛУБ: `КЛУБ-У` or `БЛОК`; `поездной`, `маневровый`, `двойная тяга` |
| `ЭК`, `К799` | 1 with the electronic map (a track entered that the map knows), 0 without; the command К799 in force |
| `установленная_кмч` | the speed set for the track: the posts' for the train's category, else the route's (field 26 is the limit in force, a scenario's limits with it; the КЛУБ's permitted is field 47) |
| `осей_в_боксовании` | the axles slipping in the train (openRTS's adhesion) |
| `ВК` | openRTS's КЛУБ's ВК pressed and taken, in force: 1 on КЖ standing (20 km/h past the signal at stop until the codes come), 2 with the РБ on К standing (Б, shunting), 0 none; empty without openRTS's КЛУБ. From 0.74.3 too, the last column |

## Testing

- `openrts_tape_test`: the line field by field against RTS's format, the
  name, a line a game second, the file shared for reading; a line read back
  (and written again the same), RTS 0.44.1's shorter line, lines that are
  not a tape's, a file read as it grows, the path and the summary.
- `openrts_dllhost_test`: `RTSGetInteger` / `RTSSetIntegerG` 7 with the
  fake locomotive DLL.
- `openrts_tape_analysis_test`: on a tape made up, the rules' findings
  (overspeed, a signal at stop passed, emergency by the pipe and by the
  journal, standings), the profile's grades across a tile edge, the journal
  read as it grows and its events on the lines, the rules file read and
  written back, the table and its CSV; an older journal with its new
  columns not known; the kind of traffic by the makeup, the number, the
  cars; a journal of 0.74.3 written and read back and the rules on it (the
  ЭПК off, the КЛУБ's curve, without the map, К799, slip, slide, the
  emergency's causes, the overspeed under the set speed); the rules by the
  kind silent without thresholds, finding with the file's for a kind and
  not for another, written and read back; a release by I with an
  overcharge and one by II, facts without norms, violations out of them;
  the three overspeeds apart (set speed, limit in force under it, the
  КЛУБ's curve a remark, none without the map); the testers' norms: the
  margins by the device, the emergency by its cause, КЖ above 60 and К on
  the cab signal (passed after a stop with the ВК at 15 a fact; without the
  ВК, at 25, without a stop, a violation; no ВК in the journal, the stop
  and the speed only; К lit standing and Б by the ВК with the РБ none; the
  ЭК off standing none), К799 a violation, too fast coming to a signal at stop (STOP,
  STOP_AND_PROCEED, the cab's Б), the standing from its last release
  (passenger, freight, a multiple unit), the efficiency check within and
  out of its norms (the step, the speed, the position, the ER; the pipe
  crept down under VЭ; II passed on the way to I), after a long standing,
  the ЭПТ check (before the pneumatic one, the cylinders, the seconds in
  I; none after a long standing), the check's time by the stations (one section or two, the freight's
  wait for a good place, no profile) and on a rise or before one; then on
  the real tapes found
  (`OPENRTS_TAPE_DIR`, `OPENRTS_TEST_ROOT`'s and openRTS's `RTS_TAPES`):
  the findings agree with the summary, the profile is sane.
- `openrts_tape_desk_test`: a tape and its journal packed and read back, a
  zip with other files or paths in it refused; a report written, read, held
  in bounds; the server's desk: the pieces, the answers, the same tape
  again, the limits, a restart; with `OPENRTS_TAPE_FILES` (paths, ";"
  between) real tapes, the times and sizes printed. `openrts_net_v2_test`:
  the messages.
- `OPENRTS_TEST_TAPE_SEND=<s>` (automated runs): the Exit page's row chosen
  so many seconds after the start.
- `--capture-tape` (the viewer's capture): the tape starts at 0.2 of
  `--capture-at` and its window opens; it rolls until the capture ends,
  when the window's tape is printed (`tape window: <file>: <lines> ...`).
