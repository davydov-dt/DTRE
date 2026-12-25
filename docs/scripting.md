# Scripting in Luau

openRTS's own modules can be written in [Luau](https://luau.org), Lua 5.1
with types and a few additions (`+=`, `continue`, `if … then … else`
expressions). The first module is the brake distributor (ВР) of the
realistic air model; train plugins come later in the same language
(`roadmap.md`, "Lua plugins"), and mods with one API for both sides
("Mods and their API" below: stages 1–5 and part of 6 built 2026-12-18, the rest planned).

Code: `script/` (the VM), `simulation/src/distributor.cpp` (the ВР),
`tools/brake-stand` (the stand), `sdk/luau/` (samples), `mods/` (the
mods, stages 1–3; their windows in the game: `viewer/src/mod_ui.cpp`),
`sdk/mods/` (the mods' types file and examples).

## The sandbox

Every script runs in a VM of its own:
- Luau's own libraries, which are safe: `math`, `string`, `table`,
  `bit32`, `utf8`, `buffer`, `vector`, `coroutine`, `debug` (`info` and
  `traceback` only), `os` (time only: `clock`, `time`, `date`). No `io`, no
  files, no processes, no `require` yet;
- the libraries' globals are frozen, the script's own globals live in a
  table of their own;
- every run and call has a budget of **operations** (Luau's calls,
  returns and loop rounds, counted): a loop that never ends is stopped
  with an error instead of hanging the game. The count is the same on
  every computer, so a script is stopped at the same place on a fast
  processor and on a slow one, and what the game computes does not
  depend on the processor's speed. Real time is only the emergency
  watchdog of a script that hangs all the same (see "Budgets" below);
- an error names the file and the line (`vr292.luau:12: …`). The game
  writes it to its console (`openrts.log` when the menu starts it), once
  per script and error, and the car goes on with its built-in distributor.

### Budgets

The game's own scripts count operations, as the mods do
([limits](api/limits.md)). Each kind of script has a budget of its own,
because they do different work:

| Script | One call | The file itself (its top level) | Watchdog, real time | On going over |
|---|---|---|---|---|
| a brake distributor's `step(c, dt)` | 20 000 operations | 1 million | 2 s | the script stops, the car goes on with its built-in distributor; the console tells why, once |
| the stock rules' `car(c)` | 100 000 | 1 million | 2 s | that script is left out from then on; the console tells why |
| a train display's `Draw` and `Event` | 200 000 | 1 million | 0.25 s | the script stops, the journal tells why; the display keeps its document |
| a track formula's value at one point | 1 million | 1 million | 2 s | the formula's field shows the error; the last good geometry stays |
| a track stretch's formulas together | 50 million | | 10 s | the same; the heaviest formula is named, with the operations one value of it takes |

- Why these numbers. A distributor's step is plain arithmetic: the
  shipped `vr292.luau` takes 3 operations a step (it has no loops), so
  20 000 leaves room for a model with iteration inside, while a train of
  100 cars at 200 steps a second cannot hold the game up. A display
  draws in loops (a scale's ticks, a table's rows): a display with a
  scale of 80 ticks, a bar and a line of text takes about 600 a frame;
  200 000 is far above any real display and well under a frame's time.
  A formula's value is one expression (1 operation); the budget of a
  million lets a formula sum a series, and the stretch's 50 million
  holds the whole build to under a second on a desktop of 2024.
- An operation is a safe point Luau passes: a call of a Luau function,
  a return, a loop's round. A call into `math` or `string` is none.
- The watchdog is real time and so differs between computers: it only
  ends a call that hangs without passing safe points. Nothing in a
  normal run depends on it.
- What a script computes does not depend on its budget: a test runs a
  ВР 292 on the stand, a display through 120 frames and two formulas
  with the usual budgets and with none, and compares every number bit
  for bit (`tests/script_budget_test.cpp`; `--dump <file>` writes them
  for a comparison between two builds).
- Before 2026-12-19 these scripts were held by real time (200 ms a
  call, a display 20 ms, a stretch 1.5 s), so a slow computer could
  stop a script a fast one let through.

## A brake distributor (ВР)

**Attaching.** In the `.wag` or `.eng`, inside `Wagon ( … )`:

```
ORTSBrakeDistributor ( "my_vr.luau" )
```

The built-in names `"483"`, `"292"`, `"305-000"` and `"305-001"` choose a
built-in distributor instead (`docs/train.md`, "Choosing a car's
distributor"); a built-in one named over a script (a mod's companion, the
car menu) replaces it.

The file lies next to the `.wag` / `.eng`. It works with the realistic air
model (the Train window, "Realistic air (openRTS)"), which a train runs
while none of its locomotives has an RTS DLL: those DLLs' driver's valves
are tuned to RTS's own distributor.

**What the script gives.** A global function `step(c, dt)`. The model
calls it every sub-step (under 2 ms in the game, 3.3 ms on the stand) for
the car, with the car's table `c` and the sub-step's length `dt` in
seconds. A call costs well under a microsecond for a script like the
sample. The script reads and changes the table:

| Field | | What |
|---|---|---|
| `pipe` | read, write | ТМ at the car, atm. Lowering it takes air from the pipe (charging, quick service) |
| `rate` | read | how fast the pipe changes, atm/s |
| `zr` | read, write | ЗР, atm |
| `tc` | read, write | ТЦ, atm |
| `ref` | read, write | a level to remember (483: its РК; 292: the ЗР when braking began) |
| `braking` | read, write | the distributor's position: braking (applying or lap) rather than release. The game only keeps it between steps; the brake force comes from `tc` |
| `emergency` | read, write | the emergency front has reached the car; set it to start the front here |
| `ep` | read | the ЭПТ target, atm (< 0: none) |
| `ep_command` | read | the line's command: `"target"` (follow `ep`, a DLL's), `"apply"`, `"hold"`, `"release"` (the openRTS 395 under the realistic air) |
| `ep_wired` | read | the car has the ЭПТ |
| `tc_max` | read | ТЦ of a full application (483: by the load) |
| `ratio` | read | `TripleValveRatio` |
| `v_pipe`, `v_zr`, `v_tc` | read | volumes of the pipe at the car, the ЗР and the ТЦ, m³ |
| `mass` | read | the car's mass, kg |
| `pace`, `sensitivity` | read | its wear (the brakes' condition, docs/train.md): its fill and release as a factor on the book's, and the pipe's fall that applies it as a factor (1, 1: as new) |
| `kind` | read | the built-in distributor the car would have: `"292"`, `"483"`, `"305"`, `"305-001"` |
| `load` | read | the 483's load mode: `"empty"`, `"medium"`, `"loaded"` (the car menu; by the mass until set) |
| `mountain` | read | the 483's mountain mode (the car menu) |
| `plug` | read | the 292's plug: `"short"` (К), `"long"` (Д), `"no_accelerator"` (УВ) (the car menu) |
| `state` | yours | a table kept between steps, for anything else |

Pressures that come back are taken as numbers not below 0; anything else
is ignored. The pipe's flow between cars, the driver's valve and the
emergency wave stay the model's.

**A sample.** `sdk/luau/vr292.luau` is the built-in ВР 292 written in Luau,
line for line (the test `openrts.distributor` checks that it gives the
same ТЦ and ЗР as the C++ one). Start from it.

## Stock rules (2026-11-16)

RTS and MSTS content cannot say some things right: a multiple unit's cars
are `Type ( Engine )` like a locomotive's, and most files give every engine
the same compressor governor. A stock rule says it by the series, not file
by file: a script in `TRAINS/OPENRTS/STOCK/*.luau` (any layer of the VFS: a
mod's folder, a pack) sees every car as it loads (`formats::load_wagon`,
`simulation::StockRules`) and may name:

| Field | What |
|---|---|
| `distributor` | `"483"`, `"292"`, `"305-000"`, `"305-001"` |
| `compressor_on`, `compressor_off` | the governor's cut-in and cut-out, atm |
| `compressor_capacity` | the compressor's delivery under the realistic air, m³ of free air a minute (none: an electric engine with seats an ЭК-7В's 0.37, any other a КТ-6's 5.3; the multiple units' rule gives 0.37) |
| `draft_gear` | the draft gear under openRTS's couplers (docs/train.md "Couplers"): `"Ш-1-ТМ"`, `"Р-2П"`, `"Р-5П"`, `"passenger"` (the Train window's passenger cars' gear), or `"none"` / nil for the file's coupling; freight cars and locomotives get the Ш-1-ТМ, passenger cars and the multiple units `passenger` |
| `passenger` | `true`: a passenger train's car where nothing names the train's category (the scenario, the server, the "Train type" of a spawn), for the speed posts; the multiple units' rule gives it (2026-12-23, testers: their cars are all `Type ( Engine )`, and an ЭД4М obeyed the freight trains' posts) |

The script defines `car(c)`; `c` holds the car as read so far: `folder`,
`file` (with its `.eng` / `.wag`), `name` (the file's Name), `engine` (an
`.eng`), `type` (`"engine"`, `"passenger"`, `"freight"`, `"tender"`,
`"other"`), `engine_type` (`"electric"`, `"diesel"`, `"steam"`), `ep` (the
ЭПТ fitted), `mass` (t), and the four fields above as the file gives them
(nil when it does not). Scripts run in their names' order, each seeing what
the one before set; one that fails is said once and left out.

Who wins: the file < the rules < the car's companion. A distributor the
file names (or a Luau one) stays, the governor is the rules' over the
file's, and the car menu's choice (kept in a mod's companion) wins over
both.

**openRTS's own one.** The pack `openrts-stock` (`PACKS/openrts-stock.zip`
beside the program, from `packs/stock`) has `multiple_units.luau`: the cars
whose folder or file names a multiple unit's series (ЭД2Т, ЭД4М, ЭД9, ЭР1,
ЭР2, ЭР9, ЭТ2 as ED2T, ED4M, ...) get the governor 6.5–8.0 atm and, with
the ЭПТ, the ЭВР 305-001 (`docs/train.md`), and `freight_locomotives.luau`: the locomotives whose
names give a freight or shunting series (ВЛ10, ВЛ11, ВЛ60К, ВЛ80, ВЛ82,
ВЛ85, ЭС4К, ЭС5К, ЭС6, 2ТЭ10, 2ТЭ116, М62, ТЭМ, ЧМЭ, ...; not the 2ТЭ10УТ)
get the 483 (testers 2026-11-20), and with it the 418; `draft_gears.luau`
gives every freight car, locomotive and tender the Ш-1-ТМ draft gear for
openRTS's couplers (testers 2026-12-10) and every passenger car the
passenger cars' gear of the Train window's setting (2026-12-12,
experimental), which `multiple_units.luau` gives the multiple units' cars
too. A mod replaces
any of them by the same path, or adds its own script beside them.

## The stand

`openrts-brake-stand` runs a distributor through a fixed program, as a
test stand with its own driver's valve would: the pipe is held to the
program, and the distributor's answer is measured.

```
openrts-brake-stand --script my_vr.luau [--mass 70000] [--ratio 2.5] [--table]
openrts-brake-stand --kind 292|483|305
openrts-brake-stand --kind 483 --load empty|medium|loaded [--mountain]
openrts-brake-stand --kind 292 --plug К|Д|УВ
```

`--load`, `--mountain` and `--plug` set the switches as the car menu does
(`--plug` takes К / Д / УВ or K / D / UV); a script sees them in `c.load`,
`c.mountain` and `c.plug`.

The program, from an empty car:

| Time, s | Pipe | What is measured |
|---|---|---|
| 0–300 | charge to 5.0 | how long the ЗР takes to 4.8 (the books' 0.48 MPa) |
| 300–360 | a step of 0.5 (4.5) | ТЦ, and how long it takes to 95 % of it |
| 360–450 | release to 5.0 | how long until ТЦ < 0.4 |
| 450–510 | full service (3.5) | ТЦ |
| 510–570 | release with an overcharge to 5.6 | |
| 570–840 | the overcharge removed at 0.15 atm a minute | stability: any rise of ТЦ (0 is right) |
| 840–900 | emergency | how long to 95 % of the full ТЦ |

`--table` adds the pressures every 10 s. A ВР that brakes during the slow
removal is marked `(ТОРМОЗИТ)`: that is the creep RTS's own distributor
has.

## Mods and their API (planned 2026-12-05; stages 1–5 and part of 6 built 2026-12-18)

The API as a reference, with signatures, phases and example mods: `mods-api.md`.
What stage 1 built is its §1.8 and §1.9, stage 2 its §1.10, stage 3 its
§1.11.

The user's wish: scripts live in one ecosystem. A mod, the server's or the
client's, works with the world, its objects and their components, and the
trains through one API split into modules (the world, rendering,
utilities, trains, objects, components…). Stages 1 and 2 are built
(below, "Stages"); the rest is a plan. The ВР and the stock rules above
stay as they are. A mod may also load a DLL of its own from its Luau
code (native modules, built 2026-12-19: `mods-api.md` §1.19): a program
with full access to the computer, installed only by hand, never sent by
a server, off by default and confirmed file by file.

### A mod

```
MODS_OPENRTS/barrier/
  mod.json5        id, name, version, api: "1.0", dependencies, permissions
  shared/          runs on both sides
  server/          only where the world is run
  client/          only at the player's
  components/      the mod's components, one file each
  locale/ru.json5  the mod's strings for tr()
  ROUTES/, TRAINS/ … models, sounds, textures: through the VFS, as mods now
```

A mod with a `mod.json5` is a script mod. Its script folders are read from
the mod itself (another layer does not replace them); its other paths join
the VFS as any mod's (`vfs.md`, "Mod").

**The two sides** (as Garry's Mod's SERVER and CLIENT):
- **the server:** whoever runs the world: the server in a network game,
  the game itself in single player;
- **the client:** what the player sees and touches.

Each side has a Luau state of its own, in single player too: there both
run in one program, but apart. They share no tables or globals and talk
only through `net`, whose events go through the same checks and the same
packing as over the network, so a mod written and tried alone works on a
server unchanged. The `shared/` and `client/` parts of a server's mods are
downloaded from the server when a player joins (kept by their hash,
downloaded again when changed); they run in the same sandbox with the
client's API, and the player sees the list of the server's mods.

**`SERVER` and `CLIENT`** (Garry's Mod's globals, the user 2026-12-05):
constant booleans in each state, `SERVER = true` in the server's,
`CLIENT = true` in the client's. `shared/` and `components/` load on both
sides, `server/` and `client/` on one; shared code splits with
`if SERVER then … end`. In single player both states run, each seeing
its own, as Garry's Mod's listen server.

### The modules

`require("@openrts/…")`, with types for completion in the code editor.

| Module | Where | What |
|---|---|---|
| `util` | both | vectors (Luau's own `vector`), units (km/h↔m/s, atm↔MPa), timers `After` / `Every`, JSON5, `log` with the mod's name |
| `time` | both | the simulation's time and the time of day, the step's event, the pause |
| `world` | both, writing on the server | the route; objects by id, name, tag, component or radius; creating and destroying; tags; coordinates (tile, metres, latitude); the ground's height and rays; the weather, the season |
| `components` | both | the registry of types, their fields, declaring a mod's own |
| `trains` | both, commands on the server | trains and cars, speed, the place on the track, pressures; the cars' modules as components; coupling and parting; events |
| `track` | both, writing on the server | tracks, switches, signals (aspects; their logic stays sigscr's), limits, platforms, mileposts |
| `players` | the server (and its own player on the client) | players, roles (engineer, helper, ДСП), their trains |
| `net` | both | events between the server and the clients; the server checks each, with limits on size and rate |
| `storage` | both | a mod's data: in the saved game, on the server, in the player's settings |
| `render` | the client | an object's look (`obj.Visual`: offset, rotation, scale, visibility, its model's nodes; never sent), material parameters, a temporary light, debug lines and labels, the camera (read) |
| `ui` | the client; forms at players on the server | RmlUi: windows and panels, screens on surfaces (cabs, the world), messages; the server opens forms at players ("Windows and screens") |
| `sound` | the client | a sound at an object, at a point or 2D |
| `input` | the client | the mod's keys (listed in the key settings), the object under the cursor |

### Objects and components

- An object, a component, a car, a train, a signal are **handles**
  (userdata) by `Id`, as Garry's Mod's entities: a deleted object gives a
  clear error ("the object is deleted") instead of a crash, and
  `IsValid(obj)` tells beforehand. One handle per object, so `==` and
  table keys work.
- An object: `Id`, `Name`, `Active`, `Parent`, `Children()`, `Transform`,
  `Get` / `Has` / `Add` / `Remove`, `Destroy()`, tags, the events
  `Changed` and `Destroying`, and a table of its own for the mods' notes
  (`obj:GetTable()`).
- **Names** (the user, 2026-12-05): in Luau, methods and fields alike are
  PascalCase: `obj:Get("Light").Range`, `light.HalfAngle`,
  `obj:Destroy()`. The files and MCP keep snake_case (`range`,
  `half_angle`); the reflection turns one into the other by one rule,
  each word capitalised (`half_angle` ↔ `HalfAngle`), abbreviations
  written as words (`TcMax`, `Id`). The ВР's table and the stock rules
  above keep their names as built.
- A component's fields are read and written by those names; a write is
  checked against the type and the limits of the description (`min`,
  `max`, an enum's names).
- A car looks as an object does: `car:Get("Doors")`, `car:Get("Brakes")`.

Where a handle finds `self.x`, in order (Garry's Mod's order: what needs no
call into the engine first):

| Step | Reading | Writing |
|---|---|---|
| 1. methods of the class and of the engine | from the class's table | — |
| 2. the engine's members (`Id`, `Object`, `Transform`) | from C++ | read only: an error; `Enabled` may be written |
| 3. the declared fields | the field's value | checked, marked changed, `FieldChanged` |
| 4. the handle's own table (`:GetTable()`) | the script's variable | written there |

A script's variable can hide neither a method nor `Id`. Both ways of doing
it are built at stage 1, the `__index` in Luau (weak tables handle → its
tables) and in C (string atoms, `__namecall`), measured on 1000
components with `Tick`, and the faster one kept; the author's code is the
same. The engine holds a living component's handle strongly until
`Destroy`, so its variables are never collected; an object's handle is
kept weakly by `Id`, strongly once a mod has asked for its table.

### A component in Luau

A file in the mod's `components/` is a component named as the file. The
engine puts the table `COMPONENT` in its environment (Garry's Mod's
`ENT`):

```lua
-- components/Barrier.luau
COMPONENT.Label = "Шлагбаум"

-- Saved in the scene, shown in the inspector, checked when written.
COMPONENT.Fields = {
    Open  = { Default = false, Label = "Открыт", Replicated = true },
    Speed = { Default = 0.5, Label = "Скорость", Unit = "м/с", Min = 0.1, Max = 3 },
    Model = { Default = "", Label = "Модель стрелы", Asset = "model" },
}

function COMPONENT:Start()
    self.Angle = if self.Open then 90 else 0   -- not declared: a plain variable, lives while the game runs
end

if CLIENT then
    -- The arm's motion is for the eye: the state is Open, sent by the server.
    function COMPONENT:Tick(dt)
        local target = if self.Open then 90 else 0
        local step = self.Speed * 60 * dt
        self.Angle += math.clamp(target - self.Angle, -step, step)
        self.Object.Visual.Rotation = vector.create(0, 0, self.Angle)
    end
end

function COMPONENT:FieldChanged(name, old)
    if SERVER and name == "Open" then
        print("Шлагбаум", if self.Open then "открывается" else "закрывается")
    end
end
```

- `self.Open`, `self.Speed`: declared fields. Saved in the scene, shown
  in the inspector with their labels and units, checked when written,
  sent to the clients when `Replicated`. Their values live in C++, so
  saving, the inspector, undo and the network never call into Luau.
- `self.Angle`: not declared, a plain variable. Lives while the game
  runs; not saved, shown or sent. `Save()` / `Load(data)` keep such
  variables in a saved game.
- `self.Object`: the object the component is on; its other components
  through `self.Object:Get("Light")`.
- **The life:** made → its fields from the scene → `Start` → `Tick(dt)`
  every step → `Destroy`. Only components with a `Tick` are called every
  step. A component's file loads on both sides, and each runs what it
  defines there (`if SERVER`, `if CLIENT`).
- **Versions** (the user, 2026-12-05): `COMPONENT.Version = 2` and
  `function COMPONENT:Migrate(fields, from)`. A scene or a saved game of
  an older version gives its fields (a table by name) to `Migrate` before
  `Start`. The engine's types the same in `describe` (`t.version(2)`,
  `t.renamed("reach", "range")`), so renaming a field in C++ breaks
  neither files nor mods; `api` in `mod.json5` names the API a mod was
  written for, the old names kept as aliases. **Built 2026-12-19**
  (`mods-api.md` §6.4): `t.version` with `t.migrate` steps, `Migrate` for
  a class; `self` there is the class, there being no instance yet.
- **Names of types** (the user, 2026-12-05): a mod's component is
  `<mod id>/<Name>` (`barrier/Barrier`), and the files keep that. The
  short `Barrier` works in scripts while one mod has it; else the error
  lists those who do. The engine's own (`Light`, `Transform`) have no
  prefix, and a mod cannot take their names.
- **Inheritance:** `COMPONENT.Base = "Barrier"` gives the parent's
  methods and fields; its method is called as `self.Base.Tick(self, dt)`.
- A component need not be a file of its own: `component("Barrier")` in any
  module gives the same class (better for the types in the code editor).
- The scene's file: `{ type: "barrier/Barrier", open: false, speed: 0.8 }`,
  the same names in snake_case. A mod's component is in the editor's "Add component" and
  works in the game; the map's author puts it on objects.

### Windows and screens: RmlUi (the user, 2026-12-05)

The client's `ui` module is built on [RmlUi](https://github.com/mikke89/RmlUi)
(MIT): documents in RML and RCSS, an HTML and a CSS of its own, as
`roadmap.md` planned for the panels and forms (2026-11-06). The game's own
windows (settings, debug views, the editor) stay ImGui; RmlUi is for what
mods, servers and trains show.

**Where a document is shown:**
- **on the screen:** a window or a panel over the game (a form, a
  timetable, a mod's HUD), drawn after the tone mapping and under the
  game's ImGui windows; in the editor, in the game's panel;
- **on a surface:** a cab's screen or one in the world (a station's
  departure board, a platform's display). The document is drawn into an
  image of its own whenever it changed, at most at its rate (the
  monitor's refresh unless the author sets less), and the image is put on
  the surface as glowing, as the
  supersampled SCREEN displays are drawn now
  (`renderer/src/screen_quads.cpp`). The surface: a SCREEN display's plane
  from the `.sd` (an RTS КЛУБ's screen replaced by a document in the same
  place), or a sub-object of the shape named in its `.openrts`. Built
  first (2026-12-13) for trains: a display over one of a car's or a
  cab's images, its variables set by the locomotive's DLL
  (`train-displays.md`); since 2026-12-14 also over a part of an image or
  on a plane of its own, and drawn by code (`surface`, below);
- **clicks on a surface:** the cursor's ray hits it → its UV → a point of
  the document → RmlUi's mouse events, so a touch screen in a cab works as
  a panel of buttons. Built for the train displays (2026-12-14): the
  click goes to the display's script and to the car's DLL.

**The logic is Luau, the document is markup.** A document's buttons name
the handlers of the mod's script (`data-event-click="done"`); a document
holds no code (no `<script>`). The data: RmlUi's data bindings
(`{{Train}}`, `data-for`, `data-if`, `data-value`) over a Luau table, the
document's `Model`: a script writes `doc.Model.Speed = 72`, and the
document is redrawn where it changed. A variable definition of ours wraps
the Luau table; RmlUi's own Lua plugin is not taken (it is written for
standard Lua, and our handles go through the reflection).

```lua
-- client/main.luau
local ui = require("@openrts/ui")

local doc = ui.Open("ui/trip.rml", {
    Model = { Train = "2042", Stations = { "Ильская", "Абинская" }, Done = false },
})
doc:On("done", function(event)
    doc.Model.Done = true
end)
doc:GetElementById("title").InnerRml = "Маршрутный лист"
-- doc:Show(), doc:Hide(), doc:Close(), doc.Visible
```

```html
<!-- ui/trip.rml; the model is always named "model" -->
<rml>
<head><link type="text/rcss" href="/openrts/theme.rcss"/><title>Маршрутный лист</title></head>
<body data-model="model">
  <h1 id="title"></h1>
  <p>Поезд {{Train}}</p>
  <ul><li data-for="station : Stations">{{station}}</li></ul>
  <button data-event-click="done" data-if="!Done">Отметить выполненным</button>
</body>
</rml>
```

**Windows from the server (forms).** A server's mod opens a document at a
player. The document lies in the mod's `client/` or `shared/` and came
to the player with the mod's download; the server sends only which
document, its model and the model's changes. The player's buttons come
back to the server as events with the values of the form's fields; the
server checks each, as any `net` event (a client may lie). A form needs
no client script.

```lua
-- server/main.luau
local ui = require("@openrts/ui")   -- on the server: forms at players only
local form = ui.ShowTo(player, "ui/permit.rml", { Train = "2042", Station = "Ильская", Signed = false })
form.OnEvent:Connect(function(name, values)
    if name == "sign" then form.Model.Signed = true end   -- reaches the player's document
end)
-- form:Close(); a player who leaves closes it
```

**Screens of trains and of the world.** A train's module (stage 5) or a
mod declares a screen on a cab:

```lua
local ui = require("@openrts/ui")
local klub = ui.Screen(car, "KLUB", {
    Surface = "SCREEN_KLUB",          -- the .sd's SCREEN display or a sub-object of the shape
    Size = { 800, 600 },              -- the document's pixels
    Document = "screens/klub.rml",
    Rate = 10,                        -- at most 10 a second (by default: the monitor's refresh)
})
function OnStep(dt)
    klub.Model.Speed = car.Speed * 3.6
end
```

A screen is drawn at the client, its model from the car's state the
client has (the fields with `Replicated`). Its buttons are the cab's
controls: they go to whoever runs the train, as a cab's switch does now
(the server for the trains it runs). In the world the same is the
component `UiScreen` (`Document`, `Surface`, `Size`, `Rate`) on an object:
a departure board the server's timetable fills.

**For all of them:**
- the theme `/openrts/theme.rcss`: the game's colours, fonts and buttons,
  labels rather than tooltips (the game's rule), so mods look one with the
  game; a mod may use its own;
- fonts with Cyrillic out of the box (a free font in a pack; FreeType,
  RmlUi's font engine);
- texts through the mod's `locale/ru.json5` (RmlUi's translation hook →
  the mod's `tr`), Russian first;
- input: the game's ImGui windows first, then the documents, then the
  game; Esc closes the top window; a text field with the focus takes the
  keys;
- drawing: an RmlUi render interface on WebGPU in `renderer` (geometry,
  textures, scissors, transforms, clip masks; RmlUi 6's filters and
  shaders later); files: the mod's own through the VFS, images also by
  links.

**What is limited** (the user, 2026-12-05: no more than Garry's Mod
limits):
- images may come by links (`https://…`), kept in a cache. The server
  sees the player's address anyway; the link's site sees it too, so the
  player has a switch "Картинки из сети", on by default;
- a document's image (a window's or a screen's): up to 8192 × 8192
  pixels, what WebGPU gives by default;
- a screen's rate: what its author sets, at most the monitor's refresh;
  by default it is redrawn whenever its document changed, up to that;
- no code in documents: the handlers are the mod's Luau, in its sandbox;
- a player's events to the server are checked by the server, as any
  `net` event.

### Drawing for mods: one canvas, render targets, shaders (plan, 2026-12-14)

A plan; built 2026-12-18 (`mods-api.md` §1.16): one canvas for documents,
screens and targets (`Draw`), `render.Target` drawn by code and shown on
models' images, material parameters and the built-in post effects; a
mod's own WGSL pass over the picture since the same day (§1.17). Not
yet: a scene's camera into a target, materials' shaders. What was built before: a
train display is drawn by code as well as
by a document: Garry's Mod's `surface` commands (`surface.DrawRect`,
`DrawText`, `DrawTexturedRectRotated`, `SetScissor`...) from a display's
Luau script or its DLL, into the same image after the document
(`train-displays.md`, "The canvas"). The steps after it:

- **One canvas for every surface.** The same command list
  (`include/openrts/formats/display_canvas.hpp`) draws into any document's
  image: a mod's window or HUD on the screen (`ui.Open`), a cab's screen
  (`ui.Screen`), a world screen (`UiScreen`). A mod writes one drawing for
  all of them; a document and the drawing share one image, so a gauge's
  needle drawn by code lies on a dial the document lays out.
- **Render targets.** A mod asks for an image of its own
  (`render.Target(w, h)`), draws into it with the canvas or with a camera
  of the scene (a rear-view camera, a station's CCTV, a mirror), and puts
  it on a surface or into a document's `<img>`. Limits per mod on count,
  size and rate; the player's settings can switch them off.
- **Shaders.** A mod's WGSL fragment for a material slot
  (`pbr-materials.md`), with named parameters its script sets
  (`material:SetFloat("Wet", 0.4)`); checked when loaded (naga), no
  bindings but its own; a shader that fails falls back to the plain
  material.
- **Post effects.** A mod's full-screen pass after the tone mapping (rain
  on the glass, a night-vision device), in an order and a time budget the
  game sets; off by default, switched per mod in the settings.
- **A browser view (CEF), maybe.** Web pages as one more source of an
  image for the same surfaces and windows. Heavy (a process of its own,
  ~100 MB and more), so only if mods really need it, and opt-in.
- **Safety.** The GPU is not sandboxed as Luau is: a shader can stall it.
  Each shader is checked when loaded, timed per frame and switched off
  when it runs over; one new when the game crashed is blocked at the next
  start. The player's mods' shaders and a server's mods' each have a
  setting, both off by default (§1.17, the plan accepted 2026-12-18).

### The reflection: one description of types

The types scripts and the editor see are described once, in C++: the
`fields()` of `scene.md` grown into a description of a type (fields,
properties, methods, events), in a function beside the class, so the
class itself (and `simulation`) knows nothing of Luau:

```cpp
void describe(reflect::Type<Light>& t) {
    t.field("colour", &Light::colour, {.label = "Colour", .colour = true});
    t.field("range", &Light::range, {.label = "Reach", .unit = "m", .min = 0.0f, .replicated = true});
    t.property("lit", &Light::lit);     // read only: a getter, no setter
    t.method("flash", &Light::flash, {.side = Side::server, .phase = Phase::command}); // arguments and result converted by type
    t.event("burnt_out");
}
```

From it: the Luau handles (which see `Colour`, `Range`, `Lit`,
`Flash`), the inspector, the scene's file, undo, the network
(`replicated`), MCP's schemas and the types file. A new field in
C++ is everywhere at once. A Luau component is one C++ type,
`DynamicComponent`, its fields from `COMPONENT.Fields`.

Not Unreal's: no generator of code, no garbage collector (C++ owns the
objects, a script holds handles), no visual scripting, methods with simple
arguments only (numbers, strings, vectors, handles, tables of values), and
only what scripts and the editor see is described: components, the cars'
modules, the train, the track's items, a few services. Started with
fields and properties (the editor needs them anyway), methods and events
as the API needs them, types as their stage comes.

**Built (2026-12-05):** fields and properties, `reflect/reflect.hpp`
(`Type<T>`: `name`, `field`, `choice`, `property`, `renamed`;
`type_of<T>()`; a member's `get` and `set` by `reflect::Value`), the
scene's components and the cars' (doors, lights, pantographs, cargo)
described with it (`scene.md`, "The reflection").

**Built (2026-12-19):** `t.method` (called by values, or bound by the
host when it takes or gives handles and tables; a side and a phase, so a
method that changes the state is a command as a field's write is),
`t.event` (a thing's own event, made when first asked for), `t.version`
with `t.migrate`, the `Meta` flags `internal` (never Luau's) and
`initial`, and `replicated` in use: what a player is sent of a component
is read from its description, the changed fields only (`mods-api.md`
§6.4, `scene.md`). Names are snake_case in the description, PascalCase in
Luau, as the fields'.

### Who may change what

- The world's and the trains' state is changed by the server only (in
  single player by the server's state inside the game). A client sees
  copies, read only (in single player too): a write is
  an error with the hint "ask the server through `net`". Objects of its
  own for the view a client makes freely, and changes how objects look
  (`obj.Visual`); neither joins the world.
- Server mods read an immutable snapshot of the previous tick and change
  the simulation only by commands, applied in their phases of the current
  tick and checked for rights, staleness and conflicts (decided
  2026-12-14, `mods-api.md` §2). A train's owners, crew (driver,
  assistant), authority and per-equipment control rights are separate; a
  mod controls a train only with the permission `trains` and the train's
  control rights for it, and does the dispatcher's (ДСП, ДНЦ) work for any
  train through the interlocking with the permission `track`.
- Train plugins (`roadmap.md`, "Lua plugins") are car modules on the same
  base: a Luau thread per car, the `Cab` / `Engine` / `Loco` context in
  the style of `ts.h`, the train wires. The shared modules are theirs too.

### Replication (proposed, 2026-12-05, after Unreal)

What the server changes reaches the players. Unreal's model, in what fits
us, with the lessons of our own network (`net.md`, the event of
2026-11-28):

| Unreal | openRTS |
|---|---|
| the server's authority; an actor `bReplicates` | the server's authority; an object goes over the network when a component of it has replicated fields |
| `UPROPERTY(Replicated)` | `Replicated = true` on a field (Luau `Fields`, C++ `describe`) |
| `ReplicatedUsing = OnRep_X` | `FieldChanged` at the client, called for what arrived too |
| conditions `COND_OwnerOnly`, `COND_SkipOwner`, `COND_InitialOnly` | `Replicated = "Owner"`, `"Others"`, `"Initial"` |
| relevance: `NetCullDistance`, `bAlwaysRelevant`, `bOnlyRelevantToOwner` | `COMPONENT.Relevance = "Always"`, `"Near"` (a radius, the world's tiles as the grid), `"Owner"` |
| `NetUpdateFrequency`, `NetPriority` | `NetRate` (at most, a second) and a priority by the distance and the time since the last send, under a budget per player |
| the push model (`MARK_PROPERTY_DIRTY`), dormancy | a write through a handle marks the field itself, and only changed objects are looked at; C++ components mark in their setters or are compared with a shadow copy at the send |
| RPCs `Server`, `Client`, `NetMulticast`, reliable or not, `WithValidation` | `net` events: `FireServer`, `FireClient(player)`, `FireAll`, `FireNear(point, radius)`; reliable by default, `Unreliable = true` for "the latest wins"; the server's handler checks |
| roles Authority / AutonomousProxy / SimulatedProxy | the owner: the server, or for a train's cars the one who runs the train (`runby`); the others see copies |
| `FFastArraySerializer`, `NetQuantize` | lists with item-level changes, `Precision` on numbers: later |

Ours on top:
- **State, never triggers.** A field holds a state (`Open`, `HornOn`),
  not a "switched on", so a lost or skipped change cannot stick: the
  lights and the horn of 2026-11-28 were changes only, within RTS's 3 km.
  One-shots (a click, a message) are events.
- **The whole state when an object becomes relevant** (a player joins or
  comes near), then the changes. The server keeps it and serves joiners
  itself.
- **Order:** to a player, one ordered stream: the field changes and the
  reliable events in the order the server made them (TCP keeps it). An
  event sent after a write arrives after it, which Unreal does not
  promise.
- **Coalescing:** within one send a field's latest value only, never a
  queue of old ones.
- **Decide on the server, show on the client:** the server sends the
  state, the client animates it (`if CLIENT`, `obj.Visual`): a barrier's
  arm moves at the client from `Open`, not by a stream of angles.
- The same in single player, packed and unpacked inside the program.
- The trains' own packets (`openrts_train_motion`, `openrts_car_view`,
  `net.md`) become its first users when the cars' components get
  replicated fields (the network's stage 2, the cars' state).

Weighed and not chosen:
- **snapshots** (Quake, Source, Garry's Mod's entities): the whole state
  every tick, as a difference from the last one the client confirmed.
  Best over UDP with losses; over TCP it gives nothing more and costs
  more with many objects;
- **everything replicated** (Roblox): no flags, the world streamed by
  area. The easiest for authors, but it sends what only the server should
  know and wastes the line. Taken from it where safe: a networked object's
  `Transform` goes by itself.

### Safety

- The sandbox as now (above).
- Limits per mod: 10 million operations a call (Luau's safe points,
  counted, the same on any computer); the processor's time a step (on the
  server some 2 ms on average: a warning, then the mod is paused); a
  watchdog for a call that hangs (`mods-api.md` §1.6); memory by Luau's
  memory categories (some 64 MB).
- Files only through `storage`, in the mod's own folder; the network only
  through `net`'s events.
- The permissions in `mod.json5` are shown to the player and the server's
  admin.

### Inside and the tools

- One Luau state per side (in single player two, apart); each mod an
  environment of its own
  (`luaL_sandboxthread`), another mod's modules through
  `require("@other_mod/…")` when it is among the dependencies. One mod's
  error does not touch the others.
- `openrts.d.luau`, the types file, generated from the registry with
  every component's fields, for luau-lsp in VS Code; aliases in
  `.luaurc`.
- The "Scripts" window: the mods, the time and memory of each, the errors
  (file, line, stack), live values through `Debug`.
- A hot reload: a saved file reloads its whole mod at a boundary between
  ticks; the state is kept by `Save` / `Load` or lives in the components'
  fields; handlers, timers and resources are cleared; if the new version
  fails to load, the old one keeps running (decided 2026-12-14,
  `mods-api.md` §9.3).

```lua
-- server/main.luau
local world = require("@openrts/world")
local net = require("@openrts/net")
net.Event("barrier.toggle").OnServer:Connect(function(player, id)
    local obj = world.Find(id)
    local barrier = obj and obj:Get("Barrier")
    if barrier and player.Role == "dispatcher" then barrier.Open = not barrier.Open end
end)

-- client/main.luau
local input = require("@openrts/input")
local net = require("@openrts/net")
input.Bind("barrier.toggle", "B", "Шлагбаум: открыть / закрыть", function()
    local obj = input.ObjectUnderCursor()
    if obj and obj:Has("Barrier") then net.Event("barrier.toggle"):FireServer(obj.Id) end
end)
```

### Stages

1. **The base**, no editor needed: mods and sides, loading from
   `MODS_OPENRTS` and packs; `require` through the VFS; the reflection's
   core and the handles; `util`, `time`, `log`, timers, events; the
   budgets, the "Scripts" window, the types file. **Built 2026-12-18**
   (`mods/`, `mods-api.md` §1.8): the server runs `--mod <id>`, the game
   the `[Mods]` mods with a `mod.json5` (in single player both sides), the
   test `openrts.mods` loads them headless. Measured there: `Vector` a
   userdata (2.6 times faster to make and add than a table), handles'
   `__index` in C. The same day (§1.9): the hot reload (`MOD.Save` /
   `MOD.Load`, the old version kept when the new one fails, the server's
   `mod reload <id>`, the game's button and its watch of the files), the
   server window's tab «Моды», the settings' window (the admin's values on
   the server, the player's own in the game). Not yet: the types file made
   from the registry (`sdk/mods/openrts.d.luau` is still written by
   hand).
2. **Trains, track, players, `net`, `storage`.** Server mods are useful
   at once: the ДСП's automation, statistics, data for an event's site.
   **Built 2026-12-18** (`mods-api.md` §1.10), with `world`'s route,
   weather and ground: the server reads every train of the session and
   applies the mods' commands before its tick through what its console
   does; single player reads the scene's trains and throws switches. The
   track is read from `simulation/`'s track network on both sides. Not
   yet: `trains.Place`, `track.LimitAt`, `track.Mileage`, the cars' cargo.
   `net` between a server and its players came with stage 3.
3. **The client and RmlUi:** `ui` on RmlUi (windows, the theme, data
   models), forms from the server, screens on surfaces (cabs, the world,
   clicks by the ray); `sound`, `input`, the debug `render`; the server's
   mods' client parts downloaded by the players. **Built 2026-12-18**
   (`mods-api.md` §1.11): the documents drawn by the trains' displays'
   RmlUi into the game's windows, panels and HUDs, the theme, data models,
   clicks with the fields; screens over a car's image; forms a server mod
   or the server itself opens at a player (the dispatcher's blanks will
   use them); sounds in the game's mixer; the mods' keys in the "Scripts"
   window; the server's mods' parts downloaded by hash; the mods' messages
   in protocol v2 revision 3. Not yet: clicks on screens (stage 5), the
   canvas over a document, a world object's light (stage 6).
4. **Objects and components**, after the `scene` module and the editor's
   live world (`editor.md`, 2.1 and 3.1): Luau components in the editor,
   their fields sent to the clients. **Built 2026-12-18** (`mods-api.md`
   §1.12): the classes of `components/`, the world's objects made by
   commands on the server and at once for a player's own view, their
   components' `Start`, `Tick`, `FieldChanged`, `Destroy`, `Save` and
   `Load`; their fields replicated by relevance (`Near` and its radius),
   `Replicated` and `NetRate`; the objects with a model drawn; the classes
   as the scenes' types for the editor. Not yet: the objects in a saved
   game. (`Migrate`: built 2026-12-19.)
5. **Train plugins** on this base; the cars' components in the common
   form. **Built 2026-12-18** (`mods-api.md` §1.13): a car's `.eng` opts in
   with `DTRETrainPlugin ( "logic.luau" )`; one sandboxed VM a plugin
   (8 MB, 10 000 operations a step on average, else steps skipped), the `Cab` /
   `Engine` / `Loco` context, wires, sounds, messages, `OnSave`/`OnLoad`
   in saved games and hot reloads; on an error the car's default module
   drives. The cars' mod components from the stock rules' `c.components`
   and the car file's `ORTSComponents`, and by `car:AddComponent`; `Tick`,
   `Emit`, replication by `Near`, `Owner`, `Crew`. Not yet: plugins on the
   server's trains (protocol v2's step 4), the consist's level.
   ~~The engine's own car components for mods~~: stage 6.
6. **More:** a wider `render` (materials, light, particles), a debugger
   with breakpoints, an MCP command. **Built 2026-12-18 in part**
   (`mods-api.md` §1.14): `render.Light` on an object, a car or a place;
   `input.ObjectUnderCursor`; the engine's `Doors`, `Lights`,
   `Pantographs` and `Cargo` of a car, read only; breakpoints that keep
   each pass's stack and locals without stopping the game, in the
   "Scripts" window, the server's console and one JSON5 request for a
   tool. After it (§1.15): the MCP tool `mods`; the engine's car
   components at a player in a network game; a model's nodes posed by a
   mod (`Visual:Node`: offset, turn, scale, visibility, animation).
   Then (§1.16): `render.MaterialParam` (colour, emission),
   `render.PostEffect` (grade, vignette), `render.Target` and `Draw`
   (images drawn by code on models and documents); then (§1.17) a mod's
   own WGSL pass over the picture. Not yet: materials in WGSL, a scene's
   camera into a target, particles; a breakpoint that
   pauses a mod (it would hold the server's tick).

They come after the editor (the user, 2026-12-05): the common order of
the editor, the network and the mods is `roadmap.md`, §9.

**Built 2026-12-19:** native modules: a mod's DLL through a C ABI (as
`train_plugin.h`) with a header-only C SDK on the same reflection
(`sdk/native/openrts_luau.h`); never sent by servers, only installed by
the player, who allows each file (`mods-api.md` §1.19). A module in a
process of its own is a plan (§1.20).

### Open questions

- **Data from others read by C++** (the user: to be thought over). RML
  and RCSS from servers and images from links are parsed by C++ without a
  sandbox (Garry's Mod keeps its browser in Chromium's). The choices, not
  exclusive:
  - decoders hardened by fuzzing and kept up to date (wuffs, libpng,
    libjpeg-turbo rather than a bare stb_image), RmlUi's parser fuzzed in
    the CI;
  - checks before decoding: the size in the header within 8192², the
    bytes within what such an image can take;
  - decoding in a process of its own, as `dllhost32` does for the DLLs:
    a crash or a hole stays there; costlier and slower;
  - images from the network decoded only while "Картинки из сети" is on.

### Settled (the user, 2026-12-05)

- Luau mods only for now; C++ mods later.
- A component is the class `COMPONENT` with `Start` / `Tick(dt)` and
  `self.x` (the user's sketch); the declared fields are what is saved.
- Objects and components are handles (userdata) with a table inside, as
  Garry's Mod's entities (`GetTable()`).
- One description of types, the reflection in C++, for Luau, the editor,
  the network and MCP.
- In Luau, methods and fields are PascalCase; the files and MCP keep
  snake_case.
- One Luau state per side.
- The server's and the client's states are apart even in one program
  (single player).
- `shared/` and `client/` are downloaded from the server.
- The client's `ui` is RmlUi, one API for mods, servers' forms and the
  trains' screens; windows come from the server with its mods.
- The globals `SERVER` and `CLIENT`, as Garry's Mod's.
- `COMPONENT.Version` with `Migrate`.
- A mod's types are named `<mod id>/<Name>`, the short name while it is
  unique.
- Replication: after Unreal or our own; Unreal's per field proposed above
  (with the weighed variants).
