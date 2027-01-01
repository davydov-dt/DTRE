# The car editor

Status: a plan (2026-12-25) with **stage 1 built**: a car's data in the
Inspector and the mode a car opens in, and of stage 2 the coupling planes
and the attachment points ("Built" below); the rest is not. It builds on the map editor's shell and
prefabs (`editor.md`, `scene.md`), the consist editor
(`consist-editor.md`, stages 3–5) and the car's components
(`car-architecture.md`).

**The user's idea (2026-12-25):**
- one editor for maps, trains and single cars or locomotives;
- a car edited as a prefab is, with a system of components;
- the outside and the cab both edited, or no difference between them;
- in the plan by all means: inheritance, attach points, parts bound to
  values, hot reload, one undo for every mode, a version in the format,
  the definition apart from the running state.

What is marked *proposed* is this document's own suggestion.

## Built: a car's data (2026-12-25)

A car chosen in the consist editor has its data in the Inspector. The
files of the game are never written: a change goes into the open project,
`Trains/TRAINSET/<folder>/<car>.eng.openrts` or `.wag.openrts`, the
companion the game lays over the car's file.

**The panel.**
- Four cards: Appearance, Physics, Systems, Controls. The main fields at
  once, the rest under "More", a search over all of them. Names, units,
  limits and choices come from the reflection (`CarData`, `EngineData`);
  the internal ones are shown and not changed. A number no file says is
  "not given", not zero.
- A value the project changes has its label in the accent's colour and a
  line under it: what the file has and "Revert". "Revert all" at the top,
  beside "Changed: N".
- Several cars at once: a value they differ in is "—", a change goes into
  each car's file, one step of the undo; in a set of flags (the brake
  equipment) the one clicked alone. The two couplers are one row while
  they are alike.
- "Wheels (NumWheels)" is that value as the file has it: content
  writes there the wheels of a four-axle car (8) or its axles (4). The
  consist's axles and the load on one are counted as the game counts them
  for the weight: half of it from 8 on.
- Curves of the braking and of the traction by the speed, only where the
  file's numbers give them; a locomotive whose DLL works its traction out
  has a line about it and no curve. The braking one is what a train
  brakes with under the player's own brake settings, asked of the game.
  Over it how it comes out of the car's brake force: the file's force is
  the shoes' at 40 km/h with the cylinder at the pressure the car's data
  give it for; with "at most real stock's" on, as it is unless
  turned off, the game takes no more of it than such a car has (not of
  `ORTSBrakeForce`) and the line gives both numbers; then times 1.3 and
  the brake pressing. Its numbers are those at 40 km/h till the pointer is
  on another speed.
- Without a project the values are shown and locked, with "Open
  project..." beside them.

**In the game.** The project's companions, saved or not, are read in place
of those of the game's files by every car made or drawn from then on: the
consist's table and totals, its pictures, the train shown on the track.
The trains already there are made again with them at Play, where they
stand. The project's built route carries the companions: on it the car runs
with them without the editor too, on other routes as it was (`editor.md`,
2.3, "The project's consists and cars").

**The checks** (`car_checks.hpp`), in words over the panel and in the
consist's problems, a click goes to the field: no mass or length, lighter
than empty, heavier than full, too much on an axle, a wheel of no railway,
the full brake (with the player's brake settings, at any speed), the
handbrake or the traction stronger than the wheels hold, the hour's
force over the greatest, its own pull over its coupler's strength, a
compressor that starts no lower than it stops, a voltage range upside
down.

**Undo and saving.** The steps are on the editor's one stack. Ctrl+S, the
Save button and "Save and close" write the companions. Another project
opened, or this one closed: the editor asks first ("Save the changes?"), and
"Do not save" drops them with it. A project that does not take them (its
file held, the disk full): a dialog says which file, and the changes stay
till they are written or dropped. A number still
being typed when all is saved is taken as Enter takes it. Everything taken back leaves the companion as it was, or no file
where there was none. A companion changed by another program meanwhile is
read, with the changes made here laid over it; the steps made before it
still go back and forth, by the values they changed, and the other
program's words stay. One that another program holds shut is not changed:
the editor says so. A companion saved in UTF-8 with a mark before it (as
Notepad may) is read, by the game too.

**MCP:** `car_data` (fields, values, where each is said, the checks),
`car_data_set`, `car_data_reset`, `car_data_save`. A car is named by its
file, else the chosen ones are meant.

**Files:** `editor/src/car_data.cpp` (the model),
`editor/src/car_checks.cpp`, `editor/src/car_panel.cpp`,
`editor/src/car_editor.cpp`, `formats/src/car_companion.cpp` (the text of
a companion); tests `car_data_editor_test`, `car_checks_test`,
`car_panel_test`.

## Built: a car opens (2026-12-25)

**The mode.** At the right of the menu's row a switch: Map, Consist, Car.
It says whose the Hierarchy and the Inspector are, and follows the hand:
the World picture is the map's, the Consist window its cars', the Studio
with a car the car's. A car opens by a double click in "Assets" and in the
consist's table, by "Open the car" in their menus and under the catalogue
(a double click on a card there still puts the car at the train's end).
The map's tools are in the toolbar only while the map is worked on; a car
has three of them: Selection, Moving, Turning.

**The tree** in the Hierarchy is made of the car's files, read aside and
never written:
- the body with its bogies, wheel sets, pantographs and doors; the lamps,
  the couplers with their hoses and cocks, the car's second model (a load
  where the car's Type is Freight, else an additional model), the models
  that stand on it;
- the cab (a passenger car's salon) as the second branch: the driver's
  seats, the controls and the instruments by the names its description
  gives them, doors, windows, lights, rooms, seats;
- what means something first; the models' own nodes last, inside their
  model, folded. A search over names and notes. A model that is missing
  or not read has its reason in the tree, the rest of the car is there.

**The picture** is the consist's Studio with one car:
- "Outside"; "Cab": from where the driver sits (a salon: by the first
  passenger's seat), a drag turns the head, the wheel moves it;
  "See-through": the body half transparent, the cab and the running gear
  whole;
- a click chooses the part under the pointer, the tree goes to it; a part
  chosen in the tree is outlined, through whatever stands before it;
- "Show the chosen" (F, a double click) brings the eye to it: a part of the
  cab from the driver's side, another from the side of the car it is on;
- Esc: back to the whole car.

**The Inspector** has the chosen part over the car's data: what the files
say of it and the data that are its own (a coupler's, the wheels'
radius).

**Moving what the car's data place** (2026-12-26): its lamps and its second
model (`FreightAnim`). The chosen one has the map's gizmo in "Outside",
"Cab" and "See-through": W moves, E turns, by the map's snapping (Ctrl the
other way), along the car's axes or its own; Esc while dragging gives it up.
A lamp has no turn about its own beam. While one lamp, or all of them, are
chosen every lamp is a point in the picture, chosen by a click; the chosen
glow is a ring of its size, a beam a cone. The Inspector has the same place
as numbers, and under them what the file says with "Revert". A step is one
of the editor's undo, and is written into the car's companion in the
project, never into the game's files. What stands in a model (its nodes) or
is placed by the model's `.sd` is only shown, and the Inspector says which.

- The lamps are the ones the game's own inspector (F12) keeps: the car's
  `Lights` in the companion, all together. A lamp that blinks between
  states moves with all of them. Where the companion has the lamps already,
  only the numbers of the moved one change.
- The chosen lamp burns on the consist shown on the track, whatever its
  conditions say (a standing train shows no lights), so its place is seen
  in the World too. In "Try it" the lamps burn by their conditions alone.
- The second model's place is openRTS's word (RTS skips it), for any car:

  ```text
  Wagon (
      ORTSFreightAnimPlace ( 0 0.35 -1.2 180 0 0 )
  )
  ```

  x to the right, y up, z to the car's front, metres; then the turn about
  the vertical, up and down (a positive one dips), and to its side,
  degrees. Left out: 0. Without the word the model is where the car's own is.

**A model of one's own on the car** (2026-12-26). A `.glb` or a `.s`
dragged from "Assets" onto the car in the Studio stands where the pointer
met the car: a mark shows the place while it is held. It is chosen at once
and moved by the gizmo or by its numbers, as a lamp is. "+" at "Attachment
points" in the tree makes a point with no model yet. The Inspector has its
name, its model (another one is dragged there), when it is seen (always,
from outside only, from inside only), what it moves with (the car or a node
of its model, found by a search; the place in the car is kept) and "Delete"
(Del). What is dropped in "Cab" is seen from inside only till it is told
otherwise. "See-through" shows all of them. A file the build has not come to
yet appears on the car right after it.

- A point is openRTS's word in the companion, for any car; RTS and an
  older openRTS skip it:

  ```text
  Wagon (
      ORTSAttach ( "Mast" 0 4.1 -6.5 90 0 0 Node ( "BOGIE1" ) Model ( "Models/mast.glb" ) Shown ( outside ) )
  )
  ```

  The name, then the place and the turn as in `ORTSFreightAnimPlace`.
  `Node`: the node of the car's model it moves with, its numbers are by
  that node then; left out: the car. `Model`: the file standing there;
  left out: the point alone. `Shown`: `outside`, `inside`; left out:
  always. A name is one of its car's: the first of a name counts, letters'
  case does not, brackets in it are written square. The name alone,
  `ORTSAttach ( "Mast" )`, takes away the point the files under have. At
  most 256 of a car; a word not known in the block is skipped.
- `Model` names a file as an object of the route does: `Models/mast.glb`
  of the project's Content, a shape of the route's `SHAPES`; before them a
  file of the car's own folder, `TRAINS/OBJECTS`, `GLOBAL/SHAPES`; last a
  path from the game's root. The project's build puts the companions and
  the models into the route, so whoever has the route sees them on it. A
  computer without the file sees the car without that model; nothing of it
  goes over the network.
- Moving or renaming such a file in "Assets" changes its name in the
  companions too, and one a car uses is not "used nowhere".
- The game draws it with the car: with its lamps' light, in its shadows,
  at every distance the car itself is drawn at. It weighs nothing and
  nothing meets it.

**Side mirrors** (2026-12-31). The game finds a car's side mirrors itself
([experimental-effects.md](experimental-effects.md), "Side mirrors"), by one
rule for every train (`assets/mirror_faces.hpp`): a node called a mirror
("mirror", "zerkalo" and the like, in any letters' case), or one under it;
in it a flat face of 0.015 to 0.3 m² that looks back along the car, at a
cab window's height, off the car's side, by its end, the rest of the node
there no bigger than a mirror with its arm. A half of a body called a mirror
for being mirrored, a headlight's reflector and a window are none. The tree
has them under "Side mirrors". Over the whole installation:
`openrts-shape mirrors <a .s file or the game's folder>`.

From the cab the car's outside is not drawn, its mirrors are, with their
housing and arm. A node may hold more than them (the 2ЭС6's has the outer
wipers too): what does not touch a mirror or its arm is parted from the node
when the model is loaded (`assets::part_mirrors`) and is drawn with the
outside alone. A mirror marked by hand in a node where none was found by
itself brings its whole node into the cab.

- One not found: click its glass in the Studio and press "This is a mirror";
  the flat face under the click is one from then on. A node chosen in the
  tree, with no click: every such face of it that looks back along the car.
- One found wrongly: choose it, "Not a mirror". "As found" takes back what
  was said of the node by hand. Each is a step of the undo.
- It is openRTS's word in the car's companion, any number of them; the model
  is never written, RTS and an older openRTS skip the word:

  ```text
  Wagon (
      ORTSMirror ( "Box07" 1.7 3.15 7 )
      ORTSMirror ( "MIRROR_R" not )
  )
  ```

  The node of the car's own model, then a point: the flat face of the node
  there (x to the right, y up, z to the car's front, metres, the model at
  rest); without the point, the whole node. `not` at the end: that is no
  mirror. Of the words about one node and point the first counts; at most 64
  of a car.
- The face moves with its node. A glass that is curved is taken by its flat
  part under the point.

**The coupling planes.** "Coupled" shows the same car at both ends of the
open one and the two planes they meet in. A plane is half the car's length
from the model's middle, so both planes are one number, the car's length:
a plane dragged by its handle moves the other as far, the cars beside it
come nearer or go away at once. By the centimetre, with Shift by the
millimetre; Esc while dragging gives it up. Let go, the length goes into
the project as one step of the undo, and the consist, its pictures and the
trains in the game take it. The two ends apart need a field the files do
not have.

The Studio of a car is at least half as high as the screen: the consist's
window under it gives way and has its height back when the car leaves the
Studio.

The car's pictures and models are its own renderer's; they are let go when
the car is closed, or after 8 s of not being shown.

**MCP:** `car_open`, `car_tree` (the parts, by depth, by a search, with
their boxes), `car_view` (what is shown, the chosen part, a click at a
point, the eye, `coupled`), `car_place` (where a lamp, the second model or
a point stands: read, moved, put back), `car_attach` (a point and its model:
made, changed, deleted), `car_mirror` (its side mirrors: listed, marked by
hand); `editor_state` has `work`: map, consist or car.

**Files:** `editor/src/car_tree.cpp` (the tree, a ray's hit),
`editor/src/car_view.cpp` (the windows), `include/openrts/editor/car_eye.hpp`
(where the picture is seen from), `viewer/src/consist_studio.cpp` (the
drawing); tests `car_tree_test`, `car_view_test`.

**Not there yet:** bindings, a car's own file, "New car from a model", "Play" that puts the open car on
a track by itself.

## The idea in one paragraph

A car is a tree of parts. A part has a place and components: a model, a
door, a lamp, a coupler, a gauge. The tree is a prefab, so it has what
prefabs have: parts used again, variants that keep only what differs, one
undo. The cab is a branch of the same tree. The editor shows the tree the
way it shows a map's objects, in the same windows.

## What there is and what is missing

| Needed | There is | Missing |
|---|---|---|
| the definition apart from the state | the definition is read once and never written; the state is components by `CarId` | one file that holds the whole definition |
| components | the scene's for objects, the car's for a running car, mods' in Luau | the car's parts as objects of a tree |
| inheritance | prefabs: nested, with overrides per copy | a prefab made of another one (a variant) |
| undo and redo | one stack for the map, the consists and the cars' data | the parts' changes put on it |
| a format's version | in scene files | in a car's file, with migrations |
| hot reload | the project's files, mods | a car's definition while it runs |
| attach points | named ones with a model, on the car or on a node | their kinds; sounds, cameras, doors on them |
| parts bound to values | an RTS cab's controls by its `.sd` and its DLL | a binding made in the editor, without a DLL |
| the check in the game | "Play" | a car put on a track by one press |

## One tree, not four layers

A car has four sides: how it looks, its physics, its systems, what one
does with it. They are **groups in the Inspector**, not the way the car is
built. A pantograph is a model, a hinge, a contact with the wire and a
button at once: split by layers, it would be in four places, and moving it
would mean four edits. So it is one part with several components, and the
Inspector shows them under "Look", "Physics", "Systems" and "Controls".

| Component | On | Holds |
|---|---|---|
| `Car` | the root | the kind, traction, place in the train, the car's numbers (`CarData`, `EngineData`: mass, brakes, traction) |
| `Model` | any part | the mesh, its LODs, when it is drawn (below) |
| `Bogie`, `Wheelset` | their parts | the pivot, the axles, the wheel's radius |
| `Coupler` | each end | the coupling plane, the kind, hoses and cables |
| `Pantograph` | its part | the reach, the side, the current |
| `Door` | its part | the way it opens, its time, which rooms it joins |
| `Light` | its part | what the F12 inspector sets now |
| `Control` | a handle, a button | its positions, what it works (below) |
| `Gauge`, `Screen` | their parts | the value shown, the scale |
| `Seat`, `Camera` | their parts | where one sits, the view and its limits |
| `Sound` | any part | the sound and what it follows |
| `Attach` | any part | a named attach point |
| a Luau component | any part | a mod's own (`mods-api.md`) |

One tree does not mean one mesh: the body, the bogies, the saloon and the
cab stay models of their own, each with its LODs.

## Outside and inside

- **When a part is drawn** (`shown` of `Model`, *proposed*): always; only
  from outside; only from inside. The rest of the tree knows no "inside".
- **When it is loaded:** a branch has its distance. The cab in detail is
  loaded when the player comes near or sits in it, not for the hundred
  locomotives a kilometre away. The distance is measured and set in
  stage 3.
- **One frame for both** is what the rooms need too
  (`car-architecture.md`, step 6): a door between the cab and the outside
  is one door.
- **RTS and MSTS cars** open as they are: the outside shape and the cab's
  are two branches, their nodes shown read-only. Their files are never
  written: changes go to the `.openrts` companion, as now.

## Variants

A base ВЛ80 and its versions: a version's file names its base and holds
only what differs.

- The same overrides as a prefab's copy has: a value, a component, a part
  taken off. New parts may be added too.
- The base changed, every version follows but for its overrides.
- The Inspector marks what differs, with "Back to the base's value" and
  "Put into the base".
- A version may be the base of another. A ring is refused, the way round
  told.
- Overrides are migrated together with the component they change (today a
  prefab's are not: `scene.md`).

## Attach points

A named place with a direction, on a part or on a model's node, so it
moves with it. Used by couplers, bogies, pantographs, extra meshes, loads,
cameras, sounds, passengers' doors.

- Kinds, so that the editor offers only what fits: coupler, bogie,
  current collector, equipment, load, camera, sound, person.
- Coupling planes give the distance between cars; the consist editor and
  the physics read the same ones.
- Shown over the car in 3D and moved with the gizmo.

## Parts bound to values

The part this plan is most worth doing for: today a lamp or a needle lives
because its node has a special name or a DLL moves it.

```json5
{ type: "Gauge", bind: { value: "brakes.pipe", from: [0, 10], turn: [-135, 135] } }
{ type: "Light", bind: { value: "lights.headlight" } }
{ type: "Control", drives: "brakes.driver_valve", positions: 7 }
```

- **The values** are the reflected fields of the car's components and what
  its modules publish, with names, units and ranges. They are picked from
  a list with a search, not typed.
- **What follows a value:** a turn, a move, a lamp's brightness, a text or
  a needle, a sound's variable, shown or not.
- **A control** gives an input to the car's modules. Over the network it
  goes to the server as every cab input does.
- **No graph of blocks.** A scale, a limit and a delay are fields of the
  binding; anything more is a Luau component.
- **In the editor** a slider moves the value, and the part moves with it,
  without starting the game.
- A DLL's switches are values too, so an RTS cab's parts can be looked at
  the same way.

## The file (*proposed*)

`<project>/Trains/TRAINSET/<folder>/<name>.car.json5`, a scene file as a
prefab is:

```json5
{
  format: "openrts-car", version: 1,
  base: "vl80_base.car.json5",
  objects: [
    { id: 1, name: "ВЛ80", components: [ { type: "Car", kind: "electric", mass: 96000 } ] },
    { id: 2, parent: 1, name: "Кузов", components: [ { type: "Model", model: "body.glb", shown: "always" } ] },
    { id: 3, parent: 1, name: "Кабина", components: [ { type: "Model", model: "cab.glb", shown: "inside" } ] },
  ],
}
```

- **Versions:** one migration per step, run at reading. The file is
  written anew only when it is saved. A file newer than the program opens
  read-only, and the editor says so. Fields it does not know are kept.
- **Built form:** the tree is baked into plain tables, as scenes are. The
  game knows neither bases nor overrides.
- **One definition for all:** a thousand equal cars share the definition
  and the models by the file's hash; each has only its own state.
- **In a consist** the car is named as now, by its folder and name; the
  game takes the `.car.json5` when there is one.

## Hot reload

A saved file is built and put in at a boundary between ticks.

- **The look** (a door's place, a lamp, a model): at once.
- **Numbers** (mass, a brake's volume): at once, the running state kept:
  pressures, speeds, positions.
- **The structure** (another number of doors or reservoirs): the state of
  that component begins anew, the others keep theirs, and the log says so.
- Only in the editor and in a single-player game.

## The network

The server runs the trains, so its definition is the truth. *Proposed:*
it tells the hash of each car's built definition; a player whose hash
differs is told which car it is before the game, not by a train that
brakes otherwise.

## The mode in the editor

Three modes: **Map, Consist, Car**. Not five: a prefab opens the same way
a car does, only without a train's components, and "Play" is a button of
every mode.

- The same windows: the tree in "Hierarchy", the car in the "Studio" tab
  the consist editor has, the parts in "Inspector", the files in "Assets".
- Over the picture three switches: "Outside", "Cab", "See-through" (the
  body half transparent).
- Opened by a double click on a car in the consist editor or in
  "Assets", or by "New car from a model".
- "Play" puts the car on a short piece of track, the player in its cab.
- Meshes are made in Blender or another program; the editor puts parts
  together and does not model.

**Checks,** in plain words, a click choosing the part: no coupler at an
end; the length not that of the model; a cab without a seat; a value the
car does not have; a model that is missing; no far LOD on a heavy model.

## Stages

Each is written when the user says so. Stage 0 comes first.

0. **What it stands on, in master:** prefabs, a car's data in the
   Inspector, the consist in 3D.
1. **A car opens.** The mode, the tree of an RTS car, the studio, its
   numbers in the Inspector, changes into the companion.
   **Done when:** a content locomotive opens with its outside and its cab
   in one tree, a changed mass is in the game, and no content file has
   changed.
2. **Parts outside.** Attach points, couplers, bogies, pantographs, doors,
   lamps, moved in 3D; undo for each.
   **Done when:** a coupling plane moved by 10 cm closes the gap in the
   editor and in the game.
3. **The cab.** Seats, cameras, controls, gauges, screens and the
   bindings; the loading by distance.
   **Done when:** a needle and a handle made in the editor, with no DLL
   and no special node name, work in a drive.
4. **A format of its own.** `.car.json5`, bases and versions, migrations,
   the built form, a car in a consist.
   **Done when:** a base and two versions run in one train; the base's
   changed mass is in both, but for the one that has its own.
5. **While it runs.** Hot reload, the checks, "Play" with one press, the
   hash over the network.
   **Done when:** a brake's number changed during a drive acts at once and
   the pressures do not jump.
6. **Rooms and scripts.** The rooms and doors of `car-architecture.md`,
   passengers' places (`passengers.md`), Luau components in the tree.

## Not in the plan

- A mesh editor.
- A graph of blocks for logic.
- An engine of components in general: a map's objects and a car's parts
  use the ones there are.
- Rewriting RTS and MSTS files.

## Questions to the user

1. **A content car as a car of openRTS.** "Make a copy in the project":
   the tree in a `.car.json5`, the models by reference, not copied.
   *Proposed:* yes.
2. **Which file wins,** when a folder has both `.eng` and `.car.json5`.
   *Proposed:* `.car.json5`; the `.eng` stays for RTS.
3. **The first car done whole,** to try the plan on: which one.

## Risks

- **Bindings and DLLs.** A car driven by a DLL takes its values from it; a
  binding may show them, not replace them.
- **Hot reload of the brakes.** Volumes changed under pressure must not
  make air out of nothing: the mass of air is kept, not the pressure, or
  the other way round; to be settled with the brakes' tests.
- **Large trees.** An RTS cab has hundreds of nodes: the tree folds and
  has a search, and only parts with components are shown at first.
