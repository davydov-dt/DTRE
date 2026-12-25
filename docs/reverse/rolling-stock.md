# Rolling stock: how RTS reads consists, engines and wagons

Reverse of `rts1.exe` (IDA, on the copy), implemented in
`formats/src/rolling_stock.cpp` and `formats/src/rts_text.hpp`. The physics
these values feed is in `runtime-overview.md`, the brakes in `brakes.md`.

Confidence: CONFIRMED (code read), PROBABLE (strong evidence, an
alternative is possible), UNKNOWN.

## 1. Text reading (`0x4578C0`, "parser_maybe")

CONFIRMED.

- **Whole file, lower-cased:** the file is decoded (UTF-16 with BOM, else the
  ANSI code page) and lower-cased with `CharLowerBuffW` before any search.
  Keywords are therefore case-insensitive and nothing else is.
- **Comments:** `Comment`, `Skip` and `_Skip` blocks are blanked first
  (`0x459B38`).
- **Keyword search** within a range of the text, in document order:
  - a match must be preceded by whitespace or the range start, and followed
    by optional whitespace and `(`;
  - the first match wins;
  - a block's content excludes the brackets; quotes are respected when the
    closing bracket is found.

  This is a text search, not a tree parse. A keyword inside another block
  is found if it comes first; a missing block reads as 0.
- **Tokens:**
  - `0x458190` skips to the next token (a quoted string counts as one);
  - `0x458688` reads one token (quoted, or up to whitespace or a bracket).
- **Numbers:** `_wtof` / `_wtoi`: the leading number of the token, the rest
  ignored.

## 2. Value units

- **Quantity parser `0x45A8AC`** (CONFIRMED): the leading number, then a
  substring check on the same token, in this order:

  | Substring | Factor |
  |---|---|
  | `kn` | ×1000 |
  | `cm` | ×0.01 |
  | `kw` | ×1000 |
  | `mw` | ×10⁶ |
  | `mph` | ×1609/3600 |
  | `km` | ×1/3.6 (km/h) |
  | `gal` | ×3.79 |
  | a trailing `t` | ×1000 |

  No other unit is converted: `m`, `n`, `w`, `kg`, `in`, `ft`, `lb`, `s` give
  the bare number. Because the checks are substrings, `kn` also matches
  inside a longer token.
- **Product parser `0x45AA40`** (CONFIRMED): `a*b` reads two quantities and
  multiplies them. It is used for `DerailRailForce`, which defaults to
  240000 when ≤ 0.
- **Brake values** are psi and are converted to atm by 1/14.69 (`brakes.md`).

## 3. Consists (`0x4770E0`, `0x477928`)

CONFIRMED.

- **Search order** for a consist name:
  1. `ROUTES/<route>/RTS_ACT/<activity>/`;
  2. `TRAINS/CONSISTS_RTS/`;
  3. `TRAINS/CONSISTS/`.

  openRTS does 2 and 3 (no activities yet), and also accepts a virtual path
  for consists in subfolders.
- **`TrainCfg`** holds:
  - the name;
  - `MaxVelocity` (`_wtof`);
  - `Durability`.
- **`Engine` / `Wagon` blocks**, read in document order inside `TrainCfg`:
  - `UiD`;
  - `EngineData` / `WagonData` (name, then folder under `TRAINS/TRAINSET`);
  - `Flip` (present = flipped);
  - `Cold` (engines);
  - `FreightAnim`;
  - `PlaceDrag`;
  - `HandbrakePercent`.

## 4. Engine and wagon files (`0x566944`, flags 21)

CONFIRMED.

- **Files:** `name.eng` / `name.wag` plus a companion with "rts" inserted
  before the extension: `name.rtseng` / `name.rtswag`.
- **Merge (`0x566F68`):** for the sections `Wagon`, `Engine` and
  `EngExtended`, the companion block's content is inserted at the start of
  the same block of the main file, so its values are found first. A section
  missing in the main file is appended.
- **`RTSInclude`** is not processed for `.eng` / `.wag`.
- **Consequence:** after the merge, the first token of the `Wagon` block is
  the companion's first value, not the name. openRTS takes the name from the
  file stem (PROBABLE that RTS keeps it from the consist).

## 5. Wagon fields (`0x44247C`)

CONFIRMED unless marked.

- **Shapes and sounds:**
  - `RTSWagonShape`, else `WagonShape`; `FreightAnim`;
  - `RTSExteriorSound`, else `Sound`; `RTSCabinSound`.
- **`Type`:** `Freight`, `Carriage`, `Engine`, `Tender`.
- **`Mass`:** `_wtof(token) · 1000`, **always tonnes** whatever the unit
  written (`80kg` reads as 80 t).
- **`Size`:** three `_wtof` values (width, height, length). Each must
  be > 0.
- **`WheelRadius`, `NumWheels`:** plain numbers (`0.625m` reads 0.625).
- **`Coupling`:**
  - **Which block:** the first block is used for coupling [0]. The second is
    searched after the end of the first; when absent it copies the first.
    In the physics, [0] is at the joint behind a car and [1] ahead of it,
    swapped for a flipped car (`runtime-overview.md`).
  - **Values:** `Stiffness`, `Damping` and `Break` are read with `_wtof`
    (the first value for both tension and compression). `r0` uses the
    quantity parser. `CouplingHasRigidConnection` is present or absent.
    `Type`: automatic, bar or chain.
  - **Defaults when 0:** stiffness mass·100 (tension) / mass·120
    (compression); damping mass·200 / mass·250; break mass·100 / mass·200.
    A second block with zeros takes the first block's values.
  - **No `Coupling` block at all:** the values read as 0 and the defaults
    apply.
- **`Friction`:** c1 (quantity), e1 (quantity), transition (`_wtof`, **no
  unit conversion**), c2 (quantity), e2 (quantity). When e1 = 0 and the
  transition is 0, e1 becomes 1.
- **`Adheasion`** (MSTS spelling): four `_wtof` values. [1] is the wheelslip
  limit factor (the adhesion), [2] its factor while sanding, [0] its factor
  while the locomotive slips (`train-dll.md`, "Wheel slip"; the ВЛ80Т:
  0.6 0.55 2.975 0).
- **`NumEngines ( n EngineAxles ( k a1 .. ak ) ... )`, `NumAxles ( n )`**
  (EngExtended): the traction motors and the axles each turns, for the
  wheel slip by motor (`train-dll.md`, "Wheel slip").
- **Derailment:** `DerailRailHeight` (quantity), `DerailRailForce`
  (product, default 240000), `DerailBufferForce`.
- **Brakes:** see `brakes.md` for the field list. `BrakeEquipmentType` and
  `BrakeSystemType` are substring checks on the block (PROBABLE: some exact
  strings were cut in the decompilation). `TripleValveRatio` ≤ 0 is an error.
  `RTSMaxReleaseRate` / `RTSMaxApplicationRate` override the MSTS values.
  `AddBrakeForce` and `ScaleBrakeForce` modify `MaxBrakeForce`.
  `TrainPipeLeakRate` is parsed but never used.
- **Engine block:**
  - `MaxPower`, `MaxForce`, `MaxContinuousForce`, `MaxVelocity`, `Sanding`,
    `DynamicBrakesMaximumForce` use the quantity parser;
  - `MaxCurrent` and `AirBrakesMainResVolume` are plain numbers;
  - the throttle `NumNotches` is in `EngineControllers / Throttle`;
  - `EngExtended`: `LibraryModule`, `Cabin`, `VariableStack`.

## 6. Paths (`.pat`)

From the file format (openRTS `formats/src/train_path.cpp`, not reversed
in RTS):
- **`TrackPDPs`:** points `tile_x tile_z x y z kind flags`. Kind 1 is a
  junction, 2 a plain point.
- **`TrackPath`:** `TrPathName`, `Name`, `TrPathStart`, `TrPathEnd` and
  `TrPathNodes`. Each node is `flags(hex) next next_siding point_index`, and
  0xFFFFFFFF means none.
- **Placement:** openRTS puts the player train's rear on the first point,
  facing the next one (MSTS explore mode). How RTS places it is UNKNOWN.

## 7. Content survey (openRTS `tools/train-check`)

On the installed content (2026-10):
- 2342 consists read, none failed. 2209 have all their stock.
- 4285 stock files load, none broken; 176 files are missing.
- 1828 engines, 1818 of them with a `LibraryModule` DLL.
- `train-check --run` (120 s full throttle, then emergency) passes for all
  2209 complete consists.

## Body on its springs and rail joints (`0x4F5B34`, parser `0x44247C`)

Wagon fields: `FrameSpringStiffness` (+280, double, absent read as 0),
`FrameSpringDamping` (+288, double, absent read as 0), `FrameOscCorrection`
(+296/+300/+304: lateral amplitude, lateral frequency, vertical amplitude;
default 1, negative → 0) — CONFIRMED. RTS's body model applies its
mass·30 / mass·1.25 defaults when the fields are absent; openRTS's uses its
kind's springs (below). Until 2026-11-26 the parser itself filled them in,
which put every car without the fields at 0.87 Hz with 0.12 damping.

Per car, three axes (offsets +116/+120/+124, rates +132/+136/+140, hunting
phase +128), integrated in 0.05 s sub-steps with spring and damper — CONFIRMED:
- lateral: Q1·m·v²/R from the radius under the bogies (|R| ≥ 1), plus hunting
  `sin(phase)·v·0.008·mass·Q1`, phase += `v·k·0.3·m·dt·Q2/damping`;
- vertical: on the first sub-step, `−0.001·n·(|v|/10.5)·m/dt²` near a node
  end, else `−0.0005·j·(|v|/10.5)·m/dt²` near a rail joint, times Q3; plus a
  term from the grade change under the bogies (not ported);
- longitudinal: `−a·m`.
- Stiffness is FrameSpringStiffness + 45 · car field +144 (UNKNOWN, perhaps the
  load).

Impacts per bogie: `n = 1 − (distance since the node end entered) / w`,
`j = 1 − (distance since the last rail joint) / w`, both clamped to 0 below,
`w = WheelRadius · 1.25 · NumWheels`. Rail joints lie every 50 m along a node,
or on nodes longer than 2000 m in groups at 0, 12.5, 25, 37.5 m every 600 m.
Crossing a joint triggers the wagon sound event 3, changing node event 2.
(Of the track of this installation's routes, 34 % (Chernyshevsk) to 56 %
(Kuban) lies in nodes over 2000 m.)

openRTS's layout (2026-11-10, not RTS; Settings and the panel's General,
"Rail joints", openRTS by default, RTS as above;
`simulation/src/rail_joints.cpp`): a node under 1000 m is jointed track, a
joint every 25 m from its start; a longer one is welded, strings of about
800 m (their count the length / 800 m rounded, sharing the length left
with weights 0.8 to 1.2) with an equalizing span of two or three 12.5 m
rails (three or four joints) before the first, between them and after the
last. The spans' rails and the weights come from the node's index
(SplitMix64), so a place sounds the same at every run and on every client.
Joints within 0.25 m of a node's end are left out (the junction's event).
The distance since a joint for the knock counts the way the bogie goes
(RTS counts it towards greater offsets either way).

Use: only the driven engine's offsets, times player mass · 0.0055, move the
cab camera (`0x424488`); the car shapes are drawn without them. openRTS
applies them to the car bodies too (viewer slider, 1 = this size); in the cab
the player is in, the cab shape stays at rest and the camera takes the
offsets, so the cab sways around the driver as in RTS. The factor is
CONFIRMED (2026-11-12): `0x4F5B34` moves the camera by the offsets times
0.0111 · `player_mass` · 0.5, that is mass / 180, and `player_mass` is
config.ini's `engineer.mass` (`0x405D2C`, 90 when missing: 0.5; both
installations here have `engineer.Mass = 65`: 0.36). openRTS with RTS's
model takes the same share (`TrainView::cab_sway_share`); before, it moved
the camera by the whole offsets, nearly three times RTS's sway in the cab.
With openRTS's model the body carries the eye whole. openRTS draws the
offsets between the last two
0.05 s steps, like the cars' places (2026-11-08); before, the cab jerked at
20 Hz however high the frame rate.

openRTS's head motion (2026-11-10, not RTS; Settings and the panel's
General, "Head motion in the cab", 0 to 3, 0.25 by default since 2026-11-12
(1 before: the neck felt too loose), 0 as RTS): the
driver's head on its neck, per car axis a mass on a spring and a damper
(`viewer/src/head_motion.cpp`: 0.9 Hz sideways, 2 Hz up and down, 0.85 Hz
fore and aft, damping ratios 0.3 to 0.35), carried by the body's offsets
above and pushed by the train's own acceleration (`v^2 / R` towards the
curve's inside, the acceleration along the front). Its lag behind the body
moves the camera and turns it: thrown forward it looks down (1.5 rad per
metre; service braking at 0.7 m/s^2 about 2 degrees, nodding back once at
the stop), aside it shifts the view twice its lag and leans that way 0.5 rad
per metre (`head_aside_shift`; until 2026-12-19 its lag and 1.5 rad per
metre, and a switch rolled the view: testers, a sharp swerve shifts the
head aside, against it, rather than tilting it), knocked up at a joint it
nods down (2.5 rad per metre); at most 0.12 m and 0.2 rad. The nod and the
tilt go into the view only, so the mouse's look is unchanged. The curve's
push is its own setting since 2026-12-19 ("Head lean in curves", 0 to 100 %,
50 by default, `head_curve_lean`): the share of `v^2 / R` the head feels,
by default a half as the body's springs count it (a line's cant takes the
rest); it had the whole of it before, and testers found the lean too much,
most on switches. With it at 0 the nods with speeding up, braking and the
joints stay.

openRTS's body motion (2026-11-12, not RTS; Settings and the panel's
General, "Body motion", openRTS by default, RTS as above;
`simulation/src/body_motion.cpp`). RTS's model drawn on every body showed
what RTS never shows: one sine of the speed, sideways and up and down, and
cars without their own `FrameSpringStiffness` / `FrameSpringDamping` (the
ED9M's motor and trailer cars; its head cars have them) all on the same
default springs, so they swayed in step, near resonance at 55 km/h, while
the head cars barely moved. openRTS's instead (since 2026-11-26 an absent
field stays 0, and each kind gets its own springs):
- **The track's errors** along each node, from its index (SplitMix64, the
  same at every run): five sines a channel, longer waves larger; the rails'
  level 2.5 mm rms (waves 6 to 40 m), the line 2.5 mm (8 to 50 m), the cross
  level 1.5 mm over the 1.5 m between the rails (6 to 35 m; 2.5 mm until
  2026-11-15, a tester: the roll is very small, the sway and yaw the most);
  the line's errors reach the body as the speed grows (the wheelsets take
  them in their play in the gauge at walking pace): none to about 5 km/h,
  3 % at 10, a fifth at 20, half at 30, all from 54 km/h (until 2026-11-15
  at any speed: as much sway at 5 to 10 km/h as at speed); one average
  track everywhere since 2026-11-15 (a tester who drove the real lines: no
  good and bad track for a start; until then each node 0.6 to 1.6 of that,
  and one under 1000 m, taken for jointed, 1.3 times rougher); faded to
  nothing over 12 m at the node's ends. Each bogie takes them
  averaged over a 2.4 m wheelbase, in the car's axes; so each car meets the
  same errors as the car ahead, later.
- **Kicks** at a bogie: a rail joint dips it (1.2 to 3.8 mm a joint, from
  the node and the joint), a junction (a node change) knocks it and jolts it
  aside; the faster, the harder (|v| / 15 m/s, at most 2.2). Since
  2026-11-13 (testers: the switches swayed the body smoothly instead of
  throwing it, the joints were soft): a junction throws that end of the body
  aside 1.5 cm at 40 km/h, up to 2 cm from 80 (a little more or less each
  junction), on a stiff spring of its own (3.5 Hz, damping 0.55: at its
  most within 0.2 s, over within a second), and only a tenth of the old
  push goes into the slow sway; a joint or a frog knocks that end down by
  its depth times |v| / 15 m/s (at most 1.5) on another (7 Hz, damping 0.5,
  gone in half a second), and 0.4 of the old dip (0.3 at a frog) goes into
  the slow bounce. The slow sway itself now follows the suspension's own stiffness and damping (below).
- **Since 2026-11-14** (testers: at speed the throw jerked the body like a
  blow; it started with a step in the body's sideways speed, up to 2 g):
  a junction pushes that end of the bogie aside and back smoothly (a
  raised cosine over about 2.5 m of track, 0.12 to 0.5 s) under a spring of
  its own (2.5 Hz, damping 0.65): 2 mm at walking pace to 6 mm from
  100 km/h on a straight route, 1.6 times that where the bogie takes a
  curve under 1500 m (the diverging route's turnout curve), a little more
  or less each junction, times the panel's "Throws aside at switches"
  (0 to 2, 1 by default; `TrainSettings::switch_throws`). At 100 km/h the
  body goes some 3 to 5 mm aside, under a quarter of g.
- **The bogies' hunting:** a lateral wave of 16 to 28 m per car (the rear
  bogie's 4 % longer, its own phase), 3.5 to 6.5 mm from 5 to 25 m/s,
  swelling and fading over 120 to 340 m.
- **The curve:** the synthetic cant is made from the curvature and the
  design speed (up to 0.15 m of outer rail, 5.7 degrees); its `g sin(cant)`
  takes most of `v^2 / R` at line speed, the rest is a lateral force at the
  body's centre of mass: it shifts and rolls the body outwards about the
  roll centre below the centre of mass, and the pull and the brake move it
  along and pitch it (the front up under power, down under braking) through
  the suspension's stiffnesses and dampers (below). A
  turnout's diverging curve at the end of a node next to a junction gets a
  fifth of that cant (the track through a turnout is all but level), so the
  car does not bank with the line's five degrees there; while the bogies
  straddle the node boundary, the chord across the diverging routes is
  replaced by the length-weighted mean of their sections' curvatures.
  Whatever the track, the lean the viewer draws — the cant together with
  the body's roll — is hard-capped at 5.4 degrees (94.25 mrad) either side.
  The cap is applied after the cant is smoothed, so no curve can bank the
  locomotive further.
- **The body:** a rigid mass on its secondary suspension in six degrees of freedom — lateral, vertical and longitudinal shifts, roll, pitch and yaw — through the differential equation `M q'' + C q' + K q = Q` (8 sub-steps of the 0.05 s train step, semi-implicit Euler; bump stops at 6 cm aside, 5 cm up and down, 5 cm along, 0.05 rad roll, 0.02 rad pitch, 0.01 rad yaw). Each bogie carries half of the suspension in the three directions and of the roll pair: `K` and `C` are assembled from their stiffnesses (N/m, N*m/rad) and dampers (N*s/m, N*m*s/rad) through the bogie points' geometry (`y_b = y + z_b*pitch`, `x_b = x + z_b*yaw - h*roll`, `z_b = z + h*pitch`, with the suspension/roll centre `h = 1 m` below the centre of mass), so pitch comes from the two bogies' levels, yaw from their lines, roll from the cross level and from lateral forces at the centre of mass, and the body's inertia comes from its size (`m*L^2/12` for pitch, `m*(L^2+W^2)/12` for yaw, `m*(W^2+H^2)/12` for roll). The vertical stiffness and damping are the car's `FrameSpringStiffness` / `FrameSpringDamping` in N/m and N*s/m when present (held to 0.5 to 3.5 Hz and damping ratio 0.05 to 1.2; EP20's 2.8e5 keeps its low zeta 0.11), else by kind (passenger 1.1 Hz / zeta 0.34, engine 1.45 Hz / 0.45, freight 2.3 Hz less when loaded / 0.23, default 1.5 Hz / 0.2); the lateral pair is softer (frequency 0.8 of the vertical, engine 0.9; zeta 0.45, engine 0.5, freight 0.35), the roll pair sits at 0.85 of the vertical frequency (engine 0.9) with zeta 0.4 (engine 0.5, freight 0.3), the longitudinal pair at 2 Hz with zeta 0.35, and an engine's hunting is 0.6 of the others'. Each car's stiffness differs by a few percent (4 %) and damping by 8 % (a seed of its own), so no two cars move in step.
- **Standing** (since 2026-11-15): once its swing has died away (its
  springs' speeds under 1 mm/s and 1 mrad/s), the body rests on the track as
  it lies under the bogies, and sets off from there; after a stop it swings
  on a moment, then rests. Before, a standing train's bodies were not
  stepped at all: each kept the pose of the moment it stopped (the front
  dipped by the brakes) and a new one had none, so as it moved off the
  springs jumped to the track's errors and the brakes' dip came back up,
  a swing at walking pace (testers on the 2TE116: "только тронулся, его уже
  качает").
- **Drawn:** the body shifted and turned about a point 1.1 m above the rails;
  the bogies and the wheels without a bogie take the move back and stay on
  the rails (with RTS's model too). In the cab the player is in the cab
  stays at rest and the camera is carried as the body carries that point.
  The "Body sway" slider scales it.
- On a passenger car at 72 km/h on average track (`openrts_body_motion_test`):
  about 1.75 to 1.9 mm of sway, 0.049 to 0.051 degrees of roll, 1.55 to 1.7 mm
  of bounce rms, the roof's side 3.1 to 3.5 mm rms; two cars' sway correlates
  about -0.53. A 138 t
  locomotive at 72 km/h on the same track: 1.6 mm of sway rms (5.1 peak),
  1.2 mrad of roll rms (3.6 peak), 1.9 mm of bounce rms; about the same at
  100 km/h. Through a 300 m radius, 10 degree turnout it banks about 1 degree
  with the cant and the body together at 60 and 100 km/h (until 2026-11-26
  the full line cant banked it about 4.5 degrees). A turnout's short reverse
  arcs away from the junction itself get the same fifth of the cant: leaving
  Kaluga-2 track 6b over the four 25 m, R 191 m arcs of the crossover, the
  total lean fell from 4.18 to 0.84 degrees. A 2TE116 moving off
  (`openrts-train-check --dll ... --body`, te116.dll): to 13 km/h no sway or
  yaw, 0.5 to 1 mrad of roll (the rails' levels as they lie), 2 mm of bounce,
  the pull lifting the front 2 to 3 mrad.

## The exterior in the cab (`0x438D50`, parser `0x44247C`)

- **CONFIRMED** wagon type byte +32: bits 0-1 the `Cabin ( "x.s" n )`
  parameter, bits 4-5 `DoNotHideExtInCabin ( n ) & 3`, bits 6-7
  `DoNotHideExtInSalon ( n ) & 3`.
- On a camera change (`0x438D50`): entering the cab hides the car's exterior
  (its shape instance flag +88 = 20) unless bits 4-5 are set; putting the
  head out of the window (camera mode 4) shows it again (flag 0), back in
  the cab hides it. Bits 6-7 do the same for a salon.
- **CONFIRMED** the outside's simple insides: the car's `.sd` `shape`
  block `ESD_Interior_Parts ( n node ... )` (the car's setup, `0x4F0BC8`)
  marks those nodes and their children (node state bit 2). Whenever the
  outside is seen from the car's cab (`DoNotHideExtInCabin`, or the head
  out of the window) `0x438D50` hides them (state flag 1, `sub_4AC0D4`),
  and shows them back for an outside camera (`sub_4AC128`). The shunters'
  `DoNotHideExtInCabin ( 1 )` (ТЭМ2, ЧМЭ3) keeps the hood in sight from
  the cab, their `ESD_Interior_Parts` (the ТЭМ2: `cab_1`, `obich`, `ui`,
  `control`, doors, wipers) are the outside's own cab. openRTS
  (2026-11-22): the same, `ExteriorDetails::interior_parts`; before that
  their simple seats and desk stood in the 3D cab. The cab `.sd`'s
  `ExteriorNodes` (node state bit 4, `0x515434`) are hidden the same way;
  not in openRTS yet.
- **CONFIRMED** only the current cab or salon is drawn (`0x438D50` hands
  its object to the draw list, `sub_4E0954`); the cars coupled to it stay
  their outsides. Through the passage door one sees the next car's end wall
  (the ED9M), or its outside's simple insides (the VL80's section b), not
  its salon or cab.
- openRTS (2026-11-11, its own, the setting «Через открытую дверь
  перехода — салон или кабина соседнего вагона», on): while the engineer is
  in a car, the cars coupled at its passage doors (`WAGON_FRONT` /
  `WAGON_BACK`) have their cab views made and their shapes loaded; their
  door at that end opens and shuts with his; through his open door the
  next car's salon or cab is drawn, and its outside everywhere but there:
  the doorway (in his car's end wall at the door's point, the door's
  `InteriorPlane` across, 0.15 m wider each side and at least the
  gangway's 1.4 m, 2.4 m from its floor; when he stands in the gangway, the
  door's plane going on into it, moved to 0.15 m ahead of his eye, the
  cuts with it) is a `renderer::ModelPortal`, tested per fragment. Through it the next car's
  outside is cut beyond its end wall (its facing door's point, 0.05 m on)
  and in the doors' opening (the door's width and 0.1 m each side, 1.9 m
  high) from 0.45 m short of it: the ED9M's end door is part of its end
  wall's node (`ZADNICA`) and lies nearer than the salon's door point, so
  it showed, low-poly and shut. His own car's outside is drawn in the
  gangway between (from 0.15 m past his wall, not in the opening within
  0.45 m of it, no higher than the opening: the ED9M's blue roof edge
  stood over the gangway; without shadow): the plates and bellows of both halves of
  the gap, which neither room has (the ED9M: 1.46 m between the walls;
  before, holes to the ballast there). The test (`portal_keeps`:
  the line from the eye through it) is made in the camera's
  depth pre-pass too (GTAO and the light clusters of the experimental
  path: before, they saw the end wall in the doorway); the shadow passes
  draw both whole. Only while the doorway is in view (a corner of it
  within about 70 degrees of where he looks); with the setting «И через
  закрытую (сквозь её стекло)» (off by default) through his shut door's
  glass too. Its lamps light as its DLL says (with his own as many as
  RTS's config.ini Shader.NumLightsInt: 64 without it, 16 in the MDD build;
  8 until 2026-11-15, when the 2ES6's desk lamps past the eighth stayed
  dark). Each
  car sways on its own springs (`Car::body`: knocks at the rail joints,
  hunting and curves, pulling and braking), so the next car moves in the
  doorway; his own cab is drawn still and the eye carried (RTS), so the
  next car moves there by its own sway only. Walking in, the room is there
  at once, and he goes straight through (`walking.md`). Checked
  (`--capture-passage 0`): the ED9M's head car into car 2's `motor9.s`,
  the VL80k's section a into b's `cabin.s`.
