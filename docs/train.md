# Train on the track (plan)

Status: done (2026-10-31), except the items under "Not in this step".
Roadmap step 2: a real consist from the content stands on a
route and can be driven with the keyboard. It must pass junctions, sound
like a train and behave like RTS where RTS defines the behaviour. Cab, DLLs,
signals and AI trains come later. The interfaces are laid out so that they
plug in without rework.

## What exists

- **Track** (`docs/track.md`):
  - track network, travellers with the RTS junction modes;
  - look-ahead, locating a position on the track.
- **Rendering:**
  - shapes with node animation (wheels, bogies, pantographs use the same
    mechanism as switch blades);
  - instanced drawing.
- **Sound** (`docs/sound.md`):
  - `.sms` runner, group choice by owner (player train → group 7);
  - joint and junction events, distance travelled, speed, acceleration,
    radius variables.
- **RTS reverse notes** (`docs/reverse/runtime-overview.md`):
  - simulation loop `0x424488`, car layout, forces;
  - coupler solver `0x505414` with 0.05 s sub-steps and static-friction
    brakes;
  - car movement by travellers `0x4F5B34`;
  - wagon type parser `0x44247C` with the coupling block and defaults.
- **Schema:** `RTS\RTSFileFormat.dat` (comes with RTS), the RTS file schema: 803 node types
  with parents, parameters and descriptions, including Coupling, Friction,
  brakes, TrainCfg, EngineData. It is the field reference for the parsers.
  It has no `MaxPower`: RTS leaves traction to the locomotive DLL.

## Content (installed)

| What | Count |
|---|---|
| `TRAINS/CONSISTS_RTS` | 1418 `.con` |
| `TRAINS/CONSISTS` | 924 `.con`, in subfolders by train type |
| `.eng` / `.rtseng` | 2247 / 724 |
| `.wag` / `.rtswag` | 6427 / 4833 |
| `LibraryModule` (DLL) | 655 engines; DLLs are deferred (`train-dll.md`) |

- **Values carry units and arithmetic:**
  - units: `2.02m`, `75t`, `1e6N/m`, `2cm`, `6mph`, `730kN`;
  - expressions: `"2.5*100t"`.
- **Text:** Cyrillic folder names, UTF-16 and 8-bit files.

## 1. Reverse notes (targeted, IDA)

Extend `docs/reverse/runtime-overview.md`, or a new `docs/reverse/train.md`:
- **Value parser:** units and `*` expressions, exactly as RTS evaluates
  them.
- **`.con` loader:**
  - `Engine` / `Wagon`, `UiD`, `EngineData` / `WagonData` (file, folder);
  - `Flip`;
  - where it looks: `CONSISTS_RTS` vs `CONSISTS`.
- **`.rtseng` / `.rtswag`:** whether they overlay or replace the
  `.eng`/`.wag` blocks, and which keys they may carry.
- **Brakes in the engine:** done, see `docs/reverse/brakes.md` (pipes and
  segments, venting, triple valve with graduated release, EP, independent
  brake, main reservoir, brake force). Left: initial pressures, the
  emergency flag source.
- **Trains without a DLL:** how RTS drives AI trains (force and braking
  model). It is the closest RTS reference for the keyboard controller.
- **Car geometry and animation:**
  - bogie positions and pitch from bogie heights;
  - wheel and bogie node animation (`0x4F0BC8`: `wheels*`, `bogie*`),
    wheel radius;
  - flipped cars;
  - the height on the rails (openRTS's own rule, `TrainView::fit_shapes`):
    the tread (the first WHEELS* node of each name's axle height less the
    wheel's radius) on the rail head, 0.1..0.5 m; the radius is
    WheelRadius unless the drawn wheel's tread (`formats::shape_wheels`,
    `RenderModel::wheel`) is off it by over 1.5 cm either way. A WHEELS*
    node drawn smaller than a railway's wheel (a tread to 15 cm, up to 30 cm
    high) is none (`formats::rail_wheel`): a passenger car's generator drive
    is a pulley under the axles, and `tsrPass_Pavlovsk-kupe1` stood 10 cm
    over the rails by its (testers 2026-12-27). The drawn
    tread, in the node's own space: the points near the vertical through
    the axle and near the horizontal, in 1 cm bands across the wheel; of
    the bands at 0.8 of the largest or more, the outermost (the flange,
    larger, is inside it; an axle's end outside is smaller); its four
    sides' mean (a circle drawn off its axle rolls about it: the ЧС7's
    rear wheels, 0.605 m below the axle and 0.644 above). Too large a
    WheelRadius lifted cars (2026-11-30: the Д1-770's 0.615 against 0.475,
    0.14 m above the rails); too small a one sank them (2026-12-03: the
    ЭР9М's motor cars, 0.425 against a 0.488 m tread, 6 cm into the
    rails, its trailers 3.4 cm). The tread puts the drawn wheels on the
    rails and the cars of one author level with each other (the ЭР9М's
    trailers with its motor cars). A wheel drawn with planes only has no
    tread: half the node's height then, when WheelRadius is over 5 cm
    larger (the rule until 2026-12-03 for every car; a WHEELS node often
    draws more than the wheel, the ВЛ80С's 0.688 m half height against its
    0.625 wheel). The log names a car held at the range's end, one without
    WHEELS nodes, and one put on its drawn wheel; `openrts-train-check
    <root> --wheels [all] [margin]` lists every car's lift by the rule
    before and now, `--wheel-profile <.s> [verts [node]]` a shape's wheels
    across.
- **Leftovers:**
  - the coupler damping step `0x504648`;
  - the rebasing of offsets;
  - when RTS calls the derailment `0x5059A8`.

## 2. Formats

In `formats`, all with byte and VFS entry points:
- **Values:** a parser for quantities with units and `*` (the RTS rules
  from step 1), with SI results and tests per unit.
- **Consists:** `.con` → `ConsistDefinition` with a list of
  `{engine|wagon, file, folder, flipped, uid}`.
- **Wagons and engines:** `.wag` / `.eng` → `WagonDefinition`:
  - shape, size, mass, wheel radius, number of wheels;
  - couplings (both ends: type, stiffness, damping, break, `r0`, rigid);
  - friction, adhesion, derailment values;
  - brake equipment and its values;
  - sounds (`Sound`, `RTSExteriorSound`, `RTSCabinSound`), lights
    (parsed, used later).
- **Engine part:** `EngineDefinition`:
  - type (electric, diesel, steam);
  - `MaxForce`, `MaxPower`, `MaxVelocity`, `MaxCurrent`;
  - brake controllers, dynamic brake values;
  - `EngExtended` (`LibraryModule`, `VariableStack`, `NumEngines`, cabin,
    and the like) — parsed and kept for the DLL step.
- **RTS files:** `.rtseng` / `.rtswag` applied as step 1 finds.
- **`openrts-train-check`:**
  - parses every `.con`, `.eng`, `.wag` of the installation;
  - resolves every consist entry to its file;
  - reports unknown keys and missing files (as the sound and track checks
    do).

## 3. Simulation

In `openrts_simulation`, no rendering.

### Model

- **`Train`:** cars in order, a direction, a reference traveller.
- **`Car`:**
  - definition, flipped flag;
  - offset in the train (`double`, m), velocity, acceleration;
  - forces;
  - brake state;
  - two bogie travellers (front and rear).

### Placement

- A consist is put on the track at a `TrackNetwork::Location` (the probe,
  or a point on the track near the camera) facing a direction.
- The cars are laid back along the track through junctions as they are set.
- Placing a train again first frees the junctions it held (`vacate()`): the
  junctions under it and those its tail still kept for ClearanceDist.
- Consist changes (RTS `0x469858` uncouple, `0x424488` meeting,
  `0x469ED8` coupling, `0x4FB8CC` pushing apart):
  - `uncouple(index, close_cocks, keep_open)`: the cars from `index` become
    a new train where they stand; hoses at the cut are disconnected. From
    the menu RTS closes both end cocks (`0x4FECB0`) and does not hold the
    couplers open. openRTS holds them open at a cut till the parts are 2 m
    apart (testers 2026-11-21: a cut coupled again at once as the parts
    touched), whoever cut: the car menu, Track control's "Uncouple cars",
    the server, another player. Until 2026-12-05 only the car menu's cut
    closed them again; the others' stayed open for good and the parts only
    pushed (testers: the 750 mm ТУ2 and ПВ40). A coupler break uncouples
    with the cocks open, so both parts vent (10 atm/s at an open end) and
    brake ("Train damaged");
  - the brake pipe flows only through connected hoses and open cocks
    (`pipe_ends`, ts.h flags byte 2);
  - `resolve_contacts()`: ends meeting within the step couple when both
    couplers are automatic and not left open, the closing speed reaches the
    coupling `Velocity` of the running train's end (RTS; until 2026-12-05
    the larger of both ends', so a 750 mm platform asking 1 m/s held off an
    engine asking 0.01) and the impact `overlap / dt · (m1 + m2)` (RTS's
    measure, which depends on where in the step the ends touch) is at most
    both cars' `DerailBufferForce`; otherwise momentum is exchanged
    inelastically and an overlap is pushed apart by the masses;
  - each end car takes its share of that impact, the other train's mass
    over both (RTS `0x58A07C`): above its `DerailBufferForce` it comes off,
    above its coupler's `Break` the coupler breaks. Until 2026-12-05 the
    whole impact derailed it (testers: the 750 mm cars, 30-40 kN, came off
    meeting at some 5 km/h and coupled no more);
  - the ends meet at the couplers' slack, `r0 / 2` of each end (`r0` of a
    rigid one), as in RTS, so a coupled joint starts unpressed. Until
    2026-11-26 the ends met body to body and the joint started pressed by
    `r0`. Its spring threw the cars apart: testers, the ЧС7 jerked "как
    будто въехал на 10 км/ч";
  - couplers that could lock but close slower than their `Velocity` only
    push the overlap apart by the masses, and the speeds stay (RTS
    `0x4FB8CC`). An engine pushing on couples once it closes at `Velocity`.
    Until 2026-11-26 the trains took a common speed, so after a gentle touch
    they never coupled;
  - the viewer keeps cuts as further trains (not driven); the driver stays
    with the part holding the master engine;
  - the driven train's meetings are told in the screen's centre for 4 s and
    in the log: coupled, a collision (kN), or buffers with the reason (too
    slow for the locks, a coupler held open or broken, a car off the rails,
    or the coupler types: the same other type couples from the car menu,
    an automatic coupler with a chain or bar one neither by touch nor from
    the menu, as RTS's menu decides, `docs/reverse/car-menu.md`). Until
    2026-12-05 only in the Train window (testers saw no word of why the
    750 mm cars did not couple), and different types were told to couple
    from the menu, which had no "Couple" for them (testers: a ТУ7 with
    chain platforms).
- Changing ends (`Train::turn_around()`): only while standing. The old rear
  becomes the train front facing the other way, the car order reverses and
  every car's `flipped` toggles (each car stays as it is on the track);
  controllers move with their cars. The viewer's key X for it is gone: RTS
  has no such key, its driver walks to the other cab and the DLL takes over
  through `ChangeLoco` (not traced yet).

### Movement

As `0x4F5B34`:
- every bogie traveller is the reference traveller advanced by the car's
  offset;
- the head uses junction mode `occupy`, the tail `release`. So trailing
  run-throughs, occupancy and clearance work as in `docs/track.md`;
- running off the end of the track stops the train (derailment is step 6).

### Forces

The RTS rules from the notes:
- rolling resistance by the MSTS `Friction` law;
- overspeed penalty above `MaxVelocity`;
- curve resistance `7/R · m`;
- grade `-sin(pitch) · m · 10`.

### Derailment

As RTS starts them (`reverse/runtime-overview.md`):
- a car whose `m · v² / R` on a curve passes its `DerailRailForce` (240 kN
  where the file gives none) overturns outwards (`0x580B30`);
- a hit above its `DerailBufferForce` makes it slide off (`0x589A14`);
- the car running off the end of the track slides on, and the cars behind
  it come off while their stopping force passes their `DerailBufferForce`
  (`0x5059A8`).

**The setting "Derailment"** (2026-12-20; `TrainSettings::derailment`, on by
default). Off, no car comes off the rails: not on a curve too fast, not at
a hard hit, not past the end of the track (the train stops there). It is for
routes whose speed limits do not match their curves: on the routes converted
from ZDSim the limits and radii disagree, and trains came off at the posted
limit.

- **Single player** (the game and the viewer): the brakes' panel, its row
  "Derailment" shown open above "All brake settings" (the start menu's
  Settings, the Train window, the game menu's "Brakes" page, which also has
  it as a row). Remembered as `derailment` in `viewer_state.ini`. One
  setting for the whole world: the driven train, its cuts, Track control's
  trains, the scenario's traffic. Both presets keep it on (RTS derails), and
  a preset chosen leaves it as it is. The viewer's `--no-derail` turns it off
  for one run, nothing remembered.
- **A network game:** the server decides for the trains it runs (server.md,
  `--no-derail`; the start form's "Derailment"; the console's
  `derail on|off`). The player's own setting is not used there: the panel
  shows "Only in single player; in a network game the server decides".
- **Known limit:** on a server with `--client-runs-trains` a player's train
  runs on his openRTS and derails as before, whatever the server has chosen:
  the protocol carries no such setting.

### Couplers

The RTS solver:
- springs per coupler with tension and compression stiffness and `r0`;
- dissipative forces as static friction;
- fixed 0.05 s sub-steps.

**openRTS: the СА-3 with the Ш-1-ТМ draft gear** (2026-12-10, testers: RTS's
couplers are "rubber", a freight train springs as if on buffers, and after
the locomotive's brake is released the tail pushes the head on). The Train
window's "Couplers: openRTS (СА-3, Ш-1-ТМ) / standard (RTS)", standard by
default (remembered as `own_couplers`; `TrainSettings::coupler_model`).
- Which cars: `WagonDefinition::draft_gear`, `ORTSDraftGear ( Ш-1-ТМ )` in the
  file or its companion, else the stock rules: `draft_gears.luau` gives it
  to every freight car, locomotive and tender, and `passenger` to every
  passenger car; `multiple_units.luau` gives the multiple units' cars
  `passenger` too. A train whose every joint has a gear at both ends runs
  openRTS's solver; any other keeps RTS's, as before.
- Passenger cars, experimental (2026-12-12, testers: "Р-2П and Р-5П,
  experimentally"): `passenger` is the gear the Train window's "Passenger
  cars' draft gear" gives (remembered as `passenger_gear`;
  `TrainSettings::passenger_draft_gear`): the files' couplings (the default:
  such a train stays on RTS's solver, as before), the Р-2П or the Р-5П.
  `ORTSDraftGear ( Р-2П )` or `( Р-5П )` in a file fixes a car's. No
  published force-travel diagram of either was found, so both curves are
  estimates from the handbooks' figures (dieselloc.ru, studref.com,
  electri4ka.com; they differ): loading F0 + (Fend - F0)(x / stroke)^n
  with a 20 kN preload, the return the loading less the preload times a
  factor that leaves 55 % of the work (the Р-2П's 45 % taken, used for both).
  Р-2П (9 rubber-metal elements, ЭР2 and coaches): stroke 70 mm, 1.0 MN at
  its end, n 2.4: 21.8 kJ (the books 20-22). Р-5П (15 elements): stroke
  80 mm, 1.13 MN, n 1.2: 42 kJ (the books 40-45); at 20 kJ taken 0.75 MN
  against the Р-2П's 0.94 (the books: forces 20-25 % lower). The rubber's
  force growing with the rate of compression and the coaches' side buffers
  are not modelled.
- Two different gears at a joint (a locomotive's Ш-1-ТМ against a coach's
  Р-2П) work in series (`draft_gears_in_series`): one force, the joint's
  travel split so that each gear from its own state gives it (a second
  state per joint, `CarState::draft_behind`).
- The model (`simulation/draft_gear.hpp`): the pair's free play between
  the heads' pulling faces (10 mm for heads of nominal size, up to 25 mm
  worn: Golovanov, Ladygin, "Автосцепка", 1956, measured across the faces)
  and then the two gears in series, each with half
  the travel at the same force. A gear is compressed whether the train
  pulls or pushes. Its force lies between the loading and the return curve
  of Sergeev's cycle (RUT (MIIT), table 2.1: A 0/0, B 0/0.2 MN,
  C 40 mm/0.8 MN, D 70 mm/2.0 MN; E 70 mm/0.4 MN, F 60 mm/0.148 MN, G 0/0).
- Stuck wedges are a state, not a stiffness (ГОСТ 32913-2014, 3.26: the
  gear held compressed by static friction). While they hold, what still
  gives is the cars' frames along their length; past the 70 mm stroke the
  metal stops and the same frames take the load (not the gear's F(x)
  carried on). One frame's stiffness for both, counted once: E·A/L of a
  four-axle gondola's centre sill, 287.1 MN/m a car (two Z-sections No. 31
  and an I-beam No. 19, 199.85 cm², 13.92 m), 143.6 MN/m the pair in
  series (`car_frame_stiffness`; a dump car 33-678's is 487, Ripol-Saragosi
  et al., PGUPS 2026; one value for every car until the cars' types give
  their own). So the preload holds 0.2 MN within 0.7 mm a gear, turning
  back drops the force to the return curve within about 6 mm, and the
  loop takes 50 kJ a full cycle (54.8 by the points).
- Each joint's play by the train's condition (2026-12-10, testers; the
  same setting as the brakes', «Condition: brakes, couplers»,
  `CarState::coupler_slack`): 10-15 mm at 10, 20-25 at 1, even between,
  each joint a draw of its own from the train's seed (a stream apart from
  the brakes'); 10 mm when "off" and until set. A save keeps it. A 40-car
  train pulled, braked and released (`test_draft_gears`): at 1 0.3 m
  longer stretched than at 10, the peak coupler force within 1 %, still no
  spring back. The wedge's, yoke's and follower's play not modelled (no
  figures found); the breaking limit still the files' Break.
- Testers' calibration answers 2026-12-10 (gap, stuck gear, stop); before
  them the play was 20 mm, the stuck wedges 500 MN/m and the stop
  200 MN/m a gear.
- Osipov's loading curve (IrGUPS 2018, Ш-1-ТМ T0: 2.5 MN at 70 mm) is kept
  as the second calibration (`sh1tm_osipov_loading`), not averaged with
  Sergeev's and not used: no return curve is published for it.
- The solver: 20 sub-steps of 2.5 ms a step, forces and static friction as
  RTS's, no velocity equalisation; the joint's force (its peak in the step)
  is the coupler force. Breaking by the files' Break, and by the swing
  (below). The cars
  move by the step's average velocity and go on from its last sub-step's
  (2026-12-12: going on from the average lost half of each step's change,
  and a train on these couplers gathered speed and braked at half the rate).
- Breaking by the swing (2026-12-13, testers; openRTS's couplers only): a
  joint's swing is a compression and then a tension, each at least 0.05 MN
  (`coupler_swing_least`), their forces summed. At each tension the
  strongest compression of the 30 s before it counts
  (`coupler_swing_window`). The limit by the train's condition
  (`coupler_swing_limit`): 0.45 MN at 1, 0.50 at 2, 0.55 at 3, 0.60 at 4,
  0.65 at 5, 0.70 at 6 (5 and 6 since 2026-12-18, testers: even 0.6 was
  hard to reach on purpose); from 7 up and "off" no break by the swing, only by the files' Break (the
  testers named no limit there yet). A swing at the limit breaks the coupler
  as the force does (`TrainEventKind::coupler_break`, its `amount` the swing
  in MN; the journal: "coupler behind car N broke by the swing"). F5's car
  pages: each joint's last swing within 30 s ("Swing, MN (30 s)"), the
  train's row the largest and its joint, and under the table the condition's
  limit and the trip's largest (`Train::largest_swing`). For 5 s after a
  train is made, loaded, coupled or cut (`coupler_swing_settle`) no swing
  or jerk counts: the draft gears settle. A saved train started at speed
  gave a swing of 0.24 MN there, which would have broken a heavy train at
  the start.
- The jerk (2026-12-11 and 2026-12-13, testers: each coupler heard as a
  train is stretched, a jerk, not the coupling sound): a joint pulled out to
  the end of its play within the draft gears' sub-steps, opening at least
  0.05 m/s (`coupler_jerk_least`), gives `TrainEventKind::coupler_jerk`, its
  `amount` how fast it opened (m/s); heard again once it is 3 mm back in its
  play. The viewer plays it at the joint (`viewer/src/coupler_sounds.*`):
  SOUND/OPENRTS/COUPLER/coupler.sms when the content has it, else openRTS's
  own script, `coupler_jerk.wav` once, louder the faster (quiet at 0.05 m/s,
  full at 1), within 400 m, at most 8 at once. openRTS ships no clip, and
  RTS has none: a mod lays it down (MODS_OPENRTS/<mod>/SOUND/OPENRTS/COUPLER).
  Off with the sound settings' "Couplers jerking".
- Tests: `test_draft_gears` in `tests/train_test.cpp`: the cycle's work
  (62 kJ in, the loop about 50), the stop, and a 40-car train pulled, braked
  by its locomotive alone and released: RTS's springs push the head on by
  0.31 m/s, the gears by nothing; the same train's speed after a 40 s pull
  and lost to the brake alike on either couplers. The Р-2П's and Р-5П's
  energies and the Р-5П's lower force, two gears in series at one force,
  and a passenger train behind a locomotive with the Ш-1-ТМ: on RTS's
  solver with the files' couplings, on the gears with either rubber gear,
  the whole pull passed. The swing's limits; the 40-car train pulled,
  braked by its locomotive and pulled again: at 10 a swing measured, every
  joint jerking, no break by it; at 1 the breaks exactly where the swing
  reaches 0.45 MN; on RTS's couplers no swing and no jerks.
- `openrts-coupler-run <root>` (`tools/coupler-run`; testers 2026-12-12): a
  freight train (60 loaded gondolas of the installation by default, behind
  a two-section AC electric as a ВЛ80с of the tool's own) on these couplers
  and the game's openRTS brakes (coaches: `P` blocks in `--consist`,
  `--coach folder/name`, a ТВЗ 61-4440 by default, with `--passenger-gear
  r2p|r5p`), over a profile of grade breaks (`--profile
  "length:grade,..."`, a sag and a hump by default), in starts, traction,
  coasting, service and emergency braking and the locomotive's brake alone:
  each joint's peak tension and compression, when and where, and the
  train's every 0.5 s (`--out`: CSV). `--cars`, `--wagon folder/name`,
  `--condition`, `--scenario`. A mixed train: `--consist "E30,L30"`
  (blocks from the head, E empty `--empty-wagon`, L loaded `--wagon`);
  `--sections 1..4`. `--loco vl10`: a 3 kV DC electric as a ВЛ10's
  section (92 t, 307 kN at the start, 2600 kW, 37 positions) for the AC
  one; `--loco te10m`: a diesel as a 2ТЭ10М's (138 t, 400 kN at the start,
  1610 kW at the rims, 15 notches); `--spin-up s`: any of the locomotives
  takes up a thrown controller no faster than idle to the last notch in s
  (a diesel's engine, an electric's positions and current protection; 0,
  the default: at once, as the keyboard driver's). `--forces name,...|all`: every joint's force each
  0.1 s from 10 s before the scenario's event (`--forces-before s` for
  longer), for a heat map of the forces along the train. Wrong handling, for the largest forces (testers: a
  coupler break model): the throttle opened as the brakes release across a
  hump, the tail still braked on the rise, moving and from a stand; the
  locomotive's brake held up to a hump and let go with a third of the train
  over, with the throttle or without; the full throttle thrown in a sag.
  Of 20 runs (5 consists x 2 or 3 sections x new or worn couplers) the
  largest: 1.54 MN of tension starting a bunched mixed train at once on the
  last notch (empties at the head: 1.7 times the locomotive's force),
  0.85 MN of compression in an emergency with the empties at the head
  (their auto mode brakes them harder a tonne than the loaded tail). The
  swing (`--swing-window 5`, `--swing-min 100`): a joint's compression and
  tension at most that far apart, each at least that much; up to 1.2 MN
  with the throttle opened as the brakes release across a hump.
  `--coupler rts`: the same on RTS's springs from the files, their force
  from the cars' motion (RTS's own is the springs' part only): 2.4 MN on
  that start, hits of 6.5 MN where the play closes in one step.
  A passenger train (two sections + 15 coaches of 59 t) started at once on
  the last notch: 1.42 MN on the Р-2П (its soft start lets the train run
  out until the gears close; 0.87 MN with the locomotive's brake held over
  a hump and the throttle opened), 0.6 MN on the Р-5П, 0.67 MN on RTS's
  springs; the locomotive's brake alone 0.34 MN of compression on all
  three. By locomotive (the 5 consists, 60 wagons behind two sections and
  75 behind three, condition 10, 4 and 1): correct handling at most the
  locomotive's steady pull behind it, the same in every condition (two
  electric sections 0.6 MN, three 0.9, two diesel sections 0.77, three
  1.17); the throttle opened as the brakes release across a hump at most
  0.69 MN behind two electric sections and 1.09 behind three; a bunched
  start at once on the last notch the largest: 0.79-0.9 MN behind two
  ВЛ80с sections, 0.84-1.02 behind two ВЛ10 ones, 1.59-1.87 behind three,
  1.31-1.34 behind two diesel sections and 2.33-3.64 behind three at once;
  with `--spin-up 15` no more than the steady pull (0.81 and 1.19 MN).
  With the force built up in 20-30 s, as testers give for reaching the
  current protection or adhesion limit in service, every start and
  traction error of all three locomotives stays within 1.26 times the
  steady pull (the most: the throttle opened from a stand on a hump with
  the tail still braked, the train's head running down the far side); the
  hard starts leave the steady pull once the force comes in under 10 s
  (three ВЛ80с sections: 1.29-1.45 MN in 5 s, 1.46-1.6 in 3 s).
  From the testers' review of RZD's recommendations against coupler breaks
  (the release after a braking, the start before the tail has let go, the
  traction lost): `release_*_level|sag|hump`, a release after a 0.7 atm
  step from 60 km/h, correct (IV until the last wagon's cylinder has
  stopped rising and 5 s on, I to 0.6 atm over the charging pressure, the
  locomotive's brake at 1.5 atm until the tail has let go, the throttle
  after that) or with one fault (`short_lap`: IV 3 s; `low_overcharge`: I
  1 s; `no_loco_brake`; `early_traction`: the throttle as soon as in II;
  `all_faults`); `start_*_level|sag|hump` after a stop on a 1.0 atm step
  (`after_release`: once the last wagon's cylinder is under 0.1 atm;
  `wait30`, `wait10`: that long after I; `at_once_thrown`: at once, the last
  notch); `trip_sag|hump` (the protection: 5 s without traction, then the
  positions again), `slip_rise` (three 1 s losses), `drop_sag|hump` (the
  controller thrown back to 0). Over ВЛ80с and 2ТЭ10М, 2 and 3 sections, 5
  consists, condition 10 and 1, the force at once or in 20 s: at most 1.36
  times the steady pull (a start 10 s after I with the train on a hump),
  swings up to 1.6 MN (a start at once on the last notch); the release
  faults bring up to 2.4 times the swing of the correct release, not more
  tension; the traction lost under way little at all. The release wave is
  RZD's (17-20 s over 100 wagons) since the 483's rework of 2026-12-13
  (v0.72.0): after a 0.7 step and I the last of 100 loaded wagons starts
  down 18 s after I in condition 10 and 24.5 s in 1, of 75 wagons 12.5 and
  17 s (the 8.5 and 11 s over 75 written here before were measured before
  that rework). `--release-speed km/h` sets the release scenarios' speed
  before the step and `--release-at km/h` puts the handle to I at that
  speed whatever the tail does (testers 2026-12-13: a release under way on
  100 wagons): from 80 km/h with the correct hold, or I at 35 km/h, over
  100 loaded and mixed wagons behind two and three ВЛ80с sections, the
  throttle at once in II raises the swing up to 0.99 MN (2.4 times the
  correct release's 0.56) and the tension to 1.43 times; no locomotive's
  brake and too little overcharge stay within the correct release's
  swing. Over every run (60, 75 and 100 wagons, the starts on the last
  notch at once left out) the swing in correct handling is at most
  0.60 MN (an emergency in a sag), the traction lost gives none, the
  locomotive's brake at 4 atm from 40 km/h 0.84-0.90 in condition 1, and
  the faults up to 1.19 MN (a release with the throttle across a hump).
  The brakes tester's cases `t1`-`t9` (2026-12-13), for a profile of a
  level and a fall (`--profile "6000:0,8000:-5"`) or a hump
  (`"4000:0,1500:6,8000:-6"`: their break is the crest), `--wagon-mass 90`
  for 70 wagons of 6300 t or `--consist L5,H6,L5,H6,L5,H6,L5,H6,L5,H6
  --half-mass 40` for a mixed 3450 t (`H`: the loaded wagon at that mass,
  by default half its load, its auto mode by that): starts at a notch
  each 5 s and 1 s (`t1`, `t2`, as placed and bunched); releases with the
  head past the break and the tail before it, the handle in IV until 5 s
  after the exhaust ends (`t3`: a 0.85 step, I to 0.65 over, the
  locomotive's brake at 2 atm for 30 s, let off smoothly over 10 s, the
  throttle 30 s after that; `t4`: a 0.75 step by II alone; `t5`: `t4`
  with the throttle at once, a notch a second; `t6`, `t7`: the same under
  20 km/h); `t8`, the train bunched by the locomotive's brake released
  with half of it past the break, `t8b` with the head 200 m past it;
  `t9`, a 0.75 step held 30 s, then I to 0.65 over and the throttle from
  II on, a notch a second. `--before name=m` moves where a case begins.
  Behind three ВЛ80с or three 2ТЭ10М sections, in conditions 4 and 1
  (nearly alike), with a swing as compression then tension in one coupler
  within 10 s, each at least 0.05 MN: none at the starts but ВЛ80с in
  condition 1 on the level (0.28-0.37; tension 0.67-1.20 MN), 0.20-0.67
  for the right releases `t3`, `t4`, `t6` (tension up to 0.43 MN),
  0.46-0.75 for `t5`, 0.65-1.02 for `t7` (tension up to 1.05 MN),
  0.36-0.56 for `t8`, `t8b`, 0.37-0.69 for `t9`. The locomotive here let
  its brake off at a wagon's rate (37 s from 2 atm) until 2026-12-13; now
  at the installed ВЛ80 and 2ТЭ10М files' 10 psi/s.

### Brakes

As `docs/reverse/brakes.md`:
- connected pipe segments, venting at open ends and in an emergency;
- charging from the main reservoir with distance attenuation `min(1, 30/L)`;
- equalisation between cars;
- triple valve with control chamber, graduated release and the
  auxiliary-reservoir limit;
- EP brake, twin (charging) pipe;
- independent brake, handbrake, brake skids;
- brake force from the cylinder ratio.

**openRTS: distributor stability on the RTS model** (2026-11-13; the Train
window's "Distributor stability in the RTS model (openRTS)", off by
default, remembered; `TrainSettings::distributor_stability`). RTS's triple
valve applies on any pipe fall below the control chamber, so a stabiliser
taking an overcharge off at 0.12–0.18 atm/min creeps the cylinders on (the
ЭД9М tape of 2026-11-12: 0 → 0.35 atm while the pipe fell 5.17 → 5.09). With
the option, while a car is released, a pipe falling no faster than the
stability (483: 0.3 atm/min, 292: 0.5) takes the control chamber down with
it (single pipe: the auxiliary reservoir, which is the chamber there), so
nothing applies; a faster fall outruns it and brakes as before. Test:
`test_distributor_stability` in `tests/train_test.cpp`.

**Keyboard brake valve: the 395 of the ВЛ10к DLL.** The cars keep the RTS
triple valve, the only brake model now. The keyboard controller's valve is
the one the ВЛ10к DLL (`tsrLoco_VL10k-1461/cab/vl10k_main.cpp`) runs on it, with the
same constants. It keeps the equalising reservoir in
`DriverHandles::equalising` (`Engine::UR`):

| Position | Key | Action |
|---|---|---|
| I | hold `[` past II (springs back to II) | УР +0.25 atm/s up to the main reservoir; pipe fed at `(УР − p)/1.8` |
| II | | УР up to the charging pressure (5.0) at ≤0.25 atm/s. Stabiliser: УР −0.003 atm/s while above the pipe. While the locomotive is braked, УР +0.15 atm/s (the DLL's own overcharge to release through the RTS valve). Pipe follows the УР (venting ≤0.5 atm/s) |
| III | | lap: vents down to the УР, else −0.005 atm/s (leaks) |
| IV | | lap with feed: +0.05 when the УР is 0.1 above the pipe |
| VЭ | | electro-pneumatic application (ЭПТ on); the pipe only vents down to the УР. Without ЭПТ it is a lap |
| V | `]` | УР −0.2 atm/s, pipe −0.25 atm/s |
| VI | `]` | emergency: pipe −1.2 atm/s |

**ЭПТ** (key K; the ЭР9Т DLL's layer):
- The demand (`DriverHandles::ep_target`, `Engine::EPTvalue`) rises at
  0.5 atm/s in VЭ and V, holds in III/IV and falls at 0.8 (I) or 0.5 (II)
  atm/s, at most 6.
- VI is pneumatic on RTS's air (the ЭР9Т's DLL).
- As in RTS, the simulation spreads the demand from the engine to the
  neighbouring cars with EP brakes, as far as the EP line runs. Those cars
  follow it within their auxiliary reservoir and ignore the pipe.
- Switched off, the demand is gone (since 2026-11-16: it used to come back
  when the ЭПТ was switched on again in a lap, and braked the train). Under
  the realistic air the valve works the cars' ЭВР by command instead (VЭ, V
  and, since 2026-12-17, VI apply, the pipe vented besides; III, IV hold;
  I, II release; "Realistic pneumatics" below).

**As in RTS:**
- RTS does not use `TrainPipeLeakRate` (no reader in `rts1.exe`), and
  openRTS does not either (since 2026-12-22, testers: the 2ВЛ60's 3.01
  psi/s, 0.2 atm/s, emptied its pipe in 25 s once a cab with its 367 shut
  was entered; RTS's held 4.9). So the
  stabiliser only works while the reservoirs draw air. An overcharge from I
  then stays until the next application.
- It does not brake the train.
- The earlier `distributor_stability` setting was removed.

#### The car menu (Num3)

RTS's menu at a coupling or a bogie (`docs/reverse/car-menu.md`), in
`TrainView::car_menu_key` / `car_menu_items` / `do_car_menu_item`:
- **Key:** Num3 (RTS layout), or ` (openRTS layout), off the cab.
  - Picking: within RTS's reach (a coupling 5 m, a bogie twice the car's
    width), the one nearest to the cursor is taken, or to the screen's
    middle when the mouse looks around. RTS takes the nearest one, which by
    a joint is often the neighbour's bogie.
  - The cab car's own bogies are offered too (RTS leaves out the player's
    locomotive).
  - In the menu, the arrows and Enter (or a click) choose an item; Esc or
    the key closes it. The engineer does not walk while it is open.
- **Joint:** uncouple, end cocks, train pipe hoses, charging pipe hoses
  and EP cable.
  - Uncouple is RTS's `(0, 0)`: the cocks stay as they are and the couplers
    are not held open. The Train window's "uncouple here" stays the closing
    one.
  - The EP demand now stops at a parted EP cable. The charging pipe itself
    is not simulated yet (no `ChargingRate`), so its hoses are only state.
- **Free end:** its cock, the coupler held open ("lever on the buffer") or
  freed, and "Couple" with a train standing within the couplers' r0 —
  `simulation::end_contact`, then `Train::couple` and `merge_units` as a
  meeting does.
- **Bogie:** brake shoe (`CarState::chocks`: 10 kN each as RTS's; under
  the realistic air as a real one holds, the wheel up on its sole and the
  axle sliding: 0.2 of the axle's load, at least 10 kN), handbrake,
  release valve, emergency valve (`CarState::valves`). The menu's
  "Chocks: at the front and rear" (`--chocks`) puts the player's train on
  them at its first and last wheels when its consist puts none
  (PlaceDrag). Two shoes hold a heavy train only so far: the cars between
  them press through the couplers and the coupler solver (RTS's) lets them
  creep, some 0.1-0.2 km/h for a ten-car ЭР9 on 4 per mille.
  - The release valve bleeds the cylinder at 0.5 atm/s; the emergency
    valve vents the pipe at 18 atm/s. Both act in both brake models. Under
    the realistic air a distributor would fill the cylinder again, so the
    release valve also works the distributor of a braked car as the real
    one does: a 483 vents its РК and releases at once, its ЗР kept; a 292
    vents its ЗР until the pipe stands above it.
- **Sounds:** RTS's discrete triggers go to the cars' SMS (80 air, 81 it
  stops, 82 / 83 hose, 84 / 85 EP, 86 / 87 cock, 59 / 62 coupler, 92 / 93
  release valve).
- **Since (2026-11-04, `docs/train-systems.md`):** the SME cable and the
  high-voltage bus (they regroup the DLLs), "Fix coupling", cargo
  information.
- **Not yet:** activity board events; multiplayer.
- **Tests:** `test_car_menu` in `tests/train_test.cpp`. `--capture-menu
  <item>` opens the menu where `--capture-camera` stands, picks the item and
  prints the menu and the car states. Given again, it opens the menu again
  for each next item (uncouple, hold the coupler open, couple: `1 15 16`).
  `--capture-uncouple <index>` uncouples the driven train before that car,
  as the Train window's button does (the engineer may sit in the cab);
  `--capture-couple front|rear` couples it at that end to the train
  standing within 5 m there, as the car menu's "Couple" (and prints where
  every train's ends are);
  `--capture-drive <index>` then makes train `index` (from 0, in the trains'
  order) the driven one, as the Train window's "drive" does.

#### Realistic pneumatics (openRTS path)

**Implemented (2026-11-01)** as `BrakeModel::realistic`
(`simulation/src/realistic_air.cpp`, the Train window's "Realistic air"
checkbox, `openrts-train-check --brake ... --realistic`, `--realistic-air` at
the start). Off by default;
the RTS model (`docs/reverse/brakes.md`) stays as it is and is the only path
with Legacy on (the server fixes the choice, like the coupler sub-steps). A
train with a legacy DLL keeps the RTS model
(`CarModule::rts_brakes`): its valve is tuned to RTS's triple
valve; since 2026-11-13 the Train window's "Trains with DLLs" can give it
the realistic air too ("Realistic air with DLL locomotives" below). What is
built, against the proposal below:
- **Pipe** (2026-11-17): per-car volumes (0.8 l per metre, a 32 mm bore),
  between two cars' centres a line with the air's inertia and the pipe's
  friction, `dq/dt = (Δp − R·q) / I`, `I = L / (c²·A)` (c = 330 m/s),
  `R = 0.006 · L + 4.0 · L · |q| / p` (p absolute; 0.025 · L alone until
  2026-12-04); about 30 sub-steps per 0.05 s, open ends venting, the
  cars' leaks. A change goes down the pipe no faster than sound (a
  closed end reflects it); the distributors' quick service carries the
  brake wave on. Until then the flow was `q = k · V · Δp` (k = 200 1/s)
  alone, with no front. The resistance is set by a 100-car loaded freight
  train with 483s (`openrts-train-check --charge`, now also measuring the
  service brake wave, full service and its release).
  The turbulent part (2026-12-04, testers' note on an open end cock):
  Darcy's `Δp = f · (L/D) · ρv²/2` with D 32 mm and the air's density by
  its pressure, `k = 4.0` being f 0.014 (a smooth pipe at Re about 3·10⁵).
  Small at a service application's or a release's flows, it chokes the
  large ones: with R alone the pipe passed any flow, and an open end cock
  emptied the whole train with the locomotive's pipe in a tenth of a
  second ("Emergency" below).
  The joints (2026-12-10, testers' note on the steady drop in II): the
  hoses, end cocks, tees and dust catchers of each joint as one more
  resistance, `R_j / (1 + |q| / q0)`, with `R_j = 1.0 · (1 + 16.5 · leak²)`
  s/m³ (the two cars' pipe leak in atm/min, the same wear draw: worn hoses
  narrow, dust catchers fill; about 1.8 at condition 6 and 4.2 at 1; 12
  until 2026-12-14, the figures below with it, "Brakes' condition") and
  `q0 = 0.0025` m³·atm/s. It tells at the small flows of the leaks and
  gives way at a charge's or a brake's (at most `R_j · q0`, about 0.004
  atm a joint at condition 6). Fitted to the testers' practice for 300
  axles in II, head to tail 0.10–0.15 at condition 6 and 0.31–0.35 at 1
  (0.35–0.40 at first; the testers chose the lower at 1, a long train
  braking by itself in III at 1–3 all the same, "Brakes' condition"
  below): 75 tank cars behind a ВЛ10 (`--charge`, which prints the steady
  pipe since; four draws) give 0.116–0.135 and 0.310–0.354, and 0.04 at
  10 (with the pipe's friction alone 0.013, 0.025 and 0.003); 100 cars
  0.18–0.20 at 6 (the testers: right for 400 axles). The tail charges the
  slower and its reservoirs only to its pipe, so its cylinder at full
  service is lower (those 75 tank cars: 3.56–3.60 at condition 6,
  3.11–3.26 at 1, 3.78 before) and fills later (90 % in about 46 s at 6,
  27 s before).
  The brake wave is Крылов's (§10, p. 23): the brake pipe's length over the
  time from the handle put to braking to the air starting into the last
  car's cylinder (0.05 atm in it). Until 2026-12-04 `--charge` gave the
  speed from the first wagon to the last ("along the wagons", the head's
  delay left out; still printed), which made the freight train's 296 m/s
  look like 383 and the passenger train's release wave 55 m/s like 183.

  | | 2026-11-17 | 2026-12-04 | 2026-12-10 | 2026-12-13 | Крылов |
  |---|---|---|---|---|---|
  | ВЛ80С + 100 loaded gondolas (1407 m): full service, 90 % of the cylinder at the first / last car | 18.6 / 46.8 s | 19.1 / 44.9 s | 19.6 / 55.4 s | 19.6 / 55.4 s | 18 / 48 s to 0.35 MPa (table 9) |
  | its brake wave | 299 m/s | 276 m/s | 263 m/s | 263 m/s | 270 m/s (table 9; 290–300 in the literature) |
  | II after full service: the last car released (< 0.4) | 41 s (the first 32 s) | 42 s | 42.4 s (the first 32.3 s) | 58.2 s (the first 37.5 s) | 60 s to 0.04 MPa |
  | its release wave | 123 m/s | 116 m/s | 93 m/s | 46 m/s | — |
  | a step of 0.7, then I: the last car's cylinder starts down (`openrts-coupler-run`, condition 10) | — | — | 13 s | 18 s | 17–20 s (the РЖД's practice) |
  | its pipe charged from empty in II, 4.5 at the tail | 516 s | 653 s | 752 s | 765 s | — |
  | a step of 0.3 (V 1.6 s) | the whole train, 0.68–0.75 | the whole train, 0.74 | the whole train, 0.51–0.72 | the whole train, 0.51–0.72 | — |
  | its emergency wave (VI) | 356 m/s | 352 m/s | 343 m/s | 343 m/s | 290 m/s (table 9) |
  | ЧС7 + 15 coaches (416 m): brake wave, full service | 252 m/s | 149 m/s | 136 m/s | 136 m/s | 120 m/s (§31) |
  | its release wave in II | 61 m/s | 55 m/s | 51 m/s | 51 m/s | 50–70 (teaching material) |
  | its emergency wave (VI) | 438 m/s | 347 m/s | 320 m/s | 320 m/s | 190 m/s (§31) |

  The 2026-12-13 column with the 483 releasing by its ЗК ("Distributor
  types" below), measured the same way; only the release moved. After a
  step of 0.7 and I (`openrts-coupler-run --cars 100 --condition 10
  --scenario release_ok_level`) the last wagon's cylinder starts down at
  18 s and is under 0.4 at 26 s (13 and 21 s before), the first wagon's
  at 3.5 and 14.5 s (1 and 11 s). The tail's pipe charges a little slower,
  the РК and ЗК now taking the pipe's air (from empty to 4.8 at the tail
  1049 s, 1017 before); after VI the train is released in 82 s (78) and
  its tail's pipe at 4.5 in 92 s (69: the ЗК empties in an emergency and
  fills again from the pipe). 20 wagons: II after full service releases
  the first in 37.8 s and the last in 38.6 s (32.6 and 33.6 before: a
  fast rise fills the ЗК from the pipe while the РК stays high, and after
  full service the ЗК has to come up some 0.6 atm first); Т07 (the
  pipe's continuity check, below) brakes 98 of 100 wagons (91) and is
  released again at 82 s (62), 20 wagons' at 38 s (34). The ЧС7's 292s
  are as they were.
  The 2026-12-10 column with the joints, the cars without wear (no
  condition set); the same day without them: 22.9 / 47.0 s, 266 m/s,
  42.5 s, 114 m/s, 675 s, 0.73–0.74, 348 m/s; the ЧС7's 136, 53 and 333
  m/s (its change from 2026-12-04 came with other fixes).
  The first two columns measured on 2026-12-04 with the waves as Крылов's (the
  2ЭС6 + 100 gondolas of 2026-11-17, then 18.6 / 48.2 s, 41 s, 524 s, is
  not in the installation at hand). On 2026-11-01, before the pipe's
  inertia, full service gave 19.1 / 55.8 s, the last car did not release
  in 300 s, the pipe charged in 614 s, and a step of 0.3 never braked the
  middle and the tail. The passenger train's brake wave came down with the
  292's threshold (below); it stays above 120 m/s at full service, whose
  fall at the head is steep, and is 100 m/s on a step of 0.3. The
  emergency wave is still too quick: in VI the fall from the head reaches
  the tail's distributors ahead of the accelerators' front (the ВЛ80С's
  last car in 4.0 s, the ЧС7's in 1.2 s).
- **Distributor types** inferred as proposed (EP equipment → 305-000 with
  the 292 behind it, `Type ( Freight )` → 483, the rest → 292), unless the
  car's file or a mod names one (`ORTSBrakeDistributor`, "Choosing a car's
  distributor" below). 483: РК with its
  0.3 atm/min stability, application at 0.15, quick service, the cylinder
  by load (3.8 / 3.0 / 1.5 atm over 60 / 35 t). Its flat mode releases
  by its ЗК (2026-12-13; Крылов §32, pp. 153–156): the main piston has
  the РК (6 l) on one side and the ЗК (5.5 l) on the other, the magistral
  part's diaphragm the pipe and the ЗК. Braked, the ЗК follows the pipe
  down. A rise of the pipe 0.15 over the ЗК moves the plunger, which lets
  the РК into the ЗК (hole 21, 0.6 mm); from 0.15 to 0.3 over it the
  plunger also opens holes 27 (two of 1 mm), the pipe into the ЗК and the
  РК into the pipe; a pipe over the РК fills the ЗК alone (testers
  2026-12-23: until then it charged the РК too, and after I on a lone
  engine the drop to the УР in II braked it again). The plunger goes back with the ЗК within 0.05 of the
  pipe (the lap's stability). Once the ЗК is within 0.2 of the РК the main
  piston goes back: the car releases fully, the two chambers joined. At
  the head, the pipe rising fast, the ЗК fills from the pipe while the РК
  stays high; at the tail, the pipe rising slowly, the РК empties into the
  ЗК and the pipe; the head starts first, the tail later and quicker
  (Крылов p. 156). A rise held releases fully at 40–48 % of the reduction
  before it (Крылов: about 40 %; table 9: 0.015–0.03 MPa by the step); a
  rise of 0.1 releases nothing, nor a rise while the cylinder still fills
  (the quick service's dip filling back). Released, the ЗК charges from
  the pipe through hole 40 (0.65 mm) and the РК from the ЗК through 0.5 mm
  in the main part, in flat mode above 2.75 atm through hole 21 (0.6 mm)
  too (Крылов p. 153; on the stand, from empty with the pipe at 5.0, the
  ЗК 1.2 atm in 20–35 s, the РК in 65–95 s), both with the pipe's air.
  Until 2026-12-23 the РК charged from the pipe itself (60 s, 3 min to
  95 %; mountain 80 s): after I on a lone engine (2ЭС4К, 4–5 s) its pipe at
  the main reservoir's 8.9 charged the РК 0.4 over the УР, and the fall to
  it in II braked the engine (testers). On a slow fall they give it back (the softness, Крылов
  p. 154; testers 2026-12-13): up to 0.02 MPa in 50 s the РК's air (by
  the ЗК, hole 44) and the ЗК's go into the pipe through hole 40, the
  diaphragm not moved; hole 40 passes that with the ЗК about 0.14 over the
  pipe. Faster, the ЗК 0.15 over the pipe moves the diaphragm and valve 29
  lets the rest into the КДР. The РК still follows a fall at 0.3 atm/min
  at most and applies at 0.15. Until 2026-12-13 both chambers' air went
  into nothing. Until 2026-12-13 a rise of 0.25 over where the pipe stood in
  lap released fully, whatever the reduction, or the pipe back within 0.06
  of the РК, and the РК charged without taking the pipe's air: after a
  step of 0.7 and I a 100-car train's tail started releasing at 12.5 s
  (in the РЖД's practice 17–20 s), and in II after full service it was
  released in 42 s (Крылов: 60). Until 2026-11-17 only the pipe back by
  the РК released, and a 100-car train's tail did not release in II for
  minutes. 292: applies at a fall of 0.25 below its ЗР (Крылов §31: its
  piston moves at a fall of 0.03 MPa and more; a passenger train's first
  step is 0.03–0.04 MPa; 0.10 until 2026-12-04, its brake wave then 250
  m/s, Крылов 120); its КДР a 1 l chamber the pipe empties into as it applies,
  0.25 off a car's pipe at 5 atm (Крылов §31: 0.02–0.025 MPa; 0.06 until
  2026-11-17); the ЗР as the reference with its
  0.4 atm/min stability (Крылов §31: a fall from 0.5 to 0.45 MPa in 75 s
  or slower brakes nothing; 0.5 by ЧИПС until 2026-11-17), full release at
  +0.12 above the ЗР, a step from any pipe level (until 2026-11-17 not
  above 4.9: from a charging pressure of 5.2 a first step of 0.3 braked
  nothing). The ЗР charge from the pipe held at 5.0: a 292's to 4.8 in
  about 160 s (Крылов: 130–180 s), a 483's 78 l in about 4.5 min
  (Асадченко; 145 s and 113 s before 2026-11-17). 305 (Крылов
  В. И., Крылов В. В., «Автоматические тормоза подвижного состава», 1983,
  §37–39):
  - its РК (1.5 l) fills from the ЗР through the application valve's 1.8 mm
    seat at about 1 atm/s (3 atm in 2.5–3.5 s); each train at a pace of its
    own, drawn when it is made (`Train::scatter_ep_fill`): the train
    0.8–1.2 atm/s, each car within 5 % of it, 0.75–1.25 in all, so the
    ЭПТ's steps have to be learnt anew (testers, 2026-11-17); it lets out
    through the
    release valve: 305-000 (coaches, 1.3 mm) from 3.5–4 atm to 0.4 in
    8–10 s, 305-001 (multiple units, 2.0 mm) in 3.5–4.5 s, taken as an
    orifice: above 0.89 atm the flow is choked and the absolute pressure
    falls with a time constant of 7.54 s / 3.34 s, below it goes as the root
    of the overpressure, so the РК reaches the air (305-001 from 4 atm in
    about 6 s, 305-000 in about 14 s). Until 2026-11-17 the gauge pressure
    fell with 4.15 s / 1.84 s (at least 0.05 atm/s), and the 305-001 took
    some 9 s to 0 (testers). Its relay keeps the ТЦ at the РК, fed from the ЗР;
  - the 292 behind it answers the pipe all the same and the switching valve
    keeps the higher side; the ТЦ on the 292's side lets out at its plug's
    rate, on the 305's at the 305's whatever the plug;
  - the ЗР is fed from the pipe while the 292 stays released (the ЭПТ is
    inexhaustible), not while it brakes;
  - the line: a DLL's EPTvalue is a target the РК fills or lets out to; the
    openRTS 395 under the realistic air works the valves as the real line
    does (`EpCommand`): VЭ, V and VI apply, III and IV hold the РК where it
    is (a graduated release by short moves to II), I and II release. In VI
    the 305 fills its РК from the ЗР by the wire while the pipe is vented
    and the 292 fills by the emergency, the ТЦ on the higher side (its
    controller, Крылов 1983 §25; 2026-12-17, testers: until then VI took
    the line's command away and the РК stood where it was, so after an ЭПТ
    step VI added nothing to it). With the wire dead (the ЭПТ off, a parted
    cable, an emergency of the ЭПК, a stop valve or ЭТ) the valves let go:
    the brakes release at the 305's rate (Крылов: "частичный отпуск
    тормозов до перехода на пневматическое торможение");
  - the РК stops at the full service's cylinder (3.8). The book has the
    ТЦ and the ЗР rise to the charging pressure with the handle left in VЭ
    long; a tester says the ЭПТ must not fill the cylinders to the pipe's
    charging pressure (a ЭД4М may be held to 4.2 and the tape's reading
    flags it, 2026-11-16), so the cap stays.
  Until 2026-11-16 the wire alone set the cylinder (with the ЭПТ on, a pipe
  reduction braked nothing: the ЭП2Д, testers), and then it released at
  0.35 atm/s, or at the 292 plug's rate once the demand was 0 (Д: about
  19 s instead of 8–10).
- **Couplings and cuts** (2026-12-07): each car's air state (its
  distributor's control chamber, stage and channel, the pipe's flows)
  goes with it into the coupled train or the part cut off
  (`RealisticAir::join`, `cut`; a train turned round, `reverse`). Until
  then a new car count reset every car's distributor to the pipe of that
  moment: coupled while the pipe stood low at the joint (the network
  game's double traction, testers), the control chambers came out low and
  a service application braked no engine.
- **Brake shoes** (`simulation/brake_shoes.hpp`, 2026-11-13): the shoes'
  friction changes with the speed and the pressing force by the formulas of
  the Russian traction rules (Правила тяговых расчётов), K the force on one
  shoe in kN, v in km/h:
  - cast iron: φ = 0.6 · (1.6K + 100) / (8K + 100) · (v + 100) / (5v + 100);
  - composite: φ = 0.44 · (0.1K + 20) / (0.4K + 20) · (v + 150) / (2v + 150);
  - disc pads: 0.35 at any speed;
  - wood (the first railways' blocks; no rule for them, a guess):
    φ = 0.45 · (v + 60) / (2v + 60).

  The content's `MaxBrakeForce` stays the force at the full cylinder
  (`BrakeCylinderPressureForMaxBrakeBrakeForce`), taken at 40 km/h; a full
  shoe presses 30 kN (cast iron) or 15 kN (composite). Cast iron then gives
  0.68 of it at 100 km/h and twice it at a stop (more at a light
  application: a lightly pressed shoe grips relatively harder); composite
  0.86 and 1.21. Each bogie has half the force on its own shoes and the
  hand brake presses the same shoes; how much of it reaches the rail is the
  next item. RTS's model keeps a force that does not depend on the speed.
  The force is for the car's own shoes (below). Other shoes put on keep the
  rigging, so a shoe is pressed as hard as before and the force at 40 km/h
  changes by their friction there (`shoe_swap_factor`, since 2026-12-17;
  testers: composite shoes on passenger cars left the train's brake
  pressing as it was): cast iron to composite about 2.1 times, composite
  to cast iron about half. The Train window's brake pressing (as cast-iron
  shoes) follows it. New shoes of the same kind change only their wear,
  not the pressing.
  - Wooden shoes (`wood`, for fun) keep the heat at their face (half the
    heat capacity), char from +250 K (losing grip, down to 0.35 of it at
    +800 K, and wearing away over about ten minutes at +500 K), catch fire
    at +400 K and, alight, warm by 4 K a second and burn away in two
    minutes: then the bogie has no brake. A bogie dragged at 60 km/h with
    20 kN smoulders after about 25 s and catches fire after about 50 s
    (the charred wood holds less; 15 s before the heat capacity was doubled
    on 2026-11-15). F5 marks "[колодки тлеют]",
    "[КОЛОДКИ ГОРЯТ]" and "[колодки сгорели]", the bogie smokes (the
    diesels' smoke, darker alight), the brake log counts the bogies alight
    (`тележек_горит`). The bogie's car menu puts on new shoes ("Колодки
    изношены или горят (поставить новые)"), and on the whole train at once
    new shoes of each car's kind ("Новые колодки на всём поезде") or this
    bogie's kind on every braked car ("... на всём поезде (как здесь)").
  - The shoes: the car's `ORTSBrakeShoeType ( cast_iron | composite | disc | wood )`
    in its `.wag` / `.eng`, else cast iron on engines and passenger cars and
    composite on freight cars; a consist entry's
    `ORTSBrakeShoes ( front [rear] )` overrides them per bogie (by the car's
    own ends; one value for both), and the bogie's car menu switches its
    shoes cast iron, composite, wood in turn (the label says which they are;
    the menu's bogie is the one towards the train's head or tail, the shoes
    are kept by the car's own ends).
    A saved situation keeps them. No file in the MaDaDev install names its
    shoes.
  - Measured (`openrts-train-check --brake`): a 10-car ЭД9М (cast iron)
    stops from 100 km/h in 327 m (RTS's model: 225 m); a ВЛ80Т with 90 loaded
    freight cars (composite) from 60 km/h in 394 m (393 m).
- **Wheel flats (ползуны)**, openRTS's own (2026-11-15; RTS has none):
  - A bogie's wheel sets sliding locked (юз; under RTS's air, a car braked
    over its adhesion and over the wheel's real grip on the rail: RTS's
    `Adheasion` threshold alone, 0.1 on the ЭД9М's head cars, wore flats on
    them and on engines at every service application until 2026-11-18,
    and never on the cars between) wear a flat: about 1 mm in 15 m slid at 20 t an
    axle, deeper the heavier the axle (√ of it), at most 12 mm. It does not
    wear away by itself (`CarState::flat`, by the car's own ends).
  - From 0.2 mm each of the bogie's two axles strikes the rail once a turn
    at its flat (`TrainEventKind::wheel_flat`): a kick to the body springs
    and a knock, both growing with the speed to some 40 km/h and hardly
    after (the wheel flies over the flat), and with the depth.
  - The knock is a real wheel-on-rail blow of the RTS install: one of
    `SOUND/ra_euro_joint1..12.wav` (else `mp_joint*.wav`) at random each
    time, its pitch ±6 % and loudness a little different, at the bogie.
    The synthesised knocks tried first sounded made (testers 2026-11-15).
  - F5 marks "[ползун N мм]"; the player is told once his train has a flat
    of 1 mm. The bogie's car menu changes its wheel sets, or every one with
    a flat on the train. The rules' speed limits by depth differ between
    editions, so none is shown or enforced.
  - Not yet: kept in a saved situation, sent to the other players.
- **Wheel slip under traction (боксование)**, as RTS (`0x424488`,
  `reverse/train-dll.md`, "Wheel slip"; 2026-11-15): the force against mass
  × 10 × `Adheasion`'s second value (× its third while sanding, × the
  rails' state), × its first once slipping, so the force must come down
  further than it went over. A locomotive with `NumEngines` / `EngineAxles`
  is checked motor by motor (`Engine::EngineForce` from its DLL): a
  slipping motor's axles spin and its force falls to a quarter; without,
  the whole locomotive slips and pulls nothing. The DLL reads the slipping
  axles in `Engine::Wheelslip` (15: all). The slipping wheel sets spin
  faster than the run (RTS `0x4F5B34`); F5 marks "[БОКСОВАНИЕ]". Until
  then a slipping locomotive kept a quarter of its force and its DLL never
  knew. In RTS's air a car braked over its adhesion has its wheels stand,
  as RTS draws them. All this with the rails "as RTS" only; with any other
  state (by the weather, the default) openRTS's own limit, below.
- **Wheel slip axle by axle** (openRTS's, 2026-11-17; the rails other than
  "as RTS"). RTS's limit takes the .eng's `Adheasion` as the adhesion: the
  2ES6's 0.9 and the 2TE10L's 0.8 are never reached, and the 2ES6's "once
  slipping" factor 1.3 let the slip go the next step, so its wheels hardly
  turned (testers: "it shows, the wheels do not spin"). Instead
  (`axle_traction`, `simulation/src/train.cpp`):
  - One adhesion at every speed, standing too: the curves' at 20 km/h
    (testers 2026-12-18; until then by the speed). The curves: Curtius and
    Kniffler, 0.33 standing, 0.28 at 20 km/h, 0.25 at 40; an AC electric
    locomotive's, on an AC line or working on AC alone, by the Правила
    тяговых расчётов, 0.28 + 4 / (50 + 6v) − 0.0006v: 0.36 standing, 0.29
    at 20 km/h, 0.27 at 40, since 2026-12-05; a diesel locomotive's by the
    same rules, 0.118 + 5 / (27.5 + v): 0.30 standing, 0.22 at 20, 0.19 at
    40, since 2026-12-06. So the traction takes 0.28, 0.29 and 0.22 (a
    start lets go at some 16, 20 and 25 % less force than before, at 60
    km/h some 13-22 % more holds). The brakes' slide keeps the speed's
    curve. This times the
    rails (their state, the treads; for the traction wet 0.75 and, since
    2026-12-06, dry 0.85 with no share for the treads; the brakes keep 1
    and 0.65). Sand halves what the rails lack of a quarter over dry: dry
    1.05 (1.125 until 2026-12-06), wet 1.0, snow 0.875, ice 0.8, leaves 0.775 (until 2026-12-05 a
    quarter over any rails). Testers 2026-12-05, a ВЛ80с: it let go at
    about 900 A dry and 600 A (160 kN a section) wet, the real one at about
    1000 and 700–900, and the sand did not hold it on wet rails.
  - Each axle's weight shifted by the pull: in each bogie the leading axle
    lighter by 0.12 of the bogie's force and the trailing one heavier, the
    leading bogie lighter by 0.06 of the whole force. A Bo-Bo at its
    starting force keeps some 86 % on its lightest axle, so the first axle
    of each bogie lets go first, then the others (as SimRail shows it).
  - An axle over its adhesion slips, its wheels spin: what it keeps falls
    from its adhesion to 0.6 of it over a second (`CarState::slip_time`),
    and it grips again once its force is under 0.9 of the adhesion as it
    is then, so sand put on (the DLL's auto-sanding too) ends a slip. Until
    2026-12-05 it kept 0.6 at once and 0.45 after, and gripped again under
    0.75 of that (testers: the breakaway abrupt, the sand no help). The DLL
    reads the slipping axles in `Engine::Wheelslip` as before; the cab's
    ammeters are the DLL's.
  - The axles' forces: the DLL's motors over the axles each turns
    (`EngineAxles`), else the force shared evenly (the engines without a
    DLL slip too; their controller no longer keeps within RTS's limit).
    `NumAxles`, else `NumWheels`, else 4 axles (at most 8), in bogies of two
    (three for six).
  - `EngineAxles ( count axle … )`: until 2026-11-18 the count was read
    for every axle, so each motor of the ЭД9М's `( 1 0 )` .. `( 1 3 )` turned
    axle 1 ("оси 2"), which slipped under the whole car's force at any
    speed (testers: "[сцепление по осям 0 284* 0 0 %]"). RTS's own limit
    checks each motor by itself and only marked the wrong axles.
  - F5: "[БОКСОВАНИЕ: оси 1,3]" and, under traction, each axle's force as a
    share of its grip, "[сцепление по осям 93 81 88 76 %]" (* slipping).
  - `openrts-train-check <root> --dll … --rails dry|wet|snow|ice|leaves`
    runs the DLLs with it.
- **Adhesion, wheel slide and the shoes' warmth** (`simulation/adhesion.hpp`,
  2026-11-13; the Train window's "Rails"):
  - The rails: as RTS (no weather), by the weather (rain wet, snow snow), or
    dry, wet, snow, ice, leaves. Their adhesion is a share of the dry one:
    wet 0.65, snow 0.5, ice 0.35, leaves 0.3. With anything but "as RTS" the
    traction limit takes it too (wet 0.75 and dry 0.85 there, "Wheel slip
    axle by axle").
  - Dry adhesion by the speed (Curtius and Kniffler): 0.161 + 7.5 / (v + 44),
    0.33 standing, 0.25 at 40 km/h, 0.21 at 100.
  - Wheel slide (юз), per bogie under the realistic air: the wheels lock when
    the shoes hold them harder than the rail's adhesion turns them; a locked
    wheel holds back with 0.75 of the adhesion, and its shoe holds it with
    the standing grip, so it rolls again only once the brake is let off that
    far, or the car stops. The engine's sand raises the adhesion by a
    quarter. F5 marks "[ЮЗ]" while it slides and "[юз был: N м]" after.
    A sliding bogie's wheels stand still in the picture (`CarState::rolled`,
    by bogie; until 2026-11-15 they turned on).
  - The shoes and the wheels' treads get wet in rain and snow (towards 1 in
    rain, 0.8 in snow and ice, 0.6 on leaves, in about 1.5 min), dry in the
    air in 10 min, and the brakes warm them: of the friction's power on the
    turning wheel a share heats a bogie's shoes (50 kJ/K, some 100 kg of cast
    iron; cooling over 200 s, at most +800 K), the wheels, far heavier, take
    the rest: cast iron 0.3 of it, composite and disc pads 0.1 (they hardly
    conduct), wood 0.8. A minute dragged at 20 kN and 60 km/h warms cast
    iron by about 100 K; an emergency of a lone VL80t from 80 km/h ends at
    +48 K (`train-check --brake`, its last 35 m sliding). Until 2026-11-15 all the heat went into 25 kJ/K, and a stop from
    speed reached the model's 800 K (testers). The friction dries the shoes'
    faces whatever the wheel takes (its energy over 0.8 MJ, to 1/e), and
    above +5 K their warmth dries them too. Wet composite shoes
    lose up to half their grip, cast iron a fifth, disc pads a tenth; dry
    treads win back 30 % of what wet rails take from the adhesion, for the
    traction too. A light application at speed for ten seconds or so dries
    the shoes (on the test train, composite: soaked 0.96, +4 K, then 0.12), as the
    drivers' drying of the shoes does. F5 marks "[колодки мокрые]" and
    "[колодки +N °C]" above +100 K; the brake log has the rails, the bogies
    sliding, the shoes' mean wetness and most warmth.
  - Measured, emergency from 60 km/h, a ВЛ80Т with 90 loaded freight cars:
    dry 401 m, wet 477 m, snow 467 m, ice 475 m; a 10-car ЭД9М from 100 km/h:
    dry 329 m, wet 366 m, ice 439 m (every car slid).
  - The MaDaDev ВЛ80Т's own brake: its `.rtseng` gives `MaxBrakeForce 164.4kN`
    and `ScaleBrakeForce 1.5`, 246.6 kN a section (0.26 of its weight at
    40 km/h); with cast-iron shoes it outgrows dry adhesion below about
    42 km/h, so both sections slide in an emergency (157 m of 401). Its
    `AirBrakesMainResVolume 900` lies outside every section of the `.rtseng`
    and RTS's merge leaves it out: the .eng's 66 ft³ count.
  - **The brakes' presets** (the Train window's "Brakes", 2026-11-18): "as
    RTS" (RTS's air, the DLL trains on RTS's air, their own gauges, the
    rails as RTS, no brake force limit, the distributors as RTS) and
    "realistic (openRTS)" (the realistic air, openRTS's valve over
    Brakes.dll, the model's gauges, the rails by the weather, the limit
    and the distributors' stability on, the brakes' condition 6, the
    pressing 100 %; RTS's: no condition) set the eight settings at once; any
    of them changed by hand makes "my own", remembered as `brakes_custom`
    and given back when it is chosen again.
  - "Limit the brake force to real stock's" (the Train window, on by
    default since 2026-11-18, `TrainSettings::limit_brake_force`): a bogie's full brake force
    is at most what real stock with its shoes gives, its stop at about half
    the dry adhesion (0.165 of the weight at no speed, as a locomotive's shoe
    pressing gives): at 40 km/h cast iron 0.077 of the weight, composite
    0.136, disc pads 0.165 (`shoe_force_limit`). For content that brakes far
    harder than the real thing, until its files are put right. Off by default
    until 2026-11-18: MaDaDev's ЭД9М gives every car 98 kN whatever its weight
    and cast iron doubles it at a stop, so its light cars (the head cars'
    43 t, the trailer's 39.5 t) slid and wore flats, its 64 t motor cars
    not, and the whole train stopped at 2.8 m/s² (testers: "будто якорь
    скинул").
  - **Brake condition** (the Train window, «Condition: brakes, couplers»
    since 2026-12-10, 2026-11-18, testers' proposal;
    `Train::set_brake_condition`, remembered as `brake_condition`; the
    brakes' wear with the realistic air only, the couplers' play with
    openRTS's couplers, "Couplers" above): 10 as from the works, 6 in
    service (the realistic preset's), 1 due for an overhaul, "off" every car as its files give it
    (the RTS preset's). Each car's wear (`CarState::wear`, `BrakeWear`) is
    drawn from the train's own seed and the condition: the train's wear w =
    (10 - condition) / 9, each car's within ±(0.06 + 0.24 w) of it, each
    figure of a car a draw of its own about the car's (a leaky pipe beside
    a good distributor). Every leak is linear in a car's wear x (testers
    2026-12-10: the scale even from 10 to 1, 6 the anchor; each leak's mean
    over the cars at 6 as with the 3 x⁴, 0.25 x² and 0.4 x² before, so 1
    leaks about twice what 6 does, not fifteen times):
    - its pipe leaks 0.01 + 0.448 x atm/min by itself at 5 atm (with the
      pressure) (the file's `TrainPipeLeakRate` is not used). The leaks are fed
      through the whole pipe, so the tail stands lower: 60 cars in II,
      0.03 atm at 10, 0.18 at 4, 0.29 at 1 (`train_test`; 0.004, 0.03 and
      0.04 before the joints' resistance of 2026-12-10, "Pipe" above); a
      minute in III, the tail's pipe falls 0.02 at 10, 0.13 at 6, 0.27 at
      1, and a car brakes by itself (cylinder over 0.4) after 27 s at 1
      (with the 483s' softness of 2026-12-13; 0.21 and 0.40, 15 s before
      it; 73 s before the joints: in III the head's pipe also falls as the
      pipe evens out), never in 3 min at 4 and 6. The tail's drop in II is
      the leaks' flow through the pipe's resistance, and with the valve in
      III the same flow empties the pipe: 0.2 at the tail of 75 cars by the
      leaks alone wants a flow that drops the pipe by more than 1 atm a
      minute in III, faster than a 483 follows (0.3), so the scale keeps
      III workable and the joints give the drop instead (with 3 x⁴,
      2026-12-06 till 2026-12-10: 0.14 at 4, 0.68 at 1, and the cars braked
      by themselves in III after 6 s at 4; 0.01 + 0.5 x² before);
    - an engine's main reservoir 0.01 + 0.1225 x atm/min at 9 atm;
    - the driver's valve's УР (since 2026-12-11, testers' figures, the
      train's condition, no draw; `Train::equalising_leak`): 0.3 atm in
      3 min at 5 atm at 1, 0.05 less each step to 0.1 at 5 (the norm, at
      most 0.1 in 3 min, measured in IV), then 0.07, 0.05, 0.03, 0.02 at 6
      to 9, none at 10; with the pressure. I and II make it up; in III,
      IV, VЭ, V and VI the УР, and the pipe the relay holds after it, go
      down by it (in IV with the ЭПК tripped the pipe stays as in II, the
      УР over it falling slowly). Both valves: openRTS's devices and the
      keyboard's;
    - its cylinder 0.005 + 0.196 x atm/min at 3.8 atm. A 483 keeps it
      filled from its ЗР and the ЗР from the pipe, so a braked train's pipe
      leaks more; a 292 does not (its piston stays in lap, the cylinder
      falls); a 305 on its side does (its relay); an engine's independent
      brake from the main reservoir;
    - its ЗР 0.002 + 0.018 x atm/min at 5 atm (testers 2026-12-18: 0.01 atm
      in 5 min at 10, 0.1 at 1), with its pressure; a draw of its own
      stream, the other figures as they were. The pipe makes it up through
      the check valve when it stands above the ЗР; a braked 292 is not fed,
      its ЗР falls and the valve releases once the pipe is the release's
      step above it (`Train::set_brake_condition`, both air models; the
      save's key `c<N>.wear_auxiliary`);
    - its distributor's fill and release 0.6 .. 1.15 of the book's
      (`DistributorCar::pace`), the pipe's fall that applies it 0.8 .. 1.6
      of it (`sensitivity`): the worse, the less alike;
    - its rigging's share of the shoes' force (`rigging`, 0.55 .. 1), the
      hand brake's too.
    At 10 the cars still differ a little (pace within about 3 %, the pipe
    0.01 atm/min). A save keeps every car's wear and the train's seed; the
    setting changed, every train draws again from its own seed. Checked
    (`openrts-train-check --charge 60` ВЛ80к, loaded gondolas, `--condition`,
    2026-12-10): a minute in III the pipe falls 0.03 atm at 10, 0.21 at 6,
    0.42 at 1, no car braking by itself within it; after a service step and
    a minute in III the cylinders stand at 0.77, 1.1 and 1.5; the brake
    pressing 53, 49 and 45 tf per 100 tf. 75 cars: the tail's pipe in II
    0.01 atm under the head's at 10 and 6, 0.02 at 4, 0.03 at 1. With the
    joints (the same day, 75 tank cars behind a ВЛ10, four draws): 0.04 at
    10, 0.12-0.14 at 6, 0.19-0.23 at 4, 0.23-0.28 at 3, 0.28-0.33 at 2,
    0.31-0.35 at 1. A minute in III: the head's pipe falls 0.67-0.74 at 1,
    0.63-0.71 at 2, 0.45-0.65 at 3, 0.38-0.56 at 4, 0.26-0.31 at 6
    (0.41-0.55, 0.38-0.42, 0.34-0.38, 0.29-0.33 and 0.20-0.23 before), the
    tail's 0.15-0.39. In III the head's pipe also falls as the drop evens
    out along the train, at first faster than a 483's stability (0.3
    atm/min, the testers: right), so the head's distributors apply and
    their quick service carries it on: the whole train brakes by itself at
    1 and 2 (the first wagon after 10-25 s), at 3 on three draws of four,
    at 4 on one, never at 6 and 10; no car did at any condition before.
    The testers took that for the drop (0.35-0.40 at 1 first, then
    0.31-0.35; 0.27-0.30 would have kept III at 3, 0.25 at 2). With the
    483s' softness (2026-12-13, the same train, two draws; the drop in II
    unchanged): a minute in III the head's pipe falls 0.39-0.40 at 1, 0.27
    at 4, 0.19 at 6, 0.05 at 10, the tail's 0.11, 0.09, 0.07 and 0.01, and
    no car brakes by itself at any condition. 100 gondolas (one draw) still
    brake by themselves at 1 (the first after 9 s; 8 s before) and at 3
    (22 s; 12 s before): there the drop of 0.4-0.5 evens out at the head
    faster than the chambers give back. Since 2026-12-14 the joints' wear
    factor is 16.5, not 12 (the testers: 0.4 at condition 1; braking by
    itself in III at 1 is fine, such a train may not run): the same 75
    tank cars, two draws, head to tail in II 0.39-0.40 at 1, 0.34-0.36 at
    2, 0.28-0.30 at 3, 0.22-0.24 at 4, 0.17-0.18 at 5, 0.13-0.14 at 6, 0.10
    at 7, 0.07 at 8, 0.05 at 9, 0.04 at 10; III brakes by itself at 1 only
    (the first car after 15-19 s); at 1 the tail's pipe at 4.5 from empty
    in about 930 s (740 before), after VI about 440 s (250). With 12: 100 cars
    (400 axles; gondolas a little more, their pipe 14 % longer a car):
    0.06 at 10, 0.18-0.20 at 6 (the testers: 0.226 is right), 0.29-0.33
    at 4, 0.36-0.41 at 3, 0.43-0.48 at 2, 0.47-0.52 at 1; III brakes the
    whole train at 1-3 and on three draws of four at 4, never at 6; the
    tail's pipe at 4.5 from empty in about 810 s at 6, not within 30 min at
    1; at full service the last car's cylinder 3.19-3.26 at 6, 2.39-2.56 at
    1 (3.48 at 10). A passenger train (ЧС7 and 15 coaches, 292s): 0.04-0.06
    head to tail in II at 1, a minute in III 0.38-0.49 at 1 down to
    0.19-0.25 at 6, no car braking by itself.
    The density check (`--charge` since 2026-12-10: II, the compressors
    off from their cut-out, the main reservoirs' fall by 0.5 timed after
    the first 0.4; the ВЛ10's two sections 1585 l, four draws): 75 tank
    cars 82-103 s at 1 (460-580 l/min of free air), 89-117 at 2, 91-123
    at 3, 106-142 at 4, 139-190 at 6 (250-340 l/min), 550 and more at 10; 75 gondolas 89-99 s at 1 and 154-182 at 6 (two draws);
    100 tank cars 69-84 s at 1, 120-151 at 6, about 400 and more at 10.
    The joints barely change it: the leaks are the same, only the tail's
    pipe, and so its leak, a little lower.
  - **Brake pressing** (the Train window, remembered as `brake_pressing`,
    50 .. 150 %, `TrainSettings::brake_force_factor`; the realistic air):
    every car's shoe force as a factor over 1.3 times the files'
    (`TrainSettings::brake_force_base`, since 2026-12-06: the old 130 % is
    the new 100 %, testers: freight 30-33 tf an axle at it, as the rules
    ask; a value kept from before turned to the new scale once). Shift+F5 and the Train window show
    the train's brake pressing (`Train::brake_pressing`): its cars' full
    shoe force at 40 km/h as cast-iron shoes would need to press for it
    (their design friction 0.27 · 140 / 300 = 0.126 there), in tonnes-force
    per 100 tonnes of weight, as the brake certificate counts it (a freight
    train needs at least 33).
  - `ORTSBrakeForce ( 74kN )` in a `.wag` / `.eng` (or its `.rts*`
    companion): the brake force at the full cylinder
    (`BrakeCylinderPressureForMaxBrakeBrakeForce`) at 40 km/h that the
    realistic air's shoes take in place of `MaxBrakeForce`. RTS's model, and
    RTS itself, which does not read the key, keep `MaxBrakeForce`: content
    tuned for RTS's constant force stays as it was there. `ScaleBrakeForce`
    and `AddBrakeForce` do not touch it, and the limit leaves it as the
    author gives it. As a start for cast iron: 0.077 x the mass x g at
    40 km/h (a 96 t ВЛ80 section about 74 kN, a 43 t ЭД9М head car about
    33 kN). `--brake-ratio` marks such a force with *.
  - **Load modes in RTS content** (2026-11-14): RTS has no load modes, so
    its content gives an empty freight car and a loaded one each a file of
    its own, each `MaxBrakeForce` that car's full application (MaDaDev's
    gondolas and tanks: 24 kN empty, 34 kN loaded). Without
    `ORTSBrakeForce` a 483 car's force is therefore taken at the full
    cylinder of the mode its mass gives (`brake_force_pressure`), not at
    `BrakeCylinderPressureForMaxBrakeBrakeForce`: before, an empty car's
    1.5 atm cut its file's force again, to 0.39 of it (an empty gondola
    braked with 9 kN). A mode set by hand changes the cylinder from there
    (an empty car on loaded presses 2.5 times harder and slides on wet
    rails, as a real one does). `ORTSBrakeForce` stays the force at the
    content's full cylinder, one figure for every mode of the same car (a
    real 4-axle freight car with composite shoes, from its cylinder and
    levers: about 48 kN, so 18 / 37 / 47 kN empty / medium / loaded).
    Measured, the ВЛ80Т consist `rzd_splotka_elektr2` (288 t) with 60 empty
    gondolas (`uz_poluvag14`, 1668 t in all), emergency from 60 km/h: dry
    168 m (246 m before, RTS's model 179 m), wet 189 m.
  - `openrts-train-check <root> --brake-ratio <folder>...` lists each engine
    of the TRAINSET folders as RTS reads it (with its `.rtseng`): its brake
    force against its weight, what its shoes make of it at a stop in an
    emergency, and whether that slides on dry and wet rails, as is and with
    the limit. The MaDaDev install, 2026-11-13 (brake force / weight at
    40 km/h; real stock with cast iron is about 0.08): ЭП20 0.067; ЭП2К
    0.119, ВЛ82м 0.120, ВЛ60 0.141, ЧС7 0.146, ВЛ10 0.155, 2ЭС4К 0.157 (all
    slide on wet rails at a stop, 2ЭС4К on dry too); ЧС4з 0.189, the ВЛ10к's
    two sections 0.100 and 0.201, ВЛ80С and ВЛ80Т 0.257; EMU cars 0.15 to
    0.28 (ЭД9М, ЭР9Т, ЭД4М, ЭР2Т: their light cars slide on dry rails). With
    the limit none slides on dry or wet rails at a stop.
  - Measured with the limit, emergency: the 10-car ЭД9М from 100 km/h in
    669 m (329 m without, five cars sliding), wet 680 m; the ВЛ80Т with 90
    loaded freight cars from 60 km/h in 432 m dry (401 m, both sections
    sliding 157 m), 498 m wet, nothing sliding.
- **Emergency:** the front starts at the driver's valve in VI (the ЭПК, a
  stop valve too; until 2026-12-06 also at an open pipe end where an
  emergency accelerator is, a 292's or a 305's not plugged off, and until
  2026-12-04 a 483's as well, so a tail end cock opened for the
  continuity check put the whole train into emergency; now each 292's and
  305's accelerator fires by the fall at its own car and sends no front,
  below, "The check from the tail") and moves from car to car at the speed of the distributor it
  reaches: 290 m/s to a 483, 190 m/s to a 292 or a 305 (Крылов, table 9
  and §31; 280 m/s for every car until 2026-12-04); the flow model alone
  would carry it faster than sound. Since 2026-11-13 a 292's accelerator
  vents its pipe for 3 s (through an 11 mm orifice since 2026-12-09;
  before, 60 1/s × the car's pipe volume × its pressure, scores of times
  as much: VI emptied a passenger train's pipe in a second; narrower than
  11 mm the check from the tail stopped short of the head) after the car goes into emergency and only then
  carries the front on; the car stays in emergency (its distributor full
  on) until its pipe is above 3.5 atm and rising. Before, the accelerators
  vented until then and the front was sent again from every car still in
  emergency, so after VI the pipe never charged again (the driver's relay
  could not beat them). A 483 has no accelerator: since 2026-12-04 it
  takes 0.5 atm off its pipe at 5 atm/s (its additional discharge,
  Асадченко 0.05 MPa) and carries the front on as the others.
  Since 2026-12-05 a front passes each car once, and a car leaves
  emergency only once its accelerator has closed (3 s, a 483's too) and
  its pipe is above 3.5 atm and rising (testers: after a coupling a
  2ТЭ116 with 33 wagons of 483s held its pipe at 3.5-3.7 atm in II, every
  wagon in emergency and braked, the main reservoir run down: a 483's pipe
  filled again from its neighbours right after its discharge, it left
  emergency, and a neighbour's accelerator still open sent it the same
  front again, back and forth along the train; that front sent again and
  again was also what took a train of 483s down in VI).
  A cab's emergency (VI, the ЭПК, a stop valve, a DLL's vent) starts a
  front as it opens, not again while it holds: an ЭПК tripped and held in
  the other section's cab (a КЛУБ left on there; its valve off the pipe,
  it vents nothing) sent a new front each time that section had left
  emergency, and the tail's pipe stayed at 2-3 atm in II (testers
  2026-12-05: on the move the train went into emergency by itself and
  held). The game's log and the brake log name each front's car and
  cause («волна экстренного от вагона …»).
- **An open end cock** (2026-12-04, testers' note: a cock opened at the
  trailing section of a 2-section locomotive emptied the leading one's
  pipe with it in a tenth of a second): the 190's bore as an orifice, 33 mm
  with a discharge coefficient of 0.7, choked while the pipe stands above
  0.89 atm (0.74 m³·atm/s at 5.3 atm, 0.89 kg/s) and subcritical below,
  instead of 60 1/s × the car's pipe volume × its pressure (five times as
  much on a 15 m car). With the pipe's turbulent friction and the relay's
  feed of 250 l·atm/s: the trailing section of an engine (a wagon behind
  it in `tests/train_test.cpp`) falls to 1.2 in 0.8 s and holds 1.1, the
  leading one stays at 2.8 (the testers: 0.15–1.5 in 0.3–0.8 s and
  2.5–3.8 in 1.5–3.5 s); with 60 cars the fall comes on from the tail:
  after a second the head is still at 5.0 and the tail below 1.
- **Т07, the pipe's continuity check** (testers' note 2026-12-04;
  Инструкция 808-2022 ПКБ ЦВ, приложение К): the train charged, the
  driver's valve in II, the last car's end cock opened for 8–10 s and shut
  (the Train window's button or the car menu, 10 s since 2026-12-05, the
  testers': at 7 s the head's fall hardly showed; 7 s from 2026-12-04, the
  testers' 5–7 s then). It is no emergency of
  the whole train: the tail's pipe empties, the fall comes on towards the
  head, and each 483 brakes by its own pipe, its additional discharge
  carrying the brake wave as in a service application; the 394 keeps
  feeding, so the head's gauge moves much less than the tail's. Measured
  with `openrts-train-check --charge … --realistic` (ВЛ80с, gondolas, the
  freight locomotives' 483 from the stock pack; the cock open 10 s; the
  395's relay as stiff as since the evening of 2026-12-05, below):

  | Wagons | Head's pipe as the cock shuts | Its lowest | Wagons braked (ТЦ > 0.3) | Every cylinder below 0.4 again, from the opening |
  |---|---|---|---|---|
  | 15 | −0.50 atm | 0.50 atm (10.5 s) | 15 | 31 s |
  | 30 | −0.35 atm | 0.36 atm (11.7 s) | 30 | 39 s |
  | 60 | −0.19 atm | 0.27 atm (2.3 s, for a moment) | 60 | 48 s |
  | 100 | −0.09 atm | 0.28 atm (3.7 s, for a moment) | 96 (100 after it) | 64 s |

  The head's needle stands at what the open cock's outflow and the 395's
  relay bring it to: the relay feeds the pipe by its fall below the УР
  (`relay_gain` in `realistic_air.cpp`, m³/(s·atm)). On a long train the
  lowest, for a few tenths of a second, is the locomotive's own 483
  starting its application with the additional discharge as the wave
  reaches it. Testers 2026-12-05 (ВЛ80с, 60 wagons, the cock 7 s): the
  needle went about 0.1 down; it should fall 0.22–0.23 and stay there
  while the cock is open, and the 418 did not light. The relay was then
  stiffer (0.40, till the evening of 2026-12-05): 60 wagons' head stood
  0.12 down as the cock shut after 10 s, 15 wagons' 0.32, 100 wagons'
  0.06, and 3 to 13 wagons at the head did not brake. At 0.25 the 60
  wagons' head is 0.17 down after 7 s and 0.19–0.20 after 10 s (0.27 if
  the cock is left open half a minute: the fall comes on to the head
  over seconds as the pipe's friction lets it), the whole train brakes,
  and the locomotive's 483 starts (its 418 lights) the surer. The rest
  moves by a few per cent (60 wagons, `--charge`): a service step's last
  wagon brakes at 4.0 s (3.8), full service fills the last one to 90 %
  in 24.0 s (22.7), II releases it in 37.5 s (37.3), the tail charges
  to 4.5 in 322 s (306); the head's pipe from empty to 4.5 in 14 s, not
  2. (2026-12-04's table, the cock 7 s, gave the moment's lowest:
  0.20–0.25 for 30 to 100 wagons.)

  In each the 418 of both sections lights: their 483s (the freight
  locomotives' from the stock pack; without it, `--mount` the pack's
  folder, the ВЛ80с has a 292 and no 418) start an application with the
  additional discharge while their ДТЦ is shut. Each section's 418 holds
  until its own ДТЦ opens (`CarState::sensor418`); the lamp ТМ in the
  working cab lights by any section's (since 2026-12-05; until then by
  its own section's alone, testers: not lit on a ВЛ80с's Т07). It needs
  openRTS's cab brakes and the cab's 418 switched on. The working cab's
  418 unpowered (its switch off, the key reverser at "0", the control
  circuits off) drops every section's with its own
  (`EngineDemands::sensor418_off`): until 2026-12-07 the lamp went out at
  "0" and lit again in the working position from the other section's
  (testers: the ВЛ82М, ВЛ80, ВЛ85, 2ТЭ10, 2ТЭ116).

  Until 2026-12-04 every wagon went into emergency, the head's pipe fell
  by 1.4 atm and the train was not released in 5 minutes. Osipov's
  0.01–0.02 MPa at the head is a guide, not a norm (the note); how many
  wagons brake no norm gives, it comes of the pipe at each.
- **The check from the tail of a passenger train** (testers' note
  2026-12-06; Инструкция 808-2022 ПКБ ЦВ, приложение К, the full test of
  a passenger train's brakes): the train charged, the last car's end cock
  opened. The instruction asks for air passing to the tail and at least
  two emergency accelerators fired at the head and two at the tail; it
  sets no head pressure and no time. Since then each 292's (and 305's)
  accelerator fires by the fall of the pipe at its own car (Мартынов on
  the 242: faster than 0.8 kgf/cm² a second):
  - its accelerator chamber follows the pipe through the 0.4 mm port
    (τ 0.6 s); once the pipe is 0.5 atm below it (about 0.8 atm/s) and
    under 4.5 atm, the accelerator opens and the car goes into emergency
    (the brake log: «ускоритель экстренного: у его вагона ТМ быстро
    падала»);
  - it closes by itself once the chamber is within 0.1 atm of the pipe,
    after 0.5 s at least and 10 s at most, and sends no forced front of
    its own (a VI's or an ЭПК's front moves as above);
  - not at an engine whose driver's valve works the pipe: after I the
    valve lets an overcharge out fast there. The 4.5 atm for the same
    reason: a ВЛ10's sections let an overcharge out from 8.7 to 5.1 in a
    second and went into emergency (`tests/data/vl10_compressor_dc.script`);
  - not by its own car's quick service: a 292 draws its КДР
    (0.02-0.025 MPa, Крылов §31) as its service application starts, and
    the chamber goes down with it. Until 2026-12-09 every 292 of a
    passenger train drew it at once, the chamber took that for a fast
    fall, and a service step of 0.5 atm or deeper put the train into
    emergency from the tail (testers: a 2ТЭ10М with 19 passenger cars;
    `test_passenger_service_steps`). The neighbours' draws still come
    along the pipe.

  The fall comes on from the tail: on 17 cars with 292s
  (`tests/train_test.cpp`) the last car fires first, 16 of 17 fire, 3
  among the first four and 4 among the last four; the cock shut, the
  accelerators close and the train charges again. With an end of the
  train's pipe open, the game's log sums the firings 3 s after the last
  («тормоза: ускорители экстренного сработали … продувка с хвоста
  пройдена»: two or more among the first four cars and among the last
  four; else «не пройдена»).
- **Distributor switches** (2026-11-12), set per car in the car menu at a
  bogie (Num3 outside), only with the realistic air; the item's label says
  the position. `CarState::distributor`, `Train::set_distributor_modes`:
  - 483 load mode: empty / medium / loaded (full ТЦ 1.5 / 3.0 / 3.8). Until
    a hand sets it, it is chosen by the car's mass as before;
  - 483 flat / mountain: mountain releases in steps (the ТЦ comes down to
    what the pipe's shortfall below РК gives; a rise under 0.03 releases
    nothing) and the РК charges from the ЗК without hole 21 (slower);
  - 292 plug (the 305's pneumatic part too): К — fill 0.5, release 0.35,
    emergency fill 0.5 atm/s (release 9–12 s, emergency to 3.5 in 6–9 s);
    Д — 0.25 / 0.16 / 0.25 (19–24 s, 12–16 s; the slower service fill is
    PROBABLE); УВ — as Д, and the car's accelerator does not vent the pipe
    (the front still passes on). A Luau distributor gets them as `c.load`,
    `c.mountain`, `c.plug` (`docs/scripting.md`).
- **Freight cars' auto mode 265А-1** (2026-12-03, testers' specification
  after 732-ЦВ-ЦЛ, the 2023 edition, and Асадченко, 2006, § 6.2;
  `simulation/auto_mode.hpp`, `TrainSettings::freight_auto_mode`). One
  brake setting, "Freight cars: auto mode 265А-1, composite shoes", with
  the realistic air only; on unless turned off (since 2026-12-03, asked
  by the developer and testers: a player who runs into trouble with it
  turns it off; the server's trains run without it). With it on:
  - every freight car with the built-in 483 (not one in Luau) has it on
    its medium mode behind an auto mode; the car menu's load mode item
    becomes "Distributor: medium mode, auto mode 265А-1 (show the load)",
    which tells the car's load, tare, gross and its ТЦ at full service;
  - every freight car brakes on composite shoes, whatever its
    `ORTSBrakeShoeType` or the consist gives (`Train::brake_shoe`; the car
    menu's shoe item says so); with the setting off its own are back;
  - the load u = (mass − tare) / (gross − tare), within 0..1 (not mass /
    gross: an empty car's tare is no load). The tare and the gross: Open
    Rails's `WagonEmptyWeight` and `FreightWeightWhenFull` (gross = tare +
    it) where a file gives them; else the tare is the file's mass, at most
    6.5 t an axle, and the gross 23.5 t an axle or the mass if heavier (RTS
    content has an empty car and a loaded one each a file of its own: the
    empty one's mass is its tare, the loaded one's its gross). Axles:
    NumWheels / 2 from 8, NumWheels below 8 (files that count the axles: a
    95 t car with 4), 4 without it. None of the MaDaDev install's 6161
    freight cars has the Open Rails keys;
  - the ТЦ at full service by the load: 0.135 MPa empty (0.12–0.16 with a
    tare up to 27 t; 27–32 t 0.16, 32–36 t 0.19, 36–45 t 0.22, the middle of
    732-ЦВ-ЦЛ's ranges), 0.29 at 50 %, 0.32 from 60 % (0.30–0.34 with the
    483's 295М chamber), linear between. The 50 and 60 % points are the
    specification's calibration points, not norms;
  - the 483 fills the auto mode's control line (1.5 l) as it would its
    cylinder, to 0.32 MPa at full service. The auto mode's relay fills the
    ТЦ from the ЗР to the line's share of the load's pressure, its valves
    open the wider the further the ТЦ is from that (at most 1 atm/s, ahead
    of the 483) and shut at it: lap, where a leak is filled again while the
    483 holds the line. As the 483 releases, the relay lets the ТЦ out,
    step by step in the mountain mode. Not a factor on the 483's pressure:
    a regulator with the ТЦ's pressure as its feedback. A band to stand in
    lap within (0.02 atm, as the 483's own) left the ТЦ that much short and
    as much in a released car;
  - the damper: the load the relay is set to follows the car's at a steady
    pace, the whole way in 30 s (20–40 s through its 0.4 mm orifice), so a
    change of the load reaches the ТЦ slowly and without overshoot; a train
    put down starts at its load. The spring's first jump of the ТЦ is not
    modelled (the sources give no figure);
  - the brake force: the content's `MaxBrakeForce` is taken at the full
    service ТЦ of the load its file's mass gives, as `brake_force_pressure`
    does for the load modes, so every service step brakes a car with the
    force it had without the auto mode (the brake pressing stays);
    `ORTSBrakeForce` stays the force at the content's full cylinder;
  - measured (`train_test`): full service fills empty wagons' ТЦ to 0.134
    MPa, half loaded ones' to 0.288, loaded ones' to 0.318 (the 483's lap
    0.02 atm short of 0.32); without it loaded ones' 0.371. The ВЛ10к with
    60 MaDaDev gondolas (`openrts-train-check <root> --charge 60 ...
    --realistic --auto-mode`): loaded (93.1 t) full service 0.315 MPa
    (0.367 without), to 90 % in 18.7 s at the head and 22.4 s at the tail
    (18.6 and 22.2 without), released by II in 32–37 s; empty (23.3 t)
    0.133 MPa, released in 26–31 s.
- **Choosing a car's distributor** (2026-11-16). RTS and MSTS content says
  nothing of it: a multiple unit's cars are `Type ( Engine )` like a
  locomotive's, the trailer cars often `.eng` too, and freight locomotives
  (2ТЭ10, ВЛ10к, 2ЭС4к) carry the EP flag. openRTS's stock rules give
  freight locomotives (ВЛ10, ВЛ80, ВЛ85, 2ЭС4к, 2ТЭ10, М62, ТЭМ2, ЧМЭ3, ...
  by the folder's or file's name; not the 2ТЭ10УТ, the ВЛ60ПК) the 483
  (testers 2026-11-20: "so it should have been from the start";
  `packs/stock/freight_locomotives.luau`, `docs/scripting.md`); their EP
  flag stays: the locomotive feeds the train's ЭПТ line and its 395
  works it, its own cylinder answers the pipe through the 483 (an ЭВР 305
  sits on a 292). A 394 does not work it (the 2ТЭ10М's «Тормоз поезда
  усл. 394»: no controller; since 2026-12-13, "openRTS's valve over
  Brakes.dll" below). In VЭ a light 2ТЭ10 with the ЭПТ on brakes only as far
  as the slow fall of the pipe takes its 483 (about 0.5); Brakes.dll fills
  its cylinder by the ЭПТ too, which a 2ТЭ10М's brake scheme (483 alone)
  does not have; kept so (2026-12-02, after testers asked for RTS's way).
  A player chooses it in the car menu at a bogie, with the
  realistic air, three lines since 2026-11-20 (the player's wish):
  "Distributor: 483, freight, by the car's type (switch to 292, passenger,
  kept in a mod)"; with a 292 "EP brake: none / EVR 305-000 / EVR 305-001
  (multiple units)" stepping round; on a locomotive "418 sensor (openRTS
  brakes): fitted, as the 483 gives (take it off, kept in a mod)" (with a
  292 none; `ORTSBrakeSensor418 ( 0 | 1 )` in the companion; the 418 in
  docs/brakes-dll-replacement.md). Back from 483 the car gets its type's
  292 or 305 again. The choice is the car's type's (its `.wag` /
  `.eng`; "by the car's type" is the file's or the stock rules', the ЭД4М's
  305-001): every car of that type changes at once, and it is written to the
  edits mod (`MODS_OPENRTS/openrts_edits`, the inspector's; openrts.ini's
  [Mods] gets it) as the file's openRTS companion
  `TRAINS/TRAINSET/<folder>/<name>.wag.openrts`:
  ```
  Wagon (
  	ORTSBrakeDistributor ( "305-001" )
  )
  ```
  `formats::load_wagon` merges it as RTS merges a `.rtswag`, over it, so the
  content's own files are not touched; the type's own choice takes the line
  out (and the file when nothing is left). An author names one the same
  way in the file: `ORTSBrakeDistributor ( "483" | "292" | "305-000" |
  "305-001" )`, the built-in ones; any other value is a Luau file
  (`docs/scripting.md`), which a built-in one named over it replaces.
  A mod's companions can be shared as a mod: one for a route's multiple
  units, say.
- **Driver's valve 395:** the pipe follows the УР through the relay
  (400 l/(s·atm), 250 l·atm/s feed, 80 vent; 20 / 50 / 20 until
  2026-11-13, the feed 150 until 2026-12-04: with the pipe's turbulent
  friction it holds the leading section at 2.8 with the trailing one's end
  cock open), fed from the main reservoir. VI vents through an orifice
  of 12 mm (113 mm², the flow by the absolute pressure as an open end
  cock's, below); until 2026-12-09 50 l/(s·atm), and with the 292s'
  accelerators an ЭД4М's pipe fell from 4.6 to 0.15 in a second
  (testers: 5 to 1 in at most 3 s, the 395's check). Now 5 to 1 at the
  head in 1.6 s on an 8-car ЭД4М, 1.8 s with a ЧС7 and 12 coaches; a
  60-wagon freight train (483s) after 40 s of VI 1.0 atm at the head and
  1.6 at the tail (was 0.1 and 0.9), its cylinders full all the same. The
  keyboard controller drops RTS's forced overcharge in II and its
  stabiliser removes an overcharge at 0.12 atm/min. In I the main
  reservoir also feeds the pipe straight through the wide channel, past
  the relay: an orifice of 200 mm² (16 mm), the flow by the two absolute
  pressures (testers' note 2026-12-09; 130 l/(s·atm), at most 130
  l·atm/s until then, 80 / 80 until 2026-11-26, 160 / 160 until
  2026-12-04), till the two stand equal; the relay opens after the space
  over the equalising piston, at the main reservoir's pressure in I
  (after the УР until 2026-12-09), and lets nothing out: the pipe at the engine runs ahead of the УР, the
  faster the shorter the train (testers 2026-11-19: on the ЭП1 and the
  ЭД4М it rose with the УР; v0.28.1's 600 / 500 made it leap to the main
  reservoir even with 60 cars). Until 2026-12-06, after 2 s of I: 7 cars'
  pipe 1.8 atm over the УР, 10 cars' 1.4, 60 cars' 1.4.
  A push in I (testers' note 2026-12-06 on the 394): while I is held the
  pipe at the engine rises over where it stood by at most the note's
  table, by the length of pipe joined to the engine and the time held
  (1 s: 0.270 MPa at 50 m, 0.142 at 100, 0.095 at 150, 0.083 from 200;
  2 s: 0.270 at 50 and 100, 0.190 at 150, 0.142 at 200, 0.114 at 250,
  0.095 at 300, 0.083 from 350; linear between). The table is for a main
  reservoir at 0.80 MPa over a pipe at 0.53, so the rise is taken in
  proportion to this main reservoir's lead over the pipe
  (`direct_rise_mpa` in `realistic_air.cpp`). The 1 s figure is reached
  in a second, from nothing (2026-12-18; before, in half a second: the
  needle leapt). Held past 1 s, the pipe at the engine runs the 2 s
  figure's lead ahead of the УР, the lead shrinking in proportion as the
  УР nears the main reservoir, none there (testers 2026-12-18, a working
  driver's rule), the table's 1–2 s rise the least; its limit's pace eases
  from the first second's to 0.25 atm/s (`direct_cap_rate`, over 0.5 s,
  `direct_ease`). Until 2026-12-20 this began at 2 s: a train from 350 m
  (the table's 1 s and 2 s rows alike) stood at the 1 s figure from 1 to
  2 s, a shelf (testers: the pipe rises smoothly; 60 wagons 5.74 from 1
  to 2 s, now 5.74, 5.98 at 1.5 s, 6.06 at 2 s, then about 0.15 atm/s
  with the УР). Moved from I to II (the УР held, the relay
  feeding), the pipe at the engine falls from where I left it at most 0.6
  atm/s (`direct_fall_rate`; 0.4 until 2026-12-20, testers: half as fast
  again) till the УР's: the space over the
  equalising piston, filled from the main reservoir in I, lets its air
  into the УР through the 1.6 mm hole and the relay holds the pipe by it,
  both ways: it feeds the pipe up to that falling limit and lets it down
  along it, its exhaust wide open (2026-12-28). Within 0.5 atm of the УР
  the fall eases (`direct_fall_ease`, 0.8 s), and the УР going down in II
  after a braking (the space and the УР evening out) no longer ends it.
  Until then the relay let nothing out before the limit reached the УР: a
  long train's pipe went down by its tail drawing on it, a short one's
  stood (testers, an ЭД2Т of 6 cars, I for 1 s from 4.6: 5.93, then 5.66 to
  5.85 for 1.9 s, then 0.3 at once; now 5.93 to 4.96 in 1.9 s, no stand,
  no step).
  The tester's 2ТЭ116 and 54 loaded gondolas (781 m, condition 6), I
  after a 0.7 step: the head's pipe +1.06 in 1 s, then 5.60 at 3 s, 6.32
  at 6 s (the УР 5.79), 7.06 at 11 s; in II from 6.32 down 0.4 atm/s to
  5.60 in 2 s (before: +1.06 in half a second, held there till 4.5 s,
  then up at 0.48 atm/s, 6.01 at 6 s; in II down to 5.59 in half a
  second; testers: both by half too fast). Until 2026-12-18 the 2 s
  figure held till the wave was back from the tail (2L / 343 m/s), then
  the limit rose at 0.5 atm/s; until 2026-12-13 at 2 atm/s, and the pipe
  at the engine leapt to the main reservoir (testers: a ТЭП70 and 13
  coaches stood at 6.1 for 2 s, then reached 7.8 in a second). Measured
  from 5.0 atm
  (`tests/train_test.cpp`): 2 wagons (60 m, main reservoir 8.7) up to
  the main reservoir in 1 s (+2.7 in 1 s until 2026-12-09); 10 wagons
  (220 m, 8.7) +1.2 / +1.7; 60 wagons (1220 m, 7.7) +0.85 at 1 s and at
  2 s. The table is for a charged pipe (2026-12-09, testers: from empty I
  charged slower than II, whose relay goes by the 394's peak at once):
  from a nearly empty pipe the share is the two's absolute ratio over the
  table's (0.90 / 0.63 MPa) where that is more (the air goes in choked,
  the light air at the head spreads slower), and the limit never holds
  the pipe under where II's relay would take it now (the valve tells its
  II УР in I: the space over the piston as in II). An 8-car ЭД4М from
  0 with openRTS's cab brakes: the head to 5 atm in 0.45 s in I, 1.7 s in
  II; the tail in 2.65 and 3.4 s (I was up to 0.3 atm under II before).
  Every valve: the keyboard's, openRTS's valve for a DLL and openRTS's cab
  brakes.
- **Main reservoir:** the real volume (`AirBrakesMainResVolume` in litres
  when above 100, else cubic feet: the install has 1 .. 84 ft³ and 175 ..
  2020 l; at a border of 50 the ВЛ80Т's 66 ft³ read as 66 l and its
  compressors cycled every few seconds) and the delivery
  `ORTSCompressorCapacity ( m³ of free air a minute )` gives (the .eng, a
  companion, the stock rules: the multiple units' 0.37, an ЭД4М's head car
  7 to 8 atm in 55 s, testers 2026-11-17; before, a КТ-6 everywhere took it
  there in 4 s). Without one, by the kind of engine: an electric multiple
  unit's car (an electric engine with seats, `PassengerCapacity`) an
  ЭК-7В's 0.37 m³/min as the stock rules give, any other (a locomotive, a
  diesel train's car) a КТ-6's 5.3 (0.088 m³·atm/s). Until
  2026-12-17 every engine without one had the КТ-6: a multiple unit the
  stock rules did not reach (a program without its `PACKS`, a series they
  do not name, the ЭП2Д) filled its 1 ft³ cars at 3 atm/s and a cold
  ЭД4М's train from 0 to 8 atm in 40 s (testers: "3 атм за пол секунды").
  Its governor is the .eng's: `AirBrakesCompressorRestartPressure` cut-in,
  `AirBrakesMainMaxAirPressure` cut-out (psi unless the value names bar,
  kPa or inHg); 7.5 / 9.0 atm when not given or not sensible. A new
  engine's reservoir starts at the cut-out. Until 2026-11-16 every engine
  ran 7.5–9.0 (a ЭД4М, 6.5–8.0 in life, testers). The installation's
  files mostly give 105–130 psi (7.1–8.8 atm), MaDaDev's ЭД4М too:
  openRTS's stock rule `multiple_units.luau` (the pack `openrts-stock`,
  `docs/scripting.md`, "Stock rules") gives the multiple units (ЭД2Т,
  ЭД4М, ЭД9, ЭР1, ЭР2, ЭР9, ЭТ2 by their series in the folder's name)
  6.5–8.0 and, with the ЭПТ, the ЭВР 305-001; a companion
  (`<name>.eng.openrts`) giving the two keys wins over it. Checked
  (`openrts-train-check --dll`, MaDaDev's ЭД4М, realistic air): cold the
  reservoirs stay at 0; the pantographs up, the 4-car train's take some
  0.013 atm/s, 0 to 8 atm in about 10 minutes (40 s before 2026-12-17);
  the 12-car's, its trailer cars' compressors too, 0.04 atm/s.
  **A cold start** (TrainState 0, the Train window's "cold") leaves the
  main reservoirs empty: a DLL's Init fills them if it means to (the ЭД4М's
  leaves them empty cold and sets 8.0 running), openRTS no longer puts 8.5
  back where Init left 0 (testers, 2026-11-16). openRTS's compressors (the
  realistic air with DLLs) wait until a DLL has power: a pantograph up, a
  diesel running, its own compressor on or traction. Started cold with the
  pipe empty, the ЗР and the РК are empty too and the cylinders released:
  Init leaves the ЗР as it was given (5), and until 2026-12-07 the
  distributors braked from it (testers: the cold ЭП2К's cylinders filled
  to 4 atm, its pipe and main reservoir empty).
  Twin-pipe stock (`Air_twin_pipe`) has its feed pipe: the engines' main
  reservoirs along the cars whose second pipe is coupled are one volume (a
  multiple unit's compressors on its motor cars feed its cab's valve).

#### The driver's valve

`simulation/driver_valve.hpp`: the 395 as a module of its own
(`step_valve_395`), which the keyboard controller works, and the boundary
between a valve and the air. A valve gives the air model its УР (the relay
holds the pipe at it), an emergency opening at the engine (VI, an ЭПК, a
stop valve), the ЭПТ demand, the independent brake's target and the
release of the engine's own brake (`EngineDemands::equalising`,
`emergency`, `ep_value`, `independent_brake`, `release_train_brake`). The
RTS model takes its pipe rate instead. Positions I, II, III, IV, VЭ, V, VI
are a cab control's states 0..6. VЭ without the ЭПТ is a lap without feed
(the ЭР9Т), or with `slow_service` a Va: the УР down 0.03 atm/s, as
Brakes.dll's. In III (lap without feed) the realistic air's relay may let
the pipe out but not feed it (`ValveOutput::feed`, `EngineDemands::pipe_feed`):
its leaks are not made up, as IV makes them up. Until 2026-11-18 it held
the pipe in III as in IV, so no leak showed there.

#### Realistic air with DLL locomotives

openRTS (2026-11-22, `viewer::apply_settings_defaults`): once per player, on
the first run of this version, the brakes are set to the "realistic
(openRTS)" preset with openRTS's brakes and КЛУБ and without Brakes.dll
where all of it is openRTS's, over what was remembered (the
`defaults_openrts_brakes` mark); later choices are kept.

The brakes' settings are one section in the start menu's Settings page and
the game's Train window (`viewer/src/brake_settings_ui.hpp`, 2026-11-22):
the preset on top ("openRTS", "as in RTS", "my own") with a line of what it
gives, and in the game a line of what the driven train has now (whose
brakes and КЛУБ, whether Brakes.dll is loaded and why it stays,
`trainplugin::brakes_dll_kept_reason`). Under "Details" the settings one
by one, each shown only where it works (those of openRTS's air hidden
without it); "Brakes.dll not loaded" says it takes effect from the next
train, the rest at once. Any change by hand makes the preset "my own",
remembered as `brakes_custom` (twelve figures).

**openRTS's cab brakes over Brakes.dll** (2026-11-18, experimental; the
Train window's "Brakes: Brakes.dll / openRTS" and "Brake numbers: as
Brakes.dll / openRTS (from the books)", remembered as `own_brakes` and
`brake_numbers`, openRTS and the books' numbers by default (before
2026-11-22 Brakes.dll; the numbers "as Brakes.dll" before 2026-12-05,
when every player not on the RTS preset was moved to the books' once,
and the server's own trains too: testers, the УР charged in II in 20 s,
the real valve's 30-40); with the
realistic air and "Trains with DLLs" not as RTS;
`trainplugin::DllAirSetting::own_brakes`,
docs/brakes-dll-replacement.md). openRTS's devices
(`simulation/cab_brakes.hpp`) work the cab's 395 or 130, 254 or 224, 4ВК,
367, combined valve, separating cock, ОТ, ЭТ, stop valves and ЭПТ instead
of MaDaDev's Brakes.dll:
- they give the model the УР, the independent brake's target and the
  ЭПТ's command;
- the cab's Brakes.dll gauges and lamps (`BR_MAN*`, `BR_LAMP*`,
  `BR_VOLT`, `BR_AMP`) show theirs;
- Brakes.dll's other cars of a multiple unit (`BR_MODE` 1) brake by the
  ЭПТ's line, not by their own independent brake;
- a locomotive's other sections (next to the driven car, the cars its DLL
  took: `LocoFlags` 0x10 without 1) take the driven cab's 254, its
  independent brake and its I (the engine's own train brake let off),
  through the sections' lines (2026-11-21, the testers: on the ВЛ10У the
  254 braked and released the first section only, the second braked by
  its distributor alone). Checked on the stand, ВЛ10-127: both sections'
  independent brake alike through VI, II and the buffer;
- the handle's ЭПТ controller is electric, the cocks are pneumatic
  (2026-12-17, testers): with the 367, the separating cock or the combined
  valve shut (the ЭД4М's and ЭД2Т's «Кран НМ» and «Кран ТМ», either or
  both) the valve is off the pipe, but its handle still applies, holds
  and releases the ЭПТ, and each car's 305 fills its cylinder from its
  own ЗР (nothing refills it while the pipe is cut off). Until then a
  valve cut off commanded no ЭПТ: the lamps П and Т lit and the cylinders
  released. And VI applies the ЭПТ as V does, the pipe vented besides;
  an emergency not of the handle's VI (the ЭПК, ЭТ, a stop valve, the
  combined valve's, the train's DLL's, a 394's VI) takes the ЭПТ's demand
  away as before. Until then VI took it away too (Brakes.dll's EPTValue
  −1) and the ЭПТ added nothing in VI (testers). Test
  `openrts.content.dll_ed4m_ept_cocks`;
- the ЭПТ's apply and release sounds (134, 122 on Brakes.sms) go by the
  air in the driven car's cylinder (2026-12-21, testers: the ЭР9Т from
  cold, the pipe, the ЗР and the cylinders empty, the cocks and the 367
  shut, sounded them at every move of the handle; RTS's does not): the
  apply while the ЭПТ applies and the cylinder fills, the release once the
  ЭПТ lets go of a level it had, for as long as the cylinder empties. With
  no air in the ЗР nothing sounds, whatever the ЭПТ is commanded; with air
  they come as before, the release lasting until the cylinder is let out
  (the realistic air's 305 lets it out slower than the ЭПТ's level falls).
  Since 2026-12-23 an engine with an ЭВР 305 (the realistic air) has them
  go by its working chamber, not its cylinder (testers, the ЭП2К: the
  cylinder let off by the ОТ button under the ЭПТ silenced the hiss while
  the train went on braking): the chamber fills from the ЗР and lets out
  whatever the cylinder is let off to (the ОТ button, the 254's I); with
  no air in the ЗР it stays empty, still silent. Without an ЭВР, by the
  cylinder as before (`CabBrakeAir::ep_chamber`, `EngineInputs::ep_chamber`).
  Test `openrts.cab_brakes` (`ept_sounds_by_air`);
- the blocking device 367 (2026-12-23, testers: on the ВЛ10 without
  Brakes.dll its key turned with the pipe charged, and its 254 braked and
  released with the lock off; RTS's does neither). Its key turns only with
  at most 0.2 atm in the brake pipe at the car and no other cab's key in
  (`trainplugin::brake_lock_refuses`), as Brakes.dll's lock in RTS and as
  the real 367M's locking piston (Крылов 1983, §28, p. 117: the handle
  comes off only after a braking with the pipe fully vented by the
  driver's valve). Not on an engine with a separating cock
  (`BR_RAZOBSHK`): its «Кран НМ» stands in the 367's place (the ЭД4М, the
  ЭД2Т, the ЧС7) and turns freely. Where Brakes.dll is loaded its own lock
  works as before. Off, the 367 shuts its three valves: the driver's valve
  off the main reservoir's line and off the pipe, and the independent brake
  valve's (254, 224, 4ВК) line to the cylinders, which keep what they had
  whatever its handle does (the independent brake's target held). A «Кран
  НМ» in its place shuts the driver's valve's feed only, its 254 working on.
  The valve's УР still goes down in VЭ, V and VI with the 367 off or the
  cocks shut: the 395 lets it out through its own ports (Крылов 1983,
  pp. 101–102), and neither the 367's valves nor the cocks stand on the
  УР's pipe; nothing refills it. Tests `openrts.dll_air`,
  `openrts.cab_brakes`.

Brakes.dll goes on running for the КЛУБ, the ЭПК, its springs and sounds:
its ЭПК's trip (`var + 8` `0x01000000`, protocol 16's `AuxExchange::flags`)
opens the pipe, and the train's DLL's
requests (`var + 32` before Brakes.dll's `Run`: the ЭПТ's hold and apply,
the handle taken as IV, the УР kept; protocol 14's `AuxExchange`) reach
openRTS's devices. A locomotive whose Brakes.dll has a parameter openRTS
does not know (a 334, a custom 292, the ЭП2Д's ППТ, `BR_KID`, the ВЛ82м's
`BR_OTID` without its cab) keeps Brakes.dll; the Train window says which.
`openrts-train-check --dll ... --brakes openrts [--numbers books]` runs
them in the harness.

**openRTS's КЛУБ-У over Brakes.dll** (2026-11-19, experimental; the Train
window's "КЛУБ: Brakes.dll / openRTS", remembered as `own_klub`, openRTS
by default (before 2026-11-22 Brakes.dll); with the realistic air and "Trains with DLLs" not as RTS;
`LegacyConsist::set_own_klub`, docs/brakes-dll-replacement.md step 3).
openRTS's КЛУБ (`simulation/klub.hpp`, `klub_screen.hpp`) behaves as
Brakes.dll's does, set against it run by run:
- **Brakes.dll's КЛУБ is switched off.** On the player's train's cars
  whose Brakes.dll has one (`PB_SETUP` 2) and one cab, the host gives
  Brakes.dll a `PB_SETUP` without 2 (protocol 15's `AuxParameterSet`).
  Brakes.dll's brakes, САУТ and ТСКБМ go on.
- **What openRTS's КЛУБ works:**
  - it takes the keys (`KLUB_B*ID`), the РБ, the ЭПК key and the power;
  - its ЭПК and КОН open the pipe;
  - it draws the screen (`KLUB_DBIL`) and the ALSN's lights and lamps;
  - its beeps and whistle go on Brakes.sms.
- **A tone when the permitted speed rises** (2026-12-17, testers: the real
  КЛУБ-У and the БЛОК give one; Brakes.dll's only at a rising limit taken
  after the train's length, so RTS had none either): the КЛУБ's notice
  tone (3198 on Brakes.sms, the БЛОК's 3196, as the cabs' own .sms name
  them too), once the permitted speed on the screen has risen 2 km/h,
  taken at its redraws. One a rise: a limit lifted, a better aspect, the
  curve's target passed, САУТ's speed climbing 10 km/h a second (redraws
  in a row each higher are one rise). None during the start (its 20 s
  test), at the first redraw with the ЭПК key in (no speed shown before),
  for the curve's metres (1 km/h now and then, rolling back), nor where
  another tone of the КЛУБ or a key of it came within the second before:
  a better aspect and a rising limit taken have their own tone, a mode, a
  speed or a track entered the key's. Brakes.dll's rules (the shadow
  against its golden runs, `klub_real_rules()`) give none
  (`KlubState::rise_shown`).
- **No codes behind cars, in the shunting mode and in double traction**
  (2026-12-17, testers: an engine shunted up to a train standing at a red,
  coupled to its last car, showed КЖ in the train mode, and the БЛОК would
  not take double traction on it). The ALSN code runs from the signal's
  end of the block towards the train and the first wheels it meets shunt
  it, so an engine with cars ahead of it (not the train's leading vehicle
  as the driver's cab faces: a second engine, one in the middle of a
  joined train, one pushing cars) gets none from any signal: Б, or К right
  after a КЖ, as without codes anywhere. It no longer keeps a КЖ "until
  the red is passed" there (that rule is for the leading cab). In the
  shunting mode and in double traction (РДТ, the "П" blinking) the real
  КЛУБ-У and БЛОК take no codes at all: Б, and the КЖ taken before is
  forgotten, so the train mode after them starts on Б. Double traction is
  the МП with the РБ held, standing, from the train mode or (the real
  devices' way for a second engine coupled up in it) from the shunting
  mode; never on КЖ or К (К799, or the ВК with the РБ, gives Б first).
  Brakes.dll's rules (the shadow, `klub_real_rules()`): codes in every
  mode, the КЖ kept, double traction from the train mode on any aspect.
  Not coupled either: another train standing between the engine and a
  signal (on the way its switches are set) shunts that signal's code
  before it, so openRTS's КЛУБ-У and БЛОК take no code from any signal
  beyond the nearest car of another train, whichever mode (2026-12-17,
  testers: on a track a train occupied in front of the coding signal the
  КЛУБ took its codes; `SignalSystem::other_train`, the КЛУБ's signal
  flag 0x10). The same for the cabs with a speed recorder on openRTS's
  own ALSN (without Brakes.dll; 2026-12-25, testers: a ВЛ60ПК before the
  cars it was to couple to showed КЖ): Б behind the cars, К after КЖ, as
  wherever there are no codes (`LegacyConsist::recorder_after`, test
  `openrts.content.recorder_cars_ahead_own`). The DLLs' ALSN arrays are
  given as before.
  A shunting signal gives no codes on those cabs either (2026-12-25,
  testers: the КЛУБ, the speed recorder and the КПД on one principle):
  Б before a closed one, КЖ only for a train come in the train order (a З
  or Ж taken since the ЭПК key was turned on). A shunting signal is told by
  its lamps (`simulation::shunting_signal`, docs/brakes-dll-replacement.md;
  test `openrts.content.recorder_shunting_own`).
- **The signal beyond the yellow one is taken as closed** (2026-12-21,
  testers: the КЛУБ does not see past its target; before, since
  2026-12-17, openRTS looked at that signal's real aspect, for a short
  block past a yellow). On Ж in the ЭК mode the train signal beyond the
  target (yellow) one is taken as closed whatever it shows: also two
  yellows with the top one blinking, the next signal open, code Ж. In the
  ALSN arrays (RTS's chain holds the next SignalNumClearAhead + 2 train
  signals, three or more on the installed routes) it has its own stop
  curve at the same 0.08 km/h a metre, ending at it as the КЖ's does (10
  km/h at least), and the permitted speed is the lower of the two. Its
  distance is the target's as the КЛУБ has it (the map's in the ЭК mode)
  plus the arrays' metres from the target to it; with openRTS's map the
  target is found in the arrays by its route database unit, and a map
  target the arrays lack (the switches set another way) gives nothing
  beyond. Past a yellow by 750 m or more (60 km/h's metres) it never
  binds, so a long block is as before; at a shorter one the train comes
  to the yellow at the curve's speed (300 m: 24 km/h). On З nothing
  beyond is braked for. Without the ЭК nothing changes: the КЛУБ without
  its map knows no signal's distance (`KLUB_YLSPD` over `KLUB_BLUCH`); nor
  with Brakes.dll's rules (the shadow, `klub_real_rules()`).
  `KlubState::stop_beyond`, `KlubWhy::curve_stop_beyond` ("Ж: торможение
  к светофору за жёлтым (считается закрытым)" in the log and on the tape).
- **К282** (2026-12-21, testers): the driver knows the signal after the
  yellow one is open; К 282 ВВОД on Ж lifts the stop curve to it (on
  other codes it is not taken). It holds until the yellow is passed (the
  target's distance comes back up by more than 5 m; with another code on
  its way, until that one is taken) or the code is no
  longer Ж; then the next signal beyond is taken as closed again. Entered
  with that signal closed after all, the train runs past the yellow onto
  its short block and the КЖ's curve brakes it hard: a violation, as on
  the real КЛУБ-У. The log says "КЛУБ: К282 принята …" and "… больше не
  действует …" (`KlubState::k282`).
- **A signal's speed with its code** (2026-12-28, testers): the target
  speed by the signal ahead (a yellow's 60, a red's 0 and 63 at most) comes
  with its code, after `ALSN_DELAY`, not as soon as the signal is the next
  one; till then the code taken before holds, its speed too
  (`KlubState::accepted_speed`, `code_held`). Past a yellow with its Ж
  still held the signal now ahead is the one beyond the yellow, taken as
  closed as before it (`code_passed`), unless К282 is in force. The metres
  to the signal are the map's at once. САУТ aims at the signal itself as
  ever (`ahead_speed`): it knows it by its track devices.
- **The overspeed's whistle** (2026-12-28, testers): the vigilance request
  an overspeed raised, and the ЭПК's whistle with it, end by themselves at
  the next redraw with the speed not above the permitted one: braked down,
  or the limit lifted (the right track entered). No РБ. A request with
  another cause (the vigilance check, КЖ, К or Б come, ТСКБМ, К257), also
  one joining the overspeed's, waits for the РБ, and an ЭПК that has
  tripped stays so (`KlubState::overspeed_request`).
- **Б after Ж** (2026-12-21, testers): with no code after Ж (Б: a track
  not coded, a white), the signal ahead has a stop curve, open or not. In
  the ЭК mode it is the КЖ's curve to it (0.08 km/h a metre, 10 km/h at
  least, `KlubWhy::curve_white_after_yellow`); without the ЭК it is led as
  at КЖ without the ЭК: 60 km/h at most, 20 towards the end of the
  nominal block section (`KLUB_BLUCH` run since Б came;
  `KlubWhy::white_after_yellow`). Past that signal, still without codes,
  the next one has its curve in turn; any other code ends it. Б after З
  has none. Not in the shunting mode, in double traction, nor where К799
  or К809 rule the white.
- **К280 and the ОТПР key** (2026-12-21, testers): К 280 ВВОД on Б after Ж
  lifts that curve (the driver sees the signal open) until the signal is
  passed or a code comes. The ОТПР key of the КЛУБ's (or БЛОК's) own
  keypad (`KLUB_BSOID`) does the same, with the accepting tone where it is
  taken, and as before it is САУТ's ОТПР too (its curve to 0); the САУТ
  block's ОТПР (`SAUT_OTPID`) is САУТ's alone and enters no К280
  (`KlubKey::departure`, `KlubState::k280`).
- **КЖ without the ЭК at a stand** (2026-12-21, testers): once the train
  has stood at КЖ without the ЭК the permitted speed is 0 until the
  signal opens (another code) or a track number is entered (one the map
  has: the ЭК's curve to the signal; one it has not: КЖ's 60 again). It
  holds if the train moves off without it (a violation). On the move,
  without having stood, it is as before: 60 at most, 20 towards the end of
  the nominal block section. The ВК standing still gives 20
  (`KlubState::kzh_stand`, `KlubWhy::kzh_standing`).
- Not with Brakes.dll's rules (the shadow, `klub_real_rules()`): none of
  the 2026-12-21 and 2026-12-28 rules; Brakes.dll has no К280 nor К282.
- **For the train's DLL** it writes into Brakes.dll's variables what
  Brakes.dll's КЛУБ would leave there (protocol 15's `AuxVarWrite`: `var +
  32` bits 1 and 4, the limits, the target, the permitted speed, the
  timer, the flags).
- **Switched on, it starts afresh:** the track number and the train's
  data are entered again. A saved game keeps its state with the car's DLL
  state.
- **Not yet:**
  - САУТ's permitted speed does not reach it;
  - two-cab engines (the ЭП20) keep Brakes.dll's КЛУБ;
  - `Engine::CurrentMilepost` is not given, so the coordinate shows 0.

`openrts-train-check ... --klub openrts` runs it, `--klub shadow` sets it
against Brakes.dll's step by step.

**The cab's air gauges** (2026-11-17; "Cab gauges show openRTS's air", on
by default, remembered as `gauges_openrts_air`; the Train window and the
launcher's Brakes): with the realistic air the needles MaDaDev's cabs name
`DTM` (the brake pipe), `DTC1` / `DTC2` (the brake cylinders: the higher of
the train brake's and the independent brake's, as Brakes.dll shows them;
until 2026-11-19 the train brake's alone, the needle at 0 with only the
254 applied), `DGR` (the main reservoir; 36 cabs of the 2026-11
install) and, since 2026-11-20, `DURA` (the equalising reservoir: the УР
the driver's valve holds, openRTS's over Brakes.dll or the DLL's taken, as
F5 and the tape have it; 66 of the 72 cabs with a `DTM`; the testers: it
stayed the DLL's and went apart from the pipe) take the car's pressures
from the model, as F5 shows them, instead of the DLL's display
values: its needles lagged (a cylinder long released still falling) and
ran ahead (the pipe leaping at position I) of the model's air (testers).
The DLL's logic is not touched, only what those needles show; every other
gauge stays the DLL's. Off, or with RTS's air: the DLL's needles, as in
RTS.

(2026-11-13; the Train window's "Trains with DLLs", remembered as
`dll_air`; works with the realistic air on, never with Legacy;
`trainplugin::DllAir`, `LegacyConsist::set_air`.) A DLL's valve is made
for RTS's triple valve, so as RTS (the default) the train keeps RTS's air.
The other two choices take the air after the valve from the model:
- **The DLL's valve** (`dll_valve`): the cab driven (LocoFlags 1) gives its
  `Engine::UR` to the model's relay; the DLL's valve, gauges, sounds and
  protections stay its own. Its `TrainPipeRate` counts only as a direct
  vent (VI, the ЭПК, a stop valve) when it is −0.6 atm/s or faster and
  either faster than its own valve would vent (that follows the pipe's
  excess over the DLL's УР about one to one: the excess + 0.3) or with its
  УР falling faster than 0.6 atm/s (its VI). On the ЭД9М's Brakes.dll V is
  −0.23 and the ЭПК about −0.9 with the УР standing at the pipe (its tape of
  2026-11-13). With openRTS's valve over it, its own УР lags after an
  overcharge and it asks to vent the pipe down to it (−0.54 at 0.54 apart
  on the stand): a plain −0.6 threshold took that for an ЭПК in the game
  (the tape of 2026-11-13 10:53). In the driven cab a DLL valve standing cut
  off (its УР below 0.5: the 367 off, a cold start) vents nothing itself,
  so any −0.6 there is a direct vent: the ВЛ80С-1886's ЭПК from a cold
  start went unseen before (2026-11-13). A vent while the ЭПК stands
  tripped (Brakes.dll's var + 8 0x01000000, openRTS's КЛУБ's too) is the
  ЭПК's exhaust (below), not VI.
- **The ЭПК's exhaust** (2026-12-10, testers): a tripped ЭПК (ЭПК-150,
  153А; openRTS's КЛУБ, its КОН, the УКБМ, Brakes.dll's) opens the pipe at
  the engine through an orifice of 26.5 mm while the driver's valve feeds
  on as it stands (`EngineDemands::epk_vent`): against II's relay at its
  most the pipe holds at about 2.25, the train braked; I as II (its wide
  channel feeds nothing then), IV no higher; III, V, VI let it go to
  nothing, and II again brings it back to 2.25 with the ЭПК still open.
  The main reservoir pays for it: a single engine's falls some 2 atm in
  10 s, and with it the pipe. The vent's sound (130) plays while there is
  air in the pipe; the ЭПТ's demand goes as in an emergency. Until then
  the ЭПК vented the pipe as VI does, the valve's feed cut off: 0
  whatever the handle (RTS's air still so). Under the pneumatics of parts
  the ЭПК is a device of its own: its breakaway valve shuts by itself at
  1.5 ([pneumatics.md](pneumatics.md)).
- **openRTS's valve over Brakes.dll** (`own_valve`, experimental): for an
  engine whose AuxLibraries run MaDaDev's Brakes.dll, its parameters say
  where its valve is (`BR_395ID1`, the cab control), its УР gauge
  (`BR_MANU1`, a display) and the charging pressure (`BR_ZARPRESS`;
  `EngineDefinition::brakes_library`). The handle's state works openRTS's
  395 (VЭ as Va without the ЭПТ), each state as the cab's StateHints name
  it (`trainplugin::valve_states`): a Roman numeral first, alone or before
  words ("[Vа]", "[VЭ Положение]", "[V торможение]"), else words:
  "экстренное" VI, "замедленным темпом" and "торможение ЭПТ" Va / VЭ,
  "поездное" II, "перекрыша без питания" III, "перекрыша с питанием" IV,
  "зарядка" / "отпуск" I, "служебное" or a bare "торможение" V. A hint in
  brackets but not in quotes ("[Торможение ЭПТ]", the ВЛ60's 394) comes
  as words, joined back up to the bracket's end (`formats` reads the
  cab so since 2026-12-07; until then the ВЛ60's Va read as V, its V as
  no position and its VI as V, testers). Cabs order
  them either way, the ЭД9М's I..VI, the ВЛ80С's VI..I (read as I..VI its II
  was a V, so the ВЛ80С braked from the start); without hints a 7-state
  control is I..VI. Until 2026-11-16 a numeral before words and a bare
  "торможение" were not read: on the ЧС7 ("[торможение]", "[VЭ
  торможение]"), the 2ЭС6, 2ЭС4К, 2ТЭ10, ВЛ60пк and ВЛ82м the valve stayed
  in II when braking (testers: "на ЧС7 без ЭПТ УР не стравливает"), and the
  ЭП2Д's VI..I ("[VI Положение]") fell back to I..VI. Every Brakes.dll cab
  of the MaDaDev install is in `openrts.dll_air`. The ЭП2Д has a second
  handle of the train brake, the КПТ (`BR_KPTID1`, its states named as its
  395's; Brakes.dll works the pipe from either): the handle moved last sets
  openRTS's valve, the 395 at first. Until 2026-11-16 the КПТ did nothing to
  it (testers braked by it, the ТЦ empty). With openRTS's brakes the
  handle commands the ЭПТ (III, IV hold; VЭ, V apply) as a 395's
  controller does (Крылов 1983, §25, pp. 108–110: in VЭ the controller
  powers the ЭВР's brake valves and the УР goes down slowly as in Va).
  A 394 has no controller (§24, pp. 98–103: its Va is a service braking
  at a slow rate of the УР, nothing more). A valve whose hint
  names the 394 and not the 395 (`trainplugin::valve_is_394`: the ЭП2Д's
  «394 кран машиниста:», the 2ТЭ10М's, 2ТЭ10У's and 3ТЭ10М's «Тормоз
  поезда усл. 394») commands no ЭПТ by its handle: its Va lowers the УР
  at 0.03 atm/s and the cylinders fill only as the ВР answer the pipe;
  nor does the handle in a cab with a КПТ, which commands the ЭПТ alone,
  as in Brakes.dll (`CabBrakeControls::valve_ep`, 2026-12-13; testers: the
  ЭП2Д's 394 in Va with the ЭПТ on filled every cylinder to 3.8 in 6 s,
  which RTS does not). The ЭПТ's buttons, the КПТ and the train's DLL
  still command it. The charging pressure is the cab's reducer
  where Brakes.dll names one (`BR_REDID1`, its StateHints "[4.0]" ..
  "[5.9]"; the ВЛ80С's starts at 5.2), else `BR_ZARPRESS`, else 5.0. The
  blocking device усл. 367 (`BR_367ID1`, a KEY switch: 0 the key out, 1
  off, 2 on) out of its operating state (`BR_367OPPOL`, 2 on the ВЛ80С)
  cuts the valve off the pipe, as it cuts the DLL's own (its УР stays at
  0; Brakes.dll lets it on only with the handles where it wants them). The
  combined valve усл. 114 (`BR_KKID1`): "Двойная тяга" cuts the valve off
  the pipe (its УР goes on), "Экстренное" vents the pipe
  (`trainplugin::brake_cab_controls`, `BrakeCabControls::read`). The УР gauge shows its УР (the cab's
  copy of the DLL's output, `TrainView::cab_state`); the other gauges
  already show the model's pressures (on the stand: the ТЦ, ТМ and main
  reservoir displays are the host's values). Brakes.dll's ЭПК, КЛУБ, САУТ
  and ЭПТ go on: its direct vents as above, its EPTvalue as it gives it.
  The separating cock (`BR_RAZID1` with `BR_RAZOBSHK` non-zero, the ЭД9М's
  "Кран тормозной магистрали"; Brakes.dll's `Run` charges the pipe only
  while its switch is not 0, decompiled 2026-11-18) shut cuts the valve off
  the pipe too; its УР goes on, on the gauge. And the DLL's own valve gets
  openRTS's УР in `Engine::UR` before each `Run` (`CarInput::equalising`):
  left to itself its УР drifted from openRTS's. Until 2026-11-18 the cock
  was not read: shut, openRTS's valve charged the pipe through it; open,
  the DLL's valve vented the pipe towards its own УР, still 0 after an
  emergency, which openRTS took for its ЭПК (testers: "ТМ моментально до
  0 почти падает").
  A locomotive with several cabs in one car (`BR_NUMCABS`; the ЭП20:
  `BR_395ID2 ( 200 )`, `BR_367ID2 ( 206 )` ... for its second) has each
  cab's switches read (`BrakesLibrary::cabs`), and the working cab is the
  first whose 367 stands in `BR_367OPPOL`, as Brakes.dll's `Run` finds it
  (decompiled 2026-11-18; the 367 is a KEY switch, state 0 its key out).
  Until then openRTS's valve read the first cab's handle: the ЭП20 started
  "on" works from its second cab, the first's handle stands at 0, VI on its
  130 valve (states VI .. I), and the УР and pipe stayed at 0 (testers;
  test `dll_ep20_cabs`).
  The mode "the DLL's valve" reads the same cocks: its УР reaches the
  pipe only with the separating cock open and the 367 in its operating
  state. Until 2026-11-18 the pipe followed it through both shut (a cab
  changed, both cocks shut, the handle at II: the pipe charged).
  Checked (`openrts-train-check --air own|dll`, ED9M-0060, six cars):
  after a vent, the pressure line's cock opened, then the brake pipe's,
  the pipe charges from 0 in about 4 s and the main reservoir (the head
  cars' `AirBrakesMainResVolume( 340 )` in litres, 2 x 170 l as the
  real ЭД4М, joined by the feed pipe) falls 0.8 atm, as testers know
  the real one (about an atmosphere). Kept as Brakes.dll does it: the
  ЭД9М's "Кран напорной магистрали" sits in the 367's place
  (`BR_367ID1 ( 75 )`), and a 367 off cuts the valve from the pipe, not
  from the main reservoir, so its УР charges with that cock shut (the
  real cock feeds the valve); the ТЭМ2 and ТУ2 map a real 367 and a
  separating cock the same way.
- At the start the pressures are those the DLLs set in Init; a pipe they
  charged has its reservoirs charged with it (`enter_new_train`): Brakes.dll
  sets the pipe (the ЭП2Д's 4.4) and leaves the ЗР and the РК at 0, so until
  2026-11-16 the whole train's ЗР started empty under the realistic air and
  charged for minutes, its cylinders filling no higher than it (the ЭП2Д
  from a running start: 0.43 in emergency, a V nothing; RTS's own air too).
  A train with no engine (cars set out alone, a placement's wagons) starts
  with its pipe, ЗР and РК empty since 2026-12-04 (testers: such cars had
  them charged, as if a locomotive had stood at them); a train with an
  engine at 5.0 / 4.8 as before (`simulation::Train`).
- In both, the compressors are openRTS's (`compressor_rate`, the .eng's
  governor; after a cold start not before the train has power): the DLLs keep
  RTS's main reservoir (its huge volume never drains), and their
  MainResRate is not taken as the reservoir's. A DLL with a governor of its
  own tells it by the sound codes 12 / 13 (MSTS's compressor on / off): from
  its 12 the compressor runs on to its 13 past the .eng's cut-out, at most
  1 atm over it and 10 atm (2026-11-22: the ВЛ10's DLL posts 12 at 7.5 and
  13 at 9.0 atm; by the .eng's 8.7 its КТ-6 sounded for good). RTS's main
  reservoir has no limit of its own (only the DLL's MainResRate moves it):
  a DLL whose scripts start its compressor's loop by codes (below) is
  followed by those codes only (its 12 / 13 may mean something else: the
  ЧС2's 12 is a hiss, its compressor 103 / 104), past the .eng's cut-out
  up to a safety valve of 10.5 atm, or 1 atm over the cut-out if higher
  (2026-12-05: the ЧС4з's DLL stops its compressor at 10.0 atm; held at
  its .eng's 8.71 + 1, its compressor sounded for good). Since
  2026-12-04 (testers: the compressor charged without its switch or
  converter on) the .eng's governor runs no car whose DLL runs its own:
  one whose sound scripts start a compressor's loop by discrete codes
  (12 / 13, the ЭП1's 101 / 102; a loop is a compressor's by its file's
  name: kompr, compr, компр in it, or a word MK, komp, comp, and since
  2026-12-09 the make KT or PK with its number, the ВЛ10's
  x-vl10-kt6.wav: until then its main reservoir charged by the .eng's
  governor as soon as the pantograph rose, its compressors off, till they
  had once run, testers) charges only while its DLL's code says so,
  its off code the trigger that leaves the loop (ReleaseLoopRelease) or
  halts the stream (HaltPlayback in TriggerActions: the ЭП2К's 111; until
  2026-12-07 not known, its compressor ran on from the 110 its DLL posts
  at the start, silent, up to the safety valve, testers),
  and one without such codes that has charged its main reservoir itself
  (MainResRate > 0, RTS's only compressor; the ЧС2's) only while it does.
  A car with such codes charges also while its DLL's MainResRate is above
  0 (the ЭД4М's `ed4m.dll` charges by it in its cab car with the ВУ on, its
  12 never sounding). A multiple unit's car without such codes whose train
  has a car with the same DLL that has them (the motor cars of the ЭР2Р,
  ЭР2Т, ЭД2Т, ЭД4М, ЭД9М: their compressors are on the head and trailer
  cars, the motor cars' .eng compressor a stand-in) charges only while its
  own DLL does: since 2026-12-04 (testers: the ЭР2Р's, ЭР2Т's, ЭД2Т's,
  ЭД4М's main reservoir charged as soon as the pantograph rose, the ВУ off
  and the compressor silent; `ed4m.dll` sets no main switch). A multiple
  unit's compressor cars (seats and such codes) run together while the
  DLL of any car of their train with the same DLL charges, as its
  governor's train wire has them. The governor is left for DLLs that show
  none of this. A DLL's MainResRate counts as its charging only while the
  sum over its car and the cars with the same DLL is above 0: the ВЛ10's
  `vl10.dll` moves air between its sections by a pair of rates (-0.505 /
  +0.495 after a hot start, its compressor off), and until 2026-12-05 the
  section with +0.495 charged silently up to the safety valve. How fast:
  by the .eng's capacity (`compressor_delivery`), but a DLL alone in its
  train that charges its main reservoir itself charges it at its own
  MainResRate (atm/s, as RTS adds it) under openRTS's cab brake devices
  (the default): its compressors as its switches have them. Since
  2026-12-07 (testers: the ЧС2 in RTS from 0 to 9 atm in some 50 s with
  both compressors and 90 s with one, its DLL's rate halving; openRTS
  took the .eng's capacity whatever the switches, 7 to 9 in 55 s): the
  ЧС2-077 from 7 to 9 in 25 s with both, 50 s with one
  (`tests/data/chs2_compressors_*.script`). Not under Brakes.dll's
  devices (they take the pipe's charging off the rate, which the
  realistic air takes itself: -0.1 atm/s while the ЧС2's pipe charged)
  and not with another car of the same DLL in the train (sections, a
  double traction: such DLLs move air between the cars by pairs of rates,
  the ВЛ10's ±0.5 atm/s, so a car's rate is not its compressor's). The horn
  (the DLL's 8 / 9), the whistle (10 / 11) and the cab's blowdown buttons
  held (NONFIXED, the hint «Продувка …», «Резервуар N» on the ВЛ82М and
  the ВЛ80с since 2026-12-07, «Водоотвод гл. резервуаров» on the ЧС4т)
  blow from the main reservoir of
  the car driven (LocoFlags 1) as orifices to the atmosphere
  (`simulation::air_use_rate`): the horn and the whistle 6 mm each (some
  39 l/s at 9 atm; the ВЛ10's DLL takes 37.5 in RTS), a blowdown button
  24 mm (some 630 l/s, as the 2ЭС4К's and the 2ЭС6's DLLs take). RTS takes
  them by the DLL's MainResRate, which the realistic air does not; until
  2026-12-05 they took no air (testers: the ВЛ10's main reservoir stood
  through a long blowdown, its compressor never starting). An engine releasing its own brake (EngineFlags
  1, the 254 in I) vents its cylinder as in the RTS model, and, as RTS
  (`0x5031D8`), the bit is cleared once the cylinder is empty (bit 2 with
  the independent brake's): the ВЛ80Т's master sets its second section's
  bit through the train wires and never clears it, so that section's
  cylinder was bled for good and its auxiliary reservoir drained (testers
  2026-11-15; `CarInput::clear_engine_flags`). Under the realistic air
  the engine then stays let off until its distributor releases (Крылов
  p. 115: the distributor's side holds the 254's piston up): its side
  empty, or a new application of it, since it released in between. A
  step while it stays applied does not brake the engine; the next
  application after a release does. Until 2026-12-17 only the side empty
  counted, and it empties at a cylinder's pace (some 11 s after a step of
  0.5 atm): a 483 released and applied again before that (a new step soon
  after II, the head's pipe falling back after a short I) kept the engine
  let off for good, and no step braked it again (testers, a ВЛ80с with
  flat cars). Test: `openrts.train` (`test_254_release_hold`).
- Checked on the ЭД9М (7 cars, `openrts-train-check --dll ... --air
  dll|own`): a V of 3 s then IV gives 2.15 / 1.94 atm in every cylinder
  and II releases it; VI empties the pipe in 2-3 s and fills every
  cylinder to 3.8 in 13 s; back in II the pipe charges again and every car
  releases (35 s with openRTS's valve, 65 s with the DLL's, whose II
  charges the УР slower). Test: `openrts.dll_air` (`tests/dll_air_test.cpp`,
  the controller on outputs of its own).

Measured (`--brake 60 "1,5VL10k-1654+943b" rzd_poluvag17_96vag_7906t_1322m`,
99 cars, 8182 t, 1372 m; on 2026-11-01, with the soft relay of then: since
2026-11-13 the relay is stiff (0.4 m³/(s·atm), feed 150 l·atm/s, 250 since 2026-12-04, exhaust 80),
so the pipe at the engine follows the УР within seconds and these release
times are no longer its figures; the consist is not in the installations at
hand to measure again):

| | RTS model | realistic |
|---|---|---|
| emergency from 60 km/h | 412 m, 44 s | 418 m, 45 s |
| the last cylinder above 0.1 atm | 2.0 s | 3.1 s (the accelerator front: 4.9 s) |
| head cylinder released in II | 8 s | 148 s |
| tail cylinder released in II | 11 s | about 13 min |

The slow release in II after an emergency is how a long freight train
behaves with a 483 in flat mode: drivers release with I (an overcharge).
The other way round, a long I overcharges the РК of the cars near the
engine: they stay braked in II until the pipe is back at their РК (a
92-car ВЛ80С train, 2026-11-13: two minutes in I took the head cars' РК to
about 6.6, the tail's stayed near 5). F5 shows the РК of each 483 under
the realistic air.

Charging the same 60 loaded gondolas behind a two-section ВЛ80С
(`openrts-train-check <root> --charge 60 <engine>... <wagon> [--realistic]`;
`--auto-mode` gives the freight cars the auto mode 265А-1; the valve in II, 5.0 atm;
it also prints the emergency, service and release waves as Крылов measures
them, §10: the train's length over the time from the handle to the last
car's cylinder starting to fill, or to fall, and the speed along the
wagons as before 2026-12-04; with `--realistic` also Т07, the last car's
end cock open 10 s, every 2 s and after it is shut, which locomotive cars' 418 lit, and the valve held 30 s in I after a charge; the freight
locomotives' 483 come from the stock pack, `--mount` a folder with
`TRAINS/OPENRTS/STOCK/*.luau` from `packs/stock` when the tool runs
outside the viewer's folder; the table below is of 2026-11-01's air):

| | RTS's model | realistic |
|---|---|---|
| from empty: head pipe to 4.5 | 124 s | 83 s |
| tail pipe to 4.5 / 4.8 | 157 / 207 s | 270 / 375 s |
| tail ЗР to 4.5 | 185 s | 327 s |
| after 40 s of VI: tail pipe to 4.5 / 4.8 | 57 / 108 s | 35 / 84 s |
| every cylinder below 0.4 | 9 s | 221 s |
ЭД4М (12 cars, 292 / 305) from 100 km/h: 314 m, 19 s, released in 45 s.

Tests: `test_realistic_air` in `tests/train_test.cpp` (II holds the train
released, a slow fall below the stability applies nothing, a service step
applies every car and II releases it, VI applies the whole train within
10 s, a legacy valve keeps the RTS model).

#### Proposal: realistic pneumatics (the design it was built from)

The RTS model (`docs/reverse/brakes.md`) stays as it is and remains the
only path with Legacy on.

**Setting.** `TrainSettings::brake_model`: `rts` (the default and the Legacy
path) or `realistic`, and the server
fixes it like the coupler sub-steps.

**Structure.** The `realistic` path has three parts:
- **Pipe** (`BrakePipe`): per-car segments with a volume `V_i` (pipe length ×
  area; the area is set from the pipe bore, the 34.3 mm in one source is
  unverified). Flow between neighbours is `q = G · (p_i − p_{i+1})`, with `G`
  from the hose and pipe resistance. Each car leaks by its condition.
  Explicit integration needs `Δt < V/G`, so the pipe gets its own sub-steps
  inside the 0.05 s step (as the coupler solver does). `G` is calibrated so
  that an emergency reaches the tail of a 100-car train in about 5–6 s and the
  release wave is 50–70 m/s (§6 of the research).
- **Distributor per car**, behind an interface: `step(dt, pipe&, state&)`
  takes air from the pipe and fills or vents the cylinder. Types:
  - `rts`: the current RTS triple valve, used for Legacy and for content
    that sets nothing else;
  - `vr483` (freight): modes empty / medium / loaded and flat / mountain;
  - `vr292` (passenger): modes К / Д / УВ;
  - `evr305` (ЭПТ, with a `vr292` as the pneumatic fallback).
  The type comes from a new openRTS key in the `.wag` (MSTS/RTS ignore
  unknown blocks). Without it, the type is inferred from `Type` (Freight →
  483, Carriage → 292, EP flag → 305 + 292). This inference needs your
  decision.
- **Driver's valve 395** (`DriverValve395`, keyboard controller): the УР
  volume, the relay and the positions I–VI. The pipe at the locomotive
  follows the УР through the relay: `q = G_relay · (p_УР − p_0)`, capped by the
  valve's capacity. I is held, not latched; the overcharge is whatever the УР
  reached while it was held.

**Equations (per car, `p` = pipe at the car).** Numbers from the research
table, marked there with their confidence.
- **Charging (all types):** `dZR/dt = (p − ZR)/τ_ZR` while `p > ZR`. The time
  constant τ_ZR is set by the charge times (483: 78 l to 4.8 in about 4.5 min;
  292: 130–180 s). The air taken is subtracted from the pipe segment
  (`ΔV·ΔZR`, volume-weighted).
- **ВР 483:**
  - РК charges from the ЗК, the ЗК from the pipe (holes 40, 0.5 mm, 21;
    above), since 2026-12-23; before, from the pipe with τ_RK (flat 3 min,
    mountain 4 min to 4.6).
  - Stability: while the pipe falls slower than `s₄₈₃ = 0.3 atm/min`, РК and
    ЗК follow it: `RK = max(p, RK − s₄₈₃·dt)`.
  - Application: when `RK − p ≥ δ = 0.15 atm`, the quick-service valve
    takes `ΔДР` (UNKNOWN for 483, to be calibrated, of the order of 0.2–0.4)
    from the local pipe segment. The cylinder target is then
    `TC* = min(TC_max(mode), k_mode · (RK − p))`, where `k_mode` puts full
    service (`TC_max`) at a drop of about 1.5 atm. The cylinder moves to
    `TC*` at the fill rate (90 % in 15–22 s), drawing from the ЗР
    (`ΔZR = −ΔTC·V_TC/V_ZR`). The cylinder never exceeds the ЗР–ТЦ
    equalisation.
  - Release, flat: when `p ≥ RK − 0.025`, the cylinder vents fully at the
    release rate (head 35–40 s, tail 20–25 s), and a lap rise below that does
    nothing.
  - Release, mountain: `TC* = k_mode · (RK − p)` follows the pipe both ways
    (graduated).
  - Emergency: a pipe rate ≥ 0.8 atm/s gives TC_max at the emergency fill
    rate.
- **ВР 292:**
  - No РК: the reference is the ЗР. Stability `s₂₉₂ = 0.4 atm/min` (0.5 in this proposal): the ЗР
    flows back to the pipe as fast as the pipe falls.
  - Application: quick-service takes the КДР volume (1 l) from the local
    segment. `TC = 3 · (ZR₀ − p)` (the ЗР : ТЦ ratio; from content
    `TripleValveRatio` where it is set) up to equalisation at a drop of
    1.3–1.5 atm.
  - Release: a pipe rise of 0.1–0.15 above the ЗР vents the cylinder fully
    (К 9–12 s, Д/УВ 19–24 s).
  - Emergency: the accelerator vents the local pipe segment, and the cylinder
    fills to 3.5 in 6–9 s (К) or 12–16 s (Д/УВ).
- **ЭВР 305:**
  - РК (1.5 l) is filled from the ЗР or vented by the controller (ЭПТ wire
    state: apply / hold / release). The cylinder follows РК through the relay
    at about 1 atm/s, minimum step 0.2.
  - Release, full or graduated: 3.5 → 0.4 in 8–10 s.
  - The ЗР refills from the pipe during braking (inexhaustible).
  - No ЭПТ (wire loss, emergency): the 292 works on the pipe.
- **Driver's valve 395:**
  - I: УР from the main reservoir through 1.6 mm. Pipe from the main
    reservoir at full valve capacity.
  - II: the reducer holds the charging pressure in the УР (freight
    4.8–5.0 / 5.3–5.5, EMU 4.5–4.8: per train, set in the panel). Above it,
    the stabiliser removes the overcharge at 0.2 atm in 80–120 s
    (≈0.12 atm/min), which is below both stabilities.
  - III and IV: lap, without and with feed.
  - V: the УР vents at 0.2–0.25 atm/s. VA: 0.5 atm in 15–20 s. VI: emergency.
  - The pipe follows the УР in every position except VI.

**Test scenarios** (`tests/train_test.cpp`, synthetic stock, plus scratch
runs on real consists):
1. Charging from empty: ЗР and РК reach the charging pressure in the stated
   times, ±20 %.
2. Stability: a pipe drop of `0.8 · s` for 3 min brakes nothing. A drop of
   `1.5 · s` brakes. Per type.
3. Sensitivity: the minimum service step (passenger 0.3, freight УР 0.6–0.7)
   applies every car of a 100-car train within the wave time. The first-step
   cylinder is in the range expected from the ratio, not zero.
4. Full service: a drop of 1.5 atm gives TC_max of the mode, and a further
   drop adds nothing.
5. Overcharge: I until the УР is at 6.0, then II. 6.0 → 5.8 takes 80–120 s,
   and no car of a 100-car freight train applies.
6. Release: 483 flat releases fully, head 35–40 s and tail 20–25 s; 483
   mountain releases in steps; 292 releases fully on +0.15; 305 releases
   graduated.
7. Emergency: the tail of a 100-car train responds in about 5–6 s; fill times
   per type.
8. ЭПТ: TC 3 atm in 2.5–3.5 s in every car at once. The pipe stays charged.
   A wire loss falls back to the 292.
9. Legacy: the RTS model is unchanged (the existing tests, `train-check
   --run`, the service-step table of the research measured with
   `brake_model = rts`).

**What changes against today:**
- Per-type distributor values replace the RTS triple valve on this path.
- The keyboard controller's brake handle becomes the 395 valve with an УР
  (held I instead of a latched release).
- The pipe becomes a flow model with sub-steps on the realistic path. The RTS
  path keeps `min(1, 30/L)`.
- Release becomes per type (full for 292 and 483 flat).
- Quick-service, load and length modes, and the emergency accelerator are
  added.

**Constraint from RTS (§8 of the research).** In RTS the driver's valves
live in the locomotive DLLs on the `ts.h` interface (sources: ВЛ10к, ЭР9Т;
the MaDaDev add-on `mdd_Libraries/Brakes/Brakes.dll` is another such valve).
They are tuned against the RTS triple valve; the ВЛ10к overcharges by itself
in II to release. A locomotive run by a legacy DLL therefore keeps
`brake_model = rts` for its train. `realistic` goes with the openRTS valve
(keyboard controller or an openRTS plugin). The VL10k source values (УР
−0.2 atm/s in V, stabiliser 0.003 atm/s, I +0.25 atm/s) are a second
reference for the 395 model.

**Open questions:**
- **Brakes.dll** (MaDaDev add-on): optional to reverse, only to match that
  stock closely.
- **Type selection:** a new openRTS `.wag` key versus inference from `Type`.
- **Charging pressure:** the panel only, or the consist and activity too.
- **Unknown numbers:** quick-service volume of the 483, pipe bore and hose
  resistance, numeric leak gradients. To be calibrated against the wave and
  release times above, unless better sources turn up (the scbist.com chapters
  of Асадченко were unreachable).

The controller (keyboard now, DLL later) only sets the `Engine` demands:
`TrainPipeRate`, `IndependentBrakeValue`, `MainResRate`, `EPTvalue`, flags.

### Time step

- **One fixed simulation step for everything: 0.05 s (20 Hz)**, the coupler
  sub-step of RTS itself. It is also the network tick, the same under any
  setting.
- **Coupler sub-steps: a setting with two paths** (like the RTS and
  experimental shading paths):
  - **RTS-compatible (default): 1 sub-step**, the coupler solver once per
    0.05 s step.
  - **Experimental: 2, 3 or 4 sub-steps** (0.025 / 0.0167 / 0.0125 s), the
    coupler solver only.
  - **Why only the couplers.** RTS integrates the coupler springs explicitly
    (semi-implicit Euler: `v += F/m·h`, then `x += v·h`), so their accuracy
    depends on h where the system is stiff:
    - a 75 t flat car with 1.5·10⁶ N/m couplers gives ω ≈ 9 rad/s,
      ωh ≈ 0.45 (under 1 % frequency error);
    - the RTS default stiffness `mass·100` (about 10⁷ N/m) gives
      ω ≈ 20 rad/s, ωh ≈ 1 (about 5 %), closer to the stability limit.
    - **Damping is not an explicit force in RTS.** The velocity
      equalisation `0x504648` resolves velocity differences once per
      sub-step as coupler movement plus plastic momentum exchange, with the
      share set by `k / (c · Δv/h)`. It depends on h directly.
    - **Slack and static friction:** `r0` gaps and static-friction brakes
      are cut per sub-step.
  - Traction, resistance, grade, brake pipe and traveller movement change
    smoothly. They gain nothing from a smaller step and run once per step.
- **Rendering** interpolates car poses between the last two steps.
- **Input** (handles, keys) applies at the next step, at most 50 ms later.
- **Difference from RTS:** RTS splits the frame `dt` (clamped to 8–1000 ms)
  into 0.05 s sub-steps plus a shortened last one, so its result depends on
  the frame rate. openRTS uses whole steps only: the same result at any
  frame rate. That is required for multiplayer and replays.
- **Multiplayer:** the server fixes the coupler sub-steps. With Legacy on
  (see `roadmap.md`) it is 1.
- **Reverse-check:** recorded runs compare against RTS behaviour (stopping
  distances, acceleration, slack run-in).

### Locomotive controller interface

- **Interface:** a locomotive gets its forces and brake demands from a
  `CarModule`. Inputs and outputs are as in `docs/train-dll.md`:
  - inputs: speed, pressures, line voltage, flags;
  - outputs: traction force, dynamic brake, brake pipe rate, main reservoir
    rate, independent brake, sanding.
- **Built-in keyboard controller for this step:**
  - throttle notches and reverser;
  - train brake: release / lap / service / emergency;
  - independent brake.
- **Traction model:** openRTS's own, from the `.eng` values (`MaxForce`,
  `MaxPower`, `MaxVelocity`, dynamic brake values), documented as such.
- **Later:** the legacy DLL bridge and the new plugin API become further
  controllers; nothing else changes.

### Train events

The train emits events for sound and, later, signals:
- joint passed (section boundary) and junction passed, per bogie;
- traveller node change (occupancy);
- end of track.

## 4. Viewer

- **Placing a train:**
  - `--consist <name|file>` (searched in `CONSISTS_RTS`, then `CONSISTS`);
  - a "Train" panel with a consist list.
  - The train is placed on a route path start (`PATHS/*.pat`, `--path`;
    rear at the start, as MSTS explore mode) or with C on the track nearest
    to the camera.
- **Controls:**
  - keys for throttle, reverser, train and independent brakes;
  - the panel shows speed, notch, pipe and cylinder pressures, forces, and
    coupler forces for the worst coupler.
- **Camera:**
  - follows the train (V);
  - free fly stays;
  - cab view is the cab step.
- **Debug views:** a view saved (Ctrl+F6) with a train in a single player
  game (2026-11-30) has the game saved beside it (`<view>.save`, docs/saves.md:
  the trains, their place, state, DLLs, the junctions) and `save = ...` in
  it; `cab = 1` when the engineer was in the cab. `--view` starts from that
  save (as `--load`) and, from the cab, keeps the engineer's camera: the same
  cab's car, his chair (seated) or feet (standing) and the head's turn. A cab
  picture reopens as it was. `--save-view-after <s>` saves one in automated
  runs; `OPENRTS_CAB_LOOK_ADD=<yaw>,<pitch>` (radians) turns the head that
  much more than saved (a check of what depends on the view).

## 5. Rendering the train

- **Car pose:**
  - position = midpoint of the bogie travellers;
  - heading and pitch from the vector between them, as RTS.
- **Submission:** car shapes are submitted every frame as dynamic instances,
  not streamed world objects. They batch with identical wagons (instancing).
- **Animation:**
  - wheel nodes rotate by distance / wheel radius;
  - bogie nodes turn to their traveller's heading relative to the car body;
  - freight animation (`FreightAnim`, the consist's and the car's own) is
    shown static (`docs/train-systems.md`).
- **Lights and pantographs** came with step 5: from the DLL, else by RTS's
  default logic from the `.eng` (`docs/train-systems.md`).

## 6. Train sounds

- **Wagon and engine sounds:**
  - `Sound` / `RTSExteriorSound` per car;
  - group 7 for the player's train, 5 or 0 for others (`docs/sound.md`);
  - positioned at the car.
- **Variables:** speed, acceleration, distance to the listener, distance
  travelled, curve radius of the car's section.
- **Events:** joint and junction events per bogie (`WagonOnJoint`,
  `WagonOnJunction`, `WagonOnAnyJoint`).
- **Engine variables:** a DLL sets Var1..8 itself (`SMSObject`). Without
  a DLL the built-in controller gives the MSTS meaning of Variable1..3:
  throttle, force against the adhesion limit, brake cylinder. Cab sounds
  came with step 5 (`docs/sound.md`).

## 7. Checks

- **Unit tests:**
  - value units and expressions;
  - consist and wagon parsing on synthetic and real files;
  - forces (friction law, overspeed, curve, grade);
  - coupler solver: two cars settle at `r0`; static friction never reverses
    motion; one solve per 0.05 s step on the RTS path, n on the
    experimental one;
  - brake pipe propagation;
  - a train across a junction (trailing run-through, release behind the
    tail);
  - a fixed step gives the same result at different frame times.
- **`openrts-train-check`:**
  - every consist parses and resolves;
  - every consist runs 60 s on a straight test track with full throttle,
    then with the brake: no NaN, finite speeds, it stops;
  - `--brake <km/h> <consist>...`: one train made of the named consists
    (searched in every subfolder), full throttle to the speed, then the
    valve to VI. Prints the stopping distance and time, when the first and
    the last car's cylinder pass 0.1 atm, the largest coupler compression
    and tension (where, when), breaks, derailments and a speed profile.
    2026-11-01, VL10-1479 + 67 / 90 freight cars (6271 / 7623 t), 60 km/h,
    level: 397 / 416 m in 44 / 45 s; the last car brakes after 1.6 / 2.0 s
    (about 600 m/s — real emergency waves are 200–300 m/s,
    `reverse/air-brakes-real.md`; whether RTS's pipe is as fast is not
    checked); compression up to 390 kN near the head 5–6 s in; no breaks,
    no derailments.
  - then the valve to II (same train): the pipe 0 → 4.2 / 3.9 atm (head /
    tail) in 20 s, 4.9 at the tail after 150 s; the cylinders are empty after
    7.5 s (head) and 9.2 s (tail) while the tail pipe is still about 1.6 atm;
    the tail auxiliary reservoir 4.32 after 60 s, 4.64 after 120 s, then
    stays at 4.79 (not 4.8 within 900 s); the main reservoir 8.50 → 8.48.
  - Why (the RTS model as ported, `reverse/brakes.md`):
    - `AirBrakesMainResVolume` is used as it stands against pipe volumes in
      m³: the VL10-1479's 750 acts as 750 m³, so the air never runs short
      (content mixes units: the VL10k has 55);
    - every car is fed from the main reservoir directly (`30 / L` factor),
      not through the cars before it;
    - the triple valve releases on any rise of the pipe, not near the
      working chamber's pressure as a 483 in flat mode does.
  - Real (`reverse/air-brakes-real.md`): an emergency wave of 200–300 m/s;
    release in flat mode only with the pipe within about 0.2–0.3 atm of the
    working chamber; an auxiliary reservoir charges in about 4.5 min; the
    main reservoir and compressors limit how fast a long train recharges.
    A "realistic air" openRTS option (off in Legacy) belongs to step 5's
    "brakes in detail", after the DLL host (DLLs drive the valves).
- **Viewer:** a real consist (VL10k with freight cars; an ED4M EMU) on
  TestRoute and Kuban:
  - accelerates, brakes, passes switches both ways;
  - wheels turn;
  - joint sounds play.
  - Checked by screenshots, and by `--volume 0` runs for sound counters.

## Order and size

| Step | Content | Depends on | Size |
|---|---|---|---|
| 1 | reverse notes: values, .con, .rtseng, brakes, AI force, bogies | — | medium |
| 2 | formats + `openrts-train-check` (parse/resolve) | 1 (values) | medium |
| 3 | simulation: placement, movement, forces, couplers, brakes, controller, events | 2 | large |
| 4 | viewer: placing, controls, panel, follow camera, saved views | 3 | small |
| 5 | rendering: car poses, wheel and bogie animation | 3 | medium |
| 6 | train sounds | 3, 5 | small |
| 7 | checks over all consists, viewer runs | all | small |

Milestone: steps 1–5 give a train that can be driven over a route; step 6
makes it audible.

**State:** all seven steps are done.
- Reverse notes: `docs/reverse/rolling-stock.md` and `brakes.md`.
- Formats: `formats/rolling_stock`, `train_path`.
- Simulation: `simulation/train`, with the 395 valve and ЭПТ.
- Viewer: `TrainView`, path and consist choice.
- Rendering: posed bogies and wheels.
- Sounds: positional.
- Checks: `train-check --run` passes 2209 of 2209; `tests/train_test`.

## Not in this step

- **3-D cab** (no 2-D cabs, no `.cvf`) and the locomotive DLLs (`docs/train-dll.md`).
- **Signals** (roadmap step 3): the train's events and look-ahead are ready
  for them.
- **AI trains, activities, timetables.**
- **Derailment:** overturning and sliding as RTS starts them
  (`reverse/runtime-overview.md`); RTS's solver for derailed trains, ground
  contact and impacts are not ported.
- **Coupling hoses:** RTS's hose handling when trains couple is not traced;
  openRTS joins only the couplers (since 2026-11-13; before, it connected
  the hoses and opened the cocks too): the brake pipe and charging hoses,
  the EP cable and the end cocks at the joint stay hanging and closed, and
  the driver joins them in the car menu at the joint, as a driver does
  after coupling.
- **Lights, pantographs, doors, multiple-unit control.**

## STATIC consists (2026-11-01)

RTS keeps a train type (`0x424488`): 0 STATIC, 1 player, 2 traffic, 3 LOOSE.
A STATIC train is not updated; a LOOSE one standing below 0.3 m/s for 30 s
gets its speed zeroed and turns STATIC; a static consist pushed without
coupling turns LOOSE and moves with the speed it got (server notes) —
CONFIRMED for the 30 s / 0.3 m/s rule, the rest from the code and notes.

openRTS: `Train::set_asleep` — an asleep train is not stepped (positions,
brakes and air stay as they are) but still occupies the track, meets
trains, couples and takes hits. In the viewer a train with the standing
role sleeps after 30 s below 0.3 m/s (a consist put down from Track control
as standing sleeps at once, as RTS's static consists); a meeting that gives
it speed, a role change or uncoupling wakes it. Track control lists such
trains as STATIC.
