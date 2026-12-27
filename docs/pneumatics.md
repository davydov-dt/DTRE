# Component pneumatics: the new brakes' first stage

Status, 2026-12-14: the architecture and the test plan; the library's
core with level 1, and its moving parts with the 395 built of them and
level 2, are done (see "Level 1 results" and "Level 2 results"). Stage 4:
the freight distributor 483 and the car are built of parts and pass the
stand's norms; trains run on the physical air behind an experimental
switch, in single player and on a server; `openrts-pneumatics compare`
and `bench` are there. The passenger distributor 292 and the ЭВР 305 of
parts followed the same day (see "Level 2 results: the 292 and the 305").
2026-12-25 added the catalogue of references, checked automatically (see
"The catalogue of references"), the 395 wholly of parts in a train, the
engine's air way and the ЭПК 150. Off by default. The old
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
  - springs with a rate and a preload, each with the place it starts to
    act at. The spring of a valve the piston lifts off its seat carries
    that valve's air too;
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
    a target pressure keeps РК within 0.03 atm of it. РК goes no higher
    than the car's full service (3.8; `distributor_full_cylinder`), as in
    today's model: however long the braking is held, the cylinder stands
    at 3.8 (until 2026-12-25 4.9 after 400 s). The old model's
    scatter of the cars' ЭПТ filling scales the brake valve's area;
  - at each engine whose controller works the pipe, the 395 fed from a
    main reservoir of the engine's volume. Between the reservoir and the
    valve and between the valve and the pipe stand the blocking device 367
    and the pipes (`parts.valve_way`). The valve works by itself
    (2026-12-25): its handle stands where the driver holds it (I, II, III,
    IV, VА, V, VI), and its channels fill and let down the УР and the УК.
    The controller hands over the handle, the charging pressure (the feed
    valve's screw) and the time of an overcharge's removal (the
    stabiliser's), and takes the УР back from the air for the gauge, the
    САУТ and the DLLs' devices (`EngineDemands::valve_395`,
    `EngineInputs::equalising`). The УР is set anew only when something
    else changed it;
  - a valve that keeps the УР itself (the 334, a DLL's, the САУТ while it
    brakes): the controller keeps the УР (and the УК, except in I) at its
    value every sub-step, and the handle is I, III, IV or VI by what it
    asks;
  - at every engine with a controller, the ЭПК 150 of parts: tripped, it
    opens its breakaway valve, which shuts by itself with 0.15 MPa left in
    the pipe ("The ЭПК 150" below);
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
  test). The УР of a valve that keeps its own is written apart too
  (`pa3.valve`). A save holds a whole state whenever it comes (2026-12-19).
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
- **What.** Seven sections, 309 parameters (`pneumatics/src/params.cpp`):
  - `car`: the pipe, the hoses, the joints, ЗР, the cylinder;
  - `parts`: the end cock, the stop valve, the release valve, the
    accelerator, an engine's way to its driver's valve and from it;
  - `vr483`, `vr292`, `evr305`, `valve395`, `epk150`: their definitions'
    numbers (`vr292.reservoir` is the passenger car's ЗР).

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
  (the engine's), the modes (the car menu). In a train the driver sets
  the charging pressure, so `valve395.charging` acts on the stand only.
  `valve395.stabiliser` is the stabiliser's screw at the usual 100 s for
  0.2; another time from the train's settings turns it from there.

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
  ГР, ПМ and ТМк (the pipes at the valve), ПК, УК, УР, О9, СТ, С1 and the
  ЭПК's chamber. A 292 shows its chambers (К40 over the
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
| II from 0: the УР to the charging pressure | 30–40 s, [К] pp. 304–305 | 2 | 34.5 s |
| II from 0: the brake pipe while the УР charges | diagram, [К] p. 108: 7.6–7.7 from 6 s to 34 s, back at 39 s (read off) | 2 | 7.76 / 7.76 / 7.76 at 6 / 20 / 34 s, back at 37.2 s |
| I from 0 | ≈30 s, not slower than II | 3 | 30.9 s |
| V: the УР down 1.0 | 4–6 s, [К] pp. 102, 305 | 2 | 4.5 s |
| IV after V: the УР warms back | +0.2–0.3 after a full service, [К] pp. 102–103 | 2 | +0.21 in 60 s after −1.0 |
| VA: the УР down 0.5 | 15–20 s, [К] pp. 103, 305 | 2 | 18.5 s |
| VA: how far the УР fell when the pipe began to | at most 0.2, 3508 8.3.28.8 | 1 | 0.03 |
| II: an overcharge 6.0 → 5.8 | 80–120 s, [К] pp. 305, 337 | 2 | 83.8 s |
| II: from 6.3, 5.7 → 5.5 | 80–120 s, ПТО-2014 | 1 | 97.0 s |
| II, IV: a 2 mm leak | at most 0.15 off, [К] pp. 304–305 | 2 | 0.13 |
| II: a 5 mm leak | at most 0.15 off, ПТО-2014 | 1 | 0.13 |
| II: a 1 and a 2 mm leak, the pipe's largest change in 1 s | no jerks (testers 2026-12-20); 0.01 is our number | 3 | 0.002 |
| Throughput: 1000 l from 6.0 to 5.0, the pipe open | 9–12 s, ПТО-2014 | 1 | 10.1 s |
| III with a 1 mm leak | not fed; the УР follows the pipe down, [К] pp. 100, 102 | 2 | pipe 4.47, УР 4.50 after 60 s |
| VI: the first second | at least 0.8 (the distributors' emergency rate), [К] pp. 132, 154 | 2 | 2.1 |
| VI: 5.0 → 2.5 | at most 3 s, ПТО-2014 | 1 | 1.25 s |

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
  and the УК follows through Г. VI empties the УК (Ат2), the pipe and the
  УР itself (recesses УР3 and УР4, hole 9 and channel 16, [К] p. 103).
- **Files.** The 395's numbers are `DriverValve395Def`'s defaults; a file
  may override them ("Device data").

#### The relay without jerks (2026-12-25)

Testers (2026-12-20): the real piston is much more sensitive and holds
the pressure steadily, not in jumps. Ours stood until the pipe was 0.026
off the УР, jumped, and stopped with the valve open, and the pipe
overshot the УР by 0.02. With 5 cars in II this repeated every 13–14 s.

- **The cause.** The static dry friction (20 N) was above the sliding one
  (15 N), and an invented soft spring (2000 N/m) held the piston. A piston
  with such a pair of numbers cannot stop at a small opening: it breaks
  loose and slides past. The feed valve's diaphragm did the same (1.0 and
  0.75 N), and its jerks went through the УК to the relay.
- **What was done.** The invented centring spring and lap are gone. The
  piston stands between two real seats:
  - down, it lifts the supply valve off its seat, against its spring and
    the main reservoir's air under it;
  - up, it lifts its stem off the hollow valve, against the brake pipe's
    air on its bore.

  The sizes and the spring are 3508/р's (tables 8.9 and 8.10), the tail
  and the bore are measured on [К] fig. 80. One friction, at rest and
  moving: 10 N, a guess. The norms hold it from above: 39 N in an oiled
  bush (3508 8.3.10), 30 N by the 2 mm leak (0.15), 25 N by the
  pipe's even fall in III, and with the engine's air way 15 N by the
  5 mm leak (0.15).
- **What had to follow.** The relay now holds the pipe under the УК by its
  insensitivity, so the plateau of 7.6–7.7 on [К]'s diagram needs the feed
  valve's port at 2.2 mm (it was 2). V's choke has Cd 0.75 (it was 0.7):
  the norm is the pipe's, and that lags the УР. The travels of the feed
  valve's and the stabiliser's diaphragms are 3508/р's 0.8 mm, no longer
  guesses.
- **What came of it.** On the stand, at leaks of 1 and 2 mm, the pipe
  changes by at most 0.002 in a second (up to 0.11 before). In a train
  (ВЛ10's two sections and 5 tank cars, condition 6, II) the piston
  stands at a small opening, and the pipe at the engine moves by 0.003 in
  a minute.
- **What follows.** To open the supply valve the pipe must be under the
  УР. While the train takes air, the pipe at the valve stands
  0.10–0.14 under the УР. The norm at a 2 mm leak is 0.15. Testers
  are asked whether the real valve does so.
- **III.** It still feeds no 1 mm leak: the pipe and the УР go down
  together.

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
| V: choke 8 | 2.3 mm, Cd 0.75 | 1; Cd 5 | [К] p. 102; V: the pipe from 5.0 to 4.0 in 4–5 s, 3508 8.3.28.6 |
| VI: pipe → air (channel 16, Ат1) | 12 mm | 4, to 5 | the old model's; ПТО-2014: 5.0 → 2.5 in at most 3 s |
| VI: УК → air, Ат2 | 5 mm | 1 | [К] p. 101 |
| VI: УР → air (УР3, УР4, hole 9, channel 16 in series) | 2.4 mm, Cd 0.7 | 3 | the way: [К] p. 103; its size by the testers: the УР from 5 to 0 in 40–45 s |
| The equalising piston (its bush) | 99.85 mm | 1 | 3508 table 8.9 |
| Its friction, at rest and moving | 10 N | 5 | at most 39 N, 3508 8.3.10; the leak and sensitivity norms; a difference between the two jerks |
| Its damping | 300 N·s/m | 5 | — |
| Supply valve: its spring | 111.8 N on the seat, 5.32 N/mm | 1 | 3508 table 8.10: 40 mm free, 19 mm under 111.8 ± 11.2 N |
| Supply valve: its seat; its tail in the cuff | 18 mm, a 45° chamfer; 13 mm | 1; 2 | 3508 table 8.9; [К] fig. 80: 12.4–13.6 mm |
| Supply valve: its port; its lift | 10.1 mm (≈80 mm²), Cd 0.62; 2.5 mm | 2, Cd 5; 1 | [К] p. 98; Cd a sharp edge's, the throughput with the engine's way; 3508 table 8.9: 2.01–3.03 mm |
| Exhaust valve (Ат3): its bore; its lift | 9 mm; 5.3 mm | 2; 1 | [К] fig. 80; 3508 table 8.9: 4.5–6.09 mm |
| Feed valve's diaphragm; its travel | 78 mm; 0.8 mm | 1 | [К] p. 98; 3508 table 8.9 |
| Its setting | 5.0 | the train's charging pressure | [К] p. 342; ПТО-2014 |
| Its spring; its port; its friction | 30 kN/m; 2.2 mm; 1 N, at rest and moving | 5 | sensitivity 0.005 MPa, [К] p. 100; the plateau's height |
| Stabiliser's diaphragm; its travel | 55 mm; 0.8 mm | 1 | [К] p. 98; 3508 table 8.9 |
| C2 | 0.45 mm, Cd 0.7 | 1 | [К] p. 98 |
| C1's pressure | 0.9 | 5 | the overcharge norms |
| The engine's way: main reservoir → valve and valve → pipe (`parts.valve_way`) | 11.8 and 17.5 mm, Cd 0.7; pipes of 2 and 2 l | 5 | the sum: СНГ app. 5, 1000 l from 6.0 to 5.0 in 9–12 s in I, 16–20 s in II; the sharing: a 5 mm leak lowers the pipe by 0.15 at most (СНГ), so no less than 16.5 mm on the pipe's side |

#### The push in I: the engine's way (2026-12-25)

In I the valve joins the main reservoir to the pipe through ≈200 mm². Our
head of a short pipe rose to the main reservoir's pressure within a
second, and the ЭП2К with 14 cars got 7.95 after 2 s in I, not the
5.8–5.9 of the live train (testers).

- **What was missing.** On an engine the blocking device 367 and the 1″
  and 1¼″ pipes stand between the main reservoir and the valve and between
  the valve and the pipe; ours stood right on both. [К] says the same
  (p. 118): the 367M's channel between the main line and the brake pipe is
  narrow, and the tape shows no overcharge in I.
  There is a norm for the whole way (СНГ app. 5): with an end cock open,
  1000 l fall from 6.0 to 5.0 in 9–12 s in I and in 16–20 s in II. Ours
  took 3.6 s in I, and the 10.7 s of II used to be read against I's norm.
- **What was done.** Two restrictions with their pipes' volume: main
  reservoir → valve and valve → pipe. Their size is by that norm and by
  the 5 mm leak's, not by the push. The push has no limit: it is what the
  way lets through.
- **What came of it.** 1000 l from 6.0 to 5.0: 10.1 s in I,
  17.2 s in II.

| The pipe's rise at the valve, atm | Testers | Before | After |
|---|---|---|---|
| I for 1 s, a pipe of 50 / 100 / 200 m | 2.7 / 1.42 / 0.83 (reckoned) | 2.62 / 2.29 / 2.13 | 1.86 / 1.16 / 0.92 |
| I for 2 s, 100 / 200 / 400 m | 2.7 / 1.42 / 0.83 (reckoned) | 2.45 / 2.17 / 2.14 | 1.73 / 1.17 / 1.08 |
| ЭП2К + 14 cars, I for 2 s from 5.1: the pipe | 5.8–5.9 (a live train) | 7.95 | 6.50 |
| 2ТЭ116 + 54 gondolas, I after a step of 0.7: in 1 s | +1.06 | +3.28 | +1.23 |

- **What is still not there.** The testers' reckoning takes an even feed
  and spreads the air over the whole pipe at once. Ours feeds less as the
  pipe nears the main reservoir, so a short train gets less (50 m in 1 s:
  1.86 instead of 2.7), and a long pipe's friction holds its head up,
  so it gets more there (400 m in 2 s: 1.08 instead of 0.83).
  Nothing was fitted to these rows.
- **The list of differences did not only shrink here.** While the valve
  stood right on the main reservoir, some rows were met by accident: too
  strong a feed hid something else. With the real way they are missed and
  went on the list:
  `push.1.50`, `push.2.100`, `push.2.150`, `push.lead`, `vi.emu`,
  `t07.fall`.

#### The valve in a train wholly of parts (2026-12-25)

Until now only the relay was of parts in a train: the controller took the
УР along at rates of its own. Now the УР's rates, its warming on lap and
the pipe's hump in II are the valve's.

| In a train | Reference | Before | After |
|---|---|---|---|
| The pipe's hump over the charging pressure in II, 8 passenger cars: from nothing / after a step / after a full service | 1.2–2.3 / 0.5–1.6 / 0.2–1.3 (testers) | −0.6 / −0.1 / −0.1 | 2.2 / 1.0 / 1.2 |
| The УР to 4.95 in II after a step of 0.8 / after a full service | ≈4 / ≈12 s (testers) | 3.0 / 6.2 s | 4.8 / 10.2 s |
| VI: the УР from 5.0 to nothing | 40–45 s (testers) | 3.5 s | 43 s |
| 2ТЭ116 + 54 gondolas, II after 6 s in I: the pipe to 5.6 | 0.4–0.6 atm/s (testers) | never fell | 1.7 atm/s |

- **What went on the list of differences.** While the controller kept the
  УР, its fitted rate met the row `vi.straight`.
- **The УР's leak** by the brakes' condition is today's model's (the norm,
  3508 8.3.28.9: at most 0.1 in 3 min).
- **Today's model has not changed.** The controllers keep the УР as
  before until the air tells them it keeps it itself.
- **The electric brake's vent, the combined valve, a DLL's vent** with the
  handle elsewhere than VI open the engine's pipe through a stop valve's
  hole (25 mm): the model has no device of its own for them.

#### The ЭПК 150 (2026-12-25)

The ЭПК was a hole of 26.5 mm, fitted so that the pipe stood at 2.0–2.5 in
II while the valve fed it harder than the norm. It is now the book's
device ([К] pp. 228–230, fig. 190):
- the breakaway valve 3 lies on a 25 mm seat; the pipe fills the chamber
  over it through hole М, 0.8 mm;
- a trip opens valve 7 and vents the chamber: the pipe lifts the breakaway
  valve and goes out through it;
- at 0.15 MPa the spring shuts the valve, tripped or not. From there the
  pipe goes only through М and valve 7, about 0.2 a minute on a 55 l
  stand.

| Check | Reference | Class | Result |
|---|---|---|---|
| Stand, a 55 l pipe: the valve shut at | 1.3–2.0, [К] pp. 230, 307 | 2 | 1.43 |
| An engine, the ЭПК tripped, II: the pipe | 2.0–2.5 (testers) | 3 | 1.64 |
| The same, I | as II (testers) | 3 | 1.55 |
| The same, III after 2 min | to nothing (testers); by the book the valve shut before | 3 | 1.41 |

| The ЭПК's parameter | Value | Class | Source |
|---|---|---|---|
| The breakaway valve's piston | 51 mm | 2 | measured on fig. 190 |
| Its lift | 7.5 mm | 1 | [К] p. 307: 6–9 mm |
| Shuts with the pipe at | 1.5 | 1 | [К] pp. 230, 307: 0.15 +0.05 −0.02 MPa |
| Its spring | 6 N/mm | 2 | fig. 190: the wire, the diameter, the turns |
| Its friction; damping | 10 N; 200 N·s/m | 5 | — |
| The chamber over the piston | 0.05 l | 5 | by fig. 190 |
| Hole М | 0.8 mm | 1 | [К] p. 307 |
| Valve 7 | 5 mm | 5 | wide against М |
| Seat; port | 25 mm; 18.5 mm | 2 | fig. 190: the channel, the gap round the nut and the outlet in series |

### Level 2 results: the 483 and the car (2026-12-14)

`tests/pneumatics_car_test.cpp` (`openrts_pneumatics_car_test`) builds a
loaded car of parts (`add_car`: the pipe, ЗР 78 l, a 14″ cylinder, the
483) and drives its pipe as the stand does. Then 100 such cars behind an
engine with the 395. Pressures in MPa; the train was run again on
2026-12-26, with the valve of parts.

| Check | Reference | Class | Result |
|---|---|---|---|
| ЗР from 0.40 to 0.45 | 25–45 s, [К] p. 312 | 2 | 41 s |
| ЗК and РК charged | 20 s to 4 min, [К] pp. 143, 153 | 2 | ЗК 54 s, РК 107 s |
| A fall of 0.02 in 50 s | brakes nothing, [К] p. 154, table 9 | 2 | 0 |
| A step of 0.06, loaded | 0.08–0.18, held 2 min, [К] p. 312 | 2 | 0.141, held |
| Full service, empty / medium / loaded | 0.14–0.18 / 0.28–0.33 / 0.39–0.45, [К] p. 145 | 2 | 0.166 / 0.305 / 0.424 |
| Full service to 0.35, hole 32 of 0.9 mm | 7–14 s, [К] p. 154 | 2 | 9.7 s |
| Emergency to 0.35, hole 32 of 0.9 mm | 7–14 s, [К] p. 154 | 2 | 7.6 s |
| The same, hole 32 of 0.55 mm | 16–22 s and 14–20 s | 2 | 18.7 s and 15.0 s |
| Released to 0.04 after full service | at most 60 s, [К] pp. 312–313 | 2 | 19.4 s |
| Flat mode: a rise of 0.03 | releases fully, table 9 | 2 | 0 |
| Flat mode: a slow rise of half the step | releases fully (40 %), [К] p. 155 | 2 | 0; a quarter keeps 0.204 |
| Mountain mode: a 0.12 step, rises to 0.41, 0.44, 0.50 | releases in steps, nearly off at the charging pressure, [К] p. 148 | 2 | 0.387 → 0.380 → 0.255 → 0 |
| 100 cars, VI: the wave | 290 m/s (240–340), table 9 | 2 | 248 m/s |
| 100 cars, VI: cylinders at 0.35, first / last | 10 / 30 s (at most 16 / 40) | 2 | 7.5 / 22.3 s |
| 100 cars, V to full service: the wave | 270 m/s (200–330), table 9 | 2 | 246 m/s |
| 100 cars, full service: 0.35, first / last | 13 / 40 s (at most 20 / 55) | 2 | 10.9 / 37.5 s |
| 100 cars, II after full service: the last at 0.04 | 60 s (at most 90), table 9 | 2 | 38.6 s |
| 100 cars, a first step of 0.06 | every car brakes and holds 2 min | 2 | 0.176–0.200, held |

The step by fig. 135 (a fall of 0.04 / 0.05 / 0.06): empty 0 / 0.087 /
0.104, medium 0 / 0.087 / 0.104, loaded 0 / 0.089 / 0.141.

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
- **A step of 0.04 in a long train** (2026-12-25) brakes every car:
  0.13–0.20 after a minute. The relay stops the pipe 0.01 under the
  УР, so the cars see a deeper step than the УР shows. On lap the УР
  warms back by 0.01 (0.015 after a step of 0.06), the pipe rises with
  it, and in the second minute some cars nearly release (no less than
  0.03). Before that a step of 0.04 hardly braked. Drivers' rule: a
  freight train's first step is 0.06–0.08.
- The train of 100 cars has 1316 nodes and takes about 15 sub-steps a
  tick; what it costs is in "Level 6 results".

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
- **A step of 0.03 in a train.** The textbook's stand norm (p. 307) is
  0.04 ± 0.01 in the cylinder, today's (732) at least 0.04; the 292 of
  parts gives 0.117, about formula 38. The CIS rules allow a passenger
  train's first step of 0.03 whatever its length. Every car begins to
  brake, but not every one holds: the 292s' additional discharge drops the
  tail's pipe below the step, then the pipe comes back, and the tail cars
  release. Before 2026-12-25 it came back by 0.013, and 4 cars of 10 held
  and 15 of 20. The relay on its real seats sets the pipe 0.01 under the
  УР, it comes back by 0.006, and 10 of 10 hold and 16 of
  20 (`step.first` in the catalogue). So near the edge small things tell:
  after 10 minutes' charging 9 of 10. From a step of 0.05 every car holds.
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

`openrts-pneumatics catalogue` runs them (see "The catalogue of
references"): each measure against its expectation, tolerance and source.
`compare` writes the plots.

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
model with the valve of parts, run on 2026-12-26):

| Scenario | Measure | Old | New |
|---|---|---|---|
| Full service (V by 0.15, then III) | cylinders first / middle / last | 0.365 / 0.353 / 0.349 | 0.409 / 0.360 / 0.360 |
| | 0.35 reached first / middle / last | 24.0 / 55.2 s / not reached | 12.5 / 20.2 / 22.8 s |
| A step of 0.06, IV 120 s | cylinders first / middle / last | 0.141 / 0.130 / 0.126 | 0.162 / 0.131 / 0.025 |
| | 95 % of the most reached first / last | 14.2 / 35.5 s | 6.0 / 8.0 s |
| | the last car's pipe at its lowest | 0.432 | 0.398 |
| | the УР right after V / at the end of IV | 0.431 / 0.431 | 0.430 / 0.446 |
| Emergency (VI) | cylinders | 0.371–0.373 | 0.410–0.414 |
| | 0.35 reached first / last | 8.2 / 10.8 s | 8.0 / 13.8 s |
| Charging from nothing (II, main reservoir 9) | the last car's pipe at 0.45 / 0.47 | 406 / 512 s | 508 s / not reached |
| | at 600 s | 0.477 | 0.470 |

What the differences say:
- **Full service.** The new model fills faster along the train: its pipe
  falls with the 483s' extra discharge. On lap the valve's УР warms back
  (0.343 → 0.362), the pipe goes with it, and away from the head the
  cylinders stop at 0.36 against the head's 0.41. While the controller held
  the УР (before 2026-12-25) every car had 0.42.
- **A freight train's first step does not stay.** The extra discharge of
  the 483s takes the pipe 0.03 under the УР at the tail, and the 483s
  there brake harder: 0.196 in the last car after 10 s. But on lap the УР
  warms back by 0.016 in two minutes, the pipe goes with it, and from the
  second minute the cars from the middle to the tail release: 0.025 in the
  last one at the end of IV. Before 2026-12-25 no УР warmed in a train and
  the step held. A train of 100 cars holds the same step. Testers are
  asked whether the real one does so.
- **Emergency.** The tail reaches 0.35 three seconds later: the physical
  pipe empties through the open ЭПК and the 483s' extra discharge, not
  at a set rate. Both are well inside table 9's 30 s.
- **Charging.** With the engine's air way a long pipe fills slower: the
  last car's is at 0.45 after 508 s, the old model's after 406, and at
  0.470 against 0.477 after 10 minutes. Before 2026-12-25 it took 441 s.
- **A step on an overcharge** (`overcharge`, added 2026-12-14 for a
  tester's question): a full service, released in I until the УР is
  0.07 MPa over the charging pressure, then II; at 160 s, the overcharge
  still on, a step of 0.06 MPa from where the УР stands, IV.
  - Old: the cylinders 0.10 / 0.02 / 0 (first, middle, last): the head
    brakes, the tail not. Its pipe falls 0.036, the head's 0.05: the
    step comes on a pipe still uneven along the train.
  - New: every car brakes, about 0.19. Then the middle and the tail
    release within a minute as their pipe rises 0.035 back to the УР after
    the dip (the flat mode releases at a rise of 0.015–0.03); the head
    holds until II.
  - The new one's overcharge goes sooner: 0.55 → 0.50 in 85 s. The УР's air
    is warm after a quick charge; it cools, and the pressure falls by
    itself, not only through the stabiliser.
  - A 292 brakes as soon as the pipe falls under what its ЗР has charged
    to (the testers' rule, and the old model's). A calibration point for
    stage 5, with the testers' practice.

A passenger train, 20 cars with the 292 (`--stock passenger --cars 20`):

| Scenario | Measure | Old | New |
|---|---|---|---|
| Full service | cylinders first / middle / last | 0.354 / 0.353 / 0.352 | 0.379 / 0.379 / 0.379 |
| | the УР and the pipe at the end of lap | 0.343 and 0.343 | 0.358 and 0.357 |
| | under 0.04 after II | 15.0–18.8 s | 8.5–12.5 s |
| A step of 0.06 | cylinders first / middle / last | 0.133 / 0.132 / 0.132 | 0.111 / 0.128 / 0.123 |
| Emergency (VI) | cylinders | 0.373 | 0.380–0.381 |
| | the first car's pipe 5 / 10 / 20 s after VI | 0.004 / 0.000 / 0.000 | 0.230 / 0.200 / 0.113 |
| Overcharge, then a step | cylinders first / middle / last | 0.118 / 0.108 / 0.106 | 0.190 / 0.219 / 0.208 |
| | released after II (first / middle / last) | holds / holds / holds | 13 / 15 / 16 s |
| | the first car's pipe in I | 0.622 | 0.625 |
| Charging (II) | the last car's pipe at 30 / 60 / 120 s | 0.376 / 0.435 / 0.474 | 0.286 / 0.417 / 0.448 |

With the ЭПТ (`--stock ep --cars 20`, the `ep` scenario): the old and the
new cylinders reach 0.373 / 0.37 in about 4 s and release alike
(0.116 / 0.117 at 6 s after II); the pipe stays near the УР in both.

What the differences say:
- **A step is weaker than formula 38 says.** The car's cylinder (14″ at
  100 mm, 1.5 l dead) with a ЗР of 55 l gives 0.226 for 0.06, and the new
  model gave as much (0.20–0.22) while the controller held the УР. With
  the valve of parts the pipe stands under the УР before the step, and
  after it the УР warms back: the pipe falls by 0.04, not 0.06, and the
  cylinders come to 0.11–0.13, as the old model's with its ratio of 2.5
  (0.13). The
  passenger cylinder's rod travel (130–160 mm) would lower both the step
  and the full service (0.35 at 160 mm): it waits for the norms'
  comparison.
- **The emergency's pipe.** A 292's accelerator vents its pipe only
  until the pipe falls near its cylinder's pressure, and the cylinder's
  air and spring shut its breakaway valve (the book: "до давления в
  магистрали примерно 0,35 МПа", p. 133). After that the pipe empties at
  the head alone, through VI and the ЭПК. The old model vented every
  car's pipe to nothing in 5 s. The cylinders are full either way.
- **The release after an overcharge** is a 292's known weak point: to
  release it needs 0.01–0.02 over its ЗР (p. 133). Before 2026-12-25 II
  raised the pipe by only 0.007 over it, and some cars held. Now the
  overcharge is nearly gone by the step (the УР at 0.50), II's hump lifts
  the pipe by 0.02–0.03, and every car releases in 13–16 s. The old model
  held every car.
- **The pipe at the head in I** nears the main reservoir's pressure as far
  as the engine's air way lets it (0.625 for 0.55 in the УР; 0.697 without
  the way). The old model's pipe followed the УР.

### Against today's norms (2026-12-14, figures of 2026-12-26)

The tables above check the devices against the 1983 textbook. Today's
norms were gathered on 2026-12-14; the valve's and the trains' figures are
of 2026-12-26 ("The catalogue of references" checks the same):
- the CIS brake rules (Правила … по тормозам, protocol 60 of 2014, the
  2019 edition) — "СНГ";
- the repair rules 732-ЦВ-ЦЛ (2011, the same numbers in the 2023 edition)
  — "732";
- the RZD rules for engines 3508/р (2025) — "3508";
- GOST 33724.1, 33724.4 and 34434.

Pressures in MPa. ✓ inside the norm, ✗ outside it, — not measured yet.

| Device / train | Norm | Source | Ours | |
|---|---|---|---|---|
| 395, V: pipe 0.49 → 0.39 | 4.5 ± 0.5 s (4–5) | 3508 8.3.28.6; GOST 33724.1 | 4.5 s | ✓ |
| 395, VA: УР 0.49 → 0.44 | 15–20 s | 3508 | 19.4 s | ✓ |
| 395, II: УР 0 → 0.49 | 30–40 s | 3508 | 37.1 s | ✓ |
| 395, I: 0 → 0.49 | 20–30 s ("резервуар времени") | 3508 | the УР 33.2 s | ✗ |
| 395, stabiliser: 0.59 → 0.57 after 0.63, a 2 mm leak | 80–120 s, evenly | 3508; GOST | 97 s, evenly | ✓ |
| 395, a 2 mm leak in II, IV | falls ≤ 0.015 | 3508 | 0.012 | ✓ |
| 395, IV after a step of 0.05, a 2 mm leak | ± 0.01 for 3 min | 3508 | the УР moves by 0.002, the pipe by 0.003 | ✓ |
| 395, the pipe after 0.15 and IV | rises ≤ 0.03 in 40 s | 3508; СНГ | 0.012 | ✓ |
| 483, full service: empty / medium / loaded | 0.14–0.18 / 0.30–0.34 / 0.40–0.45 (GOST 0.29–0.33 / 0.39–0.44) | 732 16.3 | 0.166 / 0.305 / 0.424 | ✓ |
| 483, full service: the fill to 0.35 | 7–15 s (GOST 8–15) | 732 | 9.7 s | ✓ |
| 483, released after full service | ≤ 60 s | 732 | 19.4 s | ✓ |
| 483, a step | ≥ 0.06, no release by itself | 732 | 0.142 at a step of 0.06 | ✓ |
| 483, softness: 0.60 → 0.57 in 50–60 s | brakes nothing | 732 | ТЦ 0 | ✓ |
| 483, a group of 100: the emergency wave | ≥ 275 m/s | GOST 33724.1 table 4.3 | 254 m/s (100 cars) | ✗ |
| 483, a group of 100: ТЦ 120 s after a step | 0.06–0.18 | GOST | 0.176–0.200 (0.06 by the УР, the pipe 0.01 lower still) | ✗ |
| A freight car: emergency discharge | ≥ 0.08 MPa/s | GOST 34434 3.18 | VI's first second 0.2 | ✓ |
| 292, a step of 0.03 held 1 min | ТЦ **at least** 0.04, ± 0.01 | 732 39.2.3 | 0.117, held | ✓ |
| 292, emergency to 0.35: К / Д | 5–8 / 10–16 s (GOST 4–7 / 12–16) | 732 39.2 | 6.0 / 14.4 s | ✓ |
| 292, released after emergency: К / Д | 9–13 / 19–27 s (GOST 8–12 / 18–24) | 732; GOST | 10.3 / 21.7 s | ✓ |
| 292, two steps of 0.03, then slow charging through Ø0.8 | ТЦ under 0.04 in ≤ 70 s | 732 39.2.3 | — | — |
| 292, a group: the emergency wave | ≥ 250 m/s | GOST 33724.1 table 4.1 | 227 m/s (20 cars) | ✗ |
| 305: filled to 0.29–0.3 | 2.5–3.5 s (732: 3 ± 0.5; GOST 33724.4: 2.5–4) | 3508 19.7.2 | 2.86 s, in a train 2.7 s | ✓ |
| 305: released to 0.04 | 3.5–4.5 s (732: 4.5 ± 1; GOST: 3.5–5) | 3508 | 305-000 9.4 s; 305-001 4.0 s | ✗ / ✓ |
| Passenger train: a first step | 0.03–0.06, **whatever the train's length** | СНГ item 50 | 0.03 holds in 10 cars of 10, 16 of 20 | ✗ |
| Freight train, empty: a first step | 0.04–0.06 | СНГ | 0.04 brakes 100 cars of 100 | ✓ |
| Freight train, loaded: a first step | 0.05–0.08 | СНГ | 0.05 brakes 100 cars of 100 | ✓ |
| Train check: ТЦ after a full service, passenger / loaded | ≤ 0.41 / ≤ 0.44 | СНГ app. 5 | 0.390 / 0.424 | ✓ |
| Train check: release, passenger ≤ 80 axles | ≤ 25 s | СНГ app. 5 | 20 cars, II after full service, to 0.04: 8.5–12.5 s | ✓ |
| Train check: release, freight ≤ 400 axles | ≤ 60 s | СНГ app. 5 | 100 cars: 26 s after a step, 41 s after full service | ✓ |
| The pipe's tail under the head, ≤ 300 axles | ≤ 0.03 | СНГ p. 94 | 75 cars, brake condition 6: 0.012 | ✓ |
| ЭПТ: full braking | 0.37–0.39 | СНГ | 0.37 | ✓ |
| A passenger car's rod travel, cast iron | 130–160 mm at full service, 80–120 at a first step | СНГ table III.1 | 100 mm, fixed | ✗ |

What it says:
- **The 292's step of 0.03 on the stand is in the norm.** The current
  repair rules ask for at least 0.04 in the cylinder, held within
  ± 0.01 for a minute; the textbook's 0.04 ± 0.01 is the 1983 figure.
- **A train's first step** (2026-12-25): 0.04 in an empty and 0.05 in a
  loaded freight train brake every car, 0.03 in a passenger one not yet:
  of 15–20 cars two to four at the tail release. The norms give the step
  by the УР, and the 395's relay sets the pipe 0.01 under it: the cars get
  a deeper step. The other side of it: after a step of 0.06 the cylinders
  of a long freight train stand over GOST's upper bound.
- **I fills the УР to 0.49 in 33.2 s.** 3508 speaks of a "резервуар
  времени" and gives 20–30 s; testers name 30 s for the УР.
- **The passenger car's rod travel.** 130–160 mm at a full service and
  80–120 at a first step means an elastic rigging: the travel grows with
  the pressure. Ours stops at 100 mm. With the norm's travel the full
  service falls from 0.390 to about 0.35–0.36 (the old model's) and a
  step of 0.06 from 0.20–0.22 lower.
- **The 305's default is the 305-000** of 1983 (the ВП's seat 1.3 mm,
  released in 9.4 s). Today's three documents ask 3.5–5.5 s, which the
  305-001's 2.0 mm gives (4.0 s).
- **The emergency waves are slower than GOST's**: the 483's 254 m/s
  (inside the textbook's 240–340 but under 275 for a group of 100), the
  292's 227 instead of 250. GOST measures them on its own stand, not a
  train; the cause is not found.
- **Not measured yet:** the 292's release by slow charging (732 39.2.3).

### The catalogue of references (2026-12-25)

Level 3 as one command: the norms, the textbook's figures and the
testers' remarks, each a run of the new model with its tolerance and its
source. The test `openrts.pneumatics.catalogue` checks the same and prints
the whole table.

`openrts-pneumatics catalogue [ids] [--data file] [--realistic]
[--markdown] [--values file] [--before file] [--threads N]`:
- ids' beginnings, comma separated (`395.,push.`): only those rows;
- `--data` takes a device data file ("Device data") over the built-in
  values: what a number changes is seen without a rebuild; `compare` and
  `bench` take it too;
- `--values` writes the figures to a file, `--before` shows such a file's
  beside: builds before and after a change are compared this way;
- `--realistic`: the same trains on today's model (it has no stands), its
  figures only shown;
- `--markdown`: a table for a document.

What is run:
- the 395 on the norms' stand: the УР 20 l, the brake pipe 55 l, the main
  reservoir at 8.0;
- a locomotive with the valve: its main reservoirs of 1000 l, its brake
  pipe, a 5 mm leak, an open end cock;
- trains of synthetic cars: up to 100 loaded, up to 20 passenger, a
  multiple unit. Their masses, lengths, main reservoirs and distributors
  are those of the norms' and the remarks' trains.

The rules:
- **A reference limits nothing.** It never goes into the model: the
  catalogue only compares.
- **Known differences** are the list `known_differences()` in
  `tools/pneumatics/src/catalogue.cpp`: what the model does not come to
  yet, why, and how far from the tolerance it may stand. Such a row does
  not fail the test.
- **The list only shrinks.** The test fails when a reference is missed and
  not on the list, when a difference grew, and when a row is met and still
  on the list.
- An "open" row has no tolerance: the testers have not answered yet, the
  figure is only shown.
- Coupling and uncoupling, the auxiliary reservoirs' leak, the 254 and the
  cab's devices are `openrts.train`'s: not in the catalogue.

Known differences (atm: kgf/cm²):

| What | Reference | Model | Why |
|---|---|---|---|
| `395.ii.mr`: II from 0: the УР's time with the main reservoir at 7.5 to that at 9.0 | 0.9–1.1 (testers) | 1.21 | the УР fills from the УК, and that stands higher with a higher main reservoir |
| `emu.charge`: a multiple unit of 10 cars, the pipe from 0, II, charging to 4.6: the head to 4.45 | 2–6 s (testers) | 11.3 | by the norm's throughput II passes that much air no sooner |
| `step.first.20`: the same, 20 cars | 1 (a norm) | 0.800 | the tail's pipe falls below the step and comes back: its cars begin to brake and release |
| `release.tail`: 100 loaded, a step of 0.7, I to +0.6: the tail begins to release | 17–20 s (testers) | 15.6 | the release reaches the tail sooner than on the testers' trains; the cause is not found |
| `push.1.50`: I for 1 s, a 50 m pipe: the rise at the head | 2.2–3.3 atm (testers) | 1.86 | the testers' reckoning takes the feed as constant, and it falls as the pipe nears the main reservoir |
| `push.1.100`: I for 1 s, a 100 m pipe: the rise at the head | 1.16–1.74 atm (testers) | 1.16 | the testers' reckoning takes the feed as constant, and it falls as the pipe nears the main reservoir |
| `push.2.100`: I for 2 s, a 100 m pipe: the rise at the head | 2.2–3.3 atm (testers) | 1.73 | the testers' reckoning takes the feed as constant, and it falls as the pipe nears the main reservoir |
| `push.2.150`: I for 2 s, a 150 m pipe: the rise at the head | 1.55–2.32 atm (testers) | 1.35 | the testers' reckoning takes the feed as constant, and it falls as the pipe nears the main reservoir |
| `push.2.400`: I for 2 s, a 400 m pipe: the rise at the head | 0.68–1.02 atm (testers) | 1.08 | the long pipe's friction holds its head up, the testers' reckoning has none |
| `push.build`: a 400 m pipe: the share of a second's push gained in half of it | ≤0.75 (testers) | 0.831 | the wave lifts the head at once, then the pipe's friction holds it |
| `push.length`: I for 2 s: the rise with 7 passenger cars to the rise with 60 gondolas | ≥1.2 times (testers) | 1.10 | the short train's tail sends the wave back within a second, but it adds less |
| `push.ep2k`: ЭП2К + 14 passenger cars, I for 2 s from 5.1: the largest pipe pressure | 5.7–6 atm (testers) | 6.50 | the way is by the 395's norms; the ЭП2К's is asked |
| `push.ep2k.hold`: the same, I for 5 s: the pipe | 5.7–6.4 atm (testers) | 6.87 | the same |
| `push.2te.3`: the same: the pipe at 3 s | 5.3–5.9 atm (today's model) | 6.20 | the feed falls as the pipe nears the main reservoir; today's model feeds nearly evenly |
| `push.2te.11`: the same: the pipe at 11 s | 6.7–7.4 atm (today's model) | 6.51 | the same |
| `push.2te.fall`: the same, II from the 6th second: the pipe's fall to 5.6 | 0.35–0.9 atm/s (testers) | 1.67 | without I the head loses its push at once, and the relay opens its exhaust |
| `push.lead`: the same, I until the УР is 7.0: the pipe's lead over the УР | 0–0.7 atm (testers) | -0.205 | the long train takes all the way lets through: the УР gets ahead of the pipe |
| `vi.straight`: VI: the УР's time to 2.5 to that to 0.05 | 0.4–0.6 (testers) | 0.216 | a hole empties the УР: the lower its pressure, the slower |
| `epk.ii`: the ЭПК open, II: the engine's pipe | 2–2.5 atm (testers) | 1.64 | by the book the breakaway valve holds the pipe at about its 1.5 |
| `epk.iii`: the ЭПК open, III: the pipe after 2 min | ≤0.2 atm (testers) | 1.41 | by the book the breakaway valve shuts at 1.5, then 0.8 mm vents |
| `wave.483`: 100 loaded, VI: the emergency wave of 483s | 275–340 m/s (a norm) | 254 | slower than the norm; the cause is not found |
| `wave.292`: 20 passenger cars, VI: the emergency wave of 292s | 250–340 m/s (a norm) | 227 | slower than the norm; the cause is not found |
| `cock.front`: 2 sections, the rear one's cock open, II: the front one's pipe | 2.5–3.8 atm (testers) | 0.768 | the open cock lets out more than the 395 feeds at the norm's throughput |
| `t07.fall`: the check from the tail (Т07), 2 sections + 60 gondolas, the last cock open 10 s: the head's fall | 0.1–0.25 atm (testers) | 0.305 | the way from the valve to the pipe takes its share; where the gauge stands is asked |
| `ep.release.000`: the 305-000: the cylinder from 3.8 to 0.4 | 3.5–5.5 s (a norm) | 9.35 | the textbook's 305-000 releases in 8-10 s, the norm is today's 305s' |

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

#### Faster with the same numbers (2026-12-25)

The orifices' law and the pipe's friction were worked out anew every
sub-step, though nearly all of it is constant for an orifice and a pipe.
- The nozzle's constants (its critical ratio, its choked flow, where it
  turns linear) and the pipe's roughness term are taken once; the lines
  and the driven orifices have lists of their own, not a walk over every
  link. The numbers are the same bit for bit.
- The nozzle's law takes one power instead of four:
  `Ψ² = κ/(κ−1)·s·(s−r)`, `s = r^(1/κ)`. It differs in the last digits
  (1e-13).

The processor's time per car per step, 1 before 2026-12-25 (`bench
--stock …`, 4 trains of 21 cars, 60 s, cycles, in turn on one machine):

| Stock | Before | The valve, the ЭПК and the way of parts | Sped up |
|---|---|---|---|
| Freight (483) | 1 | 1.01 | 0.67 |
| Passenger (292) | 1 | 0.97 | 0.62 |
| With the ЭПТ (292 and 305) | 1 | 0.99 | 0.62 |

- **Bigger cells** (`car.pipe.cell` in a data file). 5 m give next to
  nothing: as many sub-steps. 7 m take 0.48 / 0.41 / 0.42 of "before". But a
  14 m car has two cells then, its tee is off the middle, and the gauge
  beside an open end cock shows 0.11 instead of 0.29; the 483's wave runs
  at 246 m/s instead of 254, and a step of 0.03 in 10 passenger
  cars holds in 8 instead of 10. The rest of the catalogue
  stays. The default is still 3.5 m.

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
5. Level 3 over the catalogue. The catalogue of references, the relay and
   the whole 395 in a train, the engine's air way, the ЭПК 150, the held
   ЭПТ: done, 2026-12-25. Left: the catalogue's known differences, the
   engines' distributors and the 254 of parts, the network's sleep,
   calibration of the class-5 parameters, level 5 (coupler swings, ×1.3).
6. The testers' review. The new model becomes the default only after it
   passes and testers agree.

## Open questions

- **How far the pipe stands under the УР in II while the train takes
  air.** By the real valve's forces about 0.1 ("The relay without
  jerks"). Testers are asked.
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
  - a first step of 0.04 in a long freight train: every car brakes, but
    the УР warms back and in the second minute some of them nearly
    release; is that how the train behaves;
  - a step of 0.06 in a freight train of 60 cars weakens by itself on lap:
    the УР warms back by 0.016, and from the second minute the middle and
    the tail cars release (see "Level 4 results"): does the real train do
    so;
  - a passenger train: a step of 0.06 gives 0.11–0.13, as the
    old model's (formula 38 would give 0.20–0.22, see "Level 4 results");
    after an emergency the pipe empties at the head alone;
    after a step on an overcharge II releases every car:
    are those the cars testers know.
