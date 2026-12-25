# Component pneumatics: the new brakes' first stage

Status, 2026-12-14: the architecture and the test plan; the library's
core with level 1, and its moving parts with the 395 built of them and
level 2, are done (see "Level 1 results" and "Level 2 results"). Stage 4:
the freight distributor 483 and the car are built of parts and pass the
stand's norms; trains run on the physical air behind an experimental
switch, in single player and on a server; `openrts-pneumatics compare`
and `bench` are there. The passenger distributor 292 and the ЭВР 305 of
parts followed the same day (see "Level 2 results: the 292 and the 305").
Off by default. The old
model ("realistic air", `simulation/src/realistic_air.cpp`,
[train.md](train.md)) stays the stable default.

The user decided on 2026-12-14 to begin the new brakes architecture with
a general pneumatic solver, not just a physical driver's valve 395. Other
driver's valves, distributors and brake systems, foreign ones included,
are to be built on the same solver later.

## Why

Testers rejected fitted limits in the old model (2026-12-13). Two
examples: the plateau and the 0.5 atm/s rise of a valve held in I. The
old model lumps the brake pipe into one volume per car. It cannot give
the measured push tables or the brake wave without such limits, so each
mismatch was closed with a number. What the old model computes
physically and what is fitted:

- **Physical:**
  - the pipe air's inertia and friction;
  - the orifices of the end cocks, of position VI and of the I channel;
  - the 483's chambers and holes (Krylov);
  - the 292's КДР;
  - the 305's release orifices.
- **Fitted:**
  - the laminar resistance;
  - the 395 relay's gain and feed;
  - the hose joints' wear factor;
  - the auxiliary reservoir and control chamber time constants;
  - the 292's plug rates;
  - the accelerator;
  - the emergency wave speeds (290 and 190 m/s);
  - the equalising reservoir's rates;
  - the position I table and its rise limit;
  - the brake force ×1.3.

Old-model runs also showed a slow service wave. In a 70-car freight
train, 0.75 atm out of the equalising reservoir drops the tail pipe by
0.16 atm in 12 s and by 0.38 atm in 36 s. At 36 s the tail cylinder is at
0.81 atm while the head's is at 1.62.

## Requirements (the user's, 2026-12-14)

1. A separate library, independent of the renderer, the network
   transport and the interface.
2. Reservoirs, pipes, orifices, valves, pistons and connections as
   reusable components.
3. Conservation of the air's mass, SI units, compressible flow modelled
   correctly.
4. A distributed brake pipe model. Its convergence is checked in the
   space step and in the time step.
5. The numerical solver's own step inside the simulation tick.
6. Compatible with the state ownership model and the server simulation
   of [protocol v2](net-protocol-v2.md).
7. The testers' notes and measurements are reference tests, not
   artificial limits.
8. The origin of every physical parameter, the assumptions, and what
   needs empirical calibration are documented.
9. Comparison plots of the old and the new model are built
   automatically.
10. Performance is checked with many long freight trains.
11. The new model is switched on experimentally per server or per
    single-player simulation. The old one stays the default.
12. The coupler swing break limits (v0.74.0) are provisional. Their tests
    are repeated after the new pneumatics is validated.
13. The brake force factor ×1.3 is investigated separately and not
    removed blindly.
14. Testers can check the physical model and its parameters, not only the
    end results.

## Architecture

### The library

- `pneumatics/` (sources) and `include/openrts/pneumatics/` (headers),
  CMake target `openrts_pneumatics`, namespace `openrts::pneumatics`.
- Depends on the C++ standard library only: no renderer, network, UI,
  Luau, track or train. `openrts_simulation` depends on it, not the other
  way round.
- Three kinds of data, kept apart:
  - **Definitions.** Immutable component parameters, shared by every car
    of a type. A definition knows nothing about a running train.
  - **Topology.** Which components exist in a network and how their ports
    connect. It changes only by a command applied between ticks (see
    "State ownership").
  - **State.** Plain arrays of numbers: the air mass in each volume, the
    mass flow through each pipe face, piston positions and velocities, a
    selector's position. It is serialised as it is, and nothing else is
    needed to resume a network.

### Units and conventions

- Inside the library everything is SI: absolute pressure in Pa, mass in
  kg, mass flow in kg/s, volume in m³, length in m, time in s,
  temperature in K, force in N.
- Gauge pressure is computed only at the boundary. Helpers convert to
  kgf/cm² (the technical atmosphere, 98 066.5 Pa, the "atm" of Russian
  gauges and of the old model), bar, MPa and psi. The atmosphere is
  101 325 Pa unless a scenario sets another value.
- A flow's sign is "from port a to port b". Each component documents its
  ports.

### Components

Each component has ports, a definition (parameters) and state slots. The
first set:

- **Volume.** A fixed volume `V`: air mass `m`, temperature `T`,
  pressure `p = m R T / V`. A **variable volume** has
  `V = V_dead + A·x`, with `x` a piston's position (a brake cylinder, a
  diaphragm's chamber).
- **Atmosphere.** A boundary at a fixed pressure and temperature.
- **Orifice.** Compressible flow through a restriction. Two
  parametrisations:
  - *Nozzle.* Discharge coefficient `Cd` and bore `d`, isentropic flow
    with choking below the critical pressure ratio (κ = 1.4).
  - *ISO 6358.* Sonic conductance `C` and critical pressure ratio `b`,
    as valve catalogues give them (a route for foreign equipment).

  Near equal pressures both laws are blended into a linear (laminar)
  law. Without it the flow's slope is infinite there and small volumes
  ring. The blend's width is a numerical parameter, documented and
  checked against the tests below. ISO 6358-3 also has a laminar region.
- **Pipe.** A distributed line split into cells: inner diameter,
  length, roughness, its cells' length (see "Convergence"). Hoses are
  pipes of their own diameter and length. A bend, a coupling or a cock
  adds a local loss `ζ` at a face. Friction uses the Darcy factor:
  `64/Re` when laminar, Haaland's (or Colebrook's) formula with the
  roughness when turbulent, blended between.
- **Connection (hose coupling).** Joins two cars' pipe ends through two
  end cocks. It may leak, as a worn coupling does: an orifice to the
  atmosphere. An uncoupled hose with an open cock is an orifice to the
  atmosphere.
- **Piston / diaphragm.** A moving element:
  - areas facing chambers (each a variable volume or a fixed one);
  - a spring with a rate and a preload;
  - static and sliding friction;
  - stops;
  - viscous damping;
  - optionally a mass.

  Without a mass it moves at the speed its unbalanced force over the
  damping gives once the force exceeds static friction. This is an
  over-damped first-order model, stable with the solver's step. It is
  usual for brake valves, whose diaphragms weigh little.
- **Seat valve.** An orifice whose area follows a piston's position: the
  curtain area `π·d_seat·lift` up to the port's area, with an opening
  offset (overlap). A **spool port** does the same for a slide valve.
- **Selector.** A rotary valve moved by a hand or a command (the driver's
  valve's handle, a cock). Each position opens a set of channels; a
  channel is an orifice whose area comes from the position's table.
- **Check valve.** One-way, with a cracking pressure.
- **Assemblies.** A pressure regulator (the 395's reducer), a flow
  regulator (the 395's stabiliser), a relay valve, a distributor, a
  driver's valve: each is a named graph of the components above, with
  its own ports. A car's pneumatics is itself an assembly: its pipe
  cells, hoses, end cocks, branch pipe, cut-out cock, distributor,
  reservoirs and cylinder.
- **Commanded elements**, for later stages: electro-pneumatic valves
  (ЭПТ, the ЭВР 305's), a compressor with a governor, valves a DLL or a
  Luau module drives. They take commands from their owner (the train's
  brain) and nothing else.

### Equations

- **Lumped volumes.** Mass balance: `dm/dt = Σ q_in − Σ q_out`.
  Isothermal at the volume's temperature (assumption A1).
- **Pipes.** One-dimensional isothermal flow with friction, on a
  staggered grid: masses in the cells, mass flows at the faces.
  - Mass in cell i: `dm_i/dt = q_(i−½) − q_(i+½) + q_branches`.
  - Momentum at face i+½: `dq/dt = A (p_i − p_(i+1)) / Δx` minus the
    momentum flux's difference (`q²/(ρA)`, upwinded) minus friction
    `f q|q| / (2 D A ρ)` minus the local losses `ζ q|q| / (2 A ρ Δx)`.

  The isothermal speed of sound `c = √(R T)` is about 290 m/s at 20 °C.
  It is a result of the model, not a parameter. The cars' branches and
  volumes slow a wave further, as they do in a real pipe.
- **Mechanics.** For each piston the forces: the pressures over its
  areas, the spring, friction, the stops. Massless pistons follow the
  damped law above; pistons with a mass are integrated semi-implicitly.

### The solver's own step

`Network::advance(tick)` is called once per simulation tick (`train_step`,
0.05 s). It splits the tick into `n` equal sub-steps. `n` is the smallest
count that keeps:

- the pipe's Courant number `(c + |u|)·dt / Δx` at most 0.8, and
- each piston's travel per sub-step at most a set share of its stroke.

`n` depends only on the topology, the parameters and the state, never on
wall time, so a run is reproducible.

Each sub-step:
1. Pistons move from the last pressures. Valve and channel areas follow.
   - Taken linearly implicitly: a piston's spring, the air in the volumes
     it moves (`A_face·A_volume·γ·p/V`), and its own valves (the flow a
     move would add, over the sub-step). Without the last, a relay on a
     small chamber (the brake pipe's head cell) slams its valve open and
     shut.
   - The sub-steps follow the pistons' whole travel over a tick (one going
     stop to stop each sub-step ends the tick still), remembered a few
     ticks.
2. Pipe face flows are updated: the pressure gradient and the artificial
   viscosity explicitly, friction and local losses implicitly per face (no
   system to solve).
   - **Artificial viscosity.** It is linear, von Neumann and Richtmyer's.
     A pipe cell gets an extra pressure `−α·c·(line outflow − inflow)/A`
     (α = 0.3). It works as a diffusion of `α·c·Δx`: it damps the staggered
     scheme's ringing behind a steep front, vanishes as the cells shrink,
     and is zero in a steady flow. It narrows the stable Courant number by
     `α + √(α² + 1)`.
   - It must be explicit. Its own share taken implicitly, with the
     neighbours' explicitly, also divided the pressure's push. The wave then
     went at `c/√(1 + 2·α·Courant)`, 14 % slow.
3. Each car's lumped subsystem (its device volumes, plus its pipe cells'
   masses with the face flows of step 2 held) is solved linearly
   implicitly: one Newton step of backward Euler on a small dense matrix
   (a car has a few to about fifteen nodes). Small, stiff chambers behind
   wide holes are stable at the pipe's step.
   - Each orifice's slopes are taken at least as the secant's,
     `q/(p_a − p_b)`. A choked flow's tangent does not see the downstream
     side rise, so one Newton step carried a small chamber past the equal
     pressure. With the secant's slopes backward Euler cannot cross it, and
     at the fixed point the flow is still the law's.
4. The masses are updated from the flows. Every flow takes from one side
   exactly what it gives the other, so the network's air mass changes
   only through the atmosphere and the sources. A test checks this to
   rounding.

**Sleep.** A car's subsystem whose flows and piston speeds stay below
thresholds for a set time sleeps. A train's network sleeps when all of
its parts do. A changed input (a handle, a cock, a command) or a waking
neighbour wakes it. Sleeping parts cost nothing, as standing trains cost
nothing in the dynamics.

### Thermodynamics and other assumptions

Each assumption gets a test that bounds its error, or a note why none
exists yet.

- **A1, isothermal air at a set temperature** (20 °C by default, the
  scenario's or the weather's later). A long, thin steel pipe trades heat
  with its walls quickly compared with braking times. Reservoirs emptied
  fast (emergency) cool, and their pressure dips for seconds before the
  walls warm the air back. The state already keeps a temperature per
  volume, so a polytropic or heat-transfer model can be added later. A
  test compares a blowdown under A1 with the adiabatic one, so the size
  of the error is known.
- **A2**, dry air as an ideal gas (R = 287.05 J/(kg·K), κ = 1.4). No
  humidity, condensation or ice.
- **A3**, one-dimensional flow in pipes: the friction factor from
  correlations, local losses as `ζ`.
- **A4**, an orifice's discharge coefficient constant (or per its data).
- **A5**, pistons and diaphragms are rigid bodies with linear springs and
  Coulomb plus viscous friction. Rubber's hysteresis is not modelled.
- **A6**, a car's pneumatic geometry comes from its type's assembly. Per
  car scatter (pipe roughness, leaks, valve friction) comes from the
  train's condition, as the old model's does.

### State ownership and the server (protocol v2)

These follow from [State ownership](net-protocol-v2.md#state-ownership-decided-2026-12-13):

- A train's pneumatic network belongs to the train's island. Only that
  island's step writes it, and it touches nothing outside its network.
- Each car's part of the network (its pipe cells, hoses, devices and
  their state) belongs to the car and moves with it. A coupling or a cut
  rebuilds the island's topology from the cars' parts in the serial phase
  and carries every component's state by the car's lasting number and the
  component's id within the car's assembly. No car's air is reset by a
  coupling.
- A hose coupled or uncoupled, an end cock turned, a cut-out cock, a
  handle moved by a client: each is a command applied in its phase,
  never a direct write from another owner.
- No global mutable state: definitions are immutable and shared, caches
  are per network. Fixed sub-steps and a fixed order inside a network:
  the same inputs give the same state whatever the thread or the order of
  islands. A test steps islands in shuffled orders.
- The state serialises as it is (save, snapshot, a network transfer of a
  train between servers later). Clients get the values they show (the
  pipe, reservoirs, cylinders, the equalising reservoir) in the server's
  updates, as now. The full state stays on the server.

### Parameters and their origin

- Every parameter is a value with a unit and an origin, in one of five
  classes:
  1. *passport or drawing*;
  2. *textbook or norm*, with the book and page or the norm's clause;
  3. *a tester's estimate*;
  4. *the old openRTS model (a fit)*, kept only for comparison;
  5. *needs calibration*: which measurable effect calibrates it, and
     against which reference test.
- The device data are files a tester can read and change without a
  rebuild (a mod folder may override them): JSON5 since 2026-12-14
  ("Device data" below).
- `openrts-pneumatics describe [prefix]` prints every parameter, its
  value, unit, origin class and source.
- `docs/pneumatics.md` keeps the table of origins for the shipped
  devices. The research behind it (Krylov's textbook, the testers' notes,
  the open sources) is summarised there with references.

### Integration in openRTS

Built at stage 4 (2026-12-14).

- **A switch, not a third brake model.** `TrainSettings::physical_air`
  (`Train::set_physical_air`) works under `BrakeModel::realistic`, so
  every place that asks for the realistic air (the cab, the gauges, the
  DLL bridge, F5, the network) goes on as it is. The adapter,
  `simulation/src/physical_air.*` (`detail::PhysicalAir`), takes the
  realistic air's place in the train's step, cut, join, reverse, save and
  restore. It fills the same `CarState` fields, in atm.
- **What it builds of the cars.** The network is built again whenever the
  makeup changes (a car's distributor, a driver's valve put on or off the
  pipe, a cut, a coupling, a turn, a saved game):
  - every car's pipe in cells of 3.5 m, its hoses in the joints; a joint's
    line is shut while the hoses are parted or a cock is closed; an open
    end cock on a free hose vents the pipe through 33 mm;
  - every freight car's 483 with its ЗР (78 l) and 14″ cylinder of parts;
    its load and release modes come from the car menu (by the car's mass
    until set); its release valve vents РК through 2 mm;
  - every passenger car's 292 with its ЗР (55 l, as the old model's) and
    the car's cylinder; its plug (К, Д, УВ) from the car menu; its
    release valve vents the ЗР. A car with the ЭПТ has its ЭВР 305 too
    (the 305-001 where the file says so), the switching valve between
    the two;
  - the 305's command mirrors the old model's ЭПТ: no ЭПТ wired or the
    line off releases; the engine's apply, hold and release are the
    brake valve and the lap valve both on, the lap valve alone, both off;
    a target pressure keeps РК within 0.03 atm of it. The old model's
    scatter of the cars' ЭПТ filling scales the brake valve's area;
  - at each engine whose controller works the pipe, the 395 fed from a
    main reservoir of the engine's volume. The controller keeps the УР
    (and the УК, except in I) at its value every sub-step. The handle is
    I, III, IV or VI by what the controller asks; II and V work as IV
    after the controller's УР. Every engine with a controller has the
    ЭПК's exhaust (26.5 mm);
  - every other distributor (an engine's own, a Luau script, a car
    under the auto mode 265А-1) runs as in the realistic air, on its
    car's pipe taken as one volume (its cells' mean). The air it takes or
    gives back goes out of or into every cell alike. Such a distributor,
    unless a 483, vents its car's pipe through 11 mm when its accelerator
    fires;
  - each joint's obstruction at the small flows of leaks, growing with
    the two cars' wear ("The joints' wear" below);
  - the pipe's leaks (the file's and the wear's) from every cell; a stop
    valve pulled vents 25 mm.
- **Sub-steps.** The network takes its own. Around it the adapter steps
  the controllers and the old distributors every 5 ms when a car's
  distributor runs as in the realistic air, every 12.5 ms when only the
  engines' do (the bench: 28 against 18 µs per car per step for a
  71-car freight train).
- **Emergency.** A 292 of parts is in emergency while its main piston
  stands past its service travel; its breakaway valve lifting marks the
  car where an emergency started (a fast fall, or an open end). An old
  model's 292 or 305 is in emergency when its accelerator fires. A 483 of
  parts counts in emergency when its pipe falls 0.08 MPa a
  second or more, or below 3.0 atm (past any service application), until
  it is charged again (`Train::emergency_cars`, the brake log).
- **Save.** The network's whole state is saved, the distributors' pistons
  with it, so a restored game runs on as saved (1e-6 atm apart in the
  test). A save holds a whole state whenever it comes (2026-12-19).
  Between a cut, a coupling, a turn or a car's air put anew and the
  next step the network is taken apart, each car's own part of it
  waiting for the network built at that step; a save cannot wait for
  the step (a paused game makes none; the server's autosave and a
  train's hand-over come between ticks), so it writes what waits: each
  car's part (`pa3.part`, with what the car was built of and whether it
  was turned, `pa3.partof`), or, between a load and the first step, the
  loaded network as it came. A game saved right after an uncoupling
  under a held brake and loaded is the unsaved game bit for bit, at once
  and 20 s on, after a coupling too, and saved twice with no step
  between (`tests/car_data_test.cpp`). Before, such a save kept only the
  cars' pressures: the 483's quick service chamber and the chamber under
  cuff 26 came back empty and the held brake went deeper.
  The realistic air's keys are written from the same state, so a
  save loaded with the switch off finds the distributors as they stood.
  Turning the switch at run time hands the distributors' remembered
  state over in both directions. `Train::set_air` (the network game, a
  cut that came empty) builds the network again from the cars' air.
- **The switch.** Single player: the Train window's brake settings,
  "Pneumatics (not ready)": "the pipe, the 395 and the ВР 483 of parts",
  with the note "Not ready: its numbers are not calibrated yet; for
  checks, not for driving." (testers 2026-12-14: say so where it is
  turned on). It is remembered as `physical_air`, off by default, and
  applies with the realistic air only; `--physical-air` turns it on for
  one run without remembering it. Server: `--physical-air`, the start
  form's "Its trains' pneumatics of parts (not ready)", with the same
  note, under "The server runs the players' trains", the console's
  `physair on|off`. It applies to the
  trains the server runs; a player whose own client runs his train
  follows his own switch.
- **Not built yet.** The engines' own distributors and their brake
  valves (254 and others); the two-pipe system's feed pipe.

### The joints' wear

Built 2026-12-14. Without it the new model's pipe in II stood almost
level along a train: 0.009 kgf/cm² head to tail at condition 6, where
the testers' practice is 0.13–0.14.
- **What it is.** Each joint's line carries an obstruction
  (`LineDef::obstruction`): Δp = R·q/(1 + |q|/q0) of the mass flow q. R
  holds back the small flows of the leaks. Past q0 it gives way, so a
  charge or a brake loses at most R·q0 (245 Pa, 0.0025 kgf/cm²) a joint
  to it. A worn hose's parted inner layer behaves so: a flap the flow
  pushes aside.
- **The numbers** are the realistic air's (class 4): R = 84.15 kPa·s/kg
  (its 1 atm per m³·atm/s), q0 = 2.91 g/s (its 0.0025 m³·atm/s), and the
  wear 1 + 16.5·leak² of the two cars' pipe leaks (atm/min), as the
  testers set it on 2026-12-13. A file may change them (`car.joint`).
- **Check.** `openrts-train-check <root> --charge 75 <ВЛ10's two
  sections> <tank car> --physical --condition c`, the steady pipe in II,
  head − tail, kgf/cm²:

| Condition | 1 | 3 | 6 | 10 |
|---|---|---|---|---|
| Without the obstruction | 0.025 | 0.015 | 0.009 | 0.00 |
| With it | 0.385 | 0.270 | 0.144 | 0.017 |
| Testers' practice | 0.39–0.40 | 0.28–0.30 | 0.13–0.14 | 0.04 |

  At condition 6 the old model gives 0.138 on the same train. With the
  obstruction the tail charges slower (its pipe at 4.5 in 578 s against
  510 at condition 6), and the last car's cylinder reaches 90 % of a full
  service in 26.7 s (22.7 without; 65 s at condition 1). In VI the head's
  pipe falls from 5 to 1 in 27.6 s on this train (the old model 38.5 s;
  the 3 s of ПТО-2014 is for the engine alone).

### Device data

Built 2026-12-14.
- **Where.** JSON5 files in `TRAINS/OPENRTS/PNEUMATICS` on any layer of
  the VFS: the game's folder, a mod (`MODS_OPENRTS`), `--mount`. They are
  read in the order of their names, a later file over an earlier one, at
  the start of the game and of the server
  (`simulation/pneumatic_devices.hpp`). A train takes them when its air
  is built: a coupling, a cut, a load.
- **What.** Six sections, 288 parameters (`pneumatics/src/params.cpp`):
  - `car`: the pipe, the hoses, the joints, ЗР, the cylinder;
  - `parts`: the end cock, the stop valve, the release valve, the ЭПК,
    the accelerator;
  - `vr483`, `vr292`, `evr305`, `valve395`: their definitions' numbers
    (`vr292.reservoir` is the passenger car's ЗР).

  A file gives only what it changes:

```json5
{
  vr483: { hole_32: { bore: 0.55 } }, // the bore before 1980
  car: { joint: { wear: 12 } },
}
```
- **Units.** As this document gives them: litres, mm, mm², N, N/m, N·s/m,
  kPa, kgf/cm² for the settings (the charging pressure, C1). An orifice
  is its bore and its Cd. The load mode's springs are arrays
  (`medium: [ {}, { rate: 30000 } ]`).
- **`describe`.** `openrts-pneumatics describe [prefix] [--root
  <installation>] [--json5] [--changed]` prints each parameter: its
  value, unit, origin class and source. `--root` reads that
  installation's files first and marks what they changed. `--json5`
  writes a file to start one's own from; `--changed` keeps only what
  differs.
- **Mistakes.** The game's log (and the server's) names the file, line
  and column of an unknown key, of a word where a number goes, of a group
  given a number, and says how many values differ from the built-in
  ones. A wrong key changes nothing else.
- **Not in a file.** The car's length (from the car), the main reservoir
  (the engine's), the modes (the car menu). In a train the controller
  keeps the УР, so `valve395.charging` and the feed valve's and
  stabiliser's numbers act on the stand only.

### The inspector

Built 2026-12-14 (a developer's idea from the testers' channel): a car's
air of parts as it runs, for the brakes' work and as a lesson in how a
brake works.

- **Opening it.** F5 (the car list), a right click on a car's row,
  "Pneumatics inspector (the air of parts)". The window follows that car
  through cuts and couplings. It shows the air of the trains this game
  runs; a train another computer runs (the server, its driver) says so.
  With the physical air off it tells where to turn it on.
- **The schema.** The car's chambers as boxes: the pipe's cells in the top
  row with the neighbours' pipes at the ends, the 483's magistral part
  (МК, М26, К; КДР, ЗК, РК) over its main part (ТЦ, ЗТК, ЗР), the 395's
  ГР, ПК, УК, УР, О9, СТ, С1. A 292 shows its chambers (К40 over the
  accelerator, the spool's, the plug's, the КДР) and a 305 its РК, relay
  channel and switching valve. Each box shows its pressure in kgf/cm² over
  the atmosphere, a blue bar from 0 to 9. The links between them (holes,
  valves, channels, hoses) are lines: orange where the air flows, thicker
  for more, an arrow the way it goes and the l/min beside it; grey when
  open with no flow; dark when shut. A link to the atmosphere ends in the
  ground mark beside its chamber. A distributor that runs as in the old
  model (an engine's, a script, the auto mode) shows its ЗР
  and ТЦ with a `*` and has no links. An engine's ТЦ\* is its cylinder
  as F5 shows it, the train brake's or the independent brake's, the
  higher; the box 254\* beside it is the independent brake's alone
  (testers 2026-12-17: the independent brake on, F5 said 4.00 and the
  inspector 0). The mouse over a box or a line shows
  its values under the schema; a click puts it on the graphs.
- **The tables.** Chambers: pressure in kgf/cm² and MPa, volume in litres
  (a boundary or the old model's: none). Pistons and diaphragms: travel
  in mm between their stops with a bar, speed, and the forces in N
  (+ towards the travel's +): the air on its faces, its springs, what its
  seats and stops hold, the unbalanced rest, its static friction; moving,
  on its stop or standing. Holes, valves, hoses: the two chambers (the
  flow's + way), opening in %, flow in l/min of free air (1.204 kg/m³),
  the drop in kPa. Each row has "On the graph".
- **The graphs.** The last 30, 60 or 120 s (ten samples a second of the
  air's own time, so a pause stops them): pressures, pistons' travel,
  flows, one graph each, up to 8 lines, each line's colour its own while
  it is ticked. The legend gives every line's value now, or at the moment
  under the mouse (one moment for all three graphs). "Freeze the graphs"
  stops the sampling.
- **Where it lives.** The names are English keys in
  `include/openrts/pneumatics/inspect.hpp` (`name_parts`, `part_names`;
  a chamber's is "SHORT: description"), their Russian in
  `ui/src/text_air.cpp`; `tests/ui_text_test` checks every name has its
  text. `Network::piston_forces` and `link_ends` give the forces and the
  ends; `Train::inspect_air(car)` gives the car's snapshot
  (`simulation/air_inspection.hpp`); `viewer/src/air_inspector.*` draws
  the window. A test opens it with `--capture-air-inspector <car, from 1>`
  (its text in the capture report).

## Test plan

### Evidence classes

Every expected value in a test carries its class. The user set the
classes on 2026-12-14:

1. Real measurements and normative data.
2. Testers' expert estimates.
3. Results of the old openRTS model. These are only for comparison and
   are never a reference for the new model's physical accuracy.
4. Assumptions and unconfirmed values.

A test passes or fails only on classes 1 and 2. Class 3 is plotted next
to the result. Class 4 is reported as a note.

### Level 1: numerical verification

Analytical solutions and conservation, no brake data:

- Mass conservation to rounding over long runs with couplings, cuts and
  cocks turned.
- An orifice against the isentropic formula, choked and unchoked; ISO
  6358 against its formula.
- A reservoir emptied through an orifice against the closed-form
  isothermal solution, and against the adiabatic one (bounds A1).
- A frictionless pipe: a step's front arrives at `L / c`, and a closed
  end doubles it.
- Joukowsky's step `Δp = ρ c Δu`.
- Steady laminar flow against Hagen–Poiseuille; steady turbulent flow
  against Darcy–Weisbach with the same factor.
- **Convergence in space.** The same 1 km pipe and a 70-car train with
  cells of 14, 7, 3.5, 1.75 and 0.875 m. Compared with the finest:
  - the front's arrival time;
  - pressure against time at the head, the middle and the tail;
  - the observed order of convergence.

  The default cell size is the coarsest whose error stays below 1 % of
  the arrival time and 0.01 kgf/cm² of pressure. These criteria are
  proposals, to agree with testers.
- **Convergence in time.** At the default cell size, Courant numbers 0.8,
  0.4, 0.2 and 0.1 give the same results within the same bounds.
- Determinism: the same scenario twice, and islands in shuffled orders,
  give bit-identical states.
- Sleep: a train charged and standing sleeps, and wakes on a handle
  moved or a cock turned with no jump.

### Level 1 results (2026-12-14)

`tests/pneumatics_test.cpp`, `openrts_pneumatics_test`.

**Orifices.** The nozzle law matches two textbook forms of the choked flow
to 1e-9 and the unchoked formula to 1e-12. ISO 6358 matches its formula.
The slopes match finite differences in the choked, unchoked and laminar
ranges.

**A 20 l reservoir from 6 to 3 bar abs through 2 mm.**
- Isothermal: 31.77 s, against 31.74 s for the closed form (0.09 %).
- Adiabatic, no wall heat: 23.85 s, against 23.83 s (0.09 %).
- So assumption A1 empties a reservoir 1.33 times slower than an
  adiabatic one in a fast discharge. A1 is an upper bound on the time.
  Which reservoirs need a heat model with a finite wall conductance (to
  calibrate, class 5) is decided at level 2 against the norms' times.

**Mass.**
- A network of reservoirs, a pipe, orifices and an adiabatic volume
  drifts by 1e-15 kg in 60 s with openings changed on the way.
- No mass is ever clamped at the floor.

**Frictionless 1 km pipe, 1 m cells.**
- The front arrives in 3.4468 s against `L/c` = 3.4473 s (0.015 %).
- The flow behind it matches Joukowsky's `A·Δp/c` to six digits.
- The closed end doubles the step.

**Steady flows.**
- Laminar (4 mm × 10 m): matches isothermal Hagen–Poiseuille to six
  digits.
- Turbulent (32 mm × 100 m, 6 → 5.8 bar): matches the isothermal friction
  law with Haaland's factor to six digits.
- The momentum's convective term, left out (A3), would change that flow
  by 0.05 % at Mach 0.03.

**Convergence in space.** A 1 km pipe whose head is let down from 5.0 to
4.5 atm at once, its end closed, 30 s. Compared with 0.875 m cells:

| Cell | Tail arrival error | Max error | RMS error |
|---|---|---|---|
| 14 m | 0.58 % | 0.044 atm | 0.0058 atm |
| 7 m | 0.09 % | 0.024 atm | 0.0024 atm |
| 3.5 m | 0.07 % | 0.017 atm | 0.0011 atm |
| 1.75 m | 0.07 % | 0.009 atm | 0.0005 atm |

- The observed order is 1.14 to 1.26: first order, as the artificial
  viscosity and a step input give.
- The maximum errors come from the moments the front passes. An
  instantaneous step is harsher than a relay valve's.
- The default cell is proposed at 3.5 m, four a 14 m car. It is to be
  confirmed with testers and against the performance of level 6.

**Convergence in time.** At 3.5 m cells, Courant numbers 0.8, 0.4 and 0.2
stay within 0.009 atm of 0.1.

**Determinism and state.** The same run twice is bit-identical. A state
taken by a network of the same topology goes on bit-identically.

**Sleep and stiffness.**
- Two volumes level out and sleep after 8 s; an opening wakes them.
- A 0.05 l chamber behind 5 mm from 20 l fills at the 0.05 s tick in one
  sub-step with no overshoot.

### Level 2: components

Each device on a test bench (its own ports to fixed volumes) against its
norms and data:

- The 395:
  - the equalising reservoir's rates in V, Va and VI;
  - II holding the set pressure;
  - the stabiliser's rate eliminating overcharge;
  - the relay's sensitivity and its feed capacity at a given leak;
  - I with its full opening to the main reservoir;
  - III and IV.
- The pipe of one car: its volume, its steady resistance at a flow.
- A distributor (later stages): its sensitivity to the pipe's rate
  (applies at a set rate, stays put at the softness rate), its cylinder
  filling and release times, its modes.

### Level 2 results (2026-12-14)

`tests/pneumatics_test.cpp` checks the parts, `tests/pneumatics_devices_test.cpp`
the 395 (`openrts_pneumatics_test`, `openrts_pneumatics_devices_test`).

**The parts.**
- **Brake cylinder.** A 356 mm cylinder fills from 78 l. Its piston goes
  out once, to the shoes. The air is kept to rounding while the volume
  grows, and both volumes end at the closed form.
- **Piston on a spring.** It settles at its force balance to 0.1 %
  without overshoot, at both 50 kN/m and 500 N/m. Static friction holds
  it while the force is below it.
- **Feed valve** (a diaphragm on a poppet). Without friction it settles
  at its set pressure. With friction it sticks and slips within its band,
  `2·friction/area`, as a real one does.
- **Handle and check valves.** A handle's channels open by position. A
  check valve stops at its cracking pressure and passes nothing
  backwards.
- **State.** Pistons and handles are in the state: a run repeats bit for
  bit, and a handed state goes on bit for bit.

**The 395 on the stand.** This is the norms' stand:
- a 20 l УР inside the valve;
- a 55 l reservoir standing for the brake pipe;
- the main reservoir held at 8.5 kgf/cm² (a 1000 l one for the
  throughput).

Pressures are in kgf/cm².

| Check | Reference | Class | Result |
|---|---|---|---|
| II from 0: the УР to the charging pressure | 30–40 s, [К] pp. 304–305 | 2 | 35.8 s |
| II from 0: the brake pipe while the УР charges | diagram, [К] p. 108: 7.6–7.7 from 6 s to 34 s, back at 39 s (read off) | 2 | 7.54 / 7.45 / 7.62 at 6 / 20 / 34 s, back at 38.9 s |
| I from 0 | ≈30 s, not slower than II | 3 | 30.9 s |
| V: the УР down 1.0 | 4–6 s, [К] pp. 102, 305 | 2 | 4.8 s |
| IV after V: the УР warms back | +0.2–0.3 after a full service, [К] pp. 102–103 | 2 | +0.21 in 60 s after −1.0 |
| VA: the УР down 0.5 | 15–20 s, [К] pp. 103, 305 | 2 | 18.5 s |
| II: an overcharge 6.0 → 5.8 | 80–120 s, [К] pp. 305, 337 | 2 | 83.8 s |
| II: from 6.3, 5.7 → 5.5 | 80–120 s, ПТО-2014 | 1 | 97.1 s |
| II, IV: a 2 mm leak | at most 0.15 off, [К] pp. 304–305 | 2 | 0.06 |
| II: a 5 mm leak | at most 0.15 off, ПТО-2014 | 1 | 0.06 |
| Throughput: 1000 l from 6.0 to 5.0, the pipe open | 9–12 s, ПТО-2014 | 1 | 10.7 s |
| III with a 1 mm leak | not fed; the УР follows the pipe down, [К] pp. 100, 102 | 2 | pipe 4.47, УР 4.50 after 60 s |
| VI: the first second | at least 0.8 (the distributors' emergency rate), [К] pp. 132, 154 | 2 | 2.0 |
| VI: 5.0 → 2.5 | at most 3 s, ПТО-2014 | 1 | 1.35 s |

The whole device test runs in 0.07 s.

Notes:
- **A1 does not hold for the УР.** VA meets its norm only if the УР's
  air cools as it is let down. The textbook says the same: 5–9 °C at a
  step, 17–19 °C at a full service, and the pressure rises back on lap.
  The УР therefore keeps the energy equation, with a wall conductance of
  3 W/K (about 30 s). The rise on lap after V comes out of it: +0.21 in a
  minute after a 1.0 reduction.
- **The structure matters, not only the numbers.** The feed valve
  watches the УР, as the textbook draws it, and hole Г lies between УК
  and УР. With these, the brake pipe's plateau while the УР charges from
  nothing comes out at the diagram's height and length, with nothing fit
  to it. The УК's volume (0.5 l) is a guess; the plateau hardly depends
  on it.
- **Who lets what down.** V and VA let the УР down (choke 8, hole 22),
  and the УК follows through Г. VI empties the УК (Ат2) and the pipe.
- **Files.** The 395's numbers are `DriverValve395Def`'s defaults; a file
  may override them ("Device data").

#### The 395's parameters

The classes are those of "Parameters and their origin":
- [К] is V. I. Krylov and V. V. Krylov, "Автоматические тормоза
  подвижного состава", 1983 (pages by the book);
- ПТО-2014 is the current rules for brake maintenance.

| Parameter | Value | Class | Source; what calibrates it |
|---|---|---|---|
| УР | 20 l | 1 | [К] p. 90 |
| УР's wall conductance | 3 W/K | 5 | VA's time; the УР's rise on lap after V |
| УК (over the piston) | 0.5 l | 5 | the plateau while the УР charges (hardly sensitive) |
| Hole Г, УК ↔ УР | 1.6 mm, Cd 0.7 | 1 | [К] pp. 99–100; II charging, 30–40 s |
| I: main reservoir → pipe | 16 mm (≈200 mm²), Cd 0.7 | 2 | [К] p. 98 |
| I: main reservoir → УК, hole 2 | 5 mm | 1 | [К] p. 101 |
| II: feed valve → УК; УК → stabiliser | 3 mm; 2 mm | 5 | not limiting |
| III: hole 9, channel К | 4 mm, 3 mm | 1 | [К] p. 101 |
| III: the check valve's cracking | 0.005 | 5 | III feeds no leak |
| VA: hole 22 | 0.75 mm, Cd 0.85 | 1; Cd 5 | [К] p. 103, countersunk to 1.5 mm; VA 15–20 s |
| V: choke 8 | 2.3 mm, Cd 0.7 | 1 | [К] p. 102; V 4–6 s |
| VI: pipe → air (channel 16, Ат1) | 12 mm | 4, to 5 | the old model's; ПТО-2014: 5.0 → 2.5 in at most 3 s |
| VI: УК → air, Ат2 | 5 mm | 1 | [К] p. 101 |
| The equalising piston | 100 mm | 5 | no drawing found; a search snippet says 100 mm |
| Its friction, static / sliding | 20 / 15 N | 5 | it must move at 40 N on the stand, [К] p. 305; the leak norms |
| Its damping; centring spring | 300 N·s/m; 2000 N/m | 5 | — |
| Supply valve | port 10.1 mm (≈80 mm²), Cd 0.9 | 2; Cd 5 | [К] p. 98; the throughput, ПТО-2014 |
| Exhaust valve (Ат3) | 8 mm | 5 | the pipe following the УР in V |
| The valves' lap; stroke | 0.2 mm; ±3 mm | 5 | — |
| Feed valve's diaphragm | 78 mm | 1 | [К] p. 98 |
| Its setting | 5.0 | the train's charging pressure | [К] p. 342; ПТО-2014 |
| Its spring; its port | 30 kN/m; 2 mm | 5 | sensitivity 0.005 MPa, [К] p. 100; the plateau's height |
| Stabiliser's diaphragm | 55 mm | 1 | [К] p. 98 |
| C2 | 0.45 mm, Cd 0.7 | 1 | [К] p. 98 |
| C1's pressure | 0.9 | 5 | the overcharge norms |

### Level 2 results: the 483 and the car (2026-12-14)

`tests/pneumatics_car_test.cpp` (`openrts_pneumatics_car_test`) builds a
loaded car of parts (`add_car`: the pipe, ЗР 78 l, a 14″ cylinder, the
483) and drives its pipe as the stand does. Then 100 such cars behind an
engine with the 395. Pressures in MPa.

| Check | Reference | Class | Result |
|---|---|---|---|
| ЗР from 0.40 to 0.45 | 25–45 s, [К] p. 312 | 2 | 41 s |
| ЗК and РК charged | 20 s to 4 min, [К] pp. 143, 153 | 2 | ЗК 54 s, РК 107 s |
| A fall of 0.02 in 50 s | brakes nothing, [К] p. 154, table 9 | 2 | 0 |
| A step of 0.06, loaded | 0.08–0.18, held 2 min, [К] p. 312 | 2 | 0.142, held |
| Full service, empty / medium / loaded | 0.14–0.18 / 0.28–0.33 / 0.39–0.45, [К] p. 145 | 2 | 0.166 / 0.305 / 0.424 |
| Full service to 0.35, hole 32 of 0.9 mm | 7–14 s, [К] p. 154 | 2 | 9.7 s |
| Emergency to 0.35, hole 32 of 0.9 mm | 7–14 s, [К] p. 154 | 2 | 7.6 s |
| The same, hole 32 of 0.55 mm | 16–22 s and 14–20 s | 2 | 18.7 s and 15.0 s |
| Released to 0.04 after full service | at most 60 s, [К] pp. 312–313 | 2 | 19.4 s |
| Flat mode: a rise of 0.03 | releases fully, table 9 | 2 | 0 |
| Flat mode: a slow rise of half the step | releases fully (40 %), [К] p. 155 | 2 | 0; a quarter keeps 0.204 |
| Mountain mode: a 0.12 step, rises to 0.41, 0.44, 0.50 | releases in steps, nearly off at the charging pressure, [К] p. 148 | 2 | 0.387 → 0.380 → 0.255 → 0 |
| 100 cars, VI: the wave | 290 m/s (240–340), table 9 | 2 | 251 m/s |
| 100 cars, VI: cylinders at 0.35, first / last | 10 / 30 s (at most 16 / 40) | 2 | 7.5 / 20.5 s |
| 100 cars, V to full service: the wave | 270 m/s (200–330), table 9 | 2 | 240 m/s |
| 100 cars, full service: 0.35, first / last | 13 / 40 s (at most 20 / 55) | 2 | 11.0 / 29.0 s |
| 100 cars, II after full service: the last at 0.04 | 60 s (at most 90), table 9 | 2 | 31.5 s |
| 100 cars, a first step of 0.06 | every car brakes and holds 2 min | 2 | 0.137–0.178, held |

The step by fig. 135 (a fall of 0.04 / 0.05 / 0.06): empty 0 / 0.086 /
0.103, medium 0 / 0.086 / 0.104, loaded 0 / 0.090 / 0.142.

Notes:
- **Valve 29 is its own piston.** Spring 9 pushes the diaphragm to
  braking over its whole travel and the pusher lifts valve 29. At lap
  after braking valve 29 stays open (КДР stands at ЗК), so the softness
  valve stays shut, as the book says. With valve 29 on the diaphragm
  itself, a step released through hole 40 by itself.
- **Valve 29's bore** sets the softness: wide open it lets ЗК down at
  about 0.004 MPa/s. At 1.5 mm, the tail of a 100-car train in service
  fell slower than that and never braked.
- **The charging side's stiffness** (40 kN/m, the plunger from 0.5 mm,
  holes 27 from 0.7 mm): the plunger opens at 0.02–0.03 MPa. At 1000 N/m
  any rise of 0.01 released a step.
- **A step of 0.04 in a long train hardly brakes.** The cylinders reach
  at most 0.024 and are off after 2 minutes. The 395's УР warms back by
  0.01 after it (0.015 after a step of 0.06), the pipe rises with it and
  the 483s release. Drivers' rule: a freight train's first step is
  0.06–0.08.
- The whole car test runs in about 10 s; the 100-car train costs about
  18 µs per car per tick (1316 nodes, 14.6 sub-steps a tick).

#### The 483's parameters

| Parameter | Value | Class | Source; what calibrates it |
|---|---|---|---|
| The car | ЗР 78 l, cylinder 14″, pipe Ø34.3 mm in 3.5 m cells, hoses Р17Б 0.71 m | 1 | [К] pp. 54, 241; ГОСТ 2593-2009 |
| МК with the branch's air | 0.5 l | 5 | — |
| ЗК / РК | 5.4 l (4.5 + 0.9) / 6.0 l | 1 | [К] pp. 140–142 |
| КДР | 0.1 l | 5 | "a small volume", p. 155 |
| The branch | Ø7 mm, Cd 0.8 | 1 | fig. 132 |
| Diaphragm 7 | Ø50 mm (2.0e-3 m²) | 5 | spring 9 against the plunger's 0.01–0.025, p. 155; table 9's release at 0.015–0.03 |
| Spring 9 | 20 N at lap; 1000 N/m | 1; rate 5 | p. 152 |
| The charging side past lap | 40 kN/m | 5 | the plunger at 0.02–0.03 MPa |
| Valve 29 | 0.6 mm, Cd 0.7; seat Ø6.2 mm, spring 8 N | 5 | ЗК down at 0.004 MPa/s; opens at ЗК 0.0015 over МК, p. 154 |
| Valve 30 | met after 1.5 mm, lifts 1 mm; spring 15 N | 1; spring 5 | p. 154 |
| Travel to the stops; each valve's step | 6.5 / 4.5 mm; 1.5 mm | 1 | p. 154 |
| Holes 27 | 2 × Ø1 mm, from 0.7 mm | 1; from 5 | p. 152 |
| The plunger | Ø1 mm, from 0.5 mm | 5 | p. 155 |
| Hole 21 (flat mode) | 0.6 mm | 1 | p. 153 |
| Hole 32 | 0.9 mm (0.55 before 1980) | 1 | p. 152 |
| Valve 10 | 2.5 mm | 5 | — |
| Holes 25, cuff 26 | 6 × Ø2 mm; КДР 0.15 MPa under МК | 1 | pp. 154–155 |
| Hole 40 | 0.9 mm | 1 | ЦВ-ЦЛ-732 (0.65 mm in 1983) |
| Softness valve 36 | 75 mm², spring 30 N | 5; spring 1 | opens at ЗК 0.4 MPa, p. 153; p. 152 (35 N on p. 310) |
| Hole 41 | 1.3 mm, Cd 0.9 | 1; Cd 5 | ЗР 0.40 → 0.45 in 25–45 s, p. 312 |
| Main piston | Ø108 mm, stroke 24 mm | 1 | pp. 141, 145 |
| Its stem's area | 1.2e-3 m² | 5 | fig. 135's slope |
| Spring 6 | 200 N; 10 kN/m | 1; rate 5 | pp. 141, 311; 7 mm at a fall of 0.04–0.05, p. 143 |
| Main piston's friction | 25 / 20 N | 5 | six cuffs on the stem |
| Equalising piston | 2.5e-3 m², stroke 20 mm | 5; stroke 1 | fig. 135; p. 145 |
| Exhaust, holes 24 / 47 | 2.8 mm | 1 | p. 143 |
| Brake ports | 4 + 4 × Ø3 mm, shut past 19 mm | 1 | pp. 144–145 |
| Stem hole (slow filling) | 1.7 mm | 1 | p. 145 |
| Extra channel КДР → ТЦ | 4.2 mm, shut at 10.2 mm | 1 | p. 144 |
| Hole 44, ЗК ↔ РК | 0.5 mm, shut at 7.8 mm | 1 | pp. 142, 144 |
| Load springs | empty 12.9 kN/m + 200 N; medium + 28.7 kN/m from 3.9 mm; loaded 47 kN/m + 300 N | 5 | fig. 135, the limits on p. 145 |

### Level 2 results: the 292 and the 305 (2026-12-14)

`tests/pneumatics_292_test.cpp` (`openrts_pneumatics_292_test`) builds
the passenger distributor 292 of parts (`add_distributor_292`: the
magistral piston 7 with the cutoff spool, the main spool, the buffer
stem, the switching plug К / Д / УВ, the accelerator with chamber 40 and
the breakaway valve) on the stand's ЗР of 78 l and 14″ cylinder at
130 mm (1983, fig. 258 and 259), and the ЭВР 305
(`add_evr_305`: РК, the diaphragm with its feed and exhaust valves, the
brake valve ВТ and the lap valve ВП, the switching valve). Pressures in
MPa.

| Check | Reference | Class | Result |
|---|---|---|---|
| ЗР from 0.40 to 0.45 | 15–25 s, [К] p. 308 | 2 | 22.5 s |
| ЗР from empty to 0.48 | 130–180 s, pp. 130, 308 | 2 | 166 s |
| Steps of 0.05 / 0.08: ТЦ | formula 38: 0.205 / 0.363, [К] p. 132 | 2 | 0.217 / 0.382 |
| A step of 0.03, held 1 min: ТЦ | 0.04 ± 0.01, p. 307; today at least 0.04 (732); formula 38: 0.099 | 2 | 0.117, held |
| Full service | formula 36: 0.407 | 2 | 0.407 |
| The pipe from 0.5 to 0.4 in 2.5–3 s | no emergency, p. 308 | 2 | none |
| Emergency, К: ТЦ to 0.35 | 5–7 s, pp. 133, 308 | 2 | 6.0 s |
| Emergency, Д / УВ: ТЦ to 0.35 | 12–16 s | 2 | 14.4 / 14.5 s |
| Released after emergency, К | 9–12 s | 2 | 10.3 s |
| Released after emergency, Д / УВ | 19–24 s | 2 | 21.7 / 21.7 s |
| Softness: a fall of 0.05 in 75 s | brakes nothing, p. 308 | 2 | 0 |
| 305-000: brake to 0.3 | 2.5–3.5 s, [К] p. 308 | 2 | 2.86 s |
| 305-000: lap after 0.375 | holds | 2 | 0.373 for 30 s |
| 305-000 / 305-001: released to 0.04 | 8–10 / 3.5–4.5 s | 2 | 9.4 / 4.0 s |
| The 292 brakes through the switching valve | the 305 off: the 292 fills the cylinder | 2 | 0.380, released in 9.0 s |
| The 305 held in brake 400 s | the cylinder rises towards the pipe's 0.5–0.52, p. 194 | 2 | ТЦ 0.497, ЗР 0.50 |

Notes:
- **A step of 0.03 is open in a train.** The textbook's stand norm
  (p. 307) is 0.04 ± 0.01 in the cylinder, today's (732) at least 0.04;
  the 292 of parts gives 0.117, about formula 38. In a train
  of ten cars (`tests/train_test.cpp`) a step of 0.032 brakes only the
  first two: further back the pipe falls slower than the ЗР flows back
  through holes 5 and 6 (about 0.002 MPa/s at the piston's start, 0.005
  MPa), the 292's softness. The old model braked every car to 0.13. The
  CIS rules allow a passenger train's first step of 0.03 whatever its
  length (see "Against today's norms"); the train test takes a step of
  0.05, which brakes every car.
- **The piston's damping** (1500 N·s/m) is what makes a step land on
  formula 38: with less the piston overshoots, the cutoff spool shuts
  early, and the piston sticks in its friction's dead band short of lap
  (a step of 0.05 gave 0.151 at 300 N·s/m, 0.183 at 800).
- **A spool's edge in series with a hole** is a wide orifice (Ø12) and
  the small chamber between them, so the hole alone sets the flow.
- **The 305's diaphragm** has its lower face on the cylinder, not on the
  relay channel: the channel is 0.1 l, and the solver's implicit valve
  term over so small a chamber held the diaphragm (the cylinder crept at
  lap, the release dragged).
- **Held in brake** the 305 lets the ЗР fill from the pipe through the
  292 and the cylinder follows it to the pipe's pressure, as the book
  says. The old model held the cylinder at its limit.
- The stand's numbers for the 292's plug holes (35, 31, 32, 37, 36) are
  their bores with calibrated Cd; every value, with its class and
  source: `openrts-pneumatics describe vr292` and `describe evr305`.

#### The 292's and the 305's parameters

| Parameter | Value | Class | Source; what calibrates it |
|---|---|---|---|
| The passenger car's ЗР | 55 l | O | the old model's |
| М / ЗК / КДР / chamber 40 | 0.6 / 0.5 / 1.0 / 0.3 l | 5; КДР 1 | КДР "около 1 л", p. 128 |
| Magistral piston | 64 cm²; friction 32 / 24 N; damping 1500 N·s/m | 1; 5 | R = 32 N, p. 132; formula 38 |
| Buffer stem, spring 13 | from 14.5 mm, 100 N, 40 kN/m | 1; rate 5 | p. 132; no emergency at a full service |
| Main spool | idle travel 7.5 mm; friction 55 / 45 N | 1; 5 | p. 128; release at a rise of 0.01–0.02, p. 133 |
| Holes 5 / 6 / 22 | 3 × Ø1.25 / Ø2 / Ø9 mm | 1 | p. 130; ЗР 0.40 → 0.45 |
| Service channel 19–23 | Ø7 mm, from 5.5 to 12 mm | 5 | the fill follows the pipe's fall |
| Plug К: 34 / release 32 | Ø5.5 / 18 mm² (Cd 0.53) | 1; Cd 5 | 5–7 s; 9–12 s, p. 133 |
| Plug Д, УВ: 35, 31 / 37, 36 | Ø2.5 (Cd 0.8) / Ø3 (Cd 0.63) | 1; Cd 5 | 12–16 s; 19–24 s, p. 133 |
| Accelerator piston, valve 23 | Ø40; 3.5 mm to the valve, its seat Ø10; channel 42 Ø11 | 5; 1 | pp. 128, 133 |
| Throttle 41 | Ø0.8 mm | 1 | p. 130, p. 307 |
| 305: РК | 1.5 l | 1 | p. 190 |
| 305: ВТ / ВП | Ø1.8 (Cd 0.7) / Ø1.3 mm (Cd 0.75; Ø2.0 on the 305-001) | 1; Cd 5 | pp. 193–194; p. 308's times |
| 305: diaphragm | 63.6 cm², ±2.5 mm, feed Ø6 / exhaust Ø10 | 5; stroke 2 | p. 308 |

### Level 3: reference tests

The catalogue of reproducible scenarios is being collected on
2026-12-14. It comes from the testers' notes and the discussion history,
in a readable form and as JSON5 for automatic runs. Each scenario gives:

- the train: locomotives, cars, masses, loads, brake equipment and its
  condition;
- the initial pressures and the speed;
- the profile and where the train stands on it;
- the driver's actions with exact times;
- what is measured, the expected values and their tolerances;
- the sources (messages, documents, test results) and the simulator's
  version.

Later corrections in the discussion replace earlier conditions, so a
known mistake is not repeated.

Topics:
- charging the pipe;
- service and emergency braking;
- release waves;
- the distributors' softness;
- leaks;
- the 395;
- short pushes of the handle to I;
- the train's longitudinal forces.

`openrts-pneumatics run <scenario>` runs one. It reports each measure
against its expectation and its class, and writes CSV and plots.

### Level 4: old against new

`openrts-pneumatics compare <scenario>` runs a scenario on the old model
and on the new one. It writes a plot per measure (pressures against time
at the head, the middle and the tail, cylinders, the equalising
reservoir), both curves and the reference points with their tolerances.
It also writes an index page of every scenario. The plots are SVG with
no external tools, so they are reproducible on any machine and can be
attached to a report.

### Level 4 results (2026-12-14)

`openrts-pneumatics compare [--scenario service|step|overcharge|emergency|charge|ep|all]
[--stock freight|passenger|ep] [--cars N] [--out folder]`
(`tools/pneumatics`). It runs a train through the train's own step, once
with the realistic air and once with the physical air:
- an engine of 184 t with the keyboard controller and a main reservoir of
  60 l;
- N cars (60 by default): `freight`, loaded cars of 94 t with the 483;
  `passenger`, cars of 58 t and 24.5 m with the 292; `ep`, the same with
  the ЭПТ (the 292 and the 305), the engine powering the line. The `ep`
  scenario brakes by the ЭПТ alone (the handle's V for 4 s, then III to
  60 s, II).

Each scenario writes a CSV (every 0.25 s: the УР and the pipe and
cylinder of the first, middle and last car under both) and an HTML page:
small multiples of the УР, the pipes and the cylinders, the new model
blue, the old one orange, light and dark, a crosshair with the values, a
table every 5 s. `index.html` lists the scenarios.

60 cars, pressures in MPa, times from the handle's move (the new
model with the joints' obstruction, run again 2026-12-14):

| Scenario | Measure | Old | New |
|---|---|---|---|
| Full service (V by 0.15, then III) | cylinders first / middle / last | 0.364 / 0.352 / 0.348 | 0.424 / 0.424 / 0.417 |
| | 0.35 reached first / middle / last | 24.8 / 60.8 s / not reached | 11.5 / 18.2 / 21.2 s |
| A step of 0.06, IV 120 s | cylinders first / middle / last | 0.140 / 0.129 / 0.125 | 0.162 / 0.178 / 0.195 |
| | 95 % reached first / last | 14.3 / 35.5 s | 4.0 / 7.2 s |
| | the last car's pipe at its lowest | 0.432 | 0.407 |
| Emergency (VI) | cylinders | 0.371–0.373 | 0.417–0.423 |
| | 0.35 reached first / last | 8.3 / 10.8 s | 7.8 / 13.8 s |
| Charging from nothing (II, main reservoir 9) | the last car's pipe at 0.45 / 0.47 | 400 / 510 s | 441 / 504 s |
| | at 600 s | 0.478 | 0.485 |

What the differences say:
- **Full service.** The 483 of parts goes to its loaded mode's limit,
  0.39–0.45 by the book. The old model stopped at 0.35–0.36. The new one
  also fills faster along the train: its pipe falls with the 483s'
  extra discharge.
- **A first step deeper at the tail.** The extra discharge of each 483
  takes the pipe 0.02 under the УР at the tail, and the 483s there brake
  harder. The controller holds the УР where it was set, so the УР's
  warming that lets the car test's step back (see "Level 2 results: the
  483 and the car") does not come here. Testers are asked which is
  nearer the real train.
- **Emergency.** The tail reaches 0.35 three seconds later: the physical
  pipe empties through the open ЭПК and the 483s' extra discharge, not
  at a set rate. Both are well inside table 9's 30 s.
- **Charging.** The physical pipe lets the last cars charge to the end:
  0.485 after 10 minutes against 0.478 (0.492 before the joints'
  obstruction).
- **A step on an overcharge** (`overcharge`, added 2026-12-14 for a
  tester's question): a full service, released in I until the УР is
  0.07 MPa over the charging pressure, then II; at 160 s, the overcharge
  still on, a step of 0.06 MPa from where the УР stands, IV.
  - Old: the cylinders 0.10 / 0.02 / 0 (first, middle, last): the head
    brakes, the tail not. Its pipe falls 0.036, the head's 0.05: the
    step comes on a pipe still uneven along the train.
  - New: every car brakes, about 0.17. Then the middle and the tail
    release in 30–40 s as their pipe rises 0.03 back to the УР after the
    dip (the flat mode releases at a rise of 0.015–0.03); the head holds.
  - A 292 brakes as soon as the pipe falls under what its ЗР has charged
    to (the testers' rule, and the old model's). A calibration point for
    stage 5, with the testers' practice.

A passenger train, 20 cars with the 292 (`--stock passenger --cars 20`):

| Scenario | Measure | Old | New |
|---|---|---|---|
| Full service | cylinders first / middle / last | 0.354 / 0.353 / 0.352 | 0.390 / 0.390 / 0.390 |
| | the pipe at lap (the УР 0.343) | 0.343 | 0.333–0.339 |
| | released to 0 after II | under 20 s | 20–40 s |
| A step of 0.06 | cylinders first / middle / last | 0.133 / 0.132 / 0.132 | 0.223 / 0.214 / 0.203 |
| Emergency (VI) | cylinders | 0.373 | 0.391 |
| | the first car's pipe 5 / 10 / 20 s after VI | 0.004 / 0 / 0 | 0.262 / 0.215 / 0.120 |
| Overcharge, then a step | cylinders first / middle / last | 0.119 / 0.109 / 0.106 | 0.195 / 0.230 / 0.226 |
| | after II (the УР 0.490, 0.007 over) | all held | the middle released at once, the tail within 100 s, the head held |
| | the first car's pipe in I | 0.562 | 0.697 |
| Charging (II) | the last car's pipe at 30 / 60 / 120 s | 0.376 / 0.435 / 0.474 | 0.398 / 0.442 / 0.468 |

With the ЭПТ (`--stock ep --cars 20`, the `ep` scenario): the old and the
new cylinders reach 0.373 / 0.389 in about 4 s and release alike
(0.116 / 0.126 at 6 s after II); the pipe stays near the УР in both.

What the differences say:
- **A step brakes as formula 38 says.** The car's cylinder (14″ at
  100 mm, 1.5 l dead) with a ЗР of 55 l gives 0.226 for 0.06; the new
  model 0.20–0.22. The old model's ratio of 2.5 gave 0.13. The
  passenger cylinder's rod travel (130–160 mm) would lower both the step
  and the full service (0.35 at 160 mm): it waits for the norms'
  comparison.
- **The emergency's pipe.** A 292's accelerator vents its pipe only
  until the pipe falls near its cylinder's pressure, and the cylinder's
  air and spring shut its breakaway valve (the book: "до давления в
  магистрали примерно 0,35 МПа", p. 133). After that the pipe empties at
  the head alone, through VI and the ЭПК. The old model vented every
  car's pipe to nothing in 5 s. The cylinders are full either way.
- **The release after an overcharge** is a 292's known weak point: II
  raises the pipe 0.007 over what its ЗР stands at after the step, under
  the 0.01–0.02 the 292 needs to release (p. 133), so it depends on each
  car's friction. Drivers release in I there. The old model held every
  car.
- **The pipe at the head in I** nears the main reservoir's pressure
  through the 395's wide channel (0.697 for 0.56 in the УР). The old
  model's pipe followed the УР.

### Against today's norms (2026-12-14)

The tables above check the devices against the 1983 textbook. Today's
norms were gathered on 2026-12-14:
- the CIS brake rules (Правила … по тормозам, protocol 60 of 2014, the
  2019 edition) — "СНГ";
- the repair rules 732-ЦВ-ЦЛ (2011, the same numbers in the 2023 edition)
  — "732";
- the RZD rules for engines 3508/р (2025) — "3508";
- GOST 33724.1, 33724.4 and 34434.

Pressures in MPa. ✓ inside the norm, ✗ outside it, — not measured yet.

| Device / train | Norm | Source | Ours | |
|---|---|---|---|---|
| 395, V: pipe 0.49 → 0.39 | 4.5 ± 0.5 s (4–5) | 3508 8.3.28.6; GOST 33724.1 | 4.8 s | ✓ |
| 395, VA: УР 0.49 → 0.44 | 15–20 s | 3508 | 18.5 s | ✓ |
| 395, II: УР 0 → 0.49 | 30–40 s | 3508 | 35.8 s | ✓ |
| 395, I: 0 → 0.49 | 20–30 s | 3508 | 30.9 s (the УР) | edge |
| 395, stabiliser: 0.59 → 0.57 after 0.63 | 80–120 s | 3508; GOST | 83.8 s (6.0 → 5.8 kgf) | ✓ |
| 395, a 2 mm leak in II, IV | falls ≤ 0.015 | 3508 | 0.006 | ✓ |
| 395, IV after a step of 0.05 | ± 0.01 for 3 min | 3508 | the УР warms +0.021 in 60 s after 0.10 | — |
| 395, the pipe after 0.15 and IV | rises ≤ 0.03 in 40 s | 3508; СНГ | — | — |
| 483, full service: empty / medium / loaded | 0.14–0.18 / 0.30–0.34 / 0.40–0.45 (GOST 0.29–0.33 / 0.39–0.44) | 732 16.3 | 0.166 / 0.305 / 0.424 | ✓ |
| 483, full service: the fill to 0.35 | 7–15 s (GOST 8–15) | 732 | 9.7 s | ✓ |
| 483, released after full service | ≤ 60 s | 732 | 19.4 s | ✓ |
| 483, a step | ≥ 0.06, no release by itself | 732 | 0.142 at a step of 0.06 | ✓ |
| 483, softness: 0.60 → 0.57 in 50–60 s | brakes nothing | 732 | tested at 0.02 in 50 s (the book's) | — |
| 483, a group of 100: the emergency wave | ≥ 275 m/s | GOST 33724.1 table 4.3 | 251 m/s (100 cars) | ✗ |
| 483, a group of 100: ТЦ 120 s after a step | 0.06–0.18 | GOST | 0.137–0.178 | ✓ |
| A freight car: emergency discharge | ≥ 0.08 MPa/s | GOST 34434 3.18 | VI's first second 0.2 | ✓ |
| 292, a step of 0.03 held 1 min | ТЦ **at least** 0.04, ± 0.01 | 732 39.2.3 | 0.117, held | ✓ |
| 292, emergency to 0.35: К / Д | 5–8 / 10–16 s (GOST 4–7 / 12–16) | 732 39.2 | 6.0 / 14.4 s | ✓ |
| 292, released after emergency: К / Д | 9–13 / 19–27 s (GOST 8–12 / 18–24) | 732; GOST | 10.3 / 21.7 s | ✓ |
| 292, two steps of 0.03, then slow charging through Ø0.8 | ТЦ under 0.04 in ≤ 70 s | 732 39.2.3 | — | — |
| 292, a group: the emergency wave | ≥ 250 m/s | GOST 33724.1 table 4.1 | — | — |
| 305: filled to 0.29–0.3 | 2.5–3.5 s (732: 3 ± 0.5; GOST 33724.4: 2.5–4) | 3508 19.7.2 | 2.86 s | ✓ |
| 305: released to 0.04 | 3.5–4.5 s (732: 4.5 ± 1; GOST: 3.5–5) | 3508 | 305-000 9.4 s; 305-001 4.0 s | ✗ / ✓ |
| Passenger train: a first step | 0.03–0.06, **whatever the train's length** | СНГ item 50 | 0.03 brakes 2 cars of 10 | ✗ |
| Freight train, empty: a first step | 0.04–0.06 | СНГ | 0.04 in a long loaded train: ≤ 0.024, off in 2 min | ✗ (to check empty) |
| Freight train, loaded: a first step | 0.05–0.08 | СНГ | 0.06: every car of 100 | ✓ |
| Train check: ТЦ after a full service, passenger / loaded | ≤ 0.41 / ≤ 0.44 | СНГ app. 5 | 0.390 / 0.424 | ✓ |
| Train check: release, passenger ≤ 80 axles | ≤ 25 s | СНГ app. 5 | 20 cars: 20–40 s to zero | ✗ (to 0.04: to measure) |
| Train check: release, freight ≤ 400 axles | ≤ 60 s | СНГ app. 5 | 100 cars: 31.5 s | ✓ |
| The pipe's tail under the head, ≤ 300 axles | ≤ 0.03 | СНГ p. 94 | 60 cars after 10 min: 0.015 | ✓ |
| ЭПТ: full braking | 0.37–0.39 | СНГ | 0.389 | ✓ |
| A passenger car's rod travel, cast iron | 130–160 mm at full service, 80–120 at a first step | СНГ table III.1 | 100 mm, fixed | ✗ |

What it says:
- **The 292's step of 0.03 on the stand is in the norm.** The current
  repair rules ask for at least 0.04 in the cylinder, held within
  ± 0.01 for a minute; the textbook's 0.04 ± 0.01 is the 1983 figure.
- **In a train a step of 0.03 is not.** The CIS rules let a passenger
  train's first step be 0.03 whatever its length; ours brakes only the
  head cars. The calibration this needs is the 292's softness in a
  train (holes 5 and 6 against the pipe's fall at the tail) and the
  rigging (below), not the stand.
- **The passenger car's rod travel.** 130–160 mm at a full service and
  80–120 at a first step means an elastic rigging: the travel grows with
  the pressure. Ours stops at 100 mm. With the norm's travel the full
  service falls from 0.390 to about 0.35–0.36 (the old model's) and a
  step of 0.06 from 0.20–0.22 lower.
- **The 305's default is the 305-000** of 1983 (the ВП's seat 1.3 mm,
  released in 9.4 s). Today's three documents ask 3.5–5.5 s, which the
  305-001's 2.0 mm gives (4.0 s).
- **The 483's emergency wave**, 251 m/s, is inside the textbook's
  240–340 but under GOST's 275 for a group of 100 (on its own stand, not
  a train).
- **Not measured yet:** the 395's lap after a step of 0.05 (± 0.01 in
  3 min) and its rise after 0.15 (≤ 0.03 in 40 s); the 483's softness at
  732's rate; the 292's release by slow charging and its group wave; the
  passenger release to 0.04.

### Level 5: results that depend on the pneumatics

- The coupler swing runs (`openrts-coupler-run`, request 2026-12-13-10)
  are repeated on the new model once it passes levels 1 to 3. The swing
  break limits are revised with testers if the swings change.
- **The brake force factor ×1.3.** With the new model's cylinder
  pressures, the brake pressing per axle is compared with the norms, per
  car type. Then it is decided what the factor stood for: low cylinder
  pressure, the files' forces, or the shoes' friction. It is removed or
  kept on that finding, not before.

### Level 6: performance

`openrts-pneumatics bench`:
- N freight trains of 70 to 100 cars;
- some charging, some braking, some releasing, some standing asleep;
- the time per car per tick, the share asleep, the sub-step counts.

The protocol's target is 15 000 cars on the map and about 500 moving
trains on two to four of the server's cores. The pneumatics' share is
measured against the dynamics' (2.2–3.4 µs per car per step on one core).
The default cell size and the sleep thresholds are set with this in view.

### Level 6 results (2026-12-14)

`openrts-pneumatics bench [--trains T] [--cars N] [--seconds S]` runs T
trains of an engine and N loaded cars through the train's step of
0.05 s. The trains do different things: charging, braking by steps,
releasing, standing at lap. It prints the time per car per step for both
models.

8 trains of 71 cars, 90 s, one core of a Ryzen 7 9800X3D:

| Model | µs per car per step |
|---|---|
| Realistic air | 0.84 |
| Physical air | 18.4 |

- The physical air costs about 17.5 µs more per car per step, five to
  eight times the train's dynamics. At that price one core doing nothing
  else steps the air of about 2 500 cars at the train's 20 steps a
  second. The protocol's 15 000 cars need the sleep of standing trains
  and more cores; until then the switch is for single player and small
  servers.
- Where the time goes: the 100-car train of the car test has 1316 nodes
  and takes 14.6 sub-steps a tick. Bigger cells (5 to 7 m) and the
  sleep of a balanced network are the first levers ("The solver's own
  step").
- With cars whose distributor runs as in the realistic air (a script,
  the auto mode), the adapter steps them every 5 ms (28 µs per car per
  step in the same bench before the engines-only case took 12.5 ms).
- `bench --stock freight|passenger|ep`, 4 trains of 21 cars, 60 s:
  freight 12.4, passenger (the 292 of parts) 17.7, with the ЭПТ (the 292
  and the 305) 21.2 µs per car per step; the realistic air 0.8 in each.
  A 292 has 9 chambers and 4 pistons; it sleeps no better than the rest
  until the network's sleep comes.

### What testers can check

- Every device's parameters with their origins (`describe`).
- Any scenario run with every volume's pressure, every flow and every
  piston's position recorded, not only the gauges (`run --probe all`).
- Their own scenarios and their own parameter values from files, with no
  rebuild: a JSON5 file in `TRAINS/OPENRTS/PNEUMATICS` ("Device data";
  `describe --json5` writes one to start from).
- The comparison plots with the old model and the reference points.
- Any car's air live in the game: the inspector (F5, a right click on a
  car), its graphs of every chamber, piston and link.
- The 395's equalising piston in a train, step by step (2026-12-20):
  `openrts-train-check <root> --charge <wagons> <engines> <wagon>
  --physical [--condition <1..10>] --relay-watch <s>`. The train charges
  for 15 minutes in II, stands that many seconds in II, then takes a step
  of 0.5 and stands as long in IV. Each step shows the УР, the pipe at
  the engine and at the first car, the piston's travel and speed, and the
  supply and exhaust valves' opening and flow. At the end it says how
  often the supply valve opened and how far the pipe went from the УР.
  With `--physical` the check reads the device data as the game does, a
  `--mount` folder's too.

## Stages

1. Architecture and test plan (this document). Done.
2. The library's core (volumes, orifices, pipes, the solver, sleep) and
   level 1. Done, 2026-12-14.
3. Pistons, valves, selectors; the 395 assembled from them; level 2 for
   the 395. Done, 2026-12-14.
4. The car's assembly with a distributor (483 first, then 292 and 305),
   the adapter in the train, the switch in single player and on the
   server, `compare` and `bench`, the joints' wear, the device data. Done
   2026-12-14.
5. Level 3 over the catalogue; calibration of the class-5 parameters;
   level 5 (coupler swings, ×1.3).
6. The testers' review. The new model becomes the default only after it
   passes and testers agree.

## Open questions

- **The 395's equalising piston sticks** (a tester's note 2026-12-20: the
  real piston is much more sensitive and holds the set pressure steadily,
  not in jumps).
  - `--relay-watch` shows it in a train: the piston stands until the pipe
    is 0.026 off the УР, jumps, and sticks again with the supply valve
    open, so the pipe overshoots the УР by 0.02 before it shuts. With 5
    cars in II this repeats every 13–14 s.
  - The cause:
    - its dry friction (20 N static, 15 N sliding, a guess) is over the
      19 N under which 3508/р item 8.1.10 has a ringed piston move
      "evenly, without sticking";
    - the double valve gives no force back while open.
  - At 3 N the pipe holds within 0.002–0.009 of the УР and IV's 2 mm
    leak takes 0.010 off, not 0.060. But III then feeds a 1 mm leak: the
    УК, let down through hole 9 and the check valve, stays above the pipe
    by more than the piston's band.
  - To do at stage 5: the friction by 3508, the supply valve's spring and
    the air on its seat, and III's path. 3508's table 8.9 also gives the
    piston, 99.5 mm in a 99.85 mm bush with a lapped metal ring, lifting
    4.5–6 mm (ours ±3 mm).
- The data format: JSON5 for the device data (decided 2026-12-14); the
  scenarios as the catalogue, JSON5 too.
- The convergence criteria (1 % of arrival time, 0.01 kgf/cm²): to agree
  with testers.
- Temperature: the УР needs its energy equation (level 2). Which other
  volumes need it (the distributors' chambers, the cylinders, the
  auxiliary reservoirs in an emergency) is decided at stage 4 against
  their norms.
- Which reference values of the catalogue are class 1 or 2. The
  catalogue marks them.
- For testers (2026-12-14):
  - the mountain mode's release steps: how much of the brake goes at
    each rise of the pipe;
  - the РК's charging time: p. 153 and p. 143 read differently (the test
    takes 1 to 4 minutes);
  - a first step of 0.04 in a long freight train: the УР's warming after
    it takes the extra discharge back and nothing brakes; is that how
    the train behaves;
  - the physical air brakes harder at full service than the old model
    (0.42 against 0.35–0.36 MPa loaded) and a first step deeper at the
    tail (see "Level 4 results"): which is nearer the real train;
  - a passenger train: a step of 0.06 gives 0.20–0.22 (formula 38) against
    the old model's 0.13, and a step of 0.03 brakes only the head (see
    "Level 2 results: the 292 and the 305"); after an emergency the pipe empties at the head
    alone; after a step on an overcharge II releases only some cars: is
    that the cars testers know.
