# Brakes.dll: its interface

Brakes.dll is an auxiliary library (`AuxLibrary`) of some installed
locomotives: the cab brakes, vigilance, the КЛУБ-У and САУТ. openRTS runs
it as RTS does, or in its place its own cab devices
(`docs/brakes-dll-replacement.md`). This note holds only what a program
running beside it needs: how it is bound, its `.eng` parameters, the
`Engine` fields it shares with the train's DLL, and its variable stack,
through which the locomotives' own DLLs talk to it. How it works inside is
not described here, and nothing of its code is in openRTS.

Seen with `openrts-train-check --dll` (its stack and outputs while it runs)
and in the `.eng` files and the DLLs' exports and imports.

## 1. Interface

- **Exports:** `_InitRTSLibrary`, `_DLLVersion`, `_Init`, `_Run`,
  `_ALSN`, `_CanSwitch`, `_Switched`. No `SpeedLimit`, `ChangeLoco` or
  `LostMaster`. The `.eng` binds it with `AuxCall` `CanSwitch`,
  `Switched`, `Run` and `ALSN`, order 0: after the locomotive's DLL
  (docs/reverse/train-dll.md, "auxiliary dispatcher").
- **RTS's functions it resolves:** `RTSGetObject(ByName)`,
  `RTSGetLocoObject(ByName)`, `RTSGetCabObject(ByName)`, `RTSGetInteger`,
  `RTSSetIntegerG`, `RTSGetNamedInteger`, `RTSIsSMSTriggerOn`,
  `RTSGetTrackItems`.
- **Its object** is RTS's `AuxLibrary` (`dllhost/src/ts_abi.hpp`): `+16`
  the locomotive, `+20` its variable stack (`var` below), `+36` its own
  sound object (`AuxLibrarySound`, `Brakes.sms`).
- **Its triggers** go to its own sound object, and also to the
  locomotive's exterior and cab sounds when `TRANS_SOUND` is 1 or the
  train's DLL sets `var + 32` bit `0x100` (the 2ТЭ10's do).

## 2. Parameters (`AuxLibraryParameters`)

Up to 500 per `.eng`. Most are cab object ids, numbered per cab
(`BR_NUMCABS` cabs, the working one by `BR_367ID<k>` in `BR_367OPPOL`:
docs/train.md).

A name given twice counts by its first value (seen in a run,
2026-12-09): the ТЭМ2s give `BR_FLIPCABS ( 1 )` and further down
`BR_FLIPCABS ( 0 )`, and the library's 254 at state 2 gives 1 atm, its 395
at state 1 II, the numbering with I first. openRTS's cab devices took the
last until then, and the ТЭМ2's 254 worked the wrong way round.

| Group | Names |
|---|---|
| brakes | `BR_395ID`, `BR_254ID`, `BR_254RID`, `BR_254DID`, `BR_254DRID`, `BR_367ID`, `BR_367OPPOL`, `BR_130MODE`, `BR_224MODE`, `BR_292CUSTOM`, `BR_334ID`, `BR_418PID`, `BR_4VKID`, `BR_4VKRID`, `BR_RAZID`, `BR_RAZOBSHK`, `BR_KID`, `BR_KKID`, `BR_KPTID`, `BR_PPTID`, `BR_REDID`, `BR_OTID`, `BR_ETID`, `BR_EPT`, `BR_EPTAPL`, `BR_EPTREL`, `BR_ZARPRESS`, `BR_AUTO`, `BR_MODE`, `BR_FLIPCABS`, `BR_BUFERKVT`, `BR_SK`, `BR_SKNUM`, `BR_VOLT` |
| gauges, lamps | `BR_MANM`, `BR_MANU`, `BR_MANP`, `BR_MANC`, `BR_AMP`, `BR_AMPDBL`, `BR_LAMPO`, `BR_LAMPP`, `BR_LAMPT`, `BR_LAMPTM` |
| vigilance | `PB_RB`, `PB_RBS`, `PB_EPKKEY`, `PB_SETUP`, `PB_FLIP` |
| КЛУБ-У | `KLUB_B0ID` .. `KLUB_B9ID`, `KLUB_BxxID` (its keys), `KLUB_BxPOM`, `KLUB_DALS`, `KLUB_DBIL`, `KLUB_DPOM` (screens), `KLUB_PIT` / `KLUB_PCOUNT` (power switches), `KLUB_KASS`, `KLUB_GRSPD`, `KLUB_YLSPD`, `KLUB_TCHNUM`, `KLUB_BILTYPE`, `KLUB_BLUCH`, `KLUB_PLAMP` |
| САУТ | `SAUT_*` (16) |
| ТСКБМ | `TSKBM_PIT`, `TSKBM_SW`, `TSKBM_DISP`, `TSKBM_L1` .. `L3` |
| speed recorder | `SL_*` (70): КПД-3 (`SL_KPD*`), its МУ blocks (`SL_MU*`), clock, odometer, `SL_UKBMPW` |
| others | `ALSN_DELAY`, `BLOCK_MODE`, `TRANS_SOUND`, `RC_*` |

## 3. The cab switches it holds

Its `CanSwitch` holds the cab switches of `BR_RAZOBSHK`'s group: one
cannot leave its state while another of the group is on and the train
moves faster than 0.2 m/s.

## 4. The `Engine` fields it shares (ts.h names)

| `Engine` | Written | Read |
|---|---|---|
| `+52` `IndependentBrakeValue` | the EP pressure when `BR_MODE` is 1 (§6) | yes |
| `+56` `TrainPipeRate` | yes (−1.2 an emergency) | yes |
| `+60` `AuxilaryRate`, `+64` `MainResRate` | yes | |
| `+80` `EPTValue` | the EP pressure otherwise (−1 none) | |
| `+84` `UR` | yes | yes |
| `+104` `BrakeSystemsEngaged` | bit 2, ЭПТ | yes |
| `+106` `ALSNOn` | yes | yes |
| `+116` `EngineFlags` | yes | |
| `+120` `Flags` | САУТ | |
| `+128`, `+132`, `+136`, `+140` | | `Reverse`, `Wheelslip`, `ThrottlePosition`, `CurrentMilepost` |

It runs after the locomotive's DLL, so where both write, its values stand
(docs/brakes-dll-replacement.md).

## 5. The locomotives' DLLs reach into it

36 DLLs of the installation hold the UTF-16 name `BRAKES` (their strings).
Each looks it up with `RTSGetLocoObjectByName(lib, loco, 22, L"BRAKES",
-1)` (or a slave's, for the other cars of its unit) and goes to its
variable stack. Anything running in its place must keep that object, its
name and these offsets.

**`var + 32` is their exchange word.** Inputs (the train's DLL sets them
before the library's `Run`; it clears `0x10` .. `0x8000` at the end of
its `Run`, so they last one step):

| Bit | Set by | Meaning |
|---|---|---|
| `0x4` | nearly all, from their own switches; the КЛУБ also, from `KLUB_PIT` | the КОН or УКБМ switched on (the BTO's own description, V5.0.0, in MRC-Inc/rts-docs) |
| `0x10`, `0x20` | ЭД2Т, ЭД4М(new), ЭД9М, ЭП2Д, ЭР9П, ЭР9Т | ЭПТ hold, apply: the EP pressure built in `var + 40`, up to 4.3 atm at the rates `var + 236` / `var + 232` |
| `0x40` | the same, ЧС7, 2ЭС6 | forced emergency, set each step it is wanted (the BTO's description); openRTS's brakes take it as an emergency (2026-12-02) |
| `0x100` | 2ТЭ10, 2ТЭ10Л, 2ТЭ10У | its triggers to the locomotive's sounds (§1) |
| `0x200`, `0x400` | ВЛ10, ЭП2К, ВЛ85, 2ЭС6; `0x400` also ЭП1М, 2ЭС4К | unknown |
| `0x1000`, `0x2000` | ВЛ85 | unknown |
| `0x4000`, `0x8000` | 2ЭС6 | unknown |

Outputs (the library sets them; the train's DLLs test them, mostly to cut
traction: "bits 1, 2 or 8", the 2ТЭ10's also "bit 4 off"):

| Bit | Meaning |
|---|---|
| `0x1` | the ЭПК has tripped: vigilance unanswered, the pipe vented (`TrainPipeRate` −1.2) |
| `0x2` | the 418 (powered: its `BR_418PID` switch at state 1 or 3 alone, a KEY reverser's "Назад" and "Вперёд", not its "0"): the pipe falling faster than 0.0125 atm/s for over 0.5 s without the ЭПТ; cleared once the car's cylinder is over 0.3 atm or the 418 is unpowered |
| `0x8` | САУТ's braking |
| `0x4` | see above |

**Other offsets they use:**
- **ЭП2К:** reads `var + 40` (the EP pressure over 0.3: braking); writes
  `var + 312` = 2.0.
- **ВЛ10:** writes `var + 312` = 1.3. **ВЛ85:** 2.0. **2ЭС6:** 2.5.
  Meaning unknown.
- **ЭП20, ЭП2Д:** read `var + 116`, `+120`, `+140` (the КЛУБ's next
  target, its distance, the permitted speed) for screens of their own.
  The ЭП2Д also reads `+164`, `+168`, `+224`.
- **ЭП20:** writes `var + 296`.
- **ЭП1М:** reads `+144`, `+256`, `+308`, and `+8` bit `0x400`.
  **ЭП2К, 2ЭС6:** read `+256`, `+308`.
- **ЭП20, ЭП2К, ЭР9П, ВЛ10:** test `var + 4` bit `0x01000000` (the
  library runs, §6). **USAVPL:** `var + 4` bit `0x800`.
- **ЭП2Д:** reads `var + 224` (the distance run).
- **ТЭП70:** writes `var + 20` and `+24` (0 or 45.0: the vigilance timer).
- **RTSConnector** reads `+4` .. `+244` and writes `+280`. Not needed by
  the game, and openRTS does not load it.

## 6. Its variable stack (`var`), as far as other DLLs and openRTS use it

| Offset | What |
|---|---|
| `+4` | state flags: `0x01000000` set at the start of every `Run` (the library runs; four DLLs test it), `0x10` vigilance overdue, `0x400` the ЭПК vented |
| `+8` | flags: `0x01000000` the ЭПК vented (cleared once it recovers), `0x10000000` the ЭПК whistle, `0x800000` the warning 2 km/h below the permitted speed, `0x8` a vigilance request, `0x400000` overspeed (docs/paths.md) |
| `+24` | the vigilance timer: whistle at 5 s, ЭПК at 12 s, 45 = held |
| `+32` | the exchange word (§5) |
| `+40` | the EP pressure (to 4.3 atm) |
| `+48` | the aspect the КЛУБ last saw, a float (0 unpowered) |
| `+80` | the limit, km/h |
| `+84` | the signal's distance − 50 m |
| `+88` | flags (`0x4000`: the signal's limit 0) |
| `+100` | САУТ's target speed, km/h |
| `+116`, `+120` | the next target speed (km/h) and its distance |
| `+140` | the permitted speed |
| `+144` | the signal's distance (whole metres) |
| `+160` .. `+184` | the КЛУБ's entry: digits, flags, the numbers entered, the mode |
| `+224` | the distance run, m |
| `+232`, `+236` | the EP release and apply rates |
| `+244` | signals counted ahead (0..4) |
| `+256` | САУТ's speed shown; the ЧС7's and 2ЭС6's own screens show it |
| `+336` | a limit of its own (km/h) |

**Order within its step:** САУТ reads `+80`, `+116` and `+120` as the
`ALSN` call gave them this step, and the КЛУБ puts its own there after.
openRTS's КЛУБ (`set_own_klub`) writes those three after the library's
`Run` for that reason, the rest before it.

RTS saves the stack whole with a game.

## 7. Its sound triggers (in `Brakes.sms`)

| Codes | What |
|---|---|
| 56 / 57 | the ЭПК whistle on / off |
| 120 .. 137, 3120 .. 3137 | brakes, lamps, ЭПТ (122 / 123 its "on" / "off") |
| 3192 .. 3199 | the КЛУБ's beeps |
| 3200 .. 3223 | САУТ |
| 3250, 3251 | its switches' refusals |
| 171, 901 .. 903, 917 .. 919, 970, 3903, 3917 .. 3919, 3956, 3957 | switches and vigilance |

## How openRTS's own devices behave

openRTS's cab brakes (`simulation/cab_brakes.*`) and КЛУБ-У
(`simulation/klub.*`, `klub_screen.*`) are its own. What they do is in
docs/train.md and docs/brakes-dll-replacement.md, and is held by
`tests/cab_brakes_test.cpp` and `tests/klub_test.cpp`; `openrts-train-check`
sets them against the installed library run by run.
