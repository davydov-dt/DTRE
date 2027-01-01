# The consist editor (plan)

Status: a plan (2026-12-25); built: stage 1, assembling a consist, and
stage 2, the consist's and its cars' settings (both 2026-12-25, "Built"
under the plan). The order in which openRTS's consist
editor is built, on what the map editor has (`editor.md`: its shell, its
undo, its Assets window, its project) and on the cars' description
(`car-architecture.md`, `mods-api.md` §2 "One description"). Each stage is
coded when the user says so.

Nothing here is settled by the user yet: the answers below are the
careful defaults taken on 2026-12-25, each marked *proposed*. What the
user decides otherwise is changed here first, then in the code.

## The answers taken (*proposed*)

1. **Where it lives.** In the openRTS editor (`openrts_viewer --editor`),
   as a mode of its own: the "Consist" window beside the map editor's,
   opened by Tools → "Consist editor", or at once by the launcher's
   "Consist editor" button (`--editor-consist`). Not a program of its own:
   the renderer, the files, the undo and MCP are the editor's.
2. **The content is only read.** A content's `.con`, `.eng`, `.wag` (an
   RTS or MSTS installation, a pack, another author's mod) are never
   written. Saving goes to the editor's project (`<project>/Trains/`), or,
   with no project open, to the user's own folder
   (`<Documents>/openRTS/Consists/`). Never into the installation.
3. **The file.** A consist is a `.con` that RTS reads too. What a `.con`
   cannot say is kept in a file of openRTS's beside it,
   `<name>.con.openrts` (as a car's `<name>.wag.openrts` is now). A format
   wholly of openRTS's own (JSON5, as scenes) is not planned until the
   user asks for it: RTS's content and tools go on working with `.con`.
4. **Unknown blocks are kept.** A `.con` opened and saved again loses
   nothing: what the editor does not understand is written back as it was
   read, character for character.
5. **The game sees the project's consists with its route** (2026-12-25).
   Building the project puts `Trains/` into the built route: on it the
   project's consists come first in the start menu's list and the cars have
   the project's data; other routes and the installation do not change
   (`editor.md`, 2.3, "The project's consists and cars"). A `.con` anywhere
   else on the disk is still put on the track by Track control's "Browse…".

## The plan in short

- **A. The document.** `formats::ConsistDocument`: a `.con`'s text kept
  whole, its cars as pieces of it. Adding, removing, moving and turning a
  car change only that car's piece; the rest is never rewritten.
- **B. The model.** `editor::ConsistModel`: the document, the cars'
  definitions (`formats::load_wagon`), the totals, the checks, the steps
  of the editor's undo. No ImGui in it: the tests and MCP reach all of it.
- **C. The window.** "Consist": the cars one can take (search), the
  consist from the side, its table, the totals, the problems.
- **D. The 3D view.** The game's renderer: the consist put on the track
  beside the Edit camera as a standing train, the camera turned to its
  side. No renderer of the editor's own.
- **E. A car's data.** The reflection's `CarData` / `EngineData` shown by
  the inspector's fields (`editor/src/field_ui.cpp`), saved into the car's
  `.openrts` companion in the project.
- **F. Parts.** Couplers, bogies, wheelsets, attach points; cabs, mirrors,
  lamps, sounds; extra meshes: seen and moved in the 3D view.
- **G. Scripts.** Luau components at the consist's level (level 3 of
  `mods-api.md`, "Where a car's mod components come from") and at the
  car's (level 2).
- **H. Importing.** RTS and MSTS rolling stock taken into a project as
  openRTS's own, one way, as routes are.
- **I. The check before the ride.** Everything that would stop the train
  from being made or driven, in plain words, before Play.

## Data and files

### A consist: `.con`

As RTS writes it (UTF-16LE with a byte order mark; an 8-bit file is read
too and kept 8-bit):

```
Train (
	TrainCfg ( "name"
		Name ( "…" )
		Serial ( 1 )
		MaxVelocity ( 33.3 1 )
		NextWagonUID ( 3 )
		Durability ( 1 )
		Engine ( UiD ( 0 ) EngineData ( vl10-1461a VL10 ) )
		Wagon ( Flip ( ) UiD ( 1 ) WagonData ( 11-217 Krytye ) )
	)
)
```

- The editor understands: the name (TrainCfg's first word), `Engine` and
  `Wagon` with `EngineData` / `WagonData` (file, folder), `UiD`, `Flip`,
  `NextWagonUID`; since stage 2 `Name`, `MaxVelocity`, `Durability`, and
  of a car `Cold`, `HandbrakePercent`, `PlaceDrag`, `ORTSBrakeShoes`,
  `FreightAnim`.
- A setting changed rewrites its own block and nothing else; one that
  says nothing any more (no handbrake, no chocks, the car's own shoes) is
  taken out; one the car had not is put behind what the car's block has.
- Everything else (`Serial`, comments, blocks of other tools, anything
  inside a car's block the editor has no field for) is kept as text.
- The cars are found as RTS finds them (`formats::parse_consist`: the
  words `engine` and `wagon` before a bracket, comments left out), so the
  editor and the game always see the same cars.
- A new car's `UiD` is the largest in the file plus one; `NextWagonUID`,
  when the file has it, is raised to stay above every `UiD`.
- A new consist is written UTF-16LE. An 8-bit file given a name outside
  its code page is written UTF-16LE from then on.

### What `.con` cannot say: `<name>.con.openrts` (*proposed*)

Beside the `.con`, in the same bracket syntax, by the cars' `UiD`s:

```
ORTSConsist ( Version ( 1 )
	Car ( UiD ( 1 )
		ORTSComponents ( Component ( "door_lamp/DoorLamp" Blink ( 2 ) ) )
		Number ( "0456" )
	)
	Rule ( Filter ( Kind ( Carriage ) ) ORTSComponents ( … ) )
)
```

- Stage 1 writes none (it has nothing to put there).
- Stage 6 puts the consist's level of mod components there (per car, or
  by a filter over its cars); later stages the cars' numbers, liveries
  and loads that `FreightAnim` cannot say.
- RTS never opens it. A `.con` without it is the same consist for RTS.
- Blocks openRTS already reads inside a `.con` (`ORTSBrakeShoes`) stay
  there: RTS skips them.

### Where they are saved (*proposed*)

```
<project>/
  Trains/
    CONSISTS/<name>.con            the project's consists
    CONSISTS/<name>.con.openrts
    TRAINSET/<folder>/<car>.wag.openrts   stage 3: a content car's changed data
    TRAINSET/<folder>/…                   stage 7: the project's own cars
```

- `Trains/` mirrors the game's `TRAINS/`, beside `Content/` (which is the
  route's folder). The project's build puts it into the built route:
  `editor.md`, 2.3, "The project's consists and cars".
- With no project open: `<Documents>/openRTS/Consists/<name>.con`.
- "Save" on a consist opened from the content always asks for a name the
  first time ("Save as"): the content's file stays as it was.
- The editor refuses to write under the installation's root (the folder
  given to the editor as the game's, `Options::installation`), whatever
  path is typed.

### A car's data (stage 3)

- Read: `formats::load_wagon` (the `.wag` / `.eng`, its `.rtswag` /
  `.rtseng`, RTSInclude files, the stock rules, the `.openrts`
  companion).
- Shown: by the reflection's description of `CarData` and `EngineData`
  (`simulation/car_data.hpp`), the same that mods read with
  `components.Describe("CarData")`. The fields get labels and their
  Russian (`ui/src/text_fields.cpp`), units and ranges as described.
- Written: only the fields changed, into
  `<project>/Trains/TRAINSET/<folder>/<car>.wag.openrts` (or
  `.eng.openrts`), the companion the game already merges over the file.
  The content's `.wag` is never written.
- Fields marked `internal` (the legacy DLL's and the train plugin's
  names, the cab's files) are shown read-only.

## The window (*proposed*)

One docked window, "Consist" (`###editor_consist`): the first time (and
after the layout is reset) at the bottom over the editor's whole width,
"Assets" and the log its tabs; afterwards where it is left. With no
consist open it lists the game's consists. Every control has its caption; nothing is said only
by a tooltip; long text wraps, the tables scroll.

- **The bar:** "New", "Open…", "Save", "Save as…", "Show on the track",
  "Take off the track", "Try it" ("Stop" while it plays); the consist's
  name; a mark when it has unsaved changes.
- **Left, "Cars":** the catalogue ("The catalogue" below): a search
  field (what it looks in is said in it); the sections, one of them on;
  the cars as cards (a picture from the side, the file's name, the name
  for people or the kind, the length); how many of the cars are shown,
  at the right end of the title's row; "Add to the end", "Put before
  the chosen". A double click adds to the end, a drag puts the car
  where it is let go (the train's picture: that joint; the table:
  before that row's car; the train on the track). The chosen car's
  length, mass and kind under the cards, with "Open the car": it opens
  in the car editor (`car-editor.md`); a double click on a car's row
  opens a car of the consist.
- **Right, the settings:** the whole consist's (the speed limit; under
  "More" its name for other programs and the durability) and those of the
  chosen cars (a cold locomotive, the handbrake, chocks; under "More" the
  brake shoes; the cargo); where the chosen cars differ, "—".
- **Middle, top, "The consist from the side":** the train's picture
  ("The 3D view"): every car its own model, to scale, on the rails; a
  turned car stands turned, with a wedge by its number; a car with a
  problem has its number in red; a car whose model is not there is an
  even shape of its length. A click chooses a car (Shift and Ctrl as in
  the table), a drag moves it, the other chosen cars with it when it is
  one of them; the right button gives the cars' menu; the wheel zooms.
  Under the picture the whole train small, the part shown framed. "Whole
  train" and "Studio" stand at the right end of the title's row.
- **Middle, the table:** №, the car, its folder, length, mass, "Turned",
  its cargo and its settings in a few words (these columns are there when
  some car has any), the problem. Shift and Ctrl choose several cars.
  Buttons under it: "Towards the head", "Towards the tail", "Turn round"
  (each car where it stands), "Duplicate" (the chosen cars once more
  behind them), "Remove", and "More...": copy, cut, paste, choose all,
  turn the group round as one (its order too), insert another consist;
  the same menu by the right button on a car.
- **Middle, bottom:** the totals (cars, locomotives, length, mass, axles)
  and "Problems" (each line: which car, what is wrong, in plain words).
- **Opening:** a list of the game's consists with a search (the VFS's
  `TRAINS/CONSISTS_RTS`, `TRAINS/CONSISTS` and their folders), the
  project's and the user's own first; or a `.con` by its path.
- **Keys** (the window focused): Delete removes, Ctrl+D copies, Alt+←/→
  moves, F turns round, Ctrl+C / Ctrl+X / Ctrl+V, Ctrl+A, arrows choose the
  neighbour, with Shift a run; Ctrl+Z / Ctrl+Y are the editor's.

## Undo

- The editor's one stack (`editor::UndoStack`, the map editor's): a
  consist's step sits there among the objects', the ground's and the
  track's, and Edit → Undo names it ("Undo: Add a car").
- A step keeps the document before and after (its text: a few
  kilobytes). Undo puts the text back, so unknown blocks come back too.
- Opening another consist or "New" asks first when there are unsaved
  changes, then drops the consist's steps from the stack's reach: they
  become steps that do nothing (the stack is shared and is not cleared).
- "Save" is not a step.

## The 3D view

- **Stage 1:** "Show on the track". The consist as it is now (saved or
  not) is written to a file in the user's data folder
  (`consist_preview/`), and the game puts it down as a standing, sleeping
  train (no DLL of its cars runs, no engineer, no session started) on the
  track nearest the Edit camera (within 2 km), its head there and its
  cars laid back along the track, or the other way when they do not fit;
  the Edit camera moves to its side, far enough to see it whole, the head
  to the left as in the window's side view. After each change it is put
  down again in the same place; the camera moves again only when its
  length changed. "Take off the track" removes it; so does closing the
  window. While Play runs it is off, and after Stop it stands there again.
- **"Try it"** (2026-12-25): Play with this consist as it is now, saved or
  not, and with the cars' changed data. The train stands where the consist is
  shown on the track, else on the rails the Edit tab looks at (as "Play from
  here", `editor.md`, part 7), the player in its cab. The trains that were on
  the track give way to it; "Stop" (the same button) puts the trains, the
  clock and the consist on the track back as they were. The consist chosen
  for the game stays the one it was. Where the rails changed since the route
  was opened, the route is built and opened again first, as "Play from here"
  does; an unsaved consist would be lost then, so the editor asks to save it
  first. With a car the game does not have, or whose file cannot be read,
  the game does not start: the line beside the buttons names the car. MCP:
  `play_control` with `consist: true`.
- It is the game's renderer as it is: the cars' real models, bogies,
  loads (`FreightAnim`), the weather and the light of the route.
- **Stage 2:** a click on a car in the Edit picture (the Select tool)
  chooses it in the window, Shift and Ctrl as in the table; what stands
  before the train, the ground too, takes the click. The chosen cars are
  outlined, the active one brighter. A car dragged from the window's
  cards or from "Assets" is put before the car under the cursor, over its
  rear half behind it.
- **Later (stage 4):** the marks of couplers, bogies, wheelsets and attach
  points over the chosen car (`WideLineRenderer`, ImGuizmo), as the lamps'
  gizmo is now.
- **The train's picture and the Studio** (built: "Built: the train's
  pictures and the catalogue"): the consist with no route at all: the
  cars' own models on a straight track, a soft light, their shadow on
  the floor. The window's strip is this picture from the side; the
  "Studio" window is the same train seen round, a car close up. It is
  the game's `ModelRenderer` with models of its own: not a second
  renderer and not a built route. The route's weather and light are
  seen with "Show on the track".
- **Without a route:** the pictures and the catalogue need only the
  game's files. The editor started on a shape (`openrts_viewer --window
  --shape <a shape> --editor`) has them, so the Consist window works
  there in full. A route is still needed for: `--editor` by itself (it
  is the map editor's start and asks which route), the launcher's button
  (on the chosen route), "Show on the track" and Play. Left to do: an
  empty scene and a start with no route.

## The catalogue

- Every car there is (`TRAINS/TRAINSET/<folder>/<name>.eng` or `.wag`)
  is a card: its picture from the side, its file's name, under it the
  name its file gives for people (else its kind) and its length.
- **Sections from the data:** an engine by its `Type` (electric, diesel,
  steam), a wagon by its (`Carriage`: passenger, `Freight`: freight);
  what says neither (a tender, an engine's own wagon part) is "Other".
  "Recent": the cars taken lately, the latest first (24 of them, kept in
  `consist_recent.txt` of the user's data folder). While the section is
  open its cards keep their places, so a card double clicked again is
  the same car again; a car taken meanwhile that is not among them comes
  first. The section opened again, or its own button clicked once more,
  puts the latest first.
- **The search:** words; a card stays when each word is in its file's
  name, its folder or its name for people, whatever the case.
- **The files are read in the background**; the cards are there from the
  start with their names. What was read is kept in
  `consist_catalogue.txt` of the user's data folder with each file's
  size and time: the next start reads only the files that changed. That
  file and `consist_recent.txt` are written whole: beside, under a name
  of the process's own (`<file>.<mark>.new`), then put in place, so two
  editors at once do not write through each other; a file not written to
  its end is not put there, and what a start cut short left beside goes
  after an hour.
- **The pictures** are made in the background, only for the cards in
  view, on the processor (`assets::side_picture`: the car's model
  standing as in the train's picture), and kept as PNG files in
  `consist_pictures/` of the user's data folder, named by a hash of the
  files they are made from: the car's file, its model and its load's,
  and every file of the folders the model's textures are looked for in
  (the model's own, `TEXTURES` in it and one folder up). A car changed,
  a texture repainted, the model's `.sd` changed: a new picture the next
  time the files are published. The folder
  is held under 192 MB (cleaned down to 144 MB, the longest unused
  first); on the card at most 220 pictures (30 MB).
- Only the cards in view cost anything (a clipper), however many there
  are.
- **A short pane** (1280×720; 1920×1080 at 150 %): a whole row of cards
  is always shown, and the two buttons under the cards stay in view. The
  line about the chosen car is left out first; then the sections stand
  in one row that runs sideways (the wheel over it, an arrow at the end
  where there is more; the section that is on is brought into view);
  then the cards' pictures get lower (no lower than 0.6 of themselves).
  The catalogue's pane does not scroll by itself. The window's three
  panes are as tall as the window shows (what stands at a pane's foot is
  in view), and no shorter than the catalogue needs laid so, nor than
  13 font heights: only a window with less room scrolls, as a whole. In
  a short window the train's picture is lower too (with the small train
  under it down to 5 font heights), and the table shows no less than its
  heading and two cars: the table's buttons and the totals stay in view,
  and the middle pane scrolls only to the problems under them.
- A card dragged is the car's path (`OPENRTS_STOCK`, the payload a car
  dragged from "Assets" has): the train's picture takes it at a joint,
  the table before the row's car, the train on the track before or
  behind the car under the cursor.

## The checks

Stage 1 tells, in the "Problems" list and in the table's last column:

| Problem | When |
|---|---|
| "The consist is empty" | no cars |
| "The car's file is not there" | no `.wag` / `.eng` at `TRAINS/TRAINSET/<folder>/<name>` |
| "The car's file cannot be read" | `load_wagon` failed, with its reason |
| "The car has no model" | no `WagonShape` in the file |
| "The car's model is not there" | the shape's file is missing |
| "Different couplers" | the couplings at a joint are of different types (automatic, bar, chain) |
| "No locomotive" | a warning: no `Engine` in the consist |
| "Its load's model is not there" | a warning (stage 2): a `FreightAnim`'s shape in none of the places the game looks in |
| "Pickups will not work its load" | a warning (stage 2): it names a cargo, and the game would only fasten it to the car; with the reason |

Stage 8 adds: cables (`SMECable`, `HVBus`) broken across a joint; the
line voltages of the locomotives against each other; brake systems that
do not work together; a locomotive whose DLL or plugin is missing; mod
components whose mod is not installed; the length against a chosen path's
start or a platform; the same `UiD` twice.

A problem never forbids saving: a consist under work is saved as it is.

## Stages

Each: what is done, the files, "done when".

### Stage 1: assembling a consist

**Goal:** open a `.con` or start a new one, add, remove, move and turn
cars, see it from the side and on the track, undo and redo, the totals
and the problems, save and open again with nothing lost.

1. `formats::ConsistDocument` (`formats/src/consist_document.cpp`,
   `include/openrts/formats/consist_document.hpp`).
2. `editor::ConsistModel` and the cars' list (`editor/src/consist.cpp`,
   `include/openrts/editor/consist.hpp`).
3. The window (`editor/src/consist_window.cpp`), Tools → "Consist
   editor", its strings in Russian (`ui/src/text_consist.cpp`).
4. "Show on the track": `Bridge::show_consist`, the viewer's side.
5. MCP: `consist_state`, `consist_open`, `consist_edit`, `consist_save`,
   `consist_cars` (what a person does in the window, for scripts and AI
   clients).

**Done when:**
- every `.con` of the test installation, read and written unchanged, is
  byte for byte the same, and after an edit and its undo too;
- a car added, moved, turned and removed gives a `.con` that
  `formats::parse_consist` reads as exactly that consist, every unknown
  block still there;
- undo and redo walk the whole history both ways (a test);
- the window's captures show Russian text that fits, with its captions;
- nothing was written under the installation.

**Built (2026-12-25).** See "Built: stage 1" below.

### Stage 2: the consist's and its cars' settings

- The consist: its name, `MaxVelocity`, `Durability`.
- Each car, as the `.con` can say: `Cold`, `HandbrakePercent`,
  `PlaceDrag` (chocks), `ORTSBrakeShoes`, `FreightAnim` (a load of the
  car's folder, its mass; `cargo.md`'s bulk cargos by their names).
- Several cars chosen at once (Shift, Ctrl), edited together as the
  inspector edits several objects; a run of cars copied and pasted; a
  consist inserted into another.
- A click in the 3D view chooses a car; "Assets" drags a `.wag` / `.eng`
  onto the train or into the table; a double click on a `.con` in
  "Assets" opens it.
- Pictures of the cars in the list (the Assets window's thumbnails).

**Done when:** every block `parse_consist` reads can be set in the window
and comes back the same after saving; a consist of the test installation
with `FreightAnim` and `PlaceDrag` is changed and the rest of its text is
untouched.

**Built (2026-12-25).** See "Built: stage 2" below.

### Stage 3: a car's data through the reflection

- The chosen car's `CarData` / `EngineData` in the Inspector
  (`edit_members`), grouped (the body, the couplers, the brakes, the
  engine), with labels and Russian for every field shown.
- Changes written into the project's `.openrts` companion; "Back to the
  file's value" per field; the fields the companion changes are marked.
- The companion's writer extended from what it writes now (the
  distributor, the 418, the lamps) to any described field.

**Done when:** a mass changed in the Inspector is in the companion, the
game started with the project's `Trains/` mounted gives the car that mass,
and the content's file has not changed.

**Built (2026-12-25):** see `car-editor.md`, "Built: a car's data".

### Stage 4: couplers, bogies, wheelsets, attach points

- Shown over the car in 3D: its size box, the coupling planes at both
  ends, the bogies' pivots and the wheelsets found in the model (the
  matrices the game finds by name now), the pantographs, the lamps, the
  cab's and the passengers' places, the points freight and extra meshes
  hang on.
- Moved with the gizmo where the data is the car's file (the size, the
  couplers' lengths, lamps, `FreightAnim` places); read-only where it is
  the model's (the bogies of a `.s`).
- Attach points of openRTS's own, `ORTSAttach` in the companion: built
  2026-12-26 with a model on them (`car-editor.md`); for loads, door
  lamps, passengers' doors (`passengers.md`) not yet.
- The studio route for looking at a car with no route round it.

**Done when:** a car's coupling plane moved by 10 cm closes the gap seen
in the 3D view and in the game; an attach point added in the editor is
read by a mod's component.

### Stage 5: a car's parts: cabs, mirrors, lamps, sounds

- Extra meshes on attach points (the visual parts' plan in
  `animation.md`), each with its file, its place, when it is shown:
  built 2026-12-26 (`car-editor.md`).
- The cab and the salon: which shape, where the engineer sits, the
  cameras (the passengers' views), `DoNotHideExtInCabin`.
- Mirrors (the deferred reflecting mirrors: their planes and what they
  look at).
- Lamps: the F12 inspector's lamps editor, here for the car chosen in the
  consist.
- Sounds: the `.sms` of the outside and the cab, tried in place (the
  variables moved by sliders), openRTS's extra sounds.

**Done when:** a lamp and an extra mesh added here show in the game on
that car in every consist that has it, kept in the project.

### Stage 6: Luau scripts

- The consist's level of mod components (level 3): per car and by a
  filter over the consist's cars, written into `<name>.con.openrts`,
  read by the game when the train is made.
- The car's level (level 2): `ORTSComponents` in the car's companion.
- The components offered are those of the mods mounted
  (`components.Describe`), their fields edited as the Inspector edits
  any described type.
- What a car ends with after all four levels is shown, each field with
  the level it came from (`car:ComponentLevel`).

**Done when:** a component given to one car of a consist in the editor
runs on that car in the game and on no other; `mods-api.md`'s level 3 is
"built".

### Stage 7: importing RTS and MSTS rolling stock

- A car or a whole `TRAINSET` folder taken into the project
  (`Trains/TRAINSET/`): the `.wag` / `.eng` with what they include, their
  models and textures turned into openRTS's own as the route converter
  turns a route's, their sounds copied. One way.
- What cannot be carried (a legacy DLL's logic) is listed, not hidden:
  the car comes as a body with its data; its logic stays the DLL's until
  it is written as a plugin or in Luau.
- Building: `Trains/` goes in the built route (built 2026-12-25 for the
  consists and the cars' data: `editor.md`, 2.3); for whole cars a package
  of their own (`.orpack`, `editor.md` stage 6), each file with its licence.

**Done when:** a wagon of the test installation imported, built and
packed runs in a consist on a PC without that installation's `TRAINSET`
folder for it.

### Stage 8: the check before the ride

- The full list of checks above, each with "Show" (the car chosen, the 3D
  view turned to it).
- "Try it": Play with this consist on the track where it stands, Stop
  puts the editor back. Built 2026-12-25 ("The 3D view" above).
- The same checks as a command-line tool (`openrts-consist-check
  <file.con>`), for packs' authors and CI.

**Done when:** every consist of the test installation is checked in one
run, the list of the broken ones matches what the game refuses to load.

## MCP

The editor's server (`editor.md`, "MCP") gains, with stage 1:

- `consist_state`: the open consist: its file, its cars (file, folder,
  turned, `UiD`, length, mass), the totals, the problems, unsaved or not.
- `consist_open`: `{ game }` (a name as the game takes it, or a VFS
  path), `{ path }` (a `.con` on the disk), `{ new: "name" }`, or
  `{ dialog: "new" | "open" | "save" }` (the window's own dialog put
  before the user).
- `consist_edit`: `{ add: { car, folder, engine, at, flipped }, remove,
  move: { from, to }, flip, copy, name, choose }`, one step of the undo
  each (`choose` is not a step).
  Since stage 2 also of several cars (`cars`: a list, else the chosen
  ones): `settings: { cold, handbrake, chocks, shoe_front, shoe_rear }`,
  `load: { cargo, object, model, mass, volume, area, position, remove }`
  (a kind alone fills the car), `change_load: { index, … }`, `unload`,
  `group` (remove, flip, turn_round, duplicate, towards_head,
  towards_tail, copy, cut), `paste`; `consist: { max_velocity,
  durability, title }`; `insert: { game | path, at }`; `choose` takes a
  list too, or `{ x, y }`: the car at that place of the Edit picture
  (0 to 1 from its upper left corner).
- `consist_cars`: the cars one can take, `{ search, engines, wagons,
  limit, details }`; with `consists: true` the game's consists instead.
- `consist_save`: `{ path }` (refused under the installation).
- `consist_show`: on the track or off it.

With the train's pictures and the catalogue:

- `consist_view`: the pictures' state (the side picture's scale and
  place, the Studio's eye, the models still loading, the card's memory
  held, the processor's time of a frame and of the last one a picture
  was drawn anew in) and what sets them: `{ whole, scale, start, car,
  studio, studio_whole, yaw, pitch, distance, target, target_height }`.
- `consist_catalog`: the catalogue's state (the cars, how many are read,
  each section's count, the first cards found, the cars taken lately,
  the pictures of the cards in view, how the pane was last laid:
  `layout`) and `{ section, search, choose }`.
- `consist_catalog_take`: `{ card }`, a card among those found taken
  into the end of the consist as a double click on it does. Refused
  while the Consist window is not shown with a consist open: nothing is
  kept for later.

## Later

- Trains made of consists and the timetable's train numbers
  (`train-numbering`), the ДСП console's destinations.
- Liveries and numbers per car.
- A database of rolling stock of openRTS's own.
- The cab editor.
- A consist as a prefab in an activity or a placement
  (`placements.md`).

## Main files

- `include/openrts/formats/consist_document.hpp`,
  `formats/src/consist_document.cpp`: the `.con` kept whole.
- `include/openrts/editor/consist.hpp`, `editor/src/consist.cpp`: the
  model, the cars' list, the totals, the checks, the undo's steps.
- `editor/src/consist_window.cpp`, `consist_window.hpp`: the window and
  the MCP tools; `consist_settings.cpp`: its settings' column.
- `editor/src/host.cpp`: the menu's item, the window drawn, its tools.
- `viewer/src/window_viewer.cpp`, `viewer_scene.cpp`, `train_view.cpp`,
  `inspector.cpp` (the car under a ray): "Show on the track".
- `ui/src/text_consist.cpp`: the Russian.
- `tests/consist_document_test.cpp`, `tests/consist_editor_test.cpp`,
  `tests/consist_window_test.cpp`.
- The train's pictures: `include/openrts/editor/consist_scene.hpp`,
  `editor/src/consist_scene.cpp` (the cars' places, the strip's zoom),
  `editor/src/consist_views.cpp`, `consist_views.hpp` (the strip and the
  Studio window, `consist_view`), `viewer/src/consist_studio.cpp`,
  `consist_studio.hpp` (the drawing), `viewer/src/consist_look.cpp`,
  `consist_look.hpp` (how a car stands), `Bridge::consist_view`,
  `consist_views_close` in `include/openrts/editor/host.hpp`.
- The catalogue: `include/openrts/editor/consist_catalog.hpp`,
  `editor/src/consist_catalog.cpp` (the cards, sections, search, cache,
  the cars taken lately), `editor/src/consist_catalog_view.cpp`,
  `consist_catalog_view.hpp` (the pane, `consist_catalog`),
  `viewer/src/consist_pictures.cpp`, `consist_pictures.hpp` (the cards'
  pictures), `include/openrts/assets/side_picture.hpp`,
  `assets/src/side_picture.cpp` (a model's picture made on the
  processor), `Bridge::consist_car_picture`.
- `tests/consist_scene_test.cpp`, `tests/consist_catalog_test.cpp`,
  `tests/side_picture_test.cpp`, `tests/consist_pictures_test.cpp`,
  `tests/consist_views_test.cpp`.

## Checks (for the whole plan)

- Every stage: the build and `ctest`, plus the stage's tests.
- The round trip over every `.con` of the test installation (read there,
  written to a scratch folder): `openrts.content.consist_document` with
  `OPENRTS_TEST_ROOT`.
- The editor: `openrts_viewer --editor --route … --no-sound --fps-limit
  30`, driven through MCP; whole-window captures looked at.
- Interface strings through `tr()` / `trf()` with their Russian; the
  test scans the sources.

## Built: stage 1 (2026-12-25)

**What there is.** Tools → "Consist editor" (or View → "Consist") opens
the window, docked at the bottom beside "Assets". A consist is opened
from the game's files (a list with a search) or from a `.con` by its
path, or started new; cars are added from the list on the left (a search
by words of the name and the folder, "Locomotives" and "Wagons" ticks),
moved (the buttons, Alt+←/→, a drag in the side view), turned round,
copied and removed. Each change is a step of the editor's one undo
stack. The totals (cars, locomotives, length, mass, axles) and the
problems are under the table. "Show on the track" puts the consist down
as a standing train with the game's own renderer.

**The checks made** (`editor::check_consist`): an empty consist; no
locomotive (a warning); a car with no name; a car's file not there; a
file that cannot be read (with the reason); no model named; a model's
file not there; two cars facing each other with different couplers (a
warning).

**Saving.** "Save" and "Save as…" write a `.con` into
`<project>/Trains/CONSISTS/` when a project is open, else into
`<Documents>/openRTS/Consists/`; any path under the installation is
refused, by the window and by `consist_save` alike. The file is the
original's text with only the cars' blocks changed: comments, blocks
openRTS does not know and the file's encoding stay.

**Measured** (the test installation, `openrts.content.consist_document`):
2956 `.con` files, 39826 cars.
- Written unchanged: byte for byte the same, 2956 of 2956.
- The cars are the ones `formats::parse_consist` reads: 2956 of 2956.
- A car moved and one turned, then both back: the same consist, 2956 of
  2956; the very same text in 2940 (in the other 16 a turned car's
  `Flip ( )` was not the first block of its car: put back, it is the
  first).
- A car added, one copied, one moved, written and read again: as made,
  the rest of the file untouched, 2956 of 2956.

**Tests:** `openrts.consist_document` (the document on samples),
`openrts.content.consist_document` (the above), `openrts.consist_editor`
(the model: the lists, the edits, undo and redo over the whole history,
the totals, each check, saving refused under the installation, saved and
opened again).

**Not in stage 1** (planned further on; what stage 2 built is left out
here):
- `<name>.con.openrts` (nothing is written into it yet);
- a car whose file is not there keeps the whole consist off the track
  ("Show on the track" says which file);
- the coupler warning compares the files' `Coupling ( Type )` only:
  sections of one locomotive coupled by a bar raise it against a
  neighbour with an automatic coupler;
- names in the table are shown as the game reads them (lower case); the
  file keeps them as written.

## Built: stage 2 (2026-12-25)

**The consist.** The speed limit in km/h (`MaxVelocity`; the server takes
it as the train's top speed, 0 is none); under "More" its name for other
programs (`Name`; it follows the consist's name while the two are alike)
and the durability (`Durability`, for RTS; openRTS does not use it).

**A car.** What `parse_consist` reads, in the window's right column: a
cold locomotive (`Cold`), the handbrake in per cent (`HandbrakePercent`),
chocks under the front end, the rear or both (`PlaceDrag`), under "More"
the brake shoes of each bogie (`ORTSBrakeShoes`; the rear ones follow the front ones
until given their own), and the cargo (`FreightAnim`), any number of
pieces: a kind of `cargo.md` by its name, a piece of `RTSObjects.dat`, a
model of the car's folder, the mass, the volume, the place on the car.
"Add cargo…" offers first what a loader pours into that car
(`RTSCargo.dat`) and fills it: its room, no more than its limit. The
window says of each piece whether loaders will work it, by the game's own
rule (`CarCargo::take_consist_load`), and how much of the car's limit is
taken. The loads' mass is in the table and in the totals.

**Several cars.** Shift and Ctrl choose them in the table, in the side
view and on the track. Every setting is given to all of them in one step;
a field where they differ shows "—". Moved, turned (each, or the group as
one), duplicated, removed, copied, cut and pasted together, into another
consist opened after it too; "Insert a consist…" puts another one's cars
behind the chosen. What the editor does not know in a car's block goes
with the car.

**A number or a text is taken once it is let go** (Enter, Tab, a click
elsewhere, the mouse's button after a drag): one step of the undo, for the
cars that were chosen when it was taken in hand. Escape puts the old value
back.

**On the track.** A click chooses a car, the chosen are outlined, a car
from the list or from "Assets" is let go on the train. "Assets": a double
click on a `.con` opens it here (asking about unsaved changes), a `.wag`
or `.eng` is dragged into the table or onto the train.

**Unsaved.** "New", "Open" and a `.con` of "Assets" ask about the unsaved
consist: "Save and go on", go on without it, or back. Closing the editor
(the window's cross, File → "Quit") asks when the consist, the world's
objects or the ground are not saved: "Save and close", "Close without
saving", "Back to the editor".

**Measured** on the test installation (`openrts.content.consist_document`):
2956 consists, 39826 cars, none refused. Written unchanged, all are byte
for byte the same, and their cars are those the game reads. In 3068 cars
(282 have settings of the files' own) every setting was set, read by the
game's reader and put back: the very text in all. The speed limit, the
durability and the name were set and put back in all 2956 (the very text
in 2810; in the other 146 the file wrote a number with other than five
digits or a name without its quotes, and the same value comes back in the
editor's spelling). Two files have a `Name` whose quote is not
closed; the editor takes the name to its line's end, so the cars after it
stay.

**Tests:** `openrts.consist_document` and
`openrts.content.consist_document` (each setting set, read by the game's
reader and put back to the very text), `openrts.consist_editor` (the
groups and the settings, undo and redo over the whole history),
`openrts.consist_window` (the window itself in an ImGui with no graphics,
the mouse and the keys given to it as events: Shift, Ctrl, a field typed,
dragged and left by Escape, the menu of cargo, copy and paste, a car
dropped into the table and onto the train). `openrts_consist_window_test
--pictures <folder> <installation> <consist>` draws the window's states
into PNG files with no graphics card (`tests/imgui_picture.hpp`).

**Not in stage 2:**
- the cars' numbers and liveries;
- the loads are not drawn in the side view (a bar over the car says there
  is one);
- "Show on the track" puts the whole train down anew after each change: a
  long consist is seen to blink;
- the cars' pictures are made one after another in the background, a
  locomotive with large textures a second or two.

## Built: the train's pictures and the catalogue (2026-12-25)

**What there is.** In the Consist window the train is its cars' own
models: the strip "The consist from the side" is a picture of the
consist to scale, on the rails, in a soft light with its shadow on the
floor. A click chooses a car (with Ctrl one more, with Shift a run, as
in the table), a drag moves it (the joint it will go to is marked; near
an edge the train runs under the dragged car; dragged by one of several
chosen cars, they come together at that joint wherever they stood, also
when it is let go beside the car held), the right button on a car gives
the cars' menu, the wheel zooms about the pointer (with Shift, or
sideways: along the train), a drag of the floor or with the right
button moves the picture. A turned
car stands turned and has a wedge by its number; a car with a problem
has its number in red; a car whose model is not there is an even shape
of its length, hatched. By itself a car is as large whatever the train:
about 110 m across the picture (a car never smaller than readable), a
short train in its middle, so the picture is as tall with one car as
with seventy and nothing under it moves as cars come. "Whole train" fits
a long one whole, "Closer" goes back; the wheel of a short one goes
between its size by itself and the closest. Under the picture the
whole train is drawn small with the part shown framed: the frame is
dragged, a press elsewhere brings it there. The picture's two buttons,
and before them a line on what the mouse does in it (while models are
on their way: how many), stand at the right end of the row of its
title: the picture keeps no room over the cars for them.

"Studio" (the button beside "Whole train", or a double click on a car)
opens the same train in a window of its own, the first time as a tab
beside the World's, over the Consist window: the left button turns
the eye round the point looked at, the right or the middle one moves it
along the train and up, the wheel comes closer; "Whole train" and "To
the chosen car" place the eye; a click chooses a car, a double click
goes to it. The chosen cars have a glow on the floor beside them.

On the left the cars are cards ("The catalogue"): the sections, the
search, the cars taken lately; a card is dragged onto the train's
picture, to the joint it is let go at, into the table or onto the train
on the track.

**The look.** The pictures, the Studio and the catalogue are in the
editor's look (`include/openrts/ui/look.hpp`; docs/editor.md, "The
editor's look"): `look::button` with the look's icons,
`look::search_field`, `look::empty_state`, the colours of
`look::colour`, every size through `look::px()` or the font's, so they
grow with the interface's scale. The sections are chips (a
`look::button` lower than a button and round at its ends; the one that
is on in the accent). A card is made as `look::picture_card` is, with a
car's sides: its picture on a darker stage across its top, the car's
file name in bold (a locomotive's in the accent's text colour, as in
the table), a dim line under it; the chosen card has the accent's rim.
What stands in a title's row (the picture's buttons and its line, the
catalogue's count) goes to a row of its own where the row has no room
for it, and the line is left out first.

**How it is drawn.** `viewer::ConsistStudio`: the game's `ModelRenderer`
and `ModelLibrary`, instances of their own, so the game's frame and its
passes are as they were. The cars are placed by `editor::consist_scene`
(no window needed: the lengths, the turns, the joints) and stood as the
game stands a car (`consist_look.cpp`: lifted onto the rails by its
wheels, pantographs down, doors shut, the hoses joined inside the train
and hanging at its free ends). Two lights stand by the eye: the key
lights the side looked at; another, behind and above, casts the shadow
on the floor (a depth map of the train, blurred); a third map from above
darkens the floor under the cars. The side picture is flat (an eye
without perspective a little above the rails: a pixel is a place along
the train); the Studio's eye is a lens. The models load in the
background, four at a time; until a car's model is in, an even shape of
its length stands there with a wave over it. A picture is drawn again
only when something in it changed.

**Memory.** A picture standing still holds only itself: the frame it is
drawn in (HDR, the smoothing's samples, the depth) is let go two seconds
after its last drawing and made again for the next. A model no car of
the train has any more is let go 20 s later (an undo within that time
finds it still there). The pictures of a window behind another's tab
are let go after 8 s; closing the window lets everything go at once (the
log says how much).

**The files published anew.** The watcher looks the installation over
every three minutes and publishes the files as a new generation whether
anything changed or not. The pictures, the cards and the catalogue take
a new generation of the same files as "look again by each file's size
and time": only a changed car is read, loaded or drawn again; nothing
flickers and nothing is dropped. A picture ImGui was given is released
two frames after it is let go (a frame's windows are drawn after they
are built). A car's file that did change under the open consist (one
put where there was none, another length in it, its model put beside
it) makes the train's pictures again at the same step of the undo
(`consist_scene_key`); a model made again (its `.s` replaced) is stood
on the rails anew. A texture repainted, or put where a model looks for
one, makes the models that use it again: what each model is made of
(`RenderModel::dependency_keys`) is watched as the car files are. No car
is placed longer than 200 m and the studio's track is no longer than
6 km, whatever a file says.

**Measured** (the test installation: 9905 cars; RTX 4070 Ti SUPER,
1920×1080, MSAA 4x; Vulkan, and Direct3D 12 where said):
- The 71-car freight consist (855 m): every model in 2.3 s after it is
  opened (the part in view sooner, the rest as even shapes meanwhile).
  The card's memory: 127 MB with the side picture (5.5 MB more while it
  is being drawn), 139 MB with the Studio open too (169 MB while both
  are being drawn).
- The processor's time of a frame a picture is drawn anew in: the whole
  train from the side 0.71 ms, the default zoom 0.55 ms, the Studio with
  the whole train in it 0.65 ms; a frame with nothing changed 0.09 ms.
  The editor's frame while both pictures are drawn anew without a pause:
  33.3 ms on average and 35 ms at worst, the editor held at 30 frames a
  second.
- Let go: another consist opened: 145 MB falls to 29 MB once the
  freight's models go (20 s after they were last drawn); the window
  behind another's tab: everything in 8 s.
- The catalogue: the first reading of 9905 car files 14.5 s in the
  background; from its file the next time 0.4 s. A search of 6000 cards
  (the test) under a millisecond.
- A card's picture: 320 ms on a loading thread (the slowest of the
  sample 1170 ms), read back from its file in 2 ms; a file is 35.5 KB on
  average. The files of its folders are looked at once a publication,
  a folder on the disk in one pass: 47 ms for the sample's 57 folders,
  26 ms of them the largest (10541 files).
- Both backends, the validation's messages counted: none (Vulkan: the
  snapshot runs at 1920×1080, 1280×720 and 2560×1440; Direct3D 12: the
  run at 1920×1080).

**Tests:** `openrts.consist_scene` (the cars' places, turns and lengths
against the model's totals; the strip's zoom and joints; another key
when a car's file changes; the longest car), `openrts.side_picture` (a
model's picture made on the processor), `openrts.consist_catalog` (the
sections, the search, the cache, the files set again, a car's card
looked up, the cars taken lately and their places while shown, a file
written whole, a dragged car's path), `openrts.consist_pictures` (the
folder's cleaning, a car that is not there, a picture's name following
its folder's files), `openrts.content.consist_pictures` (a sample of
the test installation's cars drawn, then read back from the folder),
`openrts.consist_window` (a card dragged into the table and onto the
train on the track), `openrts.consist_views` (the window in an ImGui of
the test's own, no graphics: a click in the picture with Ctrl and Shift,
a car and the chosen cars dragged, each one step of the undo, every
group of five cars to every joint, a car held when the window goes, the
cars' menu, the wheel about the car under the mouse, "Whole train", the
picture as tall whatever the cars, a card double clicked and dragged
onto the picture, all undone byte for byte; a car's file put there
under the open consist; the cars taken lately keeping their places; the
pane from a tall window to a short one).

**Not done:**
- the models do not shade themselves (the floor's shadow is the
  studio's own; the game's shadow pass belongs to its frame);
- a car's own tail parts and bulk loads (`oRTSCargo_*`) are not drawn;
- the cars of an electric or diesel train are in "Electric" and
  "Diesel": the files give only the engine's type;
- a card's picture is made again when any file of its car's folder
  changes, not only one its model uses;
- the window lists the cars again at every new generation of the files
  (every three minutes); the catalogue keeps its cards through it;
- the pictures' renderer is made when a train is first shown (and again
  after the window was behind another's tab): one frame of about a
  quarter of a second;
- no start without a route yet ("The 3D view").
