# Electrification

How openRTS gives electric engines their overhead line, as RTS does
(`rts1.exe` `0x503CE4`, `0x5B53A8`; the reverse notes are in
`docs/reverse/train-dll.md` §14).

## The route's files

Both UTF-16 text in the route folder, named after the `RouteID`:

| File | What it holds |
|---|---|
| `<RouteID>.electrotype` | `ElectricSupplyTypes` (voltage, frequency, voltage drop per km, colour), `CatenaryTypes` (wire position, wires, burn factor), `ElectricSubstations` (supply type, position, voltage, power, phases) |
| `<RouteID>.electrodb` | `ElectroSections` (power sources: substation, phase, `Active`, `FeederPos`, `UseSubstationPos`, `FeederQ`; `CurrentSource`), `SectionElectrification`: per TDB vector node, its `Electricity` pieces (electrosection from an offset on; 0 is dead) and `Catenary` pieces (where a wire is) |

Read by `formats::load_route_electrification` (`openrts/formats/electrification.hpp`).
The `.trk`'s `Electrified ( 1 )` is `RouteDefinition::electrified`.
`SectionElectrification ( n` opens with the number of its `Section`
entries (Pavlovsk 1125, Kuban 644, Novokuznetsk 1342; Chernyshevsk and
Stepy Priazovya declare one more than they hold); openRTS reads the
entries, not the number.

A route built from an openRTS project gets both files from the contact
lines of its track scene (`docs/editor.md`, stage 5, part 9;
`project/catenary_power.hpp`): each stretch that carries a current is an
electrosection with a substation of its own, 27.5 kV 50 Hz or 3.3 kV
direct, no drop along it (no `FeederPos`); its `Catenary` pieces run from
the first mast to the last, the rest of the nodes has no wire. The
`.trk`'s `Electrified` is not needed for it.

The dispatcher's console hatches the tracks with no wire blue on the
station diagrams, by the same data (`signalling/route_wire.hpp`,
docs/native-signalling-implementation.md, "The diagram").

## The line under an engine

`simulation::Electrification::at(node, offset, point, engine)`, in the order
RTS takes:

1. **An `.electrodb` with electrosections:** no wire over the point (no
   catenary piece covers it) gives nothing; a wire on a dead piece
   (electrosection 0) gives a dead line. Otherwise the electrosection's
   source: the only one, else the chosen one (`CurrentSource`, or what the
   Track control switch set), else every enabled source with the highest
   voltage winning. The source's voltage is its substation's `Voltage` ×
   `FeederQ` % − `VoltageDrop` per km of distance from the feeder (or the
   substation with `UseSubstationPos`); the frequency is the supply
   type's.
2. **Only an `.electrotype`:** its first supply type everywhere.
3. **Only `Electrified` in the `.trk`:** each engine the middle of its first
   `WorksOnLineVoltages` range (an engine without any gets 3 kV DC, an
   openRTS choice).
4. **Not electrified:** no voltage.

## The train's line

Before each step `Electrification::apply` looks under every electric engine
with a pantograph up (risen to the top of its animation, else what the DLL
wants, else while the train works) and not burnt, takes the highest voltage
found in each group of cars joined by the high-voltage bus (an engine
without one is a group of its own) and gives it with its frequency to every
electric engine of that group (`CarState::line_voltage` /
`line_frequency`): RTS's `LineVoltage` / `LineFreq`. No pantograph up in
the group: 0 V.

- **Engines with a DLL** see it in `Locomotive::LineVoltage` / `LineFreq` and
  decide themselves (the VL10k opens its breaker on AC and scales its force
  by voltage / 3000; the VL82m shows both voltmeters).
- **Engines without a DLL** (the keyboard driver, test trains) pull only on a
  kind of current one of their `WorksOnLineVoltages` ranges has (AC or DC by
  the frequency; any when the engine lists none). The voltage level is not
  checked: real lines run outside the listed ranges near substations
  (Chernyshevsk reaches 3.8 kV against the VL10k's 2.5..3.5 kV).
- Native plugins get it in `DtreTrainInputs::line_voltage` / `line_frequency`.

The Train window's "each engine its own voltage" ignores the route's line
(as an electrified route without an `.electrotype`): a DC engine such as
the VL10k then works on Kuban's AC line too.

## Docking stations

A section with several sources (Pavlovsk's ИЦВЖТ: 3.3 kV DC and 27.5 kV AC)
is fed from its `CurrentSource`. Track control's *Electrification* layer
switches the source, as the dispatcher's "Switch power source" does in RTS.
The option "a section with several sources feeds what the engine works on"
is what RTS does in an activity: the first source whose substation voltage
and frequency an engine works on, in its `WorksOnLineVoltages` order.

**The current by the route** («ток по маршруту», 2026-12-18, as RTS's
dispatcher sets it, testers): a route laid for a train gives the pieces of
track it runs over, from under the train to the route's end, in sections
with several sources, their own supply (the network's `0x4645`): the source
the train's electric engines work on, the first in the leading engine's
`WorksOnLineVoltages` order (`Electrification::supply_route`). The pieces
keep it till a route of a train on the other kind of current is laid over
them, so a DC train on track 3 and an AC one on track 5 of one docking
section each have their own current. A dual-system engine's route, a
diesel's, or a route off such sections changes nothing.
- **Network game:** the dispatcher's routes on the server (the console's
  routes, station routes, a route without a train once a train takes it);
  each change goes to every player and console as `0x4645` and into the
  snapshot of those who join later. RTS's clients take it as well.
- **Single player:** a train on a path (an activity's, Track control's): the
  way the dispatcher reserves for it, as it is reserved. A train driven
  without a path sets nothing; the option above serves it. The pieces' state
  is not saved: the paths set it again after a load.
- The section's own switch (Track control, the server's `section`) still
  chooses for the pieces no route has set; `-1` in `0x4645` gives a piece
  back to its section.

## The current, the wire, the substations

As RTS (`0x503CE4`, `0x5B6030`; details in `docs/train-systems.md` and
`docs/reverse/train-dll.md` §17):
- the cars joined by the high-voltage bus share the line (an engine without
  one has its own);
- the line current is the group's power over the voltage, split by the
  raised pantographs, and goes to the DLLs (`LineCurrent`);
- a pantograph past `MaxLineCurrent` burns the wire at once, or with
  `MaxLineCurrentCatenaryBurnTime` when the heat (current / the wire's
  `BurnQ`, cooled by `MaxLineCurrentVelocityIncrease`) reaches the limit;
  it gives no line for 60 s;
- each substation phase's load over 2 s windows is in Track control's
  electrification layer. RTS's client only reports it (package `0x4649`);
  the voltage does not sag with it, and `PowerDecline` is not used.

## Arcs at the pantographs (openRTS)

Beyond RTS (2026-11-24, testers): a jagged, flickering blue-white thread
of light from the wire down to the pantograph's head, a new shape every
frame (drawn as lightning's channels, with their halo and bloom), drawn out
as the head drops away, blown back on the run; a soft glow and a light round
it; a snap as it strikes and, while it burns, a hissing buzz (pulsing at
100 Hz on an AC line) cut off with it (`viewer/src/pantograph_arcs.cpp`).
- When the head touches the wire (risen) and when it leaves it (going
  down), on a live line, in any season. A dead line: none.
- In winter (the season, or snow falling: ice on the wire), now and then
  while running, about one a second at 60 km/h, two at 120, at the
  train's first raised pantograph the way it runs; the ones behind it half
  as often, on a wire it has partly cleaned (until 2026-12-01 only the
  first one; testers: all of them spark).
- Where: over the pantograph's head along the car (its highest PANTOGRAPH
  node when up), 6.25 m over the rails. A set of PANTOGRAPH nodes whose
  highest point rises less than 0.3 m is a roof switch moved on a
  pantograph's channel, not a pantograph: none there (the ВЛ80С's
  mid-body disconnector; testers 2026-11-30: sparks in the middle of the
  body).
- The sounds: a mod's SOUND/OPENRTS/PANTOGRAPH/arc_snap.wav and
  arc_buzz.wav (looped), else ones made by openRTS. Their checkbox in the
  sound settings (openRTS's own sounds: "Pantograph arcs crackling and
  buzzing", `sound_pantograph_arcs`, on by default) turns them off; the
  arcs stay seen.

## Not done

- Drawing the wires from the catenary types (RTS draws them itself). The
  wires of the map editor's contact lines are geometry of the built
  route.
- The activity's `SetTrainElectricity`, the dispatcher console's power
  controls (roadmap step 6).

## Installed routes

| Route | Line |
|---|---|
| Kuban | 27.5 kV 50 Hz (the 2026-11 build: its `.electrodb` is the 2025 one, its track redrawn; 5 of its 644 electrified nodes are no vector nodes now and 5 lie on other track, passed over) |
| Chernyshevsk | 3 kV DC (the 2026-11 build: also 25 kV 50 Hz) |
| Pavlovsk | 27.5 kV AC and 3.3 kV DC (a docking station) |
| Novokuznetsk | 3.5 kV DC and 27.5 kV AC |
| Kievskij hod, the test route | electrified without an `.electrodb` |
| Uspensk | not electrified |

Tests: `openrts.electrification` (a synthetic line with a dead stretch and a
docking section, the fallbacks, the keyboard driver) and
`openrts.content.electrification` (the installed routes: the kinds of
current each `.electrotype` declares are live on it; a stale `.electrodb`'s
nodes, 1 % at most, are reported).
