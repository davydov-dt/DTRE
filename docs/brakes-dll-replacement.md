# Replacing Brakes.dll (plan)

Status: under way (2026-11-19): steps 0, 1 and 2 done; step 2's devices
(`simulation/cab_brakes.hpp`) in the game as an experimental setting
(docs/train.md, "openRTS's cab brakes over Brakes.dll"), Brakes.dll by
default. Step 3: 3.1 .. 3.4 done, the КЛУБ-У (`simulation/klub.hpp`)
step for step with Brakes.dll's, in the game as an experimental setting
(docs/train.md, "openRTS's КЛУБ-У over Brakes.dll"). The developer's
request:
stop patching openRTS around MaDaDev's `Brakes.dll` and replace it, after
learning how a train's DLL talks to it.

Why: every brake fix of 2026-11 was a patch around it. openRTS's valve
over its УР, the cocks it reads, the ЭП20's second cab, the КЛУБ's
thresholds that the routes' +3 km/h hides (docs/paths.md). Its air and
openRTS's realistic air keep diverging.

## What Brakes.dll is

An auxiliary library (docs/reverse/train-dll.md, "auxiliary dispatcher"),
not a locomotive's DLL. 1685 `.eng` files of the installation load it,
beside their own DLL:

```
AuxLibraries (
  AuxLibrary(
    AuxLibraryName ( "BRAKES" )
    AuxLibraryModule ( "../mdd_Libraries/Brakes/Brakes.dll" )
    AuxCall ( "CanSwitch" 0 )  AuxCall ( "Switched" 0 )
    AuxCall ( "Run" 0 )        AuxCall ( "ALSN" 0 )
    AuxLibraryParameters ( 500  BR_395ID1 ( 2 )  BR_367ID1 ( 75 )  KLUB_B0ID1 ( 413 ) ... )
    AuxLibrarySound ( "../mdd_Libraries/Brakes/Brakes.sms" ) ...
```

(the ЭД9М's; USAVP and RTSConnector are libraries of their own beside it).

**Systems**, by its parameter names:

| Prefix | Names | What |
|---|---|---|
| `BR_` | 48 | 395, 254, 367, 130 / 224 modes, cocks, ЭПТ, ЭПК mode, gauges, lamps, cabs |
| `KLUB_` | 45 | КЛУБ-У: its keys, screens, lamps |
| `SL_` | 70 | the speed recorder (КПД-3, its МУ blocks), clock |
| `SAUT_` | 16 | САУТ |
| `RC_`, `TSKBM_`, `PB_` | 8, 6, 5 | radio, ТСКБМ, others |

## How a train's DLL and Brakes.dll talk

1. **The same objects, one after the other.**
   - RTS runs the locomotive's `Run`, then Brakes.dll's (`AuxCall` order
     0: after).
   - Both read and write the same `Engine` (docs/reverse/train-dll.md):
     `UR` `+84`, `TrainPipeRate` `+56` (−1.2 when its ЭПК trips),
     `EPTValue` `+80` and `IndependentBrakeValue` `+52` (the EP pressure it
     builds), `BrakeSystemsEngaged` `+104`, `ALSNOn` `+106`.
   - Brakes.dll writes last, so it wins.
2. **Its own memory, by name.**
   - ed9m.dll calls
     `RTSGetLocoObjectByName(loco, 22, L"BRAKES")`. Object 22 is an
     auxiliary library.
   - Through its `AuxLibrary::var`, it sets bits in Brakes.dll's variables
     at `var + 32` for each car of its unit: `0x10` hold the EP brake,
     `0x20` apply it.
   - Brakes.dll's `_Run` builds the EP pressure from these bits: up to 4.3
     atm, at its rates `var + 236` / `var + 232`. It writes the pressure to
     `EPTValue` or `IndependentBrakeValue` and plays its triggers 122 / 123
     / 134.
   - So **a train's DLL commands the ЭПТ by writing into Brakes.dll's
     variable stack**. Anything replacing it must keep that object, its
     name and those offsets.
3. **The cab.**
   - The switches are shared, by the ids in `AuxLibraryParameters`.
   - Brakes.dll vetoes and answers their moves through its aux
     `CanSwitch` / `Switched`. The locomotive's DLL reads the same
     switches.
   - The КЛУБ's and the recorder's screens go through `RTSGetCabObject`.
4. **RTS's API.**
   - `RTSGetTrackItems`: the КЛУБ's map, its speed posts and the next
     object's line.
   - The aux `ALSN` call: the signals, the train's lowest limit, the next
     limit and its distance.
   - Also: `RTSGetInteger`, `RTSSetIntegerG` (the tape), `RTSGetNamedInteger`,
     `RTSIsSMSTriggerOn`, `RTSGetCabObject(ByName)`, `RTSGetLocoObject(ByName)`.
5. **Sound.**
   - `Brakes.sms` is a sound object of its own.
   - Triggers: 56 / 57 the ЭПК whistle on / off; 3196 / 3198 the КЛУБ's
     beeps; 122 / 123 / 134 the ЭПТ.
6. **Its state** lives in its variable stack. RTS saves it whole with a
   game.
   - The КЛУБ part, traced (docs/paths.md):
     - `var + 80` the limit (km/h, from `ALSN`);
     - `+140` the permitted speed;
     - `+8` flags: `0x10000000` whistle, `0x800000` the warning 2 km/h
       below, bit 8 the vigilance request;
     - `+24` the vigilance timer: whistle at 5 s, ЭПК at 12 s;
     - `+336` a limit of its own.

Step 0 (done 2026-11-18, `docs/reverse/brakes-dll.md`) answered the
rest:
- 34 of the installation's DLLs reach into `BRAKES` as ed9m.dll does.
  `var + 32` is their exchange word: they set bit 4 (the safety devices
  powered) and their ЭПТ and other commands, one step each.
- They read its bits back to cut traction: 1 the ЭПК tripped, 2 the 418,
  8 САУТ's braking. That is why the ЭД9М will not make its circuit
  without the ЭПК and the КЛУБ.
- What it writes of `Engine`, its parameters and sound triggers are
  listed there.

## The way: an openRTS "BRAKES" in the host

A train's DLL must find a `BRAKES` library where it looks, with the
variables it writes, or it stops working (the ЭД9М's ЭПТ). So the
replacement is a library of openRTS's own at that boundary. Patching
openRTS around a running Brakes.dll, as now, is what this replaces.

- **dllhost** keeps presenting an `AuxLibrary` named `BRAKES` per car,
  with a variable stack of Brakes.dll's size, but runs no Brakes.dll
  code.
  - Each step it hands openRTS what the train's DLL wrote (`var + 32`,
    the switches).
  - It writes back what the train's DLLs read: `Engine`'s fields,
    gauges, lamps, `var`.
- **simulation** does the work as openRTS's own modules, testable without
  a DLL:
  - 395 (`driver_valve`, done), 254, 367 and the cocks (the
    `BrakesLibrary` reading is done), 130 / 224, ЭПТ, ЭПК with its key
    and whistle;
  - then the КЛУБ-У, the recorder, САУТ;
  - all on the realistic air.
- **A switch per locomotive:** Brakes.dll or openRTS's. Any car whose
  parameters openRTS does not understand keeps Brakes.dll, so nothing that
  works breaks. Brakes.dll stays the default until testers have had
  openRTS's on the ЭД9М and the ЭП20.
- **A second setting, its numbers** (the user's, 2026-11-18): "as
  Brakes.dll" or "openRTS" (the books'). The books' are the default since
  2026-12-05 (the user's; testers: with Brakes.dll's the УР charged in II
  in 20 s, the real valve's 30-40). Every player not on the RTS preset was
  moved to them once (`brake_defaults` 2), and the server's own trains
  take them too.
  - With openRTS's brakes it picks the coefficients: the rates, the
    pressures, the times.
  - "As Brakes.dll" takes the installed library's, as runs show them.
  - "openRTS" takes the real devices' where the books or testers' videos
    differ, each difference listed for the user to decide.
  - Brakes.dll's own numbers cannot change without changing its code.

## Steps

0. **Its interface** (`docs/reverse/brakes-dll.md`): its `var` as the
   other DLLs use it, the `Engine` fields it writes, its switch
   parameters and sound triggers, and where the other DLLs reach into it.
   Notes describe behaviour and interfaces; no code of it goes into the
   repo.
1. **Golden runs** (done 2026-11-18: `--record`, `tests/data/golden/`, `tools/reverse/golden_report.py`).
   - Scripted drives through `openrts-train-check --dll ... --script` with
     Brakes.dll (`tests/data/*.script`, as `ep20_cabs`).
   - Each run records its `var`, `Engine`'s outputs, sounds and the
     screens' texts.
   - The replacement is compared to them step by step. Testers' videos and
     the books give the real device where Brakes.dll differs.
2. **The brakes part:** 395, 254, 367 and cocks, 130 / 224, ЭПТ (with
   `var + 32`), ЭПК, gauges and lamps.
   - In "openRTS brakes" mode Brakes.dll still runs for the КЛУБ and the
     rest, and its brake outputs are not used.
   - First on the ЭД9М and the ЭП20, whose cabs differ most.
   - 2.1 (done): what its brakes do, set down.
   - 2.2 (done): the devices as `simulation/cab_brakes.hpp`
     (`step_cab_brakes`, `tests/cab_brakes_test.cpp`): the 395 and 130,
     the 254, 224 and 4ВК, the cocks, the ЭПТ's commands, the gauges and
     lamps, the 418; two sets of numbers (below).
   - 2.3 (done): the host and the controller: the devices work the
     realistic air instead of Brakes.dll's valve; the train's DLL's
     `var + 32` bits before Brakes.dll's `Run` reach them (protocol 14,
     `AuxExchange`); the cab's gauges and lamps (`BR_MAN*`, `BR_LAMP*`)
     show theirs; Brakes.dll's ЭПК trip opens the pipe. The springs and
     the air sounds: "The rest", stage 1 (2026-11-20). Since 2026-12-11
     the gauges' values are also written into the cab's displays after
     Brakes.dll's `Run`, or in its place when it is not loaded: a train's
     DLL draws a needle of its own from them (the 2ЭС6's ТЦ1 from its
     ТЦ2; without Brakes.dll it stood at 0).
   - 2.4 (done): the harness (`--brakes openrts [--numbers books]`) and
     `tools/reverse/golden_compare.py` against the golden runs. The ЭД9М
     and the ЭП20 match them in the УР, the independent brake and the
     ЭПТ; the pipe and the cylinders differ by the air (RTS's in the
     golden runs). In III the УР follows the realistic pipe down as the
     ЭПТ's reservoirs refill from it (the book: the УР follows the pipe
     in III). In VI Brakes.dll applies the ЭПТ only once the pipe is under
     0.1 atm; openRTS's devices until 2026-12-17 not at all, since then
     from the start, as the 395's controller does (testers: in VI the ЭПТ
     added nothing to the pneumatic emergency).
   - 2.5 (done): the two settings in the Train window; a car with a
     `BR_334ID`, `BR_292CUSTOM` or a parameter not known keeps Brakes.dll.
   - Left for testers: the ЭД9М and the ЭП20 in the game with
     "Brakes: openRTS"; the differences below.
3. **КЛУБ-У on one locomotive** (the ЭД9М), as its own module:
   - the map from the track items;
   - the permitted speed and the braking curve;
   - the warnings, vigilance and the ЭПК;
   - modes, keys, screens, sounds.

   Compared to the golden runs and testers' recordings. The +3 km/h
   option becomes the КЛУБ's own setting. The developer's choice
   (2026-11-19): first the КЛУБ as Brakes.dll has it, the real КЛУБ-У's
   features (the ЭК by track numbers, the ALSN's frequency, the shunting
   codes) later as openRTS's settings.
   - 3.1 (done): what its КЛУБ does, set down. Brakes.dll
     keeps no map and no track numbers: a number entered only switches the
     "ЭК" mode on, and the КЛУБ follows what RTS's ALSN gives along the
     set path. openRTS needs none either.
   - 3.2 (done): the harness's line (`line_signal`, `line_post`,
     `line_aspect`, `when` / `then` by the front's metres, `press` for the
     keys; the record gains the cab's aspect and the screens' texts) and
     two golden scripts: `tests/data/golden/ed9m_klub.script` (the ЭК, the
     train's data, the curves, a КЖ stopped at, the red passed with the
     ВК, an overspeed that vents the ЭПК) and `ed9m_klub_modes.script`
     (commands, 799 / 800, the МП's shunting mode, the ЭПК key, the
     КЛУБ's power, "РЕЖИМ БЕЗ ЭК", КОН).
   - 3.3 (done): `simulation/klub.hpp` (`step_klub`), its tests
     (`tests/klub_test.cpp`) and `openrts-train-check --klub shadow`:
     openRTS's КЛУБ beside Brakes.dll's on the same inputs, every step
     set against Brakes.dll's variables (the aspect, the limits, the
     target, the permitted speed, the vigilance timer, the flags, the
     track number, the entry, the ЭПК, the КЛУБ's sounds). Both scripts:
     every step the same (openrts.content.klub_ed9m,
     openrts.content.klub_ed9m_modes). Brakes.dll's arithmetic matters
     there: its km/h are a double product kept in a float (the own limit
     at a signal is let go past it only so).
   - 3.4 (done): in the game: the Train window's "КЛУБ: Brakes.dll /
     openRTS".
     - Brakes.dll's КЛУБ is switched off by its `PB_SETUP` without 2
       (protocol 15, `AuxParameterSet`).
     - The module's ЭПК and КОН vent the pipe.
     - The screen (`KLUB_DBIL`) and the lamps are drawn from the module's
       state (`simulation/klub_screen.hpp`); the shadow sets them against
       Brakes.dll's too, every object the same on both scripts.
     - Its sounds go on Brakes.sms.
     - What the train's DLL reads of a КЛУБ is written into Brakes.dll's
       variables (protocol 15, `AuxVarWrite`).
     - Both scripts pass that way too (openrts.content.klub_ed9m_own,
       openrts.content.klub_ed9m_modes_own).
     - The +3 km/h option stays the game's own (the limits reach the КЛУБ
       through it).
   - 3.5 (in part, 2026-11-19): what the testers told of the real
     КЛУБ-У set against Brakes.dll's ("The real КЛУБ-У against
     Brakes.dll's" below); their recordings (the approach to a signal,
     К282) not posted yet.
   - 2026-11-19: every cab of an engine (the ЭП1, ЭП2К, ЭП20: the working
     cab's keys and devices, each cab's screen), the БЛОК's screen (the
     ЭП20, 2ЭС6) and `KLUB_BILTYPE` 2's (the ЭП2К), the assistant's ALSN
     lamps (`KLUB_B<n>POM<cab>`, read by a wrong name length until then),
     and what Brakes.dll's other parts keep, read back from its variables
     every step (protocol: `want_aux_vars` while openRTS's КЛУБ works):
     САУТ's "on" (`+4` bit `0x40`) and permitted speed (`+256`) in the
     game too, its coefficient (`Engine +120`) and distance (`+308`),
     ТСКБМ's timer (`+12`). The limit and the next target go into
     Brakes.dll's variables after its `Run` (`AuxVarWrite::after_run`):
     САУТ reads `_ALSN`'s there before the КЛУБ. Its sounds go on the
     locomotive's SMS with `TRANS_SOUND` 1 as Brakes.dll's do. Set against
     Brakes.dll's step by step: `openrts.content.klub_2es6`, `_ep20`,
     `_ep2k`, `_ep1` (standing: the ЭК, К799, the aspects).
   - Not in it yet: САУТ and ТСКБМ of openRTS's own (Brakes.dll's run on),
     `Engine::CurrentMilepost` (the coordinate).
4. **The other cabs**, by the `KLUB_*` and `BR_*` ids of each family; then
   the recorder, САУТ, ТСКБМ.
5. **Brakes.dll not loaded** for a locomotive switched to openRTS's.

Each step keeps the switch back to Brakes.dll.

### The rest (2026-11-20)

The testers asked for openRTS's own devices in place of Brakes.dll's
altogether (the request accepted 2026-11-20): ТСКБМ, САУТ and the 3СЛ-2М
behave as the content expects them to, as the КЛУБ does. Brakes.dll is
MaDaDev's library; openRTS neither ships nor changes it, and with
"Brakes.dll" chosen everything works as before. Each stage below keeps the
switch back to it. Compatibility is checked as for the КЛУБ: the same
scenarios run with Brakes.dll and with openRTS side by side
(`openrts-train-check --klub shadow`), and their results compared.

1. **The springs and the air sounds** (done 2026-11-20). openRTS's cab
   brake devices play the content's air sounds (Brakes.sms, on the
   locomotive's SMS too with `TRANS_SOUND`; the 31xx forms with
   `BR_130MODE` / `BR_224MODE`): the valve's I and II feeding, V, the pipe
   vented, II at the charge, the ЭПТ's apply and release, the ТМ needle
   over the pipe, the 254's and 4ВК's filling and letting out
   (`LegacyConsist::own_air_after`). The valve's feed is the realistic
   air's (`CarState::valve_feed`, the 395 relay's flow into the pipe). The
   ТМ needle lags by the handle and the train's length. The springs
   (`trainplugin::brake_springs`): the 254's, 254Д's and КПТ's last
   position back once neither its key nor the mouse holds it. The 4ВК's
   direction now follows `BR_FLIPCABS`. Against the golden runs
   (`ed9m_brakes`, `ep20_brakes`, `--brakes openrts`): the same sounds
   phase by phase; the times differ by the air (in VI the realistic pipe is
   empty in under a second). In VI openRTS's ЭПТ did nothing until
   2026-12-17; since then it applies, its 134 with it (docs/train.md,
   "openRTS's cab brakes over Brakes.dll"). Since 2026-12-21 the ЭПТ's
   apply and release sounds go by the air in the driven car's cylinder,
   not by its command alone: a train with no air is silent (testers: the
   ЭР9Т from cold, the cocks and the 367 shut, sounded them; RTS's does
   not). Since 2026-12-23 by its ЭВР's working chamber where it has one:
   the cylinder let off by the ОТ button no longer silences them (testers,
   the ЭП2К).
2. **ТСКБМ** (done 2026-11-20): with "КЛУБ: openRTS" ТСКБМ is openRTS's
   too, part of the КЛУБ's step: its timer for the screens and the train's
   DLLs, its display and lamps (`TSKBM_DISP`, `PIT`, `L1` .. `L3`, L2's
   blink), its whistle, request, warning and the ЭПК at 0; any switch
   starts it again. Checked: `openrts.content.klub_ed9m_tskbm` (a new
   script) and the ЭП20's (the БЛОК), with the КЛУБ's own runs
   (`..._own`).
3. **САУТ** (done 2026-11-20): with "КЛУБ: openRTS" САУТ is openRTS's too
   (`simulation/src/saut.cpp`), part of the КЛУБ's step, for the КЛУБ's
   screens and the train's DLLs: its keys in the working cab, its modes
   (ГР, УК, КОМ, ПОД, К20, ОТП), its target and distance, its braking (the
   DLLs cut traction; beyond Brakes.dll, 2026-11-26, on openRTS's brakes:
   a service application as the real САУТ-ЦМ makes, the УР taken 0.5 atm
   under the charging pressure at 0.3 atm/s once over its permitted speed,
   0.3 atm deeper every 5 s it stays over, 1.5 at most, let go 3 km/h
   under it, always: no setting since 0.53.1, testers 2026-11-29), its displays (`SAUT_DBID`, `SAUT_DFID`), its sounds
   (on the locomotive's SMS with `TRANS_SOUND`), its announcements from the
   track items (platforms, crossings and the routes' `%n` sidings:
   Новокузнецк, Чернышевск, Павловск, Кубань and Степи Приазовья have
   them); the КЛУБ's screen shows "СРЫВ ЭПК САУТ". Checked: every КЛУБ
   script (the ЭД9М's, 2ЭС6, ЭП20, ЭП2К, ЭП1) and a new one,
   `openrts.content.klub_ed9m_saut_own` (the modes, the aspects, a red at
   90 .. 100 m) on openRTS's own КЛУБ and brakes. Its run beside Brakes.dll's
   (`klub_ed9m_saut`) was dropped 2026-11-23: late in its 600 s the content's
   DLL parts from it for reasons outside the КЛУБ. Not in the checks: the ЭД9М's
   braking coefficient (it brakes with its ЭПТ), the announcements (the
   check runs on a line without them).
4. **The speed recorder** (done 2026-11-20 for the 3СЛ-2М): with "КЛУБ:
   openRTS" the cabs without the КЛУБ that have `SL_SPEED1` take openRTS's
   speed recorder and ALSN vigilance (`simulation/recorder.cpp`): the
   needle, the clock wound by its key, the rolling odometer, the periodic
   check by the aspect and the speed with its whistle, the requests, the
   ЭПК venting when overdue or when the train runs with the ALSN off, the
   lamps (`SL_PSS`, `SL_HL`), the ВК on К, the РБ, the РБС, the ВК and the
   clock's key, its sounds. Checked on the ВЛ10
   (`openrts.content.recorder_vl10`: the КЖ's check and its venting, the
   ALSN off on the move, the РБ and the РБС, the clock), with its own run
   (`..._own`). Not openRTS's yet: the КПД-3 (`SL_KPDSPD1`: ВЛ60к, ВЛ60пк,
   2ВЛ60к, ВЛ80С), the УКБМ (`SL_SETUP` 8: 2ТЭ10У, 2ТЭ10В, 3ТЭ10У, 2М62У),
   the МУ blocks (`SL_SETUP` `0x10`: no content of the installation);
   openRTS's tape (docs/tape.md) from it. Its state goes with the DLL's
   state, before its КЛУБ's (a saved game, cars handed over in a network
   game; 2026-12-07: until then it started afresh, and a ВЛ10 given back at
   a network cut vented its pipe by the ЭПК at once). The ALSN's state each step starts from
   `Engine::ALSNOn` as the train's DLL left it (2026-11-30): Brakes.dll reads
   the shared field. The ТУ2's tu2.dll keeps it 1 and its recorder
   (`SL_SETUP` `0x20`, no ЭПК key) leaves it so: the "ALSN off on the move"
   rule never runs. Ours kept its own 0 and vented 12 s after starting on
   openRTS's brakes (testers). `OPENRTS_RECORDER_TRACE` prints each second the
   ALSN, the DLL's ALSNOn, the 12 s timer and the vent.
5. **The rest of the cab** (done 2026-11-20): the coordinate
   (`Engine::CurrentMilepost`) as RTS works it out
   (docs/reverse/train-dll.md §21; `simulation/milepost.cpp`), given to
   every engine of the player's train before its DLLs run
   (`CarInput::current_milepost`): the КЛУБ's coordinate lines and САУТ's
   modes read it (on Kuban: 1338 km at Albashi, moving 0.46 .. 0.55 km in
   500 m by the posts' spacing). The `RC_*` parameters are the
   RTSCONNECTOR library's (MaDaDev's link to its programs): nothing to take
   over there; openRTS does not load that library (since v0.74.3).
6. **The cars Brakes.dll keeps whole** (the list made 2026-11-20, over the
   installation's 2517 `.eng` with Brakes.dll in 52 families):
   - Taken now: the cars with `BR_KID` and the ВЛ82м's `BR_OTID` take
     openRTS's cab brakes (223 + 16 `.eng`: the 2ТЭ10М, 2ТЭ10Л, 2ТЭ10У,
     2ТЭ10В, 3ТЭ10М, 3ТЭ10У, ТЭП10Л, ВЛ80С, ВЛ82м). Of 2517, 263 keep
     Brakes.dll's brakes.
   - 2026-11-24: the 334 (`BR_334ID`, the ЭР2's and ЭР9's valve: 51
     `.eng`) is openRTS's (`CabBrakeControls::valve334`: 0 emergency, 1
     braking, with the ЭПТ on the ЭПТ alone, 2 lap, 3 train holding the
     ЭПТ, 4 and 5 train and charge, the УР to the charge at 0.5 atm/s), and
     the custom 292 (`BR_292CUSTOM`: 170) no longer keeps Brakes.dll: on
     openRTS's air the engine's distributor is a real one. Their trains have
     no КЛУБ, so Brakes.dll is still loaded for its vigilance, ЭПК and ALSN;
     the Train window says that it then may limit the train by its own
     rules.
   - 2026-11-30: the 334's handle as Brakes.dll reads it. The index above
     runs from V; the handle's state (the ЭР9П's cabs: 0 I, IIA, II, III,
     IV, 5 V, `BR_FLIPCABS 1`) is turned by `BR_FLIPCABS` as the 395's and
     then counted from V (`5 - direct_state`). Taken as it was, I vented
     the pipe and V released (testers). Measured against Brakes.dll on the
     ЭР9П-199 (`openrts-train-check --dll`, each position from a charged
     train): I takes the УР to the main reservoir (now as the 395's I,
     the pipe through the relay valve), IIA and II to the charge, III and
     IV lap the pipe (IV with the ЭПТ braking), V vents it.
   - 2026-11-30: the 334's II and IIA after I: the УР down at 0.5 atm/s
     only to 0.1 over the pipe, then an overcharge off at 0.01 atm/s
     (`valve334_overcharge`; Brakes.dll's: 8 to the pipe's 5.3 fast, then
     5.3 to 5.05 in 24 s; the books' numbers: the 395's stabiliser).
     Taken down at 0.5 atm/s all the way to the charge, the pipe fell from
     5.7 to 4.5 in 3 s and the cars braked (testers, the 2026-11-28
     event: the overcharge came off too fast). The 395 was measured as it
     should be: its stabiliser, 0.002 atm/s.
   - 2026-11-30: openRTS's САУТ braking (it takes the УР down past the
     valve, `LegacyConsist`, `klub_saut_service`) plays the valve's V
     sound (128 / 129, `CabBrakeControls::saut_venting`) while it lowers
     the УР and the pipe follows; it braked silently (testers, the
     2026-11-28 event).
   - 2026-11-24: a car with no vigilance of Brakes.dll's at all (no
     `PB_SETUP`, no РБ or ЭПК key: the ЭР9's and ЭР2's cars between the head
     cars, their brakes only) no longer counts as "no КЛУБ": it needs
     nothing more of Brakes.dll (until then one such car kept it loaded for
     the whole train). Of the installation's cars with Brakes.dll, 2217 are
     now all openRTS's (722 before), the ЭР9ПК's whole trains among them.
   - 2026-11-24: a cab without the КЛУБ whose vigilance is the speed
     recorder's (`SL_SPEED1`, openRTS's recorder) no longer keeps
     Brakes.dll: the ALSN delay (`ALSN_DELAY`: a new aspect taken once it
     has stood that long, Б after КЖ shown as К) is openRTS's then
     (`LegacyConsist::RecorderCar`). Test
     `openrts.content.recorder_vl10_no_brakes_dll`. Of the installation's
     cars with Brakes.dll, 2648 are all openRTS's.
     2026-12-12 (testers: a 2ТЭ116 and a 2ТЭ10Л in a depot with no signal
     ahead showed К, Б by the ВК went back to К a few seconds on, then the
     whistle and the ЭПК):
     - Brakes.dll's `_ALSN` before that delay too, where its library has
       the `ALSN` AuxCall: no code (0, 8) is Б, unless the last code was
       КЖ (the red stays); the cab's lights show the accepted aspect, as
       Brakes.dll's Run leaves the cab;
     - the delay reads the cab's aspect as the train's DLL left it
       (`CarOutput::run_aspect`, the host's protocol 25): the ВК's 2, which
       the recorder writes into the cab's aspect for the rest of its step
       as Brakes.dll does, came back as the track's code, and past the
       delay that "better" code took the ВК off;
     - 2026-12-18 (testers: the white marker `T_Always_W` on crossovers and
       dead ends left the next signal's aspect in the cab): a DISTANCE head
       at RESTRICTING before the first train signal ahead of the leading
       cab gives Б before the delay, as Brakes.dll's `_ALSN` and openRTS's
       КЛУБ (`distance_white`) do.
     Test `openrts.content.recorder_vk_white` (Brakes.dll's) and `_own`, on
     one script.
   - 2026-11-24, the rest of the recorders (`simulation/recorder.hpp`):
     - the КПД-3 (`SL_KPDSPD1`): its screen (the speed, in tenths under 10
       km/h; the clock; the acceleration with its sign) or its two screens
       and keys (the acceleration, the clock, the date, two numbers), its
       lamps and light; the vigilance as the needle recorder's;
     - the УКБМ (`SL_SETUP` 8) in place of the needle recorder's timer: a
       check every 30 s (120 on the whitest aspects), the РБ in its window
       passes it, missed the lamp and shorter checks until the РБ and the
       РБС, too fast on К or КЖ the whistle at once; its power switch off
       with the ALSN on, the same;
     - the МУ blocks (`SL_SETUP` 0x10, no needle, no КПД-3): their own
       vigilance (by 6, 10, 20, 60 km/h), the permitted speed by the aspect
       (on КЖ falling after 700 m), the speed blinking near it, the clock,
       the coordinate, the date, the self-test;
     - САУТ or ТСКБМ alone (the ВЛ85's `PB_SETUP` 1, the 2ТЭ116's 4) run in
       openRTS's КЛУБ's step without the КЛУБ;
     - `BR_AUTO` (the ДТ116's) only keeps Brakes.dll from the slave
       sections: openRTS's devices work each car's air anyway;
     - a cab not driven (another section's, `LocoFlags` without 1) shows its
       car's pipe, main reservoir and cylinder on its gauges, its УР at 0,
       as Brakes.dll's there (2026-11-26; before, every needle stood at 0:
       testers, the ВЛ10's second cab "воздух по нулям");
     - a multiple unit's ЭПТ (`BR_MODE` 1, 2026-12-12): the driven cab's
       devices command every car, the train's DLL's requests (`var + 32`
       0x10, 0x20) only the car whose `BRAKES` they are on, as each car's
       Brakes.dll builds its own EP pressure (`EngineDemands::ep_hold_own`);
       each car's DLL is shown its own ЭВР's pressure as its independent
       brake (`CarState::ep_pressure`). Before, the driven car's requests
       went to the whole line and every DLL was shown the line's level:
       an ЭП2Д braking by its trailer cars braked its motor cars too, and
       they dropped the electric brake (testers).

     Every one of the installation's 3187 cars with Brakes.dll can run
     without it ("Brakes.dll не загружать", from the next train). Tests:
     `openrts.recorder` (the УКБМ, the КПД-3, the МУ), and runs without
     Brakes.dll of the ЧМЭ3, ВЛ85, ДТ116, 2ТЭ10В, 2ТЭ116, 2ТЭ10М.
   - 2026-11-22: the ЭП2Д's ППТ (`BR_PPTID`, 26 `.eng`) is openRTS's: at
     0, with the ЭПТ on, its КПТ commands the ЭПТ by itself (VI, V, VЭ
     hold and apply, IV and III hold; PROBABLE, from Brakes.dll's `_Run`).
     The ЧС2's `BR_OTIDID1` (a typo, 23 `.eng`) is a name Brakes.dll never
     reads and no longer keeps it. `openrts-train-check <root>
     --brakes-survey` lists every family and why "without Brakes.dll"
     leaves it loaded (`trainplugin::brakes_dll_kept_reason`).
   - 2026-12-13: the driver's valve's handle commands the ЭПТ (III, IV
     hold; VЭ, V hold and apply) only as a 395's controller does
     (`CabBrakeControls::valve_ep`). A valve whose cab hint names the 394
     and not the 395 (`trainplugin::valve_is_394`: the ЭП2Д's «394 кран
     машиниста:», the 2ТЭ10М's, 2ТЭ10У's and 3ТЭ10М's «Тормоз поезда усл.
     394») has no controller (Крылов 1983, §24, pp. 98–103; §25, pp.
     108–110): its Va only lowers the УР at 0.03 atm/s, its V, IV and III
     work the pipe alone. And in a cab with a КПТ (`BR_KPTID`) the handle
     commands none of it, the КПТ does, as in Brakes.dll.
     The buttons, the КПТ and the
     train's DLL still command the ЭПТ; the lamps and the voltmeter and
     ammeter then show what it is commanded. Testers: the ЭП2Д's 394 in Va
     with the ЭПТ on filled every cylinder to 3.8 in 6 s (in RTS it does
     not); now the cylinders fill only as the ВР answer the pipe
     (`openrts.content.ep2d_394_va`). The 395's VЭ and V still apply the
     ЭПТ. On the 2ТЭ10М, 2ТЭ10У and 3ТЭ10М (no КПТ in the cab)
     Brakes.dll's handle gives the ЭПТ its commands by the rule above, so
     under RTS their 394 in Va applies it (not measured); openRTS's brakes
     follow the 394 there too.
   - Every other parameter the installation gives Brakes.dll is read by
     openRTS's devices (the brakes' `understood()` rules over every
     `.eng`).
7. **Brakes.dll not loaded** (done 2026-11-20 for the КЛУБ's cabs): with
   "Without Brakes.dll where all of it is openRTS's" (the Train window, from
   the next train; `LegacyConsist::set_without_brakes_dll`, train-check
   `--brakes-dll none`) a car whose every part openRTS has — its brakes
   understood, a КЛУБ openRTS takes (with ТСКБМ and САУТ), no speed
   recorder — gets a `BRAKES` library without code
   (`AuxLibrarySpec::stub`: no DLL loaded; its parameters and Brakes.sms
   kept). Not in the host's process at all (2026-11-21): until then the
   host loaded it at its start to report it, mapped with nothing of it
   called; the Cab window says "не загружена (приборы openRTS)". The first
   train of a run too: it is made before the first frame, which read the
   box only then (until 2026-11-21 it always had Brakes.dll loaded, the
   testers' ВЛ10У-053 with 75 cars; a train loaded later had not). Checked
   on the stand with MaDaDev's Brakes.dll, its modules listed
   (`EnumProcessModulesEx`): with the box on, the ВЛ10У-053's host has
   vl10.dll and RTSConnector.dll, not Brakes.dll. openRTS's КЛУБ and cab brakes stay on for that train on the
   realistic air (to go back, load the train again with the box off). What
   the train's DLL reads from the brakes there (that they run, the
   distance, the ЭПТ's pressure, the 418, a braking position, the ALSN, the
   switches' sounds) openRTS gives. Without it every КЛУБ script passes (the
   ЭД9М's КЛУБ, modes, ТСКБМ, САУТ; the 2ЭС6, ЭП20, ЭП2К, ЭП1); tests
   `openrts.content.klub_ed9m_no_brakes_dll`, `klub_ep20_no_brakes_dll`. A
   multiple unit's other cars (the ЭД9М's motor and trailer cars, no КЛУБ)
   keep Brakes.dll. Since 2026-12-23 the 367's lock is openRTS's there
   too: its key does not turn with more than 0.2 atm in the pipe or another
   cab's key in, not on an engine with a separating cock
   (`trainplugin::brake_lock_refuses`, docs/train.md; testers: the ВЛ10's
   key turned with the pipe charged). Not yet without it: the speed
   recorder's cabs (their ALSN delay), the 334 / 292 / ППТ, the КПД-3,
   УКБМ, МУ; the cassette's state; the cab's aspect as the train's DLL
   reads it (openRTS's КЛУБ keeps its own); a saved game without it not
   checked.

In a network game the modules run in `simulation`, so the server can run
them later as it does the air.

## The numbers

`CabBrakeNumbers::brakes_dll()` and `openrts()`. openRTS's are Brakes.dll's
where those fall within what the books give, else the books'. Sources:
Крылов В. И., Крылов В. В., «Автоматические тормоза подвижного состава»,
1983 (the book's pages); `docs/reverse/air-brakes-real.md`.

| What | Brakes.dll | The books | openRTS |
|---|---|---|---|
| V: the УР down | 0.22 atm/s | 0.5 → 0.4 MPa in 4–6 s, 0.17–0.25 (p. 102) | 0.22 |
| VЭ (Va): the УР down | 0.03 atm/s | 0.5 → 0.45 MPa in 15–20 s, 0.025–0.033 (p. 103) | 0.03 |
| II: the stabiliser | 0.002 atm/s | 6.0 → 5.8 in 80–120 s, 0.0017–0.0025 (air-brakes-real, 9) | 0.002 |
| II: the УР up | 0.25 atm/s at most | from the space over the equalising piston through the 1.6 mm hole (p. 100); the peak gone in 30–40 s (Крылов 1980, p. 77); a straight line, 0 to 5 in about 40 s (the 395's diagram of its processes, testers) | one rate, from empty to the charge in 40 s (5.0: 0.125 atm/s) |
| 254: III, VI | 1, 4 atm | 1.0–1.3, 3.8–4.0 atm (p. 115) | 1, 4 |
| I: the УР up | 0.18 atm/s at most | through a 1.6 mm hole, no time given (p. 99) | 0.18 |
| III: the УР after the pipe | 0.1 atm/s | through the 1.6 mm hole, down only (p. 100) | 0.1 |
| VI: the УР out | 0.4 atm/s | through wide channels, no time given (p. 103); 5 to 0 in 40–45 s, a straight line (testers 2026-12-10) | 0.12 |

**II: the pipe ahead of the УР (2026-12-03, testers).** The reducer's air
goes into the space over the equalising piston first and into the УР
after it through the 1.6 mm hole (p. 100); the relay goes by that space.
While the УР is under the charging pressure (charged from empty, a
release after braking) the relay holds the pipe at the charging
pressure and the УР fills behind it at its own rate: the ТМ's needle
runs ahead of the УР's, the more the shorter the train (a locomotive
alone: the ТМ at the charge in 2 s, the УР 20 s later; 60 wagons: the
ТМ ahead some 20 s, then behind). Brakes.dll's pipe goes to max(УР, T)
in II the same.

**II: the peak over the charging pressure (2026-12-03, testers; the
books' numbers only).** The reducer, set by the УР, opens the wider the
further the УР is short of its charge and feeds the space over the piston
faster than the 1.6 mm hole lets the air on into the УР: the space, and
the pipe after it, stand over the charging pressure until the УР is there
(the diagrams of the 394 and the 395-3, Крылов 1980 p. 77, Асадченко 2002
p. 58). The space is max(T, УР + (8.7 − УР) × g / (1 + g)), g the УР's
shortfall in atm, and no higher than the main reservoir; the УР fills
from it at one rate, from empty to the charge in 40 s (the hole choked
under the space; until 2026-12-10 at (space − УР) / 20 s, which took it
to 4 in some 12 s and then crept on: testers, a straight line on the
395's diagram), and is held at the charge by the reducer once there; back
after a step of 0.5 in some 4 s, after a full service in some 12. 8.7 is
the main reservoir the reducer's opening was set at:
the reducer feeds by the УР's shortfall, so the УР fills at one rate
whatever the main reservoir holds (testers 2026-12-05; until then MR stood
in the formula, the УР from 3.5 to 4.9 in 41 s at MR 6 and 15 s at 8.5,
now 14 s at either). The ВЛ80с (MR 8.7, the charge
5.2), the pipe at the head over the charge from empty / let off after a
step of 0.5 / after a full service: alone +2.0 / +0.7 / +1.5 atm, 5
wagons +1.7 / +0.6 / +1.2, 20 wagons +0.9 / +0.5 / +0.8, 60 wagons +0.2 /
+0.4 / +0.5; at the charge again in about 35 / 15 / 25 s (the diagrams'
short train: +1.5–2.0 / +0.8–1.3 / +0.5–1.0, 30–40 s, read by hand within
±0.3). The distributors do not brake on the fall: a 292's ЗР and a
483's РК charge too slowly to follow the peak (the most the РК of a 483 in
mountain mode stood over the falling pipe: 0.08 atm, 0.15 applies), and
the 418 by the pipe's fall (a locomotive without the 483's channels) does
not count the pipe coming down with the space. With the УР at the charge
II gives no peak; an overcharge after I is the stabiliser's, as before.
Brakes.dll's numbers keep its max(УР, T) and its 0.25 atm/s.

**The overcharge let out (sound 136, `kran395lik.wav`).** Brakes.dll
plays it while its ТМ needle is 0.2 atm over the pipe, its needle
falling behind the pipe. openRTS's devices: the same, and while II lets
the pipe's overcharge out through the relay's exhaust (the pipe 0.1 atm
over what the valve holds; off under 0.02). With the books' numbers the
needle shows the pipe as it is: the needle's rule alone broke the sound
into pieces with the pipe's own steps as it fell (testers 2026-12-03, the
ВЛ80с from I to II).

**The differences** (the user decides on each):
1. **The charging pressure.** Brakes.dll holds the УР 0.1 atm below the
   one `BR_ZARPRESS` or the reducer's label names (the ЭД9М's 4.6 gives
   4.5, the ЭП20's 5.1 gives 5.0). The reducer holds what it is set to,
   within 0.005 MPa (p. 100). openRTS: the pressure named.
2. **The 254's I.** It lets the engine's own train brake off (p. 114);
   Brakes.dll does so only with `BR_BUFERKVT` (0 on the ЭД9М and the
   ЭП20). openRTS: always.
3. **The 254's II.** Brakes.dll lowers its target 0.1 a step (about
   3 atm/s); openRTS drops it at once and the cylinder lets out at the
   engine's own rate (the book: fully released within 13 s, p. 114). In
   the game they look alike.
4. **The gauges' needles.** Brakes.dll's lag: the ТЦ 0.2 atm/s within 0.5
   of the pressure and 1 atm/s beyond, the ТМ falling 0.5 atm/s. openRTS:
   the pressures as they are, as the cab gauges under openRTS's air
   already show them (testers, 2026-11-17).

**Not modelled, for a decision:** the УР warms after a braking and gains
0.005–0.01 MPa after a step and 0.02–0.03 MPa after full service (p. 103).
In IV the pipe follows it, so a 483 in flat mode may release (it releases
on a rise of 0.015–0.03 MPa).

The ЭПТ's level for cars on RTS's air (`ep_value`) fills at 1 atm/s and
lets out 0.65 atm/s, as Brakes.dll's on the ЭД9М (its golden run); on the
realistic air the cars' ЭВР take only the command and fill and let out at
their own rates (docs/reverse/air-brakes-real.md).

The 418 (2026-11-20, the testers' request; Афонин и др. §4.7, Асадченко
§4.3.5) works as the real one with both sets of numbers under the realistic
air, on a locomotive with the ВР 483 only (`simulation::sensor418_fitted`):
the testers: the 418 is a freight locomotive's, a 292's (the ЭП1's, a ЧС's,
a multiple unit's) has none. openRTS's stock rules give freight
locomotives the 483 (`packs/stock/freight_locomotives.luau`,
docs/scripting.md), and the car menu takes the 418 off or the 483 away
(docs/train.md). Its ДДР closes when that 483 starts an application with
its additional discharge (its quick service, an emergency); with its ДТЦ
still closed (the distributor's ТЦ channel under 0.5 kgf/cm²: it opens at
0.4-0.7, set to 0.5, by МПС's ЦТ-533 and the ВЛ11's signaller; РЖД's: out
over 0.07 MPa; the testers) the relay picks up and holds itself: the lamp ТМ and no traction (for the
train's DLL as well), until that channel opens the ДТЦ. The channel is the pressure the
distributor works its cylinder to (`DistributorState::channel`), not the
cylinder: the engine's own brake let off (the 254) while the train brakes
puts the lamp out all the same. A service application: a flash (some 2.5 s
on the ВЛ10 from V); a break: lit until the channel fills (the testers: it
gets there), an emergency the same in under a second; a channel held short
of the ДТЦ would keep it lit. An overcharge going (a slow fall) and a
release do not set it off, nor the ЭПТ braking the train by wire with the
pipe standing (the 483 starts nothing). With the ЭПТ switched on the lamp
stays out, as in RTS (2026-12-03, the testers on a ВЛ10 with the ЭПТ: out
while its switch is on, working again once it is off). Only an engine
with the ЭПТ has it switched on: its brake systems' EP, as the train's ЭПТ
needs too (`CabBrakeAir::ep_fitted`). A locomotive DLL may report the ЭПТ
on for an engine without it, and the 418 stayed out on it for good
(testers 2026-12-09: a freight ВЛ10у, neither a service application nor
an emergency lit the lamp ТМ, since 2026-12-04). Where Brakes.dll's
brakes work, its own 418 stays.

A locomotive's section with an `.rtseng` (the ВЛ80с, ВЛ80т, ВЛ80к, the
2ТЭ116, ЧМЭ3, ТЭМ2, ЧС4т, ТЭП70БС of the installation: 617 files) was read
as no locomotive until 2026-12-03: the `.rtseng`'s Wagon block comes first,
and the `Type` of one of its lights was taken for the car's. So the car
menu had no 418 for them and their 418 never worked; the car's type is now
read from the block's own entries only.

## The real КЛУБ-У against Brakes.dll's (step 3.5)

What the testers, drivers of real КЛУБ-У, told (the Discord thread,
2026-11-18 .. 19) against what Brakes.dll's КЛУБ does,
and so openRTS's (step 3 repeats it).
Their recordings (the approach to a signal, К282) are not posted yet.

| The real КЛУБ-У (testers) | Brakes.dll's (and openRTS's) |
|---|---|
| The position by GPS against the electronic map (ЭК) of its section; "ЭК" in the ALSN line | no map: a track number entered switches the "ЭК" mode on |
| The target comes from the map by the track number entered, even when the train is on another track | the next signal on the path the train takes (its switches as set); the number chooses nothing |
| Entered before the entry signal: the target is the entry Н, then the track's signal (Н3, НМ3); after the exit, the first block signal | the next signal ahead: the same where the number matches the route |
| НМ21, НМ31, НМ41 along the main track need no new number; a switch onto another track does | no chains: always the next signal |
| A red at the target: the braking curve to the signal of the track entered | a straight curve, 0.08 km/h a metre (12.5 m a km/h) to the next signal; the real curve's shape not told |
| Without the ЭК (no number, or not in the map): no target, no distance, the aspect's top speed | `KLUB_GRSPD` (the ЭД9М's 120); after a yellow `KLUB_YLSPD` (60), after КЖ 20, at `KLUB_BLUCH` (1000 m); "РЕЖИМ БЕЗ ЭК" |
| Back to the ЭК by itself once the number entered is on the map ahead (track 3 at the next station) | the mode stays as long as a number is entered |
| The +3 km/h depends on the depot; without it the speed blinks from 97, sounds from 98, whistles over 100 | the same with round limits (the routes' +3 taken off by the game's option) |
| The ALSN's frequency: no codes off the section's | "50ГЦ" / "25ГЦ" shown by the line's current (DC / AC); no frequency logic |
| The shunting mode: the signal ahead keeps giving КЖ (the testers' wish) | the shunting mode (МП on Б) shows Б at 60, whatever the codes |
| The shunting mode gives 60 whatever the track's limits, with a track entered too | САУТ went on braking to the ЭК's limits (the switches ahead); openRTS's since 2026-12-05: 60 for САУТ too, no target shown |
| Switched on before a prohibiting train signal: КЖ; before a shunting signal: Б. КЖ to a train come in the train order to a train signal (route, exit) at stop, kept when that signal opens on shunting | КЖ at once, whatever stands ahead. openRTS's since 2026-12-05: with a shunting signal (its shunting head alone) nearer than the train signal a КЖ is Б unless the train came in the train order (`KlubState::train_order`: З or Ж in the train mode since the КЛУБ was switched on; off with the power and in the shunting mode). Since 2026-12-25 a shunting signal is told by its lamps (`simulation::shunting_signal`: a white lens with a blue or a red one, no yellow, no green, the white never at CLEAR, which a covering signal's is), whatever its heads' function: the routes' blue and white ones are INFO or DISTANCE, the red and white ones NORMAL, none SHUNTING, so before that the rule never came into play on a route. Switched off, the КЛУБ forgets the codes taken (Brakes.dll's showed К after a КЖ) |
| The МП key on З or Ж: the shunting mode, no Б needed first | on Б only. openRTS's since 2026-12-05: on Б, Ж and З, standing |
| The КЛУБ block's подтяг, отпр, ОС and К20 keys work as the САУТ block's | `KLUB_BSPID`, `KLUB_BSOID`, `KLUB_BSKID` as САУТ's подтяг, отпр, К20; its ОС did nothing. openRTS's since 2026-12-05: all four (`KLUB_BSCID` the ОС) |
| The acceleration with its sign, + speeding up the way the cab faces | openRTS's showed it towards the train's front: after a cab change speeding up read "-" (fixed 2026-12-05) |
| К on the cab signal only once the train passes the signal (even on a white shunting aspect), or on the КЛУБ at a change of the codes' frequency | К as soon as the signal that gave КЖ opens without codes (a shunting aspect), before the train passes it. openRTS's since 2026-12-02 (`KlubState::kzh_distance`): that signal keeps giving КЖ until the train is past it (`klub_kzh_until_passed()`, off in the shadow against Brakes.dll), since 2026-12-13 also opened white on its train head (code Б: the dispatcher's shunting order sets RESTRICTING there), standing or running; no frequency logic |
| К282: on Ж the driver tells the КЛУБ the signal after the yellow one is open, no stop curve to it | not in Brakes.dll. openRTS's since 2026-12-21 (`KlubState::k282`, docs/train.md) |
| The КЛУБ does not see past its target: on Ж the signal beyond the yellow one is closed for it, whatever it shows | Brakes.dll brakes to the yellow alone. openRTS's since 2026-12-21 in the ЭК mode (`KlubState::stop_beyond`; 2026-12-17 to 2026-12-21 it looked at that signal's real aspect) |
| Б after Ж: a stop curve to the signal ahead, open or not; without the ЭК 60, 20 towards the block's end, as at КЖ. К280 or the КЛУБ keypad's ОТПР lifts it; the САУТ block's ОТПР is САУТ's alone | Б's 40 (its start speed). openRTS's since 2026-12-21 (`KlubState::after_yellow`, `KlubState::k280`, `KlubKey::departure`) |
| КЖ without the ЭК, the train stood: 0 until the signal opens or a track number is entered | 60, 20 towards the block's end. openRTS's since 2026-12-21 (`KlubState::kzh_stand`) |
| The target speed by a signal only once its code is received: a yellow ahead gives no 60 before the Ж | the target is the signal's at once, only the aspect waits for `ALSN_DELAY`. openRTS's since 2026-12-28 (`KlubState::accepted_speed`, docs/train.md) |
| The track's sign (ПР, НП) entered wrong: the signal the other way of the entered track (Н3 for an even train onto 3) till the КЛУБ puts the sign right, 5-7 s | the sign changes nothing. openRTS's since 2026-12-28 (`ElectronicMap::other_way`, "The track entered" below) |
| The ЭПК's whistle started by an overspeed ends by itself once the speed is not above the permitted one, no РБ | only the РБ ends it, and not while over. openRTS's since 2026-12-28 (`KlubState::overspeed_request`, docs/train.md) |
| К799: on white only once the speed on white is entered and confirmed | on white at once, at the speed before, while the speed is entered |

openRTS's КЛУБ does К799 the real КЛУБ-У's way (2026-11-19, the
developer's choice; `KlubState::white_799_entry`); К809 and К800 as
Brakes.dll's. The shadow sets only the entry against Brakes.dll's from К799
until its screen redraws after the speed is entered.

The testers' rules of 2026-12-05 (no КЖ before a shunting signal, the МП on З and
Ж, the shunting mode's 60 for САУТ) and of 2026-12-17 (a tone when the
permitted speed shown rises, the КЛУБ-У's and the БЛОК's; Brakes.dll's
beeps only at a rising limit taken; docs/train.md) and of 2026-12-21 (the
signal beyond the yellow one closed, К282, Б after Ж, К280 and ОТПР, КЖ
without the ЭК at a stand) and of 2026-12-28 (a signal's speed with its
code, the overspeed's whistle over by itself, the target while the
track's sign is wrong) are openRTS's under one
switch, `klub_real_rules()`; the shadow against Brakes.dll's golden runs
turns it off.

So the real КЛУБ-У's map (a target by the track number) and the ALSN's
frequency are openRTS's to add later as settings (the developer's choice,
2026-11-19). Open with the testers: the frequency of a section; the
shunting mode (how it comes on, its speed, vigilance, the way out).

### openRTS's electronic map (ЭК), first version

With openRTS's КЛУБ the Train window's "Electronic map (ЭК) from the route
database" (on by default, remembered as `klub_map`) gives the leading cab
the map's target (`simulation/electronic_map.hpp`, the testers' rules of
2026-11-19 .. 20). Off, or on a route whose database has no station tracks:
Brakes.dll's way above.

- **The map** is made when the route loads, from its `.rtsdb`: its station
  tracks (RoutePoints of PointType 2: a station, a name such as `3`, `1А`,
  `2БП`, `6ч`, the track's two ends; the number is the name's leading
  digits) laid on the track from one end to the other, and its stations'
  ends at the lines (PointType 1 with flag 2, where the entry signals
  stand). Not the signals' letters: they are filled on some routes only
  (Kuban 900 of 1406), the station tracks on all (Kuban: 130, every one
  placed, in 0.1 s). A train signal (a NORMAL head) on a track or within
  60 m past its end is that track's (its exit or route signal); one within
  40 m of a station's end, its entry.
- **The target:** from the front, the way to the nearest track of the
  entered number ahead within 10 km, every branch looked at, then on along
  the switches' MainRoute; the target is the first train signal along it,
  its distance along that way. So a number entered before the entry gives
  the entry Н, then the track's own signal (Н3, НМ3), after the exit the
  first block signal; a wrong number gives the distance to the entered
  track's signal, whatever way the switches lie. The aspect stays the
  codes' (ALSN of the track the train is on). The screen names the target
  by its letter where the database has one.
- **A side track is taken in front of its turn** (2026-11-21, the testers:
  "the ЭК sees the tracks only in front of the signal the turns to the
  side lie beyond"): a track whose way turns off MainRoute (a facing
  junction's other branch) is taken, the ЭК not yet on, only where at most
  one train signal stands before that turn. An entry Н with a route signal
  НМ past it and the switches past НМ: "без ЭК" up to НМ, then НМ and the
  track's signal; where the switches lie right past Н, from in front of Н
  as before. Once taken it keeps it (out of its station onto the line);
  the main track (no turn) at once. Kuban, 2 km out before Албаши with 3
  entered: "без ЭК" up to the block signal, then the entry and track 3's
  signal.
- **In the station** (2026-11-20, the testers' request: on track 6 with 1
  entered the КЛУБ drew ЧМ6, on 1 with 3 НГ1; the way-to search had found
  the next station's track 1, through ЧМ6): the front on another track of a
  station with the entered one, or in its throat past its entry signal
  until it passes a track's signal, takes the entered track's signal the
  way it runs, as the real КЛУБ-У's map by its coordinate. Measured along
  that track from its point abreast of the front (in the throat: the
  metres up to its near end, straight on, added); of two tracks of the
  number ("2", "2А"; "6н", "6ч") the nearest beside the front with a
  signal ahead. Past the entered track's far end (its signal nearer than
  the train's own) the metres the front is on past it count: that signal
  passed, the next one on along its way (to 2026-11-21 the distance stood
  at the metres from the track's end to its exit, 2, and past 50 m the
  way-to search took it). However far aside the track is (a park of the
  station's; the testers' 2026-11-21: "wherever the park is"; to then not
  for a track more than 500 m off). Over every station track with another
  of its station's numbers entered, both ways (measured with the 500 m
  limit): the entered track's signal in 76 % (Чернышевск), 84 %
  (Новокузнецк), 87 % (Kuban).
- **On the line** (2026-11-21, the testers' request: an odd train on track
  1 with 2 entered follows track 2's block signals): the lines' tracks
  carry the numbers of the station main tracks (1, 2) they go on from
  (a side track's way out made the throat a "line" of its number: with 6
  entered at Деревянковка the distance stood at 548 m), along MainRoute
  from each end up to the next station's track, 40 km at most (not on
  where a side track joins: its number stops there; nor through another
  station's or a block post's switches, below; a node led onto by two
  numbers, a single line, gets none). The front on one of another number
  than the entered, not in a station with the entered track nor left off
  its way, takes the entered one's next train signal abreast (within
  200 m) the way the train runs: those facing as most of that node's
  signals do, so on a double line its block signals with their backs to
  the train. Measured along that track from its point abreast of the
  front (where it begins ahead, past a station's throat, the metres up to
  it, straight on, added). Kuban, 2 km out before Албаши on track 1 with 2 entered: track
  2's ALSO block signals one after another over 4 km, a back-facing head
  (`T_Head_YGR_Back`) among them left out. With no such track abreast (a
  side track's number on the line) as before: on along MainRoute; but
  see "A stretch without the entered track" below.
  A single line (along most of its node no other line track within
  25 m, whatever its number) is run both ways: there the target is the
  next signal facing the train, whatever way most of its signals face
  (2026-12-23, testers: Chernyshevsk's Сырниково — Озёрная, one track
  numbered 2, four even block signals to three odd ones; an odd train
  with 2 entered was shown the even ones with their backs to it).
  **The numbers by the line** (2026-12-23, testers' requests on
  Chernyshevsk): a single line is 1, whatever its stations' main tracks
  are named (the КЛУБ-У's line track on a single line; a station's
  approach beside it with no block signal too); a double line's track
  whose block signals, named by digits alone ("9", "12"; not "5-1" or
  "7I"), are four fifths or more of one parity is that parity's, odd 1
  and even 2 (Базарово — Промышленная: its odd track, block signals 9 ..
  1, led out of Базарово's 2, had been 2, and 1 entered took the even
  track's signals); else its main track's as above. These go before a
  main track's number where two ways reach a node. A track no station's
  way reaches along MainRoute (Б/п 1453 км — Агрогородок: the odd track
  is joined at both ends by a switch's other branch) takes its number
  from such block signals, two or more, all one way and of one parity;
  without it the even track beside had been taken as a single line, and
  1 or 2 entered both gave the odd one's signals. The line numbers
  conflicting between two stations on a single line are gone with it
  (Chernyshevsk 7 nodes, Novokuznetsk 2, Pavlovsk 1, Stepy 3).
  **A stretch's tracks by its entry signals** (2026-12-31, a tester on
  Chernyshevsk's Бахметьево-2 — Бахметьево-1): where a station's entry
  signals 1Ч and 2Ч (1Н and 2Н) stand on two ways from one and the same
  station and one of the ways has no number by the rules above, the ways
  are the stretch's tracks 1 and 2 (two numbered ones stay as they are).
  There the two tracks run up to 200 m apart, the first off
  MainRoute: that one had no number, the second was taken as a single
  line's 1, and 1 entered on the first led to the second's ЧД, not Ч.
  `openrts-path-check <root> <route> x --ek-lines` lists every line node
  with its number and signals.
  **A stretch without the entered track** (2026-12-25, testers'
  request on Chernyshevsk's Агрогородок — Лесной Посёлок: with 2 entered
  the ЭК led along the single line as with 1): a main track's number the
  stretch has not (2 on a single line, whose track is 1) follows the rule
  the side tracks' numbers have (3 on a single or a double line). The ЭК
  leads up to the first signal past its own track's at the station left,
  is "без ЭК" from it (the mode described under "Без ЭК", nothing of its
  own), and leads again once the next station's entry is the next signal,
  that is from the last signal before it. So an even train with 2: the
  post's Ч, 4, "без ЭК", from block signal 2 on Ч of Лесной Посёлок, Ч2,
  10, "без ЭК". The first signal past its own: past the station's last
  one too, the ЭК being on in the stations as before (Зеленогорск's ЧМ2
  then Ч1: past Ч1); at a station without the track (Рзд. Карабулак has 1
  and 3) past the exit it leads by, at a block post past its entry. A
  post between two such stretches stays "без ЭК". 2 entered in the
  middle of such a stretch: "без ЭК" at once; entered again (or after
  another number) short of the first signal past its own: the ЭК up to it.
  Such a stretch is a single line whose train signals face both ways in
  like numbers (`ElectronicMap::one_track_line`): a track of a double line
  whose other one is farther off than 25 m or has no number is not taken
  for one, the ЭК as before there. The line's own number entered on it
  late (testers 2026-12-28, Совхозная — Рзд. 17 км: 2 left entered, "без
  ЭК", then 1): the ЭК at once. It was "без ЭК" up to the last signal
  before the next station, whose track 1 is a side one: the number was
  looked for there, with a side track's rule, not on the line under the
  train. A side track's number entered on the
  line with no station within 10 km was given the ЭК; now "без ЭК" too.
- **The track entered** (2026-11-21, the testers' request): П, the number,
  ВВОД, then the screen's "ПРИЗН. ПРАВ." (1 the right track, "ПР"; 0 the
  wrong one, "НП"), ВВОД. The number, and the ЭК's target and distance
  with it, change only at the second ВВОД, as with command 799's speed
  (Brakes.dll's at the first); 0, no track, at once
  (`KlubState::pending_track`). Both fields show the last ones (the track
  number, its sign) until a digit replaces them (Brakes.dll's 0). The
  shadow sets nothing against Brakes.dll's meanwhile, and until the screen
  redraws. Each entry, the
  same number too, starts the ЭК afresh (`KlubState::track_entries`): left
  off its way ("без ЭК"), the number entered again takes the map again.
  The sign by the train's direction (testers 2026-12-09): an even train's
  even tracks are ПР and odd ones НП, an odd train's the other way;
  entered against it, the КЛУБ puts it right after 6 s
  (`klub_sign_delay`; the real КЛУБ-У's 5-7 s). The direction is the
  map's: at each station with the routes' table by the route the train
  runs (Ч… even, Н… odd), so it changes where the line's numbering does
  (Бахметьево-1 → Бахметьево-2); none known yet, the sign as entered.
  While the sign is wrong as entered the ЭК's target is the track's signal
  for the trains the other way, its back to the train, with its name and
  metres (testers 2026-12-28, as the real КЛУБ-У's;
  `ElectronicMap::other_way`): in a station the one at the track's start
  (Внуково, an even train coming onto 3, 3ПР: Н3, then 3НП and Ч3), on
  the line the nearest one ahead along the map's way (a single line's
  block signals, an entry), up to the start of the entered track at the
  next station with it; another track's signals are none of its. None
  ahead (the train past it already, a station without the number), or
  "без ЭК": the target as ever. Only the target changes: the code is the
  rails', so Б after Ж has its stop curve to the nearer signal and may
  end in the ЭПК's trip, as on the real one. The map's own state, К1,
  the track left, К282 and К280 outlast it. A sign turned wrong by
  itself (the line's numbering changes under way) is not the driver's
  mistake: the target as ever (`klub_sign_back`). Not with Brakes.dll's
  rules. The number is shown with its sign
  also "без ЭК", a number the map has nothing for too (testers
  2026-12-13: it was shown bare); 0, no track, stays bare.
- **The next object line** (2026-11-21, the testers: checking the ЭК they
  could not see which signal it took): the Train window's "КЛУБ's object
  line: platforms, crossings, switches and limits", off by
  default (remembered as `klub_objects`). Off, the line (objects 21, 22,
  the distance 20) always shows the target signal; on, as Brakes.dll's: a
  platform, a crossing or a limit within 500 m in its place
  (`KlubScreenInputs::objects_line`). With the ЭК's map (testers
  2026-12-28) the objects are those along the entered track's way
  (`ElectronicMap::way`, `way_objects`), whatever way the train's own
  switches lie, and for any number (Brakes.dll's line shows them at odd
  numbers alone); before, those on the train's way. The switches of that
  way are shown too ("СТРЕЛКА", no number: the route's data have none),
  only short of the target signal: past a station's exit its throat would
  take the line for good. "Без ЭК" there are none: the КЛУБ has no place
  on the map. With the map off, or no way of it found, as before. The
  station's name (line 27), САУТ's points and the DLLs' own lists stay
  the train's way's.
- **САУТ's limits** (2026-12-31, a tester: 102 entered at Бахметьево-1, the
  map's way went over a crossover to the other line, where a 43 stands, the
  train straight on, and САУТ braked together with the КЛУБ). САУТ does not
  know the entered track: while the КЛУБ takes the limits of the map's way,
  САУТ gets those of the way the train really goes, and the signal at its
  real distance (`SautInputs::own_limits`, `KlubState::saut_way`). Of the
  limits ahead it takes the one to be braked to first
  (`SpeedLimit::strictest`), not the nearest. "Без ЭК" САУТ and the КЛУБ
  have the same ones, as before.
- **A route's ЭК corrections** (2026-12-23, the testers' request: where a
  route's station tracks are named otherwise than the real КЛУБ's map
  numbers them, a file of corrections, not a rule for one route in the
  code): `GLOBAL/OPENRTS/EK/<route folder>.json5`, from any layer (a
  route's pack, a mod; openRTS's own `openrts-ek.zip`, from
  `packs/ek`, the first being Chernyshevsk_RTS's, from the testers'
  notes). A station listed leads a number entered along the tracks
  given, by their names in the route database, instead of its tracks of
  that number: those tracks are the entered one's for the routes, the
  parks and the signals abreast; a number it does not list, the other
  stations and the lines as without the file. `codes`: a number entered
  standing for another on the line and at the stations not listing it
  (101 for 1: a station's own track 1 where 1 leads along another), all
  over the route; a number of 1 to 98 is a track's and is not taken as a
  code.

  ```json5
  {
    codes: { "101": 1, "102": 2 },
    stations: {
      "Базарово": { "1": "2", "2": "1" },
      "Нижневолжск": { "1": ["2С", "2АВ", "4АВ", "4Б", "4", "4А"] },
    },
  }
  ```

  Chernyshevsk_RTS: Бахметьево-1 1 along 3, 2 along 4; Базарово 1 along
  2, 2 along 1; Промышленная 1 along 2 and 2А, 2 along 1 and 1А;
  Боголюбово 1 along 2, 2А, 2Б; Сырниково 1 along 5; Озёрная 1 along 2;
  Лесной Посёлок 1 along 2ч, 2н; Чернышевск past НМ1–4 1 along 4, 2
  along 3; Нижневолжск 1 by Н, НМ2С, НМ2В, НМIVВ, НМ4В, НМ4Б, НМ4, Н4А, 2
  by Н, НМ1С, НМ1В, НМIIIВ, НМ3В, НМ3Б, НМ3, Н3А; 101 and 102 the
  station's own 1 and 2. The tracks the file names that are not on the
  map, and a malformed file, are noted in the log; the КЛУБ takes 101 to
  127 as other numbers. The corrections mostly follow the stations'
  «Главный путь» routes (the route database's flag 1). The test
  (`electronic_map_test`) stands a train on Базарово's 2, Нижневолжск's
  2С and Промышленная's 2А with 1, 2 and 101 entered;
  `openrts-path-check … --ek-drive <track> --ek-file <file>` drives a
  route's paths with a file not yet installed.
- **A line's own number** (2026-12-28, the testers' request: the main
  tracks of a line's stations change between 1 and 2, and the number had
  to be entered again at each): the corrections file's `lines`. `number`
  entered (1 to 127 but 99) stands on that line for its stretches' track
  `track` (1 or 2); `stations` are the line's stations in a row, as they
  lie on the route.

  ```json5
  {
    lines: [
      { number: 11, track: 1, stations: ["Совхозная", "Рзд. 17 км", "Казарка"] },
    ],
    stations: {
      "Рзд. 17 км": { "11": "2" },
      "Казарка": { "11": "2" },
    },
  }
  ```

  A station of the line whose main track is another lists it for the
  number in `stations`. One that does not leads the number along its own
  tracks of that number (2026-12-31, a tester: with `number: 2, track: 1`
  the stretches are led along 1 and every station's 2 is its 2, nothing to
  list), and with none, along its tracks of `track`. The line is the stretches between the list's
  neighbouring stations, both ways, and the stations themselves on the
  way to the next one: at a fork the ЭК leads along the line and not to
  the `main` of `branches` (К1 works as ever). Off the line the number is
  a track's as any other: at an end station, heading out of the line, the
  ЭК goes up to the first signal past its exit, then "без ЭК" until a
  stretch's track is entered. The line changes nothing for the same
  number at the route's other stations, so 1 to 98 may be taken here too.
  Noted in the log: stations that are no neighbours on the route (with
  the neighbours' names).
  A code that means the line's number (`codes: { "111": 11 }`, 2026-12-31,
  a tester) leads along the line too, as 101 along 1; before, the
  stretches were "без ЭК" with it.
  The test (`electronic_map_test`) drives the line Бахметьево-2 —
  Тимасовская (Chernyshevsk_RTS) with 11 and with a code of the whole
  route, 111, for the same targets, out of the line and onto it, and at
  Данилово (Pavlovsk_RTS) a line through a fork.
- **К1 at a fork** (2026-12-23, the testers' request, as the real
  КЛУБ-У's): a station whose lines lead to more than one neighbouring
  station is listed in the corrections file's `branches`, by the
  neighbours' names in the route database: `main`, the line the ЭК
  takes by default (one name, or one for each side), `others`, the
  branches, `reach`, how far past the exit К1 is taken (metres, 1000 if
  not given).

  ```json5
  {
    branches: {
      "Данилово": { main: "Краснодарская", others: ["Новоданилово"], reach: 1000 },
    },
  }
  ```

  The ЭК (by the station routes' table) leaves such a station only by
  the routes whose line leads to the neighbour chosen: the main one
  until К1 is entered, not the line by its number or the shortest route
  as elsewhere (Pavlovsk's Данилово, even trains with 1 entered: both
  lines are line track 1, and the ЭК took Новоданилово whatever way the
  train went). К (command mode), 1, ВВОД switches it to the next of the
  others its lines lead to that way, and round to the main one again;
  the ЭК's way is planned again at once (the train may already be on
  the main line's route in the throat). Taken while the ЭК is on, at
  the station or within `reach` past the exit signal of its route out
  (the last of the station's track signals along it); past that, "без
  ЭК", at a station not listed, and out by its side with one line it is
  not taken. The screen shows nothing of it (whether the real КЛУБ-У
  does is not known): the log says "КЛУБ ЭК: К1 принята, ЭК ведёт на …"
  or why not. From there the ЭК leads along the line chosen up to the
  next station, the train itself gone by another one (К1 forgotten, or
  entered in vain) or not: it does not go over to the train's line by
  itself, that left К1 without a meaning (testers 2026-12-31). The
  signals, the metres to them, the limits and the kilometres on the
  screen are the chosen line's, as far from the exit signal as the train
  has gone (`EkState::beside`), and the tape has the same kilometres;
  САУТ's are the train's own. К1 within `reach` switches to the next line here too. At
  the station the train really comes to (its entry signal passed or a
  track of it taken) the ЭК finds its place anew by the number entered,
  and the choice is forgotten; so too where the chosen line's track ends
  or the number is taken off. Back from a branch nothing is needed: the
  station's routes from the branch lead on to its other side as they
  always did. A route's neighbour is found along the line from the
  route's end, every branch of the way followed up to the first other
  station met (its end at the line, its entry signal or a track of it);
  `openrts-path-check … --station-routes <station>` lists them ("toward")
  for a route's file, and `--ek-drive … --ek-k1 <m>` enters К1 at those
  metres of a path driven. Names not on the map, or that none of the
  station's lines lead to, are noted in the log; a malformed entry (an
  unknown key, no `main`) leaves the file not taken, as the other
  sections. The test (`electronic_map_test`) drives Данилово with a
  test-only fork (reach 200 m): К1 three times on track 1 (Новоданилово,
  Краснодарская, Новоданилово), Ч16 past Ч1 for the branch, not taken
  300 m past Ч1, out the other way or "без ЭК". In `packs/ek`:
  Chernyshevsk_RTS's triangle (testers 2026-12-28): Бахметьево-1, main
  Базарово, К1 to Бахметьево-2 (before, with 1 entered, the ЭК took the
  line to Бахметьево-2 by itself); Бахметьево-2, main Базарово, К1 to
  Бахметьево-1; Базарово, main Бахметьево-1, К1 to Бахметьево-2.
- **"Без ЭК":** no number, 99 (the instructions' way into it), a number no
  station of the route has; the entry signal of a station without the
  entered track passed; a main track's number on a stretch without that
  track (2026-12-25, above); or, a track other than the main ones (1, 2)
  entered, past the first signal on past its own along its way
  (2026-11-21, the testers): past its route signal НМ3 the exit Н1 after
  the crossover, past its exit Н3 the first block signal. The train on
  another track (its switches for its own): its station's exits passed
  on (several heads of one too), "без ЭК" past the first block signal; once
  the entered track abreast is behind (its signal passed), the target that
  block signal along the train's way, the junctions as set (else the next
  station's entry), not another park's track of the number further on
  (Новокузнецк-Восточный, 1Г with 7: 7Г's signal, then the first block
  signal 5.8 km on; until then 7А's, 3.9 km on, and "без ЭК" at the second
  head of 1Г's exit). The main tracks' numbers stay the ЭК's out of the
  station by the other main track: the line's track of the number (above).
  To 2026-11-21 at any other track's signal passed. No target then, the
  aspect's speeds (`KLUB_GRSPD`, `KLUB_YLSPD`); the screen shows "РЕЖИМ БЕЗ
  ЭК" and the number entered. Without a station track ahead the ЭК goes on
  along MainRoute while the train is on the entered track's way (out of its
  station onto the line).
- **Back by itself** before the entry signal of another station with the
  track: the target is that entry (where the entries are not known, one
  train signal or none before the track). Not back in the station it was
  left in (Albashi's `2А` after its track 1 signal).
- **Limits by the entered track** (testers 2026-11-26): in the ЭК mode the
  limits ahead are the map's way's, not the train's: the way to the
  nearest track of the number entered and 1.5 km on through it
  (`ElectronicMap::way`), its speed posts, and 43 km/h at each switch it
  takes off the straight (MainRoute): a facing one onto its other branch,
  a trailing one from it (off a side track onto the main). The next limit
  the КЛУБ gets is the most restrictive of them ahead (v² + 2·0.6·d), so
  a train on track 2 with track 4 entered is brought down to 43 at the
  switch from 2 to 4. A switch's limit holds from the head over it; the
  КЛУБ lifts it once the entered length has run past (0: at the head).
  That length is the entered car count in conventional 14 m cars
  (условные полувагоны) for every train, with ЭПТ or without; until
  2026-12-13 25 m a car with ЭПТ (24 on the screen's ДИСТ.).
  The route's limits the КЛУБ gets are those at the head
  (`SpeedLimit::at_head`), the switches' and the speed posts' alike: it
  holds a rise for the entered length itself. Until 2026-12-20 it got the
  train's limit, which already waits for the rear to pass the post, and
  then held it the entered length again (testers: a 2ЭС6 of 40 cars,
  about 1000 m, 72 entered, held its limits far past the posts). The
  game's own limit (the screen, the auto driver) and the DLLs' (`Route`)
  still wait for the rear.
  The route's data give a switch no speed of its own; it is taken from
  its shape's side branch (tsection.dat, `switch_speed`): radius under
  600 m 43, from 600 m 83 (1/18), from 1100 m 123 (1/22): each + 3 km/h,
  as the routes' speed posts give their limits (testers 2026-11-29). No
  lower one: the 25 of a slip ("Slip" in the shape's file name) came also
  where there was no English switch. Off by default since 2026-12-07 (the
  КЛУБ settings, once for every player) until the ЭК's way is fixed:
  testers had 40 km/h on Pavlovsk_RTS from Сеченово to Ильичёвск-1, an
  even train on track 1 taken as going off the straight.
  The way goes by the switches as they lie where it can (0.53.1): a
  facing junction passed against its position counts 1 km more in the
  search, so a crossover onto the other main track a metre shorter is not
  taken over straight on (testers 2026-11-29: Pavlovsk_RTS, past Н1 of
  Краснодарская track 1 the limit fell to 40 at once). A track reached only
  that way is still found.
  Without such a track ahead the train's own way's limits stand.
- **The target** (0.53.1): the signal's speed or the next limit, whichever
  asks the lower speed now by the curve (speed + 0.08 km/h a metre). Before,
  the signal nearer won whatever it asked: a yellow's 60 at the entry
  signal hid the side track's switch limit just past it (testers
  2026-11-28).
- **The ALSN's frequency** (2026-12-03, the testers' request; Brakes.dll
  only shows it, by the line at the pantographs): the track's is taken from
  the route's line under the player's cab, whatever the pantographs (25 Hz
  under an AC line, 50 under a DC one and off electrified routes; over a
  wire without voltage, a neutral section, the last one stays). In the ЭК
  mode the КЛУБ takes the track's and the F key (`KLUB_BFID`) does
  nothing. Without the ЭК the F key turns it 25, 50, 75, 25 … (the
  КЛУБ's key sound); at the start it is the track's. Another than the
  track's for 6 s, the КЛУБ takes no codes: Б after З or Ж, К after КЖ
  (the signal opened on shunting does not keep КЖ then). The screen shows
  the frequency taken (25ГЦ, 50ГЦ, 75ГЦ); the log says each change and the
  codes lost and back.
- **ВК on К** (2026-12-03): standing on К, the ВК with the РБ held gives Б
  (Brakes.dll's), and with the РБС held as well (the real КЛУБ-У's, the
  testers).
- **The station routes' table** (2026-12-04, the testers' plan: the ЭК's
  way to the entered track to be its station's route to it, whatever way
  the switches lie and wherever the train goes; first the table read, then
  the testers' station schemes as rules, then the search rebuilt on it).
  The map reads the route database's station routes (rts_server.exe's
  «Маршруты поездов»: a route from one route point to another, its path
  the switches in order with the branch each is set to) and lays each on
  the track (`simulation::StationRoutes`, the server's dispatcher's until
  then, now shared; the server hands its own laid table to its map).
  Each way a route runs (`ElectronicMap::routes`, `MapRoute`): its ends
  (a station track of the map, or an end onto a stretch), the train
  signals facing its way in order, a track's exit signal up to 30 m past
  its end included (a route to a track ends at the track's point, a few
  metres short of it), and the switches it passes off the straight with
  the ЭК's speeds; `routes_into` / `routes_out_of` a track. Kuban: 828
  routes, all laid; Kievskij_hod: 3653 routes of 58 stations, all laid
  (1495 from a line to a track, 1455 from a track to a line, 524 track to
  track, 164 line to line); Албаши's "Н => НМ1 => 3 путь": Н, НМI, Н3, one
  facing switch, 43 km/h. The ЭК takes its way by it since 2026-12-05
  (below). Routes
  without a table (ZDS conversions, routes without a route database) have
  none. `openrts-path-check <root> <route> x --station-routes <station|*>`
  prints them ("@<file>" for a name in UTF-8); the log line of the map
  says how many were laid.
- **The ЭК by the table** (2026-12-05, the testers' station schemes and
  rules, parks included): at a station with routes in the table the ЭК's
  way is its routes, whatever way the switches lie and wherever the train
  goes.
  - **The chain:** from where the train comes in (the line's end of the
    station, a track) the routes starting there the way it runs, a route
    run backwards only where none starts there. Park by park: onto a track
    of the entered number (the nearest park's, whose routes go on from its
    end); without one, the default, even trains (a route named Ч…) onto
    track 2, odd (Н…) onto 1; where its track has no route there, its own
    «Главный путь» onto another track (testers 2026-12-25: out of
    Новокузнецк-Пассажирский's 5 only onto 3м; past Ч5 the ЭК showed Ч2М of
    track 2 beside and "без ЭК" at once, now ЧМ3), and with none such from
    that park's 2 / 1; out of the last park onto the line by the route that keeps the
    train's parity, onto the main track, not onto the wrong one (with 1 or
    2 entered onto the line track of that number first). Numbers 1 and 2
    go on to the line; another stops past the route out of its last park.
  - **Where the train is on it:** by its metres along the chain (from the
    last frame, within 300 m); else the table's routes the front is on
    (the one entered past its first signal); else ahead, the switches as
    they lie, to the first route's start.
  - **With and without ЭК:** 1 and 2 always with ЭК (on the line before a
    station as before), but on a stretch without that track (testers
    2026-12-25, above). Another number: "без ЭК" up to the signal before
    the one that leads onto the track (its route signal or the entry: with
    12 from the line at Краснодар-1, from ЧМII on, ЧМ12 next), with ЭК up
    to the first signal past the track's own (past ЧМ12 the next one; past
    that "без ЭК", the ЭК leaving the chain onto the line only up to the
    next signal). Standing on a track of the number: with ЭК at once.
  - **A number entered on the way** (rule 14) is planned from the start of
    the route the train is on: 12 entered past ЧМI with 1 gives ЧМ12 at
    once. In the throat that is the route out of the train's own track,
    also after the chain was planned from another track beside it (below):
    out of Малохитовка's 4, 2 entered past Ч4, then 1 gives line 1's «1»,
    not ЧII. On a station track a number entered after another gives what
    it gives entered first (testers 2026-12-25): on Прокопьевск's 3, after
    6 (Ч6), 3 and 7 gave "без ЭК" and 1 and 2 Ч6 again, planned from track
    6. `openrts-path-check … --ek-order` enters every number after every
    other one, and again after it, on each station track: over six routes
    (without the entries again) 116,070 cases of 1.41
    million had another answer, now 8,538, nearly all at big stations
    (Сухиничи-Главные, Успенская) where the number before already told the
    train's direction.
  - **Another track of the station entered** (testers 2026-12-05): the
    train on a track of another number, its park having a track of the
    entered number, is taken to stand on that track abreast of itself,
    the chain starting there. This holds also short of the route out of
    its track (Chernyshevsk's Дачная: the routes out by Ч4–Ч7 start 5 m
    before them) and running onto the track through a throat the table has
    no routes of; there the ЭК starts at the signal before the one that
    leads onto the track. At Немцово, on 2 at ЧМ2: 4 gives ЧМ4, 1 gives
    ЧМ1, not "без ЭК" or ЧМ2. At Дачная, on 5 anywhere: 6 gives Ч6, then
    ПЧ past Ч6 abreast (it stands 46 m short of Ч5), not "без ЭК" or Ч5.
    In the throat past its own track's signal (testers 2026-12-13,
    `throat_instead`): while the entered track's own signal is still ahead
    abreast, the train is taken to run on that track too. Out of Uspensk's
    Малохитовка's 4, 2 entered past Ч4 gives ЧII, which stands beside some
    75 m on, then line 2's block signal (that one was shown at once). That
    signal behind, or the route the train is on leading onto a track of
    the number: the routes from the train's own track (rule 14).
  - **No route from the train's way leads onto the entered track** (testers
    2026-12-31, `ElectronicMap::abreast_of_number`): a real КЛУБ goes by where
    the train is along the line and the track entered, not by how it came
    there. Where all of the above gives "без ЭК", and the number is a side
    track of the station the train is at, the nearest route onto that track
    (or out of it, its own signal still ahead) that the train is abreast of,
    within 150 m, takes it on, up to where the ЭК of that track ends. At
    Chernyshevsk's Совхозная the switches past ЧМ2 lead to 2 and 4 only:
    there 3 gives Ч3, not "без ЭК". The number in two parks beside the train:
    "без ЭК", as before. It is worked out beside the ЭК's own state, which
    goes on unchanged: whatever the ЭК finds by itself comes first. Checked
    by `openrts-path-check <root> <route> x --ek-drive 1 --ek-sweep`: every
    route of every station with each of its numbers, entered every 100 m and
    driven along.
  - **A main track's number entered, the train on the other line track**
    (testers 2026-12-08): the ЭК knows the entered track, not where the
    train runs. Come in from the line on the other line track, the chain
    starts at the entry of the line track of the entered number beside
    the train's (within 300 m), the train taken to run on it abreast, and
    leaves onto the line track of that number. At Игнатово an even train
    on 2 with 1 entered: ЧД, ЧМ1, Ч1А, then line 1's 2-1 (was: the real
    Ч over the crossover onto 1, ЧМ1, Ч1А, then 2-2 back on 2).
  - **Abreast where two routes join** (testers 2026-12-09): the train
    on another track than the entered one, the route out of the
    entered track starting a little ahead of the front abreast, the
    chain stays on the route before till the front is abreast of that
    start. It was lost there in the game's small steps (the tests' 5 m
    stepped over it): "без ЭК" at the track's own signal abreast
    instead of up to the next one. Chernyshevsk's Казарка, an even
    train on 2 with 3 entered: Ч3, then 8, "без ЭК" past 8. The run
    onto the line past the routes ends at a train signal of the map
    passed, not a shunting one.
  - **The track left entered again** (rule 13, testers 2026-12-09):
    past the entered track's own signal, short of the next one,
    another number entered and then that track's again: the ЭК up to
    that next signal once more (was "без ЭК" past the routes' end).
    Рзд. Ейский, out of 3: 3, then 1, then 3 short of 8: 8. A track
    entered in the КЛУБ no longer wipes the map's state: it starts
    afresh keeping the route the train is on and its direction, so a
    number entered on the way (rule 14) is planned in the game as in
    the tests. The entered track's routes are taken up again with it
    (`EkState::LeftExit::chain`, testers 2026-12-28): the target was the
    next signal along the train's own track. Kievskij_hod's Внуково, an
    odd train on 1 at НI, abreast past Н3 (it stands 70 m short of НI): 3
    gave the block signal «5», 3 entered twice or after another number
    НI. That signal never passed, the train gone another way: the number
    is looked for as any other one.
  - **The track's own exit** (testers 2026-12-23): the first signal of
    the route out at the track's end or past it. A route out laid from
    the track's other end runs along all of it and has the track's
    route signal first: Chernyshevsk's Рзд. Карабулак, «Н3 => Н
    Анисовая» from the start of 3 with НМ3 in its middle, an odd train
    out of 3 with 3 entered was "без ЭК" right past Н3; now the block
    signal 5, "без ЭК" past it.
  - **A signal's name** in the КЛУБ line as the route names it ("8",
    "8-I", "2II", "НД"): nothing added (testers 2026-12-09: a block
    signal of a double-track line without its line track in the route
    is shown without it). Its Roman numerals in Arabic since 2026-12-12
    (testers: the screen's font has no Latin I or V): a run of Latin
    I/V/X or Cyrillic І that reads as a number from 1 to 39 is that
    number, a hyphen put between it and a digit beside it ("2-II" 2-2,
    "ЧII" Ч2, "НМIIIВ" НМ3В, "1II" 1-2; "НIIII" left).
    `simulation::klub_arabic_numerals`; in station and platform names
    only a run standing alone ("ПАВЛОВСК-I" ПАВЛОВСК-1, "Iловайськ"
    left: a Ukrainian І).
  - **A line's long node with a station track's end on it** (testers
    2026-12-09, Novokuznetsk, v0.66.0: approaching Зеньково on line 2 with
    1 entered the ЭК showed Ч, not ЧД). The line tracks take their number
    from the stations' main tracks outwards, but stopped at any node a
    station's track lay on, so a stretch whose line is one long node each
    way with the next station's track at its end (б/п 343 км - Зеньково)
    had no number, and the rule for another line track's number (its
    signals abreast, then its entry ЧД) never came. Such a node is now the
    line's when the line runs on it for 50 m from the side it is entered
    or left by; its track part stays the station's, and the points abreast
    are looked for off the tracks only. Two heads at one place on that
    line (back to back): the one facing the train.
  - **Back-to-back signals' names** (testers 2026-12-09, Novokuznetsk:
    block signals named "1+УКСПС" .. "4+УКСПС" not in the КЛУБ line):
    each of two heads at one place facing opposite ways has its own unit
    in the route database, the one facing the other way written 20 m
    along the track, where the dispatcher's console keeps it
    (`docs/reverse/dispatcher.md`). The names were taken only by the
    item's own place, so both heads took the first unit there: a named
    head lost its name to its partner's empty one, or a wrong-track head
    showed its partner's. Now a unit no head stands at goes to that
    moved head (`simulation::signal_units_by_item`): on Novokuznetsk all
    63 such units are on a head, the line's own direction named, the
    wrong-track heads as the route has them (none). The КЛУБ, the ALSN's
    names and the map take them; the server too.
  - **A block post's through routes** (from the line on to the line, no
    track at either end; testers 2026-12-09): the one along its track of
    the entered number first, then as out onto the line. Novokuznetsk's
    б/п 343 км, an even train with 1 entered: ЧД, then Ч1 along 1 (was:
    Ч2, the route along 2 taken, the one along 1 ending at a wrong
    track's signal).
  - **Another station's switches stop a line's number** (testers
    2026-12-13, Uspensk): a number carried along MainRoute from a
    station's main track stops where it would run on through the
    switches of another station's routes (their ways from the entry to a
    track and from a track out) or a block post's (a station of no
    numbered tracks whose routes all run from the line to the line).
    Uspensk's Пост 890 км joins the single line from Песчаная Балка to
    Федосово's double one: track II had Федосово's 2 and, through the
    post's switch, Песчаная Балка's 1, so none (with 1 entered the ЭК
    took II's signals, with 2 "без ЭК"); now the single line keeps
    Песчаная Балка's 1, I and II Федосово's 1 and 2. Kievskij_hod's
    Солнечная's 2 no longer runs on through Внуково's throat either. The
    test goes over every route of the installation: no line node gets
    two numbers through a third station's switches. Left as they are and
    only listed: two tracks of one station meeting in its throat
    (Малохитовка 1/2, Ильичёвск-II, Таганрог-II); a single line straight
    between two stations whose main tracks there are 1 and 2 is 1 since
    2026-12-23 (above).
  - **The wrong track's block signals with their backs, on the routes
    too** (testers 2026-12-13, Uspensk): past the last route of the chain
    planned, on a line track the train runs against the way of (its
    signals' way known), that way's block signals with their backs to
    the train, then the next station's entry facing it, as on the line;
    the train itself on such a track, its routes left behind, the same
    (`ElectronicMap::against_line`). Out of Малохитовка's 4 with 1
    entered on the way out, the ЭК showed Федосово's ЧД 3.3 km on up to
    the route's end and line 1's «1» only then; on the wrong track 1
    itself ЧД all the way. Now «1» at once. No station's signal with its
    back to the train.
  - The way's signals are the chain's, its limits the switches its routes
    take off the straight (43 km/h, as above), then 1.5 km on along
    MainRoute; with 1 or 2 entered no switch limits at all (testers
    2026-12-08: the ЭК takes the train straight on along that main
    track). Stations without the table, and a train on none of its
    routes, as before.
- Not yet: manual tables for stations the database names
  otherwise. The log says each change (`КЛУБ ЭК, track 3: target НМ3 in
  1234 m`, `… без ЭК`).
- Tests: `tests/electronic_map_test.cpp` (Kuban, content: Albashi's tracks
  entered from Староминская, driven through on track 1 to Деревянковка;
  standing on its track 1 with each other track entered, both ways; the
  station routes' table: every route laid, Албаши's route to track 3;
  Pavlovsk_RTS's Краснодар-1 by the table: 12 from the line, 7 from 7, 12
  entered on the way with 1; Немцово: 4, 1 and 2 entered on 2 at ЧМ2, the
  run along 2 out onto the line with 4, and with 2 then 4 or 1;
  Игнатово: an even train along 2 with 1 entered (from ЧД along 1 out
  onto line track 1, no switch limits) and with 2;
  Chernyshevsk_RTS's Дачная: 4-7 entered on 5 400 m short of Ч5, the run
  along 5 with 6, and with 5 then 7; Казарка: on 2 with 3 entered in 5 m
  and 0.25 m steps, the signals passed as the game gives them; Рзд.
  Ейский: out of 3 with 3, then 1 and 3 again on the routes out and
  past them; Рзд. Карабулак: out of 3 with 3, 5 past Н3; the line
  numbers of Базарово — Промышленная (1, 2), Б/п 1453 км — Агрогородок
  (1, 2) and Лесной Посёлок — Б/п 1453 км (1, single); the stretches
  without the entered track: an even train from Б/п 1453 км through Лесной
  Посёлок toward Озёрная with 2 and with 1, 2 entered again and entered on
  the way, Озёрная's entry with 2, Промышленная — Базарово with 3, and
  Лесной Посёлок with the corrections, 1 and 2; Novokuznetsk's б/п 343 км: an even train along 1 with 1
  entered and along 2 with 2, on to Зеньково along 2 with 1 (ЧД), the
  …УКСПС units on their heads; Прокопьевск: every number after every other
  one, standing on every track; Новокузнецк-Пассажирский: out of 5 onto 3м
  with 5, and with 3 entered past Ч5; Kievskij_hod's Внуково: on 1 at НI
  every number twice and again after every other one, 3 left there
  entered at other stations, the objects of 3's way, an even train onto 3
  with 3ПР (Н3 for 6 s, then Ч3) and on the line before it; the single
  line from Пост 890 км to Песчаная Балка with 1ПР; Uspensk's Пост 890 км: II, I and the single
  line numbered 2, 1, 1; out of Малохитовка's 4 onto line 2 and onto the
  wrong track 1 with 1 entered on the way: «1» with its back, and with 2
  entered past Ч4: ЧII beside, then «2», in steps of 5 m and 0.25 m; every
  route: no line number through a third station's switches),
  `tests/klub_test.cpp` (`test_electronic_map`,
  `test_stretch_without_the_track`, `test_objects_by_the_map`,
  `test_signal_speed_with_its_code`, `test_overspeed_whistle_ends`,
  `test_sign_wrong_target`).

## Open

- **Licence:** Brakes.dll is MaDaDev's, under its own licence
  (`mdd_Libraries/License_for_RTrainSim_Add-ons_MaDaDev.pdf`).
  openRTS's is written anew from behaviour; the content's `.eng`
  parameters are read as data.
- **Content:** other authors' content may use Brakes.dll in ways the
  installation's does not show.
- **The 2ЭС4К with the ЭК** (found 2026-11-19, the shadow): with a track
  number Brakes.dll keeps the limit at `KLUB_GRSPD` (120) and the target
  at 120 / 10 000 m, as without the ЭК, where openRTS's takes the line's
  100: its `_ALSN` seems to see another limit there (the 2ЭС4К's DLL?).
  Not traced.
