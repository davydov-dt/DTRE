# Track network in RTS

Status: static analysis of `rts1.exe` plus measurements on the 7 installed
routes (`openrts-track-check`). Implemented in `formats` (`track_sections`,
`track_database`) and `simulation` (`track_geometry`, `track_network`,
`track_traveller`). Plan and acceptance: `docs/track.md`.

| Address | Role |
|---|---|
| `0x483694` | route loader: tsection.dat (sections, shapes), .tdb |
| `0x481AF8` | TDB track nodes |
| `0x482680` | TDB item table |
| `0x481440` | traveller: advance by a distance |
| `0x4882A8` | position inside one section |
| `0x47ECD0` | leave a node: pins, junctions, modes |
| `0x48C85C` / `0x4F9550` | junction release / clearance after a facing tail |
| `0x47E26C` / `0x47E364` | traveller from a world position |
| `0x4F5B34` | train movement: car, bogie, front and rear travellers |
| `0x47F214` / `0x48106C` | look-ahead for items / `block_state` |

## Geometry: tsection.dat

### CONFIRMED

- **The files (2026-11-30, disassembly).** The route's `.trk` may name the
  global file: `UseTSection ( name )` (`0x407A29`; none: `tsection.dat`).
  The loader `0x483694` reads `<root>GLOBAL\<name>` (sections and shapes),
  then the route's own `tsection.dat` in its folder (the folder the `.tdb`
  is read from; `TrackSections`, `SectionIdx`: dynamic track's sections).
  So a route with its own rails can keep a global file of its own beside
  the shared one instead of replacing it. No installed route uses
  `UseTSection`; openRTS does not read it yet.
- **Dynamic track (2026-11-30).** RTS reads the world object `Dyntrack`
  (`dyntrack` among its world types) and draws it by bending a piece of
  track: `GLOBAL/SHAPES/dyntrack.s` (20 m along +z: ballast, sleepers,
  rails, snow), whose `.sd` gives `ESD_Dyntrack ( ShapeLength ( 20.0 )
  CurveSubdivision ( 5.0 ) )`. No installed route has dynamic track.
  openRTS draws it so too (`renderer/src/dynamic_track_shape.cpp`): the
  piece repeated along the object's sections, the last one cut where the
  track ends, cut across every 5 m to follow a curve, one model a
  `Dyntrack` (`<world file>.<UiD>.dyntrack`). The object's sections:
  `TrackSection ( SectionCurve ( c ) uid a b )`, five, those with uid
  4294967295 unused; a straight's `a` is its length, a curve's `a` its
  angle in radians and `b` its radius (CONFIRMED for MSTS by Open Rails's
  reader, `WorldFile.cs`, and its builder, `DynamicTrack.cs`: the curve's
  centre to the right for a + angle). A + angle turns to +x, as
  `tsection.dat`'s (its `A1t500r10d.s` has `SectionCurve ( 500 -10 )` and
  its rails go to -x). `Elevation` is read, not used (Open Rails does not
  use it either). Open Rails lays the sections by the object's whole turn
  (a pitch: the track's grade) but keeps each cross-section level (the
  mesh turned by the heading alone, no roll); openRTS turns the bent model
  with the whole object, so on a curve with a grade the cross-section leans
  by about the grade (under a degree at 0.02).
- **A route's own sections.** A route's `tsection.dat` keeps its dynamic
  track's sections in the same form as the world object's, with no
  `SectionSize`: `TrackSection ( SectionCurve ( c ) index a b )` (`b` 0: a
  straight of length `a`; else a curve of radius `b`, angle `a` in
  radians), and `SectionIdx ( n TrackPath ( id count sections… ) … )`, a
  path a `Dyntrack` (its `SectionIdx`; the track database's vector
  sections name it as their shape). Open Rails reads them so
  (`RouteTrackSection`, `TrackPath` in `TrackSectionsFile.cs`). openRTS
  reads these sections beside the global ones
  (`formats/src/track_sections.cpp`); before 2026-11-30 it took them for
  the global form and lost them.
- **Sections:**
  - `SectionSize (gauge length)` gives a straight;
  - `SectionCurve (radius angle)` gives an arc: `length = |angle| · π/180 ·
    radius`, the angle is stored in radians;
  - `SectionSkew (deg)` keeps the radius at 0 and gives the straight an
    angle;
  - route-local sections are indexed after the global ones.
- **Shapes:** `FileName`, `NumPaths`, `MainRoute`, `ClearanceDist`,
  `SectionIdx (n x y z deg s1..sn)`, flags.
  - A junction's default and initially selected branch is the shape's
    `MainRoute`.
  - `ClearanceDist` is the facing-tail clearance.
- **Position in a section (`0x4882A8`).** In MSTS axes, as openRTS uses
  them; RTS works with X negated:
  - the start of the section is (x, y, z) with pitch `ax` and heading `ay`;
    forward is `(sin ay, 0, cos ay)`;
  - arc: `turn = angle · f` (fraction f of the length), forward `R·sin|turn|`,
    lateral `R·(1 − cos turn)` to the right for a positive angle;
  - height: `y − sin(ax) · forward`;
  - the end heading is `ay + turn`;
  - skewed straight: RTS scales the skew angle by f as well.
- **Measured** (sections of one node, end of k to start of k+1): this
  convention gives a median of 0.5–0.7 mm and a p95 of 0.7–2.5 cm on all
  routes. The 7 other sign combinations are metres off.

## Topology: .tdb

### CONFIRMED

- **Vector nodes:** per section 16 values — section, shape, world tile x/z,
  world uid, two flags, a hex string, tile x/z, x y z, pitch, heading, roll.
  RTS negates x on load.
- **Pins of a vector node:** `TrPins (1 1)`: pin 0 is the node's start,
  pin 1 its end.
- **Junction node:** `TrJunctionNode (a shape b)`, `UiD (world tile x/z,
  world uid, flag, tile x/z, x y z, angles)` and `TrPins (1 2)` — trunk
  first, then the branches. All 555 Kuban junctions have exactly 2
  branches.
- **Pin direction** (all Kuban pins agree; matches the RTS check in
  `0x47ECD0`):
  - a pin to a vector node: 1 = that node's start (enter forward), 0 = its
    end (enter backward);
  - a pin to a junction: 1 = its trunk (a facing move), 0 = a branch side
    (a trailing move).
- **Links:** vector nodes link only through junctions and end nodes (Kuban),
  and junction links meet the vector ends within 0.1 mm (median).
- **Items:** `TrItemSData (offset along the node, flags)`, `TrItemRData
  (x y z tile)`, and type-specific blocks (`TrSignalType (flags dir angle
  type)`, `TrSignalDirs`, `SpeedpostTrItemData`, platform and siding names).

## Traveller and junctions

### CONFIRMED (`0x481440`, `0x47ECD0`)

- **State:** node, section index, offset in the section, offset from the
  node start, a direction flag, and the cached pose.
- **Leaving a node:** RTS follows the pin and continues through junctions
  until it reaches a vector node.
- **Facing move** (enter at the trunk): take the selected branch.
  - occupy (train head): mark the junction occupied;
  - release (train tail): register a clearance of `ClearanceDist` for this
    train (`0x4F9550`).
- **Trailing move** (enter from branch k): always exit through the trunk.
  - occupy: **the switch is thrown to k** — a run-through, no derailment.
    If another train holds the junction and the activity fails on forced
    junctions, the activity fails (`0x41B4F4`);
  - release: clear the occupied flag, drop this train from the reservation
    list, and set the switch to the next reservation's branch or to the
    default (`0x48C85C`);
  - probe (look-ahead): the move fails if k is not the selected branch;
    `block_state` reports this as `BLOCK_JN_OBSTRUCTED`.
- **End node:** the advance fails; a car then derails (`0x5059A8`) unless
  derailment is disabled.

### CONFIRMED (`0x47E364`) — traveller from a world position

For each vector node near the point (tile ±1), section by section:
- a section is tried only if its start is within its length + 0.1 m of the
  point;
- RTS samples the section every **5 m** and takes the **first** sample
  within tolerance + 2.6 m;
- the last section before an end node also tries its very end (−1 cm).

openRTS `TrackNetwork::locate` returns the nearest point instead (2 m
samples, refined).

### CONFIRMED (`0x47F214`, `0x48106C`)

Look-ahead stops only at a matching item or an end node, and never keeps
visited nodes; see `signals.md` for the closed-loop hang. openRTS bounds it
by distance and visited (node, direction) pairs.

### CONFIRMED (`0x483694`, `0x414D24`, `0x4121BC`) — hand switches

- **The flag:** `tsection.dat`'s `ManualJunctionShape ( )` sets bit `0x10`
  of the track shape's flags (`+16` of the 28-byte shape; `0x483694`
  also sets 1 tunnel, 2 road, 4 crossover, 8 `MainRoute` given). In the
  installed `GLOBAL/tsection.dat` it marks the `…Mnl` switch shapes.
- **Thrown on foot:** with no locomotive (the engineer on the ground),
  `0x414D24` also picks a world object of kind 18 (a junction's track
  object) whose position is within **5 m** of the eye, the nearest of
  everything it picks. Left out: a junction with its lock byte (`+56`)
  set; in a scenario (`dword_61D7CC`), one with a reservation queue
  (`+52`). In a scenario or a network game (`dword_61D31C + 36`) only a
  junction whose shape has bit `0x10`; in a free run any.
- **Enter** (`0x4121BC`, picked object type 7, without Ctrl): the next
  branch, round to the first (`+12` + 1, 0 at `+32`); in a network game
  it is asked for (`0x4D1EB8`: `0x4642`, the junction index and the
  branch, `u32` each) and the server's answer stands, else set at once
  (no occupancy check).
- **Nothing else of a player throws a junction in a network game:**
  `0x4D1EB8` is called only from here. `rts1.exe` sends `0x460A` only for
  the junctions its own trains run through within a step (`0x4CBFC4`,
  from `0x4CBF0C`, both ends of a train) and as a mini-server host
  (`0x4D1D58`); `0x4609` / `0x460A` from `0x4D14F0` (UNKNOWN when). The
  RTS server takes a player's `0x460A` as sent, its lock byte too, with no
  check (`rts_server.exe` `0x40C52C`); `0x4642` only when the junction is
  neither locked nor reserved (`0x40C5A4`).
- openRTS: `TrainView::junction_at_hand` / `throw_by_hand`; the free
  run's throw goes through `TrackNetwork::throw_junction` (refused while
  occupied or held).

### UNKNOWN

- **Switch blade frame in RTS:** how RTS maps junction state to the blade
  frame is not traced. Content and screenshots support MainRoute = frame 0,
  other branch = frame 1 (see `shape-animation.md`).
- **The two other numbers of `TrJunctionNode`.**
- **The hex string in vector sections.**

## Track retarders (2026-12-08)

Hump retarders: a world object that brakes the cars near it with a force
the dispatcher sets. They come only from the route's `.objectindex`;
nothing in the shape's `.sd` or in the `.w` makes one (the shape alone, as
on Kuban_RTS, is a plain static). openRTS: `track.md`, "Track retarders".

| Address | Role |
|---|---|
| `0x4DB6C0` | `<route>.objectindex` loader (types `0x4DBBFC`, refs `0x4DBDF8`) |
| `0x4EC194` / `0x4ED400` | the retarder's description / a ref's over its type's |
| `0x4EDB4C` | the points onto the track (`0x47E26C`) |
| `0x4ECC6C` | a point's setting: force, animation frame, sound |
| `0x424488` | car physics: the retarder force (both integration paths) |
| `0x548C8C` / `0x548058` / `0x5480D8` | the dispatcher's map: press, pick, drag |
| `0x4D277C` / `0x4C3DE0` | network: send / apply `0x464B` |
| `0x5788A0` | save restore, block `0x456F` |

### CONFIRMED — the file

- `ROUTES/<route>/<route>.objectindex`: the `SIMRTS` header, UTF-16 text.
  RTS's route utility writes it.
- `GlobalObjectTypes ( n ObjectType ( ID ( i ) Type ( t ) Name ( "…" ) Filename ( shape.s ) [ObjDescr ( … )] ) … )`:
  `Type ( 2 )` is a track retarder, `Type ( 1 )` a loading object
  (`cargo.md`).
- `GlobalObjectRefs ( n Ref ( ID ( i ) ObjType ( type ID ) ObjUiD ( uid ) Position ( tx tz x y z ) QDirection ( x y z w ) [ObjDescr ( … )] ) … )`:
  one retarder each. A ref's `ObjDescr` replaces its type's block by
  block: `BrakeForceRange`, `Points` (all the points), `Sound`,
  `InitialState` (every point).
- A ref's description is put together in this order (`0x4DBDF8`, each
  over the one before by `0x4ED400`): the `ESD_Retarder` block of its own
  shape's `.sd` (its `Filename`, when it has one), that of its type's
  shape's `.sd` (read once with the type, `0x4DBBFC`), its type's
  `ObjDescr`, its own `ObjDescr`. A ref with none of them is no retarder.
- The `.sd` is looked for as `<base>SHAPES\<shape>d`, then
  `<base>GLOBAL\SHAPES\<shape>d`, the same base string for both
  (`0x4ED08C`), and read for the token `esd_retarder` (type 2; type 1 has
  its own block). PROBABLE: the base is the route's folder, so the second
  path is never found. No installed shape's `.sd` has the block. openRTS
  looks in the route's `SHAPES`, then in `GLOBAL/SHAPES`.
- The retarder's `ObjDescr`:
  - `BrakeForceRange ( min max )`, newtons;
  - `InitialState ( p )`, the setting at start in percent; none is 0;
  - `Points ( n Point ( X Y Z MaxY MaxEffRadius EffDecline [Animation ( … )] ) … )`;
  - `Sound ( file.sms )`.
- A point's place: (X, Y, Z) in the ref's frame (X mirrored, as in
  shapes), turned by `QDirection`, plus `Position`.

### CONFIRMED — on the track

- At load each point is put on the track by the search of `0x47E364`
  (above) with a tolerance of 2.5 m: the first 5 m sample within 5.1 m.
  The point gets that vector node and its offset along the node (the
  sample's, so in 5 m steps). A point found on no track brakes nothing.
- The node keeps a list of its points. A car looks only at the points of
  the node its own position is on: a point near a node's end does not
  reach a car on the next node.

### CONFIRMED — the force

- A point's setting is a percent `p`, 0..100. Its force is
  `F = min + (max − min) × p / 100` (`0x4ECC6C`; below 0 is 0, the
  dispatcher's drag keeps 0..100).
- Each car, each physics step, each point of its node with `F > 0`:
  ```
  d = | car offset along the node − point offset − car length / 4 |
  d ≤ MaxEffRadius:  F
  EffDecline = 0:    0
  otherwise:         max(0, F − (d − MaxEffRadius) × EffDecline)
  ```
- The result joins the car's brake force (`brakes.md`), next to the shoes
  and the chocks. So it is friction: it slows a car to a stop in either
  direction and never pushes it, whatever the speed.
- Every car, locomotives too. The points add up: two refs in one place
  brake twice.
- `MaxY` is read and saved; the physics, the track search, the map and the
  sound do not read it. PROBABLE: unused.

### CONFIRMED — control

- The dispatcher's map draws retarders with "Show retarders"; the point
  under the mouse is picked. The left button pressed on it hides the
  cursor, and a vertical drag changes `p`: up is more, the whole 0..100
  per a tenth of the map's height (`Δp = −Δy × 100 / (0.1 × height)`).
  Released, the cursor is back.
- The drag is taken only when `max − min > min` (`0x548058`); PROBABLE
  meant as `max > min`.
- A point's `Animation` does not play: its frame shows the setting,
  `round(p / 100 × (frames − 1))`.
- Sound: `Sound ( file.sms )`, one sound at the ref's `Position`
  (`0x4EC958`). Discrete triggers (`0x4A9F48`): 1 / 2 the setting rises /
  falls, 3 / 4 it is changing / it stopped, 5 / 6 a car starts / stops
  being braked. Curves (the `.sms` parser `0x4DD0EC`, the values
  `0x4A769C`):
  - `SpeedControlled` — the speed of the car braked last, m/s (absolute);
  - `Variable1Controlled` — the setting `p`, 0..100;
  - `Variable2Controlled` — the force on that car, N (after the distance
    falloff; 0 when no car is braked);
  - `Variable3Controlled` — the set force `F`, N.

  `Variable*_Inc_Past` / `_Dec_Past` triggers work on the same values.
  openRTS plays it, and its own sound where a retarder has none:
  `track.md`, "Track retarders".

### CONFIRMED — network and saves

- `0x464B` (`multiplayer-protocol.md`): ref ID `u32`, point index `u32`,
  `p` `f32`. The client sends one per change, or every point of a ref
  (`0x4D277C`). An ID that is not a retarder: "Object ID %i not found or
  is not a track retarder. Server route mismatch". The server takes it
  from dispatchers only.
- A save keeps every ref's `p` per point (block `0x456F`). Restoring
  checks the ref and the point count ("point count not match", "object
  not found or not a track retarder").

### Installed routes

| Route | Retarders |
|---|---|
| Novokuznetsk | type `TKG_zamedl.s`, 26 refs, each its own `BrakeForceRange` (40, 70 or 250 kN) and one point: radius 10 m, decline 5000 N/m |
| Stepy_Priazovya | 2 refs in the same place, 50 kN |
| Chernyshevsk_RTS | an empty file |
| Kuban_RTS, Uspensk_RTS | no file: their `TKG_zamedl.s` are statics |

None has `InitialState`, `Sound` or `Animation`: every retarder starts
released and does not move.

## Measurements on installed routes (`openrts-track-check`)

| Route | Vector / junction / end | Joints median / p95 / max | Components |
|---|---|---|---|
| Chernyshevsk_RTS | 1626 / 973 / 333 | 0.5 mm / 1.0 cm / 200 m | 11 |
| Kievskij_hod_RTS | 2960 / 1795 / 535 | 0.6 mm / 0.7 cm / 65 m | 45 |
| Kuban_RTS | 921 / 555 / 177 | 0.7 mm / 1.7 cm / 0.22 m | 5 |
| Novokuznetsk | 2248 / 1343 / 467 | 0.6 mm / 1.1 cm / 0.23 m | 6 |
| Pavlovsk_RTS | 1780 / 1061 / 377 | 0.5 mm / 1.3 cm / 0.32 m | 6 |
| TestRoute_RTS | 58 / 36 / 8 | 0.7 mm / 2.5 cm / 0.16 m | 2 |
| Uspensk_RTS | 1234 / 724 / 297 | 0.6 mm / 1.2 cm / 62 m | 62 |

- **Gaps of tens of metres** are single defects in the route data. They
  appear in the tool's "worst joints" list and do not stop a traveller:
  topology chooses the next section.
- **Uspensk_RTS** has one dangling pin (node 1016 → 0), treated as a track
  end.
- **Section ends against their `TrackObj` origin:** median ≤ 1 mm. A p95 of
  2.5 m comes from switch paths that start off the shape origin.
