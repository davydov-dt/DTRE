# The mods' API: a reference (planned)

Status (2026-12-14): a plan. No mod runs yet. The source of truth is
`scripting.md`, "Mods and their API (planned, 2026-12-05)" and its
subsections; this document turns it into a reference with signatures and
examples, and fits it to the server's state ownership of protocol v2's step 3
(`net-protocol-v2.md`, "State ownership"). The Russian copy is
`docs/ru/mods-api.md`.

What is marked how:
- **exists**: in the code now, with its file;
- **planned**: named in `scripting.md` or `roadmap.md`, not built;
- **decided 2026-12-14**: the user's decision on this document's questions;
- *proposed*: planned work whose name or shape this document suggests. Not
  decided; the open questions are at the end.

The example mods are in `sdk/mods/examples/` ("Examples" below), the draft
types file is `sdk/mods/openrts.d.luau`.

## Decided 2026-12-14

1. **Snapshot and commands.** Server mods read an immutable snapshot of the
   world as it was at the end of the previous tick and make commands. The
   commands are applied in their phases of the current tick, each checked
   for rights, staleness and conflicts. A mod never writes the simulation's
   state directly (§2).
2. **Owner, crew, authority and rights are separate.** A train's owner, its
   crew (driver, assistant), the authority that computes it and the rights
   to work each piece of its equipment are independent notions. Mods with
   the permission do the dispatcher's (ДСП, ДНЦ) work for any train,
   players' trains too, through the interlocking's API; working a train's
   controls needs rights of its own (§3.4).
3. **A hot reload reloads the whole mod**, at a boundary between ticks: its
   state saved and restored, its handlers, timers and resources cleared;
   if the new version fails to load, the old one keeps running (§9.3).
4. **A car's components come from four levels**: the pack's configuration,
   the car's definition, the consist's rules and the car itself (its
   instance), in one override order; the instance's components stay with
   the car's lasting id across couplings, cuts and saves (§6.4).
5. **Coordinates are the route's metres** in the public API, with helpers
   to tiles and back: `Vector` (three doubles) and `Location` (a tile and
   the metres in it); modders never have to work with tiles (§4.3).

The user's requirements of the same day, written in below: the mods' order
and how conflicting commands are resolved (§2.5); limits on CPU, memory,
commands and graphics (§1.6); a versioned API (§9.2); the public API never
tied to the engine's internal layout, pointers or array indices (§4.2).

## 1. A mod

### 1.1 The folder

As `scripting.md` lays it out:

```
MODS_OPENRTS/station_auto/
  mod.json5        the manifest
  shared/          runs on both sides
  server/          only where the world is run
  client/          only at the player's
  components/      the mod's components, one file each
  locale/ru.json5  the mod's strings for tr()
  ROUTES/, TRAINS/ … models, sounds, textures: through the VFS, as mods now
```

- A mod with a `mod.json5` is a script mod. Its script folders are read
  from the mod itself, never replaced by another layer; its other paths join
  the VFS as any mod's (`vfs.md`, "Mod").
- **Entry files** *(proposed)*: `shared/main.luau`, `server/main.luau`,
  `client/main.luau`. Each runs once when its side loads the mod; other
  files are modules for `require`. Every file of `components/` is a
  component named as the file.
- **Paths of documents and files** *(proposed)*: a mod names its files from
  the folder of its side: `ui.Open("ui/stats.rml")` in `client/main.luau` is
  `client/ui/stats.rml`, then `shared/ui/stats.rml`. A leading `/` is the
  game's root (`/openrts/theme.rcss`), as in the train displays.

### 1.2 The manifest *(proposed form)*

`scripting.md` names its contents: id, name, version, `api`, dependencies,
permissions. JSON5 like the project's other files; snake_case keys:

```json5
{
  id: "station_auto",            // a-z, 0-9, _; the folder's name
  name: "Автоматика станции",
  version: "1.0.0",
  api: "1.0",                    // the API version it was written for (§9.2)
  description: "…",
  license: "GPL-3.0-or-later",
  dependencies: { station_stats: "1.0.0" },   // id: the lowest version
  permissions: ["track", "players"],
  settings: {                    // shown with their labels to the admin / player
    station: { default: "Ильская", label: "Станция" },
    distance: { default: 2500, label: "Задавать маршрут за, м до станции", min: 500, max: 10000 },
  },
}
```

- `settings` are read in Luau as `MOD.Settings` with PascalCase names
  (`freight_track` → `FreightTrack`), by the reflection's rule. Each has a
  visible label, never only a tooltip (the game's rule).
- **Permissions** *(proposed list)*. Shown to the player and the server's
  admin before the mod runs (`scripting.md`, "Safety"). A call without its
  permission is an error.

| Permission | Lets the mod | Shown as |
|---|---|---|
| `trains` | work the trains it has control rights on (§3.4): controls, traffic, couple, cut, place, remove, names | «управлять поездами, на которые есть права» |
| `track` | the dispatcher's (ДСП, ДНЦ) work through the interlocking: switches, signals, routes and segments, for any train (decided 2026-12-14) | «работа ДСП: стрелки, светофоры, маршруты» |
| `world` | create and destroy the world's objects, the weather, the season | «объекты мира, погода» |
| `time` | the time of day, the clock's speed, the pause | «время и пауза» |
| `players` | messages and forms to players | «сообщения и окна игрокам» |
| `files` | files in the server's folder of the mod (`storage.Server`) | «файлы на сервере» |

Reading the world, `net`, `storage.Save`, `storage.Player`, a client's own
windows, sounds and keys need none.

### 1.3 The two sides

From `scripting.md` (settled 2026-12-05):
- **the server**: whoever runs the world: the server in a network game, the
  game itself in single player;
- **the client**: what the player sees and touches.
- Each side has a Luau state of its own, in single player too, where both
  run in one program but apart. They share no tables or globals and talk
  only through `net`, with the same checks and packing as over the
  network.
- `SERVER` and `CLIENT` are constant booleans in each state. `shared/` and
  `components/` load on both sides, `server/` and `client/` on one.

### 1.4 Where mods are loaded from

| Where | What runs | Status |
|---|---|---|
| `MODS_OPENRTS/<mod>/` or `<mod>.zip`, enabled in `openrts.ini` `[Mods]` | the player's mods: in single player both sides, in a network game their client parts | the folder and the list **exist** for VFS mods (`vfs.md`); script mods planned |
| a pack with a `mod.json5` at its root | as above | planned (stage 1); the form *(proposed)* |
| the server's own list | the server's mods: their `server/` on the server; `shared/`, `components/`, `client/`, `locale/` and the files they use downloaded by each player who joins | planned; the list's place *(proposed)*: the server window's start form and `--mod <id>` |

- Downloaded parts are kept by their hash and fetched again when they change
  (planned). The player sees the server's mods' list (planned).
- A player's own mods keep only their client parts on someone else's server
  *(proposed)*: their `server/` runs only where the player runs the world.
- `require("@openrts/<module>")` gives an engine module;
  `require("@<mod id>/<path>")` another mod's file when that mod is among
  the dependencies (planned); `require("./x")`, `require("../shared/x")`
  the mod's own files *(proposed: Luau's require by path)*. All through the
  VFS, from the mod's own folders.
- The load order is in §2.5.

### 1.5 The life of a mod

On each side *(proposed order; the steps are the plan's)*:

1. The world is loaded: the route, the trains placed, the scenes.
2. For each mod in the load order (§2.5): `shared/main.luau`, then its
   components are registered (`components/*.luau`), then
   `server/main.luau` (on the server) or `client/main.luau` (on the
   client). A main file may connect events, start timers, open documents
   and make commands (applied in the first tick); it runs under a longer
   limit than a call (§1.6).
3. The components on objects and cars get their fields (the levels of
   §6.4, the saved game, `Migrate` when older) and `Start`.
4. The tick (server) or the frame (client), §2.
5. A player joins: `players.Joined` on the server; his client downloads the
   server's mods' client parts and runs steps 2–3 for them.
6. A saved game or an autosave: `storage.Save` and the components' `Save`
   go into it.
7. The end: `MOD.Unloading`. A reload: §9.3.

### 1.6 The sandbox and the limits

The VM **exists** (`script/src/luau.cpp`, `include/openrts/script/luau.hpp`):
- Luau's safe libraries only (`math`, `string`, `table`, `bit32`, `utf8`,
  `buffer`, `vector`, `coroutine`, `debug.info` and `traceback`, `os` time
  only); no `io`, files, processes;
- the libraries' globals frozen (`luaL_sandbox`), the script's globals in a
  table of its own (`luaL_sandboxthread`);
- a time limit on every call, 200 ms by default (`Vm::set_time_limit`); a
  loop that never ends is stopped with an error.

Every mod has limits on CPU, memory, commands, the network, storage and
graphics (decided 2026-12-14). The values are *proposed* unless marked:

| Limit | Value | On going over |
|---|---|---|
| **CPU:** one call | 200 ms (the VM's default, **exists**) | the call stops with an error |
| a mod's main file | 1 s | the mod is not loaded |
| a mod's time a tick on the server | about 2 ms on average (planned) | a warning, then the mod is paused; the admin resumes it |
| a mod's time in one tick | 10 ms | the rest of its slot's work this tick (timers, `Tick`s) waits for the next tick; written in the journal |
| a car component's or a train plugin's time | 0.2 ms a car on average | it skips that step; the train goes on (`roadmap.md`, "Lua plugins") |
| a client mod's time a frame | 1 ms on average | a warning, then its `Tick`s and timers run every other frame |
| **Memory:** a mod's state on each side | about 64 MB (planned; Luau's memory categories) | an error in the call that asked for more |
| a train's plugins' VM (step 4) | 8 MB | the plugin fails (§9.1) |
| **Commands:** a mod's commands a tick | 256 | refused as `"limit"`, a warning once |
| on one thing a tick | one: the later replaces the earlier (§2.5) | |
| a mod's queued segments | 64 | refused as `"limit"` |
| a mod's world objects | 10 000 | refused as `"limit"` |
| **Network:** `net` events | `MaxSize` and `MaxRate` per event; defaults 16 KB and 20 a second from a player, at most 64 KB | dropped before the handler, written in the journal |
| a mod's sending to one player | 64 KB a second | the excess waits; unreliable events are dropped first |
| **Storage:** `storage.Server` | 16 MB a file, 256 MB a mod | the write is refused with an error |
| `storage.Save`, `storage.Player` | 4 MB, 1 MB | the write is refused with an error |
| **Graphics** (client, a mod): lights | 64 | `render.Light` gives an error |
| sounds at once | 32 | the oldest stops |
| open documents, screens | 16, 8 | an error |
| debug lines and labels | 4096 a frame | the rest are not drawn |
| a document's image | 8192 × 8192 (what WebGPU gives by default) | not drawn bigger |
| render targets (stage 6) | 8 and 256 MB of GPU memory | an error |
| a server's mods at a player | half of each graphics limit | as above |

Files only through `storage`, the network only through `net`'s events. A
mod has no HTTP *(proposed: none planned)*. The "Scripts" window shows each
mod's time, memory, commands and graphics against its limits (planned for
time and memory).

### 1.7 Stages

The parts of this reference by `scripting.md`'s stages:

| Stage | What of this reference |
|---|---|
| 1. The base | mods and sides, loading, `require`; `MOD`, `util` (log, timers, JSON5, units), `time`, events, commands; `Vector`, `Location`; the reflection's core and handles; limits; the "Scripts" window; the types file |
| 2. Trains, track, players, `net`, `storage` | `trains` (owner, crew, rights), `track`, `players`, `net`, `storage`, `world`'s route, weather and ground *(proposed: here)*; server mods are useful at once (the dispatcher's automation, statistics, an event's site) |
| 3. The client and RmlUi | `ui` (windows, forms from the server, screens), `sound`, `input`, the debug `render`, downloading the server's mods' client parts |
| 4. Objects and components | `world`'s objects, `components`, `COMPONENT`, the four levels of a car's components, Luau components in the editor, their fields replicated |
| 5. Train plugins | the `Cab` / `Engine` / `Loco` context; the cars' components in the common form |
| 6. More | a wider `render` (render targets, materials, post effects: the plan of 2026-12-14), a debugger, an MCP command |

They come after the editor (`roadmap.md` §9: mods' stages 1–2 are item 6
there). By then step 3 of protocol v2 is in, which is why this reference
follows its ownership model.

## 2. The server's tick and the mods

The server's simulation from step 3 on (`net-protocol-v2.md`, "State
ownership", decided 2026-12-13): every mutable object has one owner, owners
change each other's objects only by commands, and commands are applied in
fixed phases of the tick. A mod is one more source of commands (decided
2026-12-14). This section says where a mod's code runs, what it reads, how
its commands are checked and applied, and in what order.

### 2.1 Owners

| Owner | What it owns | Who runs its code |
|---|---|---|
| a train's island | the train, its cars, their components (the engine's and the mods'), its train wires, its plugins' state, its owners, crew and control rights | the trains' phase; in parallel from step 4 |
| the interlocking (the infrastructure) | switches, signals, routes and segments, sections' occupancy | the infrastructure phase |
| the session | players, the world's objects and their components, time, weather | the inputs phase |

A mod's own Luau variables, timers, `storage`, forms and `net` events are
its own, not the simulation's state.

### 2.2 The phases of a tick

| # | Phase | What runs there | Mods |
|---|---|---|---|
| 1 | inputs | first the mods' slot; then this phase's commands of every source in the order of §2.5: the session's (objects, time, weather) and the trains' controls and traffic | **the mods' slot**: events of the last tick, command results, `net` handlers, timers, `time.Step`, world components' `Tick` |
| 2 | trains | each island steps: its cars' modules (DLLs, plugins), car components' `Tick`, the train's physics; reads the infrastructure as it was at the tick's start | train plugins, car components (server part) |
| 3 | contacts and couplings | contacts between trains, couplings, cuts, trains placed and removed | none; applies the mods' commands of this phase |
| 4 | infrastructure | switches, signals, routes, segments, occupancy | none; applies the mods' track commands |
| 5 | outputs | replicated fields and events to the players | the mods' `net` events and forms' models go out in the order made |

- **The mods' slot** runs in one thread, in a fixed order: (1) the events of
  the last tick, in the order they happened (`trains.Coupled`,
  `track.SegmentChanged`, `Command.Finished` …); (2) the players' `net`
  events, in the order they came; (3) timers due, by their time; (4)
  `time.Step`; (5) the world components' `Tick`. Within each, the mods in
  the load order (§2.5).
- **While paused** the server runs the inputs phase only: `net` handlers,
  forms and the session's commands work; `time.Step`, timers and the trains
  stand still.

### 2.3 What a mod reads and how it writes (decided 2026-12-14)

- **Reads** in the mods' slot see an immutable snapshot of the world as it
  was at the end of the previous tick: trains, cars and their components,
  owners and crews, the infrastructure, the world's objects, time, weather,
  players. The same snapshot for every mod; reading again in the same tick
  gives the same value, whatever the mod has asked for.
- **No direct write into the simulation's state.** Every change is a
  command:
  - a method that changes something gives back a `Command` (§4.5):
    `train:Go()`, `switch:Throw(1)`, `track.QueueSegment(…)`,
    `world.Create(…)`, `time.SetSpeed(2)`;
  - writing a field through a handle in the mods' slot (`obj.Name = "x"`,
    `comp.Open = true`) queues a "set field" command, applied in phase 1 of
    the same tick; until then reading it gives the snapshot's value. To
    know the result, use the component's `Set(fields)`, which gives back the
    `Command` *(proposed)*.
- **Written at once** is only what is the mod's own: its Luau variables and
  a handle's own table (`GetTable()`), its timers and connections, its
  `storage`, its forms' models and `net` events (they leave in the outputs
  phase).
- **Code inside an island** (a car component's server part, a train plugin)
  is that owner's own code, run in phase 2 as the engine's modules are: it
  writes its own island's state at once (its component's fields, the
  plugin's `Engine` outputs and cab displays, its train's wires) and
  changes anything else by commands. It reads the infrastructure from the
  tick's snapshot (§2.8).

Where each kind of command takes effect:

| Command | Applied in | Its effect seen by the mod |
|---|---|---|
| the session's: a field of a world object, `world.Create`, `Destroy`, tags, time, weather | 1, after the mods' slot | at the next tick's mods' slot |
| a train's: a control (`train:Hand`), traffic (`Go`, `Stop`, `Turn`, `SetTraffic`), name, notes, kind, control rights | 1, after the mods' slot | the same |
| a coupling or a cut (`trains.Couple`, `train:Cut`), a train placed or removed, a car's instance components | 3 | the same; `trains.Coupled` / `Parted` then |
| switches, signals, routes, segments (`switch:Throw`, `signal:SetAspect`, `track.QueueSegment` …) | 4 | the same; the trains see it at the next tick's phase 2 |

A command's `Finished` fires at the next tick's mods' slot.

### 2.4 Checking a command (decided 2026-12-14: rights, staleness, conflicts)

Each command is checked when its phase applies it, against the state as the
commands before it in that phase left it:

1. **Rights.** The mod's permission (`mod.json5`, §1.2) and the target's
   own: control rights on a train's equipment (`train:CanControl`, §3.4), a
   dispatcher's lock on a switch or a signal, an object the mod may touch.
2. **Staleness.** A command carries the tick of the snapshot it was made on
   and the versions of what it names *(proposed, which versions)*: a
   train's structure version (its cars, kind, owners, crew) for a train's
   commands; both trains' for a coupling; a switch's, signal's or segment's
   change counter for the interlocking's; a field's change counter for a
   "set field". If one of them moved between the snapshot and the
   application (the train coupled or was cut, the segment passed, the
   object was deleted), the command is refused as stale. Movement alone
   (a train's speed and place) makes nothing stale: what depends on it
   (an occupied switch, a train between) the owner checks anew.
3. **Conflicts** (§2.5).
4. **The owner's own rules**: the interlocking's (occupied, held by a route,
   an oncoming train's segment), the island's (a control the cab lacks, a
   value out of range).

A refused command finishes with `ok = false`, its `Refusal` (`"rights"`,
`"stale"`, `"conflict"`, `"rule"`, `"limit"`) and the reason in the game's
language: the same text a console gets ("the junction is held by the route
of train 25").

### 2.5 The order of mods and conflicting commands

The order is fixed, so the same inputs give the same result at any number
of threads (ownership requirement 4). The order itself is *proposed*:

- **The load order of mods**: a mod after every mod it depends on; else the
  list's order (the server's list for the server's mods, `[Mods]` for the
  player's own); a tie by id. Mods in a dependency cycle are not loaded
  (the journal names the cycle). This one order is used everywhere: main
  files, every step of the mods' slot, applying commands, reloading.
- **Within a mod**: commands in the order it made them.
- **Sources within a phase**, applied one by one in this order:
  1. the server's console and the admins;
  2. the dispatchers (ДСП, ДНЦ): the consoles in the game and the server
     window, in the order their commands came;
  3. the players' hands (the crews), in the order they came;
  4. the mods, in the load order.
  The islands' own code (DLLs, plugins, car components, the traffic
  driver) does not command in phase 1: it acts in phase 2.
- **A conflict** is two commands of one tick that change the same thing (a
  field, a piece of a train's equipment, a switch, a signal, a train's
  structure) to different values, or that need the same thing (two routes
  over one switch: there the interlocking's rules decide).
- **Between sources the first applied wins.** A later command on the same
  thing is refused as a conflict naming who changed it ("switch 12 was
  thrown this tick by the dispatcher"); one that asks for the same value is
  done with no change. So a person comes before a mod, and an earlier mod
  in the load order before a later one.
- **Within one source the latest wins.** A mod's second command on the same
  thing in one tick replaces its first, which finishes as refused,
  `"conflict"`, "replaced by a later command".
- **Across ticks there is no conflict**: each tick's command is a new
  decision on a new snapshot. A dispatcher keeps a mod off a switch or a
  signal by locking it (a lock refuses a mod's commands as rights).
- **Segments** are a queue, not a tick's conflict: the interlocking sets
  them by its priority and queue (`server.md`, "Station routes"), a mod's as
  anyone's.

### 2.6 The client

- A client mod runs on the render thread *(proposed)*, once a frame: (1)
  what arrived from the server is applied (replicated fields, so
  `FieldChanged`; `net` events, so `OnClient`); (2) keys; (3) timers; (4)
  `time.Frame`; (5) the client components' `Tick`; (6) documents redrawn
  where their models changed. Mods in the load order.
- It reads copies of what the server sent, read only (`scripting.md`, "Who
  may change what"). A write to the world's or a train's state is an error
  with the hint "ask the server through `net`".
- It writes freely what is its own: `Visual`, objects of its own for the
  view (`world.Create` on the client, never joining the world), lights,
  sounds, documents, keys, `storage.Player`.
- Its hands on a train go as everyone's: the cab's controls are the crew's,
  a mod does not move them on the client.

### 2.7 Single player

Both states run in one program (`scripting.md`). The server's state steps
the world by the tick above; the client's draws. Between them `net` packs
and unpacks inside the program, with the same checks, so a mod tried alone
works on a server unchanged. *(Proposed:)* the one player has the role
`admin`.

### 2.8 Code inside islands; ready for step 4

Step 4 steps the islands on a job system with one Luau VM per train
(`net-protocol-v2.md`). The API above already allows it:
- a car component's server part and a train plugin touch only their own
  island, read the rest from the tick's snapshot and change it by commands;
  none of it needs the game thread;
- they share no Luau tables with the mod's other server code. From step 4
  the mod's car components and plugins are loaded again in each train's VM;
  a module they `require` from `shared/` gets its own copy there. To tell the
  mod's server code something, a car component calls `self:Emit(name, …)`;
  the mod gets it as `components.Emitted` at the next mods' slot
  *(proposed)*;
- world components and the mod's server code stay in the session's state,
  in the mods' slot, as the settled "one Luau state per side" says.

## 3. How things work together

### 3.1 From a mod to the players

```
 server mod, mods' slot of tick N
   reads the snapshot: the world at the end of tick N-1
   track.QueueSegment(train, route)  ─┐
   train:Hand("C_MAIN", 3)          ─┤ commands, in the order made
   trains.Couple(a, b)              ─┘
        │
        ▼ applied in tick N by their owners, source by source (§2.5),
        │ each checked: rights, staleness, conflicts, the owner's rules
   phase 1: the session's, controls, traffic → the session, the train's island
   phase 3: couplings, cuts                  → the islands
   phase 4: switches, signals, routes        → the interlocking
        │
        ▼ state changed; fields marked changed; events noted
   phase 5: replicated fields and net events → each player, one ordered stream
        │
        ▼ the player's frame
   copies updated → FieldChanged, OnClient → client mod, documents redrawn
        │
        ▼ the player clicks a button of a form or a window
   net event → the server, mods' slot of a later tick → checked → commands …
        │
   tick N+1, mods' slot: Command.Finished(ok, why, refusal), trains.Coupled, track.SegmentChanged …
```

### 3.2 A server mod and its client part

- They share nothing but `net` events and replicated fields. Declare the
  events once in `shared/` (`station_stats/shared/events.luau`) so both sides
  use the same names and options.
- The server sends state (a summary, a field), the client shows it. Send the
  whole state when a player joins (`players.Joined`) and changes after; a
  joiner never waits for the next change.
- Every event from a client is checked on the server: the role
  (`player.Role`), the values' types and ranges, the rate. A client may lie.
- A form (`ui.ShowTo`) needs no client script at all: the server sets its
  model, the player's buttons come back as `form.OnEvent`
  (`station_auto/server/main.luau`).

### 3.3 Storage

| Scope | Side | Where | For |
|---|---|---|---|
| `storage.Save` | server | in the saved game, the server's placements and autosave *(proposed)* | what the mod's world needs after a restart |
| `storage.Server` | server | files in `<the server's data folder>/mods/<mod id>/` *(proposed)* | logs, statistics, data for other programs |
| `storage.Player` | client | the player's settings, `<user data>/mods/<mod id>.json5`; a server's mod's per server *(proposed)* | the player's choices: a window's place, a key |

### 3.4 A train's owner, crew, authority and control rights (decided 2026-12-14)

Separate, independent notions:

| Notion | What it is | In Luau | Status |
|---|---|---|---|
| **Owner** | whom the train belongs to. Today a train may have several equal owners (`Train::owners`, `train-owners.md`) | `train:GetOwners() -> { Player }` | decided; the list *(proposed)*, see the open questions |
| **Crew** | the players who work the train: its locomotive crews in its cabs | `train:GetCrew() -> Crew`; `crew:GetMembers()` | decided |
| **Driver** | the crew member at the controls of the leading cab (машинист) | `crew:GetDriver() -> CrewMember?` | decided |
| **Assistant** | the driver's assistant in that cab (помощник машиниста) | `crew:GetAssistant() -> CrewMember?` | decided |
| **Authority** | the host that computes the train's simulation | `train:GetAuthority() -> Authority` | decided |
| **ControlPermissions** | who may work each piece of the train's equipment | `train:CanControl(who, equipment) -> boolean`; `train:GetControlPermissions()` | decided |

```luau
local crew = train:GetCrew()
local driver = crew:GetDriver()
local assistant = crew:GetAssistant()
for _, member in crew:GetMembers() do
    print(member:GetRole(), member:GetPlayer().Nick)
end
if train:CanControl(player, "BrakeValve395") then
    -- …
end
```

- **Where the crew comes from**: the game's current owners and helpers work
  (`train-owners.md`), not invented here. An owner seated in a cab, a
  helper (помощник) and a guest with "controls" are crew members of the
  train in their cabs. A member has a role (`"driver"` or `"assistant"`)
  and a cab (`member:GetCab() -> Car`): in each manned cab the one at its
  controls is that cab's driver, another in it its assistant. How roles
  pass within a cab follows that work as it grows (planned there).
- **Authority** today: the server for the trains it runs, an owner's
  openRTS (its host) for a train still run there (`train-owners.md`); from
  step 3, decision 5 of protocol v2, the server for every train. A mod reads
  it and never changes it. Kept apart from the owner so a later split of
  the computing (several hosts) does not change the API.
- **Equipment ids** are stable strings, never indices: the engine's names
  for common equipment *(proposed list)*: `BrakeValve395` (the driver's
  brake valve), `BrakeValve254` (the independent brake), `Controller`,
  `Reverser`, `MainSwitch`, `Pantographs`, `Horn`, `Sander`, `Headlights`,
  `PassengerDoors`, `Safety` (КЛУБ, the ЭПК); any other cab control by its
  name in the cab's `.sd` (`K_GV`). Each cab control belongs to one
  equipment id: by its kind where the engine knows it, else its own name
  *(proposed)*.
- **Default rights** *(proposed, from today's rights)*: the driver works all
  of his cab's equipment; the assistant the same (as a guest with
  "controls" today); the owners may narrow or widen them per equipment
  later; nobody else has any. The server's own logic (traffic) works the
  trains it computes.
- **Mods** work a train's equipment (`train:Hand`, traffic, couple, cut,
  remove) only with the permission `trains` and the train's control rights
  for the mod: on a train with no owner and no crew (traffic, static,
  loose) a mod has them; on any other only when an owner or the admin
  grants them *(proposed)*. A command without them is refused as rights:
  "train 2042: mod station_auto has no right to BrakeValve395".
- **The dispatcher's work is not control**: switches, signals, routes and
  segments go through the interlocking's API, for any train, players'
  trains too, with the permission `track` (§3.5).

### 3.5 The dispatcher's (ДСП's, ДНЦ's) automation

A server mod with the permission `track` can do what a dispatcher does at
the console, for any train (decided 2026-12-14; `server.md`, "The
dispatcher's console"; "Station routes"):
- find what a train can take next (`track.Next`, the console's `next`) and
  queue a segment (`track.QueueSegment`, the console's `segment`); route a
  train to named signals (`track.RouteTo`, the console's `route`); throw and
  lock switches; set signals' modes and aspects;
- the interlocking checks a mod's command as a console's: a junction locked
  or held by another route, an oncoming train's segment, a train between.
  The reason comes back in `Command.Finished` and `segment.Why`;
- its segments show on every dispatcher's console like anyone's; a
  dispatcher may cancel them, and the mod sees `track.SegmentChanged` with
  `"cancelled"`. The journal names the mod as the source *(proposed)*;
- the example `station_auto` does it for one station, with a panel at the
  dispatchers to turn it off.

### 3.6 Data for an event's site

The site's proxy reads files a server mod writes with `storage.Server`
(`station_stats` writes `stats.json` and `stations.csv` every 30 s), as it
can read the server's own industry statistics now
(`<data>/server/<route>/industry/statistics.json`, `server.md`). A mod does
not call the site.

### 3.7 Car components and train plugins

- A car component (`door_lamp`) runs on both sides: the server part in its
  train's island decides the state (`Lit`), the client part shows it.
- A train plugin (`simple_loco`) runs on the server only, in its car's
  island (protocol v2's decision 5: the cab's brain on the server). The
  crew's clients send their hands; the cab's lamps and needles come back to
  the crew with the car's state.

### 3.8 The editor

Stage 4: a mod's components are in the editor's "Add component" and its
inspector, with their labels and units, their fields checked by the same
description (`editor.md`, 3.1, **exists** for the engine's components). The
editor's MCP tools (`object_set` …, **exists**) set a mod component's fields
the same way.

## 4. Common rules and types

### 4.1 Names and units

- PascalCase in Luau for methods, fields and module functions
  (`obj:Get("Light").Range`, `world.Find`); snake_case in the files and MCP
  (`range`, `half_angle`). The reflection turns one into the other: each
  word capitalised (`half_angle` ↔ `HalfAngle`), abbreviations as words
  (`TcMax`, `Id`) (settled).
- Units: metres, seconds, m/s, kg, N, atm (kgf/cm²), degrees
  (`roadmap.md`, "Lua plugins": RTS's units). `util.Units` converts.

### 4.2 Ids and handles: never the engine's layout (decided 2026-12-14)

The public Luau API is never tied to the engine's internal layout, pointers
or array indices. A mod names things by lasting ids and handles only:

| Thing | Its id | Status |
|---|---|---|
| a world object | `ObjectId`, a whole number below 2^53 (`scene.md`) | the id **exists** in the scene |
| a car | `WagonId`: its lasting number (`TrainCar::lasting`, the car id of protocol v2), kept across couplings, cuts and saves; below 2^53 *(proposed)* so a Luau number holds it exactly | the number **exists** |
| a train | its number, never reused (below 2^32, `net-protocol-v2.md`) | planned |
| a player | the session's player id | planned |
| switches, signals, platforms, station routes, segments | opaque ids, stable for the same build of the route; no arithmetic on them, never an index | *proposed* |
| a place on the track | `TrackPlace` with an opaque track id (§6.6) | *proposed* |
| equipment | a string (§3.4) | decided |
| a component type | `"<mod id>/<Name>"` or the engine's name | settled |

- Lists the API gives (`train:Cars()`) are fresh Luau arrays in a stated
  order (head to rear), not views into the engine's arrays; a place in such
  a list is not an id. A car's place in its train, a door's index in its
  shape, a track database node's index are not in the API: the reflection
  hides such fields from Luau (`CarDoor::index` is the shape's door order;
  a `Meta` flag `internal` *(proposed)*).
- The display scripts' `display.Car` (**exists**) is a car's place in the
  train: it predates this rule; when display scripts join the mods' API it
  becomes a car handle *(proposed)*.

**Handles** (settled in `scripting.md`): an object, a component, a car, a
train, a signal, a player are handles (userdata) by their id.
- One handle per object: `==` and table keys work.
- A gone object's handle gives the error "the object is deleted";
  `IsValid(h)` tells beforehand.
- Where a handle finds `h.X`: (1) the class's and the engine's methods, (2)
  the engine's members (`Id`, `Object`, `Transform`: read only, `Enabled`
  may be written), (3) the declared fields (checked when written, a command
  on the server's mods' slot, `FieldChanged`), (4) the handle's own table
  (`GetTable()`). A script's variable hides neither a method nor `Id`.

### 4.3 Coordinates: `Vector` and `Location` (decided 2026-12-14)

**The route's metres** are the public coordinates: X east, Y up, Z north,
as the route's scene keeps positions (`scene.md`: double, the route's
metres, its tiles included). *(Proposed formula:)* X = TileX × 2048 + x,
Z = TileZ × 2048 + z, with x, z the metres from the tile's centre as in the
`.w` files. Helpers convert to tiles and back; modders never have to work
with tiles.

**Why not Luau's `vector`.** Luau's built-in `vector` is single precision
(float32). Its step at a distance from the origin:

| From the origin | float32 step |
|---|---|
| 10 km | 0.001 m |
| 100 km | 0.0078 m |
| 500 km | 0.031 m |
| 1000 km | 0.0625 m |
| 10 000 km | 1 m |

MSTS routes lie on a world grid of tiles, often thousands of tiles from tile
0, so their metres run to thousands of km: a float32 position there is off
by up to a metre. Hence a double type.

**`Vector`**: three doubles, `X`, `Y`, `Z`, in the route's metres. Luau has
no double vector of its own, so `Vector` is a userdata (or a table with a
metatable; chosen at stage 1 by measurement). It is an immutable value:
every `Vector` is one allocation (about 40–64 bytes) that the GC collects,
and arithmetic makes a new one. The API keeps it cheap:
- hot work uses Luau's own `vector`, which allocates nothing, near one
  place: `p:ToLocal(origin) -> vector` gives float32 metres from a nearby
  origin (1 mm within 8 km), and `origin:Add(v) -> Vector` gives the
  position back;
- methods that take or give numbers make no temporaries:
  `p:Unpack() -> (x, y, z)`, `p:DistanceXYZ(x, y, z)`, `p:Offset(dx, dy,
  dz) -> Vector`;
- reading a position (`obj.Transform.Position`, `car.Place.Position`)
  makes a `Vector`; keep it in a local rather than reading it again in a
  loop.

`Vector.new(x, y, z)`; members `X`, `Y`, `Z` (read only), `Length()`,
`Distance(other)`, `DistanceXYZ(x, y, z)`, `Unpack()`, `Offset(dx, dy,
dz)`, `Add(v: vector)`, `ToLocal(origin) -> vector`; `+` and `-` with another
`Vector`, `*` by a number, `==`, `tostring`. `net` and `storage` carry it.

**`Location`**: a tile and the metres in it: `TileX`, `TileZ` (whole
numbers) and `X`, `Y`, `Z` (metres from the tile's centre; Luau numbers, so
doubles; float32 when written to RTS files). For exchange with RTS data:
`.w` files, the track database, `MstsLink`. `Location.new(tileX, tileZ, x,
y, z)`, `world.ToLocation(p: Vector) -> Location`,
`world.FromLocation(l: Location) -> Vector`.

**Luau's `vector`** stays for what is local and small: offsets on an object
or a car (`Visual.Offset`, a light's offset), directions, normals,
colours, and component fields of kind `vector`. A component that keeps a
world position declares a field of kind `position` (a `Vector`)
*(proposed)*.

### 4.4 Events

*(Proposed form; the plan's events use it: `form.OnEvent:Connect`,
`net.Event(…).OnServer:Connect`.)*

```luau
type Event<T...> = {
    Connect: (self, handler: (T...) -> ()) -> Connection,
    Once: (self, handler: (T...) -> ()) -> Connection,
}
type Connection = { Connected: boolean, Disconnect: (self) -> () }
```

Handlers are called in the order they connected; on the server in the
mods' slot, on the client at the frame's start. An error in a handler is
written and the next handler is called; the connection stays.

### 4.5 Commands

A call that changes the simulation's state gives back a command (decided
2026-12-14: no direct writes; the form *proposed*):

```luau
type Refusal = "rights" | "stale" | "conflict" | "rule" | "limit"
type Command<T> = {
    Status: "queued" | "done" | "refused",
    Refusal: Refusal?,      -- why refused, as a kind
    Reason: string?,        -- why refused, in the game's language
    Result: T?,             -- what it made: a train, a segment, an object
    Finished: Event<(boolean, string?, Refusal?)>,   -- at the next mods' slot
}
```

Errors found at once (a wrong argument, no permission in `mod.json5`, a
call on the wrong side, a gone handle) are Luau errors, not refusals.

### 4.6 Values that cross

`net` events and `storage` take nil, booleans, numbers, strings, Luau
vectors, `Vector`s, `Location`s and tables of those (keys strings or 1..n;
no cycles, no functions). `net` also takes handles: sent as their ids,
found again on the other side, nil there when gone. `storage` takes no
handles: keep the `Id`.

### 4.7 Texts

Player-facing texts are Russian first (the game's rule). `tr(key)` gives the
mod's text in the player's language: `locale/<language>.json5`, then
`locale/ru.json5`, then the key itself; `trf(key, …)` fills `{1}`, `{2}` …
*(proposed)*. A document takes the same through a data transform:
`{{'board.title' | tr}}` *(proposed)*. The journal's lines a mod writes go
as written; the engine's own messages to mods (errors, refusals) go through
the game's `tr()` like every journal line.

## 5. Globals

| Global | Type | Side | Status |
|---|---|---|---|
| `SERVER`, `CLIENT` | `boolean` | both | planned (settled) |
| `IsValid(value)` | `(any) -> boolean` | both | planned |
| `MOD` | `ModInfo` | both | *proposed* |
| `Vector`, `Location` | constructors and types (§4.3) | both | decided 2026-12-14 |
| `tr(key)`, `trf(key, …)` | `(string) -> string` | both | planned (`tr`), *proposed* (`trf`, lookup order) |
| `component(name)` | `(string) -> ComponentClass` | both | planned |
| `COMPONENT` | `ComponentClass` | both, in `components/` files | planned |
| `print(…)` | writes `util.Log.Info` | both | *proposed* |
| `require(path)` | engine modules, the mod's and its dependencies' files | both | planned |

`MOD` *(proposed)*:

| Member | Type | What |
|---|---|---|
| `Id`, `Name`, `Version` | `string` | from `mod.json5` |
| `Api` | `string` | the API version it states, `"1.0"` (§9.2) |
| `Side` | `"server"` or `"client"` | this state's side |
| `Settings` | `{ [string]: any }` | `mod.json5`'s settings as set, PascalCase |
| `SettingsChanged` | `Event<(string)>` | a setting changed (the admin's window) |
| `Unloading` | `Event<()>` | before the end or a reload's switch: write what is left |
| `Save`, `Load` | `(() -> any)?`, `((any) -> ())?` | the mod's own state across a hot reload (§9.3) |

## 6. The modules

Each table: the member, its signature, the side (S server, C client, both),
the phase (§2: **read** reads the snapshot or, on the client, the copies;
**own** writes the mod's own at once; **→1**, **→3**, **→4** a command
applied in that phase of the tick; **→5** sent to the players in the
outputs phase; **ev** an event), and its status. The full types are in
`sdk/mods/openrts.d.luau`. `scripting.md`'s table of modules is the list:
`util`, `time`, `world`, `components`, `trains`, `track`, `players`, `net`,
`storage`, `render`, `ui`, `sound`, `input`. There is no `scene` module in
Luau: the C++ module `scene` (**exists**, `include/openrts/scene/`) holds the
objects `world` hands out.

### 6.1 `util` (both; stage 1)

| Member | Signature | Side | Phase | Status |
|---|---|---|---|---|
| `After` | `(seconds: number, handler: () -> ()) -> Timer` | both | own | planned |
| `Every` | `(seconds: number, handler: () -> ()) -> Timer` | both | own | planned |
| `Timer:Cancel()`, `Timer.Active` | | both | own | *proposed* |
| `Log.Info`, `Log.Warn`, `Log.Error` | `(...any) -> ()` | both | own | planned ("`log` with the mod's name"); names *proposed* |
| `Debug` | `(name: string, value: any) -> ()` | both | own | planned (`Debug` in the "Scripts" window); form *proposed* |
| `Json5.Encode` | `(value: any, options: { Json: boolean?, Indent: boolean? }?) -> string` | both | read | planned (JSON5); names *proposed* |
| `Json5.Decode` | `(text: string) -> any` | both | read | planned |
| `Units.KmhToMs`, `MsToKmh`, `AtmToMPa`, `MPaToAtm` | `(number) -> number` | both | read | planned (units); names *proposed* |
| `ApiVersion` | `string`: the game's API version, `"1.0"` | both | read | *proposed* (§9.2) |

- Timers run in the game's time *(proposed)*: they stand while it is paused;
  on the server in the mods' slot, on the client in the frame. `Every`
  never fires twice in one tick to catch up.
- `Log` writes a journal line `mod <id>: <text>` (`openrts.log`, the
  server's journal) and the "Scripts" window.
- Errors: a negative or NaN time.

### 6.2 `time` (both; stage 1)

| Member | Signature | Side | Phase | Status |
|---|---|---|---|---|
| `Now` | `() -> number` (s since the session began) | both | read | planned; name *proposed* |
| `TimeOfDay` | `() -> number` (s since midnight) | both | read | planned |
| `Paused`, `Speed` | `boolean`, `number` (1..3600) | both | read | planned |
| `Step` | `Event<(dt: number)>` | S | ev, mods' slot | planned ("the step's event"); name *proposed* |
| `Frame` | `Event<(dt: number)>` | C | ev, frame | *proposed* |
| `PauseChanged` | `Event<(boolean)>` | both | ev | *proposed* |
| `SetTimeOfDay`, `SetSpeed`, `SetPaused` | `(number) -> Command<nil>`, `(number) -> Command<nil>`, `(boolean) -> Command<nil>` | S | →1 | *proposed*; the console's `time`, `speed`, `pause` (**exists**, `server/src/console.cpp`); permission `time` |

- On the client `Now` and `TimeOfDay` are the server's clock as the client
  estimates it (protocol v2, "One clock").

### 6.3 `world` (both, changes on the server; stage 2 for the route and the weather *(proposed)*, stage 4 for objects)

| Member | Signature | Side | Phase | Status |
|---|---|---|---|---|
| `Route` | `{ Id: string, Name: string, Folder: string }` | both | read | planned ("the route") |
| `Find` | `(id: ObjectId) -> Object?` | both | read | planned |
| `FindByName` | `(name: string) -> { Object }` | both | read | planned; name *proposed* |
| `WithTag` | `(tag: string) -> { Object }` | both | read | planned; name *proposed* |
| `WithComponent` | `(typeName: string) -> { Object }` | both | read | planned; name *proposed* |
| `InRadius` | `(point: Vector, radius: number) -> { Object }` | both | read | planned; name *proposed* |
| `Create` | `(name: string, options: CreateOptions?) -> Command<Object>`: on the server a networked object; on the client an object of the view only, its command done at once | both | S →1, C own | planned; permission `world` on the server |
| `ToLocation`, `FromLocation` | `(Vector) -> Location`, `(Location) -> Vector` | both | read | decided 2026-12-14 (§4.3); names *proposed* |
| `ToLatLon` | `(Vector) -> (number, number)` | both | read | planned (latitude) |
| `GroundHeight` | `(point: Vector) -> number` | both | read | planned |
| `Raycast` | `(from: Vector, direction: vector, length: number) -> RayHit?` | both | read | planned ("rays") |
| `Weather`, `Season` | `Weather`, `Season` | both | read | planned |
| `WeatherChanged` | `Event<(Weather)>` | both | ev | *proposed* |
| `SetWeather`, `SetSeason` | `(kind, options?) -> Command<nil>`, `(season) -> Command<nil>` | S | →1 | planned; the console's `weather`, `season` (**exists**); permission `world` |

`CreateOptions`: `Parent`, `Position: Vector`, `Rotation: vector`
(degrees), `Tags`, `Components` (type → fields). `RayHit`: `Position:
Vector`, `Normal: vector`, `Distance`, `Object?`, `Car?`, `Terrain`.
`Weather`: `Kind` (clear, rain, snow, storm), `Dynamic`.

**An object** (a handle; stage 4):

| Member | Signature | Side | Phase | Status |
|---|---|---|---|---|
| `Id` | `ObjectId` | both | read | planned |
| `Name`, `Active` | `string`, `boolean` | both; changed on the server | read / →1 | planned |
| `Parent` | `Object?` | both | read | planned |
| `Children` | `(self) -> { Object }` | both | read | planned |
| `Transform` | the `Transform` component; `Position: Vector`, `Rotation: vector`, `Scale: vector` | both | read / →1 | planned (the C++ `Transform` **exists**, double position) |
| `Get`, `Has` | `(self, typeName) -> Component?`, `-> boolean` | both | read | planned |
| `Add` | `(self, typeName, fields?) -> Command<Component>` | S (C: its own view objects, at once) | →1 | planned |
| `Remove` | `(self, typeName) -> Command<nil>` | S (C: its own) | →1 | planned |
| `Destroy` | `(self) -> Command<nil>` | S (C: its own) | →1 | planned |
| `AddTag`, `RemoveTag`, `HasTag`, `Tags` | | both; changed on the server | →1 | planned ("tags"); names *proposed* |
| `Changed`, `Destroying` | `Event<(typeName)>`, `Event<()>` | both | ev | planned |
| `GetTable` | `(self) -> table` | both | own | planned |
| `Visual` | `Visual` | C | own | planned (`obj.Visual`) |

- The world's objects belong to the session; a server mod changes them by
  commands applied in phase 1 (§2.3). On the client a write to a world
  object's field is the error "<Type>.<Field> is the server's: ask the
  server through `net`".
- `Visual` *(planned: offset, rotation, visibility; never sent)*: `Offset`,
  `Rotation` (degrees), `Scale` *(proposed)*, `Visible` (local `vector`s),
  and `Visual:Node(name)` *(proposed)* for a node of the object's or car's
  shape (`Visible`, `Offset`, `Rotation`).
- The engine's components (**exist**, `include/openrts/scene/components.hpp`):
  `Transform` (`Position`, `Rotation`, `Scale`), `Model` (`File`), `Light`
  (`Colour`, `Intensity`, `Range`, `HalfAngle`, `Kind`), `MstsLink`
  (`TileX`, `TileZ`, `Uid`); the converter's MSTS components
  (`assets/src/world_scene.cpp`). Their Luau handles are planned.

### 6.4 `components` and the reflection (both; stages 1 and 4)

The description of types **exists** in C++ (`include/openrts/reflect/reflect.hpp`):
`Type<T>` with `name`, `field`, `choice`, `property`, `renamed`;
`type_of<T>()`; a member's `get` and `set` by `reflect::Value`; `Meta` with
`label`, `unit`, `min`, `max`, `colour`, `replicated`, `asset`. Planned:
`t.method`, `t.event`, `t.version`, and the Luau handles made from it.
*Proposed:* a `Meta` flag `internal` that keeps a field out of Luau (§4.2).

| Member | Signature | Side | Phase | Status |
|---|---|---|---|---|
| `components.Types` | `() -> { string }` | both | read | planned ("the registry of types"); name *proposed* |
| `components.Describe` | `(typeName: string) -> TypeDescription?` | both | read | planned; name *proposed* |
| `components.Emitted` | `Event<(Component, string, ...any)>` | S | ev | *proposed* (§2.8) |
| `component(name)` | `(string) -> ComponentClass` | both | own | planned |

`TypeDescription`: `Name`, `Label`, `Fields` (each `Name`, `Kind`,
`Label`, `Unit`, `Min?`, `Max?`, `Choices?`, `Replicated`, `ReadOnly`),
`Methods`, `Events`. `Kind` is the reflection's: `boolean`, `integer`,
`real`, `text`, `vector`, `choice`, `object`, `asset`, `list`, `structure`;
and `position` *(proposed, §4.3)*.

**A component's handle:**

| Member | What | Status |
|---|---|---|
| `Object` | the object it is on (a car for a car's) | planned |
| `Car` | the car, for a component on a car | *proposed* |
| `Type` | `"Light"`, `"barrier/Barrier"` | *proposed* |
| `Enabled` | may be written (a command from the mods' slot) | planned |
| its fields | by PascalCase names, checked against the description (type, `Min`, `Max`, a choice's names); written from the mods' slot as commands (§2.3), from its own island's code at once | planned; the writes decided 2026-12-14 |
| `Set(fields)` | `-> Command<nil>`: several fields in one command, with its result | *proposed* |
| `FieldChanged` | `Event<(name: string, old: any)>` | planned |
| `GetTable()` | the handle's own table | planned |
| `Emit(name, …)` | a car component's word to its mod's server code | *proposed* |

**A component in Luau** (`COMPONENT`, a file of `components/`; stage 4).
From `scripting.md`; what is added here is marked:

| Member | What | Status |
|---|---|---|
| `Label` | the inspector's name, Russian first | planned |
| `Fields` | name → `{ Default, Label?, Unit?, Min?, Max?, Choices?, Asset?, Replicated? }` | planned (`Choices` *proposed*) |
| `Version`, `Migrate(self, fields, from)` | the fields of an older scene or save, before `Start` | planned (settled) |
| `Base` | the parent component's name: its fields and methods (`self.Base.Tick(self, dt)`) | planned |
| `Relevance` | `"Always"`, `"Near"`, `"Owner"`, `"Crew"` | planned (replication); `"Crew"` *proposed* |
| `Radius` | metres for `"Near"` | *proposed* |
| `NetRate` | changes a second at most | planned |
| `Start(self)` | after the fields are set | planned |
| `Tick(self, dt)` | every step: on the server in the owner's phase (a world object's: the mods' slot; a car's: its island in phase 2); on the client every frame. Only components with a `Tick` are called | planned; phases *proposed* |
| `FieldChanged(self, name, old)` | on the server when the change is applied; on the client also for what arrived | planned |
| `Destroy(self)` | before it goes | planned |
| `Save(self) -> any`, `Load(self, data)` | its plain variables in a saved game and across a reload | planned |

- A component's type is `<mod id>/<Name>`; the short name works while one
  mod has it, else the error lists those who do. The engine's names
  (`Light`, `Transform`) cannot be taken (settled).
- The scene's file keeps it in snake_case: `{ type: "barrier/Barrier", open:
  false, speed: 0.8 }` (planned).
- **Replication** (`scripting.md`, "Replication", proposed there after
  Unreal): `Replicated = true`, `"Owner"`, `"Others"`, `"Initial"`. Under
  protocol v2 the owner of every state is the server (a car's: its train's
  island); *(proposed:)* for a car component `"Owner"` means the train's
  owners and a new `"Crew"` its crew (what the cab's instruments need), and
  for a world object `"Owner"` means nobody but the server. The state is
  sent whole when an object becomes relevant, then its changes; a field
  holds a state, never a trigger; within one send only a field's latest
  value.

**Components on cars.** A car looks as an object does (`car:Get("Doors")`,
planned). The engine's car components **exist** in C++
(`simulation/src/car_reflect.cpp`): `CarDoors`, `CarLights`,
`CarPantographs`, `CarCargo`. In Luau they go by short names *(proposed)*:
`Doors` (`Doors`: each `Name`, `Group`, `Time`, `Open`, `Wanted`;
`Groups`, `GroupsOpen`; the shape's door index stays internal), `Lights`,
`Pantographs` (`Wanted`, `Rise`, …), `Cargo` (`Loads`, `Loadable`,
`FillPercent`, `LoadMass`, `MassLimit`); `Brakes` is planned. For a mod
they are read only: a car's state changes by its modules and by the
commands of §2.

**Where a car's mod components come from** (decided 2026-12-14: four levels
and one override order; the files' forms and the rules' details
*proposed*):

| # | Level | Where it is written | Status |
|---|---|---|---|
| 1 | the pack's configuration | a pack's or mod's rules for many cars: the stock rules (`TRAINS/OPENRTS/STOCK/*.luau`, **exist** for brakes), their `c.components` *(proposed)* | decided |
| 2 | the car's definition | its `.eng` / `.wag`: `ORTSComponents ( Component ( "door_lamp/DoorLamp" Blink ( 2 ) ) )` *(proposed form)* | decided |
| 3 | the consist's rules | the consist: per entry or by a filter over its cars (form *proposed*: an openRTS addition to the `.con` or the consist editor's data, which waits) | decided |
| 4 | the instance | one car by its `WagonId`: commands (`car:AddComponent`, `car:RemoveComponent`, field writes), the editor, a dispatcher | decided |

- Each level says, per component type: add it (with fields), set some of
  its fields, or remove it.
- **The order**: levels 1 → 4; a later level overrides an earlier one. For
  one type, the latest level that says anything about it decides whether
  the car has it (add or remove); each field takes its value from the
  latest level that sets it, else the class's `Default`.
- **Within one level**, two sources about the same type or field: the later
  in that level's order wins, and the journal names both once. The order:
  level 1, the stock rules in their files' order (as they run now, by
  path), mods' packs in the load order; level 2, the file's own order;
  level 3, the consist's filters first, then its entries from the head.
- The engine's own car components (`Doors`, `Lights`, `Pantographs`,
  `Cargo`, `Brakes`) come from the car's file and modules: no level adds or
  removes them *(proposed)*.
- **Resolved** when a car is made (placed, a consist loaded). From then the
  instance holds its components and their fields: they stay with the car
  across couplings and cuts (cars move between islands with their state,
  ownership requirement 5) and in saves, by its `WagonId`.
- **A saved game loaded**: levels 1–3 are resolved again from today's files
  (an updated pack applies), then the saved instance on top: its own
  additions and removals, every component's saved fields and `Save` data.
  A component whose mod is missing keeps its saved data as it was and is
  written back unchanged (as scenes keep unknown components, `scene.md`);
  it comes back with its mod.
- `car:ComponentLevel(typeName) -> "pack" | "definition" | "consist" |
  "instance"` tells which level decided it *(proposed)*.

### 6.5 `trains` (both, commands on the server; stage 2)

| Member | Signature | Side | Phase | Status |
|---|---|---|---|---|
| `All` | `() -> { Train }` | both | read | planned; name *proposed* |
| `Get` | `(number: number) -> Train?`: by its train number | both | read | planned |
| `Near` | `(point: Vector, radius: number) -> { Train }` | both | read | *proposed* |
| `Car` | `(id: WagonId) -> Car?` | both | read | *proposed* |
| `Couple` | `(first: Train, second: Train) -> Command<Train>` | S | →3 | planned ("coupling"); the console's `couple` (**exists**) |
| `Place` | `(consist: string, at: TrackPlace, options: { Number?, Name?, Forward? }?) -> Command<Train>` | S | →3 | *proposed*; the console's `place` (**exists**) |
| `Added`, `Removed` | `Event<(Train)>` | both | ev | planned ("events"); names *proposed* |
| `Coupled` | `Event<(Train, { Car })>`: the train now, the cars taken in | both | ev | *proposed* |
| `Parted` | `Event<(Train, Train)>`: the train, the part that left | both | ev | *proposed* |
| `Stopped`, `Started` | `Event<(Train)>`: its speed fell below or rose above 0.1 m/s | both | ev | *proposed* |
| `KindChanged` | `Event<(Train, old: TrainKind)>` | both | ev | *proposed* |
| `CrewChanged` | `Event<(Train)>`: its owners, crew or control rights changed | both | ev | *proposed* |
| `CargoChanged` | `Event<(Car, before: { Load }, after: { Load }, by: Player?)>` | S | ev | *proposed*; fed as the industry statistics are (`server/src/industry_stats.cpp`, **exists**) |

**A train** (a handle by its number; `TrainKind`: `player`, `static`,
`traffic`, `loose`):

| Member | Signature | Side | Phase | Status |
|---|---|---|---|---|
| `Number` | `number`: the dispatcher's train number, its id | both | read | planned |
| `Name`, `Notes` | `string` | both | read | *proposed*; the console's `name`, `notes` (**exists**) |
| `Kind` | `TrainKind` | both | read | *proposed* |
| `Speed`, `Length`, `Mass`, `Moving` | m/s, m, kg, `boolean` | both | read | planned ("speed"); the rest *proposed* |
| `Version` | its structure's version: cars, kind, owners, crew (`net.md`, "Protocol v2") | both | read | *proposed* |
| `Head`, `Rear` | `TrackPlace` | both | read | planned ("the place on the track") |
| `Cars` | `(self) -> { Car }`: head to rear | both | read | planned (cars) |
| `GetOwners` | `(self) -> { Player }` | both | read | decided 2026-12-14 (§3.4) |
| `GetCrew` | `(self) -> Crew` | both | read | decided 2026-12-14 |
| `GetAuthority` | `(self) -> Authority`: `{ Kind: "server" }` or `{ Kind: "host", Player }` | both | read | decided 2026-12-14 |
| `CanControl` | `(self, who: Player, equipment: string) -> boolean`; `who` a player or the mod (`MOD`) | both | read | decided 2026-12-14 |
| `GetControlPermissions` | `(self) -> { [string]: { Roles: { CrewRole }, Players: { Player }, Mods: { string } } }` | both | read | decided; form *proposed* |
| `Platform` | `(self) -> Platform?`: the platform it stands at | both | read | *proposed* |
| `Segments` | `(self) -> { Segment }`: its route's queue | both | read | *proposed* |
| `Hand` | `(self, control: string, state: number) -> Command<nil>` | S | →1 | *proposed*; the console's `hand` (**exists**); needs `CanControl` on the control's equipment |
| `Go`, `Stop`, `Turn` | `(self) -> Command<nil>` | S | →1 | *proposed*; the console's `traffic go`, `stop`, `turn` (**exists**) |
| `SetTraffic` | `(self, { TopSpeed?, Up?, Down?, Couple? }) -> Command<nil>` | S | →1 | *proposed*; `traffic speed`, `traffic couple` |
| `Cut` | `(self, before: Car) -> Command<Train>`: that car and the ones behind it leave | S | →3 | planned ("parting"); the console's `cut` |
| `SetKind` | `(self, kind: TrainKind) -> Command<nil>` (not `player`) | S | →1 | *proposed*; the console's `kind` |
| `SetName`, `SetNotes` | `(self, text: string) -> Command<nil>` | S | →1 | *proposed* |
| `Remove` | `(self) -> Command<nil>` | S | →3 | *proposed*; the console's `remove` |


**A crew** *(decided 2026-12-14; `train-owners.md` for where its members
come from)*: `crew:GetMembers() -> { CrewMember }`, `crew:GetDriver() ->
CrewMember?`, `crew:GetAssistant() -> CrewMember?`. **A member**:
`member:GetRole() -> CrewRole` (`"driver"`, `"assistant"`),
`member:GetPlayer() -> Player`, `member:GetCab() -> Car`.

**A car** (a handle by its `WagonId`; `CarKind`: `engine`, `passenger`,
`freight`, `tender`, `other`, as the stock rules' `type`):

| Member | Signature | Side | Phase | Status |
|---|---|---|---|---|
| `Id` | `WagonId`: its lasting number (`TrainCar::lasting`, **exists**) | both | read | planned |
| `Train`, `Flipped` | `Train`, `boolean` | both | read | *proposed* |
| `File`, `Name`, `Kind`, `Mass` | `.eng` / `.wag`, its Name, `CarKind`, kg | both | read | *proposed* |
| `Speed`, `Place` | m/s, `TrackPlace` | both | read | planned ("speed, the place") |
| `Get`, `Has`, `Components` | as an object's | both | read | planned |
| `AddComponent`, `RemoveComponent` | `(self, typeName, fields?) -> Command<nil>`, `(self, typeName) -> Command<nil>`: the instance level (§6.4) | S | →3 | decided (the level); names *proposed* |
| `ComponentLevel` | `(self, typeName) -> string?` | both | read | *proposed* |
| `Loads` | `(self) -> { Load }`, `Load = { Cargo: string, Mass: number }` | both | read | *proposed* |
| `Visual` | as an object's | C | own | planned |

- Who: every control command needs the permission `trains`, the server, and
  the train's control rights for the mod (§3.4); a missing permission is a
  Luau error, missing rights a refusal. The island checks the rest (a
  control the cab lacks, a speed out of range) and refuses with the reason.
- Pressures: through `car:Get("Brakes")` *(planned component)*: `Pipe`,
  `Cylinder`, `Auxiliary`, `MainReservoir`, `Equalising` in atm, as the
  displays' variables name them (`train-displays.md`, **exists** there).

### 6.6 `track` (both, changes on the server; stage 2)

`TrackPlace` *(proposed)*: `{ Track: TrackId, Offset: number, Forward:
boolean, Position: Vector }`: an opaque id of a piece of track, the metres
along it, facing along it or against it, and where that is.

| Member | Signature | Side | Phase | Status |
|---|---|---|---|---|
| `Locate` | `(point: Vector) -> TrackPlace?` | both | read | planned ("tracks") |
| `Switch`, `Switches`, `SwitchesNear` | `(id) -> Switch?`, `() -> { Switch }`, `(point: Vector, radius) -> { Switch }` | both | read | planned ("switches") |
| `Signal`, `Signals` | `(id: number) -> Signal?` or `(name: string) -> Signal?`, `(filter: string?) -> { Signal }` | both | read | planned ("signals"); the console's `signal`, `signals` |
| `Stations` | `() -> { string }` | both | read | *proposed*; the console's `stations` |
| `Routes` | `(station: string, filter: string?) -> { StationRoute }` | both | read | *proposed*; the console's `routes` |
| `Next` | `(train: Train, options: { Back: boolean? }?) -> { RouteChoice }` | both | read | *proposed*; the console's `next` |
| `QueueSegment` | `(train, route: StationRoute, options: { Back?, Hold?, Rear?, Priority? }?) -> Command<Segment>` | S | →4 | *proposed*; the console's `segment` |
| `Segments` | `() -> { Segment }` | both | read | *proposed*; the console's `segments` |
| `RouteTo` | `(train: Train, signals: { Signal }) -> Command<nil>` (signals or their names) | S | →4 | *proposed*; the console's `route` |
| `CancelRoute` | `(train: Train) -> Command<nil>` | S | →4 | *proposed*; `route <train> cancel` |
| `LimitAt` | `(place: TrackPlace) -> number` (m/s, 0 none known) | both | read | planned ("limits") |
| `Mileage` | `(place: TrackPlace) -> (km: number, picket: number)` | both | read | planned ("mileposts") |
| `Platforms`, `PlatformAt` | `(station: string?) -> { Platform }`, `(place) -> Platform?` | both | read | planned ("platforms") |
| `StationAt` | `(place: TrackPlace) -> string?` | both | read | *proposed* |
| `SwitchChanged` | `Event<(Switch)>` | both | ev | *proposed* |
| `SignalChanged` | `Event<(Signal, old: string)>` | both | ev | *proposed* |
| `SegmentChanged` | `Event<(Segment)>` | both | ev | *proposed* |

**A switch:** `Id` (opaque), `Branch`, `Branches`, `Locked` (by a
dispatcher, against players and mods), `Held` (by a route), `Occupied`,
`Position: Vector`; `Throw(branch) -> Command<nil>` (→4, the console's
`junction`), `Lock(on) -> Command<nil>` (→4). Refused while occupied or
held by a route, with the reason.

**A signal:** `Id` (opaque), `Name` (its name in the route database, the
литера), `Aspect` (the sigcfg name: `"STOP"`, `"STOP_AND_PROCEED"`,
`"RESTRICTING"`, `"APPROACH_1"`, `"CLEAR_2"` …), `Mode` (`"manual"`,
`"open"`, `"auto"`), `Dispatcher` (its aspect a dispatcher's pick),
`Position: Vector`, `Place`; `SetAspect(aspect)`, `Open()`, `Auto()`,
`Close()`, `Default()`, each `-> Command<nil>` (→4, the console's `signal
…`). Their logic stays sigscr's (`scripting.md`).

**A platform:** `Id`, `Name`, `Station`, `Length`, `Place`.

**A station route:** `Id`, `Name`, `Station`, `From`, `To`, `Flags`,
`Laid` (`server.md`, "Station routes"). **A choice** of `Next`: `Route`,
`Back`, `Rear`, `MainTrack`, `WrongTrack`, `TrackLength?` (onto a station
track, "[П]"), `Distance`.

**A segment:** `Id`, `Train`, `Route`, `Back`, `Hold`, `Rear`, `Priority`,
`State`, `Why?` (why it waits, as the consoles show it), `Cancel() ->
Command<nil>` (→4). `State`: `"waiting"`, `"set"` (1), `"partial"` (2: set
part of the way), `"occupied"` (3: the train on it), `"passed"` (4), and
`"cancelled"`.

- Who: commands need `track` and the server; they work for any train,
  players' trains too (decided 2026-12-14): routes are the dispatcher's
  work, not control.
- A dispatcher's lock or another train's route refuses a mod's command as
  it refuses a console's.

### 6.7 `players` (the server; the client's own player; stage 2)

`Role` *(the roles of `net-protocol-v2.md`, item 11, proposed there)*:
`player`, `helper`, `dispatcher`, `admin`, `observer`. A session role; a
crew role (`"driver"`, `"assistant"`) is a train's (§3.4).

| Member | Signature | Side | Phase | Status |
|---|---|---|---|---|
| `All`, `Get`, `ByNick` | `() -> { Player }`, `(id) -> Player?`, `(nick) -> Player?` | S | read | planned ("players"); names *proposed* |
| `Local` | `Player?`: this client's own player | C | read | planned ("its own player on the client") |
| `Joined`, `Left` | `Event<(Player)>` | S | ev | *proposed* |
| `RoleChanged` | `Event<(Player, old: Role)>` | S | ev | *proposed* |

**A player:** `Id`, `Nick`, `Role` (planned: `player.Role`), `Connected`,
`Seat: Car?` (the car he is in), `Position: Vector?` (his camera),
`OwnedTrains() -> { Train }` (planned: "their trains"), `CrewTrain() ->
(Train?, CrewRole?)` (the train he works and his role in it;
*proposed*), `Message(text, kind?)` (S, own, permission `players`; the
console's `say`, **exists**). `kind`: `"box"`, `"hint"`, `"line"` (the
plugin C ABI's message kinds 1, 2, 3, **exists**). A player who left keeps
his handle until he is forgotten; `Connected` says.

### 6.8 `net` (both; stage 2)

| Member | Signature | Side | Phase | Status |
|---|---|---|---|---|
| `net.Event` | `(name: string, options: { Unreliable?, MaxSize?, MaxRate? }?) -> NetEvent` | both | own | planned (`net.Event`, `Unreliable`); `MaxSize`, `MaxRate` *proposed* |
| `OnServer` | `Event<(Player, ...any)>` | S | ev, mods' slot | planned |
| `OnClient` | `Event<(...any)>` | C | ev, frame | *proposed* |
| `FireServer` | `(self, ...any) -> ()` | C | sent at once | planned |
| `FireClient` | `(self, player: Player, ...any) -> ()` | S | →5 | planned |
| `FireAll` | `(self, ...any) -> ()` | S | →5 | planned |
| `FireNear` | `(self, point: Vector, radius: number, ...any) -> ()` | S | →5 | planned |

- Names are the mod's own *(proposed)*: `"update"` in `station_stats` is
  `station_stats/update` on the wire, so mods do not clash. Declare an event
  on both sides with the same options (in `shared/`).
- Reliable by default, in one ordered stream with the replicated fields: an
  event sent after a change arrives after it. `Unreliable = true`: "the
  latest wins", an older one still queued is dropped (planned).
- The server checks each client event before the handler: size, rate,
  values that unpack. The handler checks the rest: who sends it
  (`player.Role`, the crew rights), types, ranges.
- In single player the same packing and checks inside the program.
- An event fired at a player who is gone is dropped.

### 6.9 `storage` (both; stage 2)

| Member | Signature | Side | Phase | Status |
|---|---|---|---|---|
| `Save:Get`, `Save:Set`, `Save:Remove`, `Save:Keys` | `(key) -> any`, `(key, value) -> ()`, … | S | own | planned ("in the saved game"); names *proposed* |
| `Server:Read`, `Server:Write`, `Server:Append`, `Server:Remove`, `Server:List` | `(name) -> string?`, `(name, text) -> ()`, … | S | own; written off the tick *(proposed)* | planned ("on the server"); permission `files` |
| `Player:Get`, `Player:Set`, `Player:Remove`, `Player:Keys` | as `Save` | C | own | planned ("in the player's settings") |

- File names: letters, digits, `_`, `-`, `.`, no folders, no `..`
  *(proposed)*; text only (UTF-8). A wrong name is an error.
- `Save` is written with the saved game; on the server with every autosave
  and placement of the whole world *(proposed)*.

### 6.10 `ui` (the client; forms on the server; stage 3)

RmlUi documents in RML and RCSS (settled 2026-12-05). The train displays
built on RmlUi **exist** (`viewer/src/train_displays.cpp`,
`viewer/src/rml_render.cpp`, `train-displays.md`); the mods' `ui` is
planned.

| Member | Signature | Side | Phase | Status |
|---|---|---|---|---|
| `ui.Open` | `(path: string, options: { Model?, Visible?, Kind? }?) -> Document` | C | own | planned; `Visible`, `Kind` (`"window"`, `"panel"`, `"hud"`) *proposed* |
| `ui.Message` | `(text: string, kind: MessageKind?) -> ()` | C | own | planned ("messages"); form *proposed* |
| `ui.ShowTo` | `(player: Player, path: string, model: table?) -> Form` | S | →5 | planned; permission `players` *(proposed)* |
| `ui.Screen` | `(car: Car, name: string, { Surface, Size, Document?, Rate? }) -> Screen` | both *(see below)* | own | planned |

**A document** (planned unless marked): `Model` (a Luau table the document
binds: `doc.Model.Speed = 72` redraws only what shows it), `Visible`,
`On(event, handler: (UiEvent) -> ()) -> Connection`, `GetElementById(id) ->
Element?` (`InnerRml`; `SetClass`, `SetAttribute`, `Focus` *proposed*),
`Show()`, `Hide()`, `Close()`, and `Draw` *(proposed)*: a function
`(surface, width, height)` drawing over the document with the same
`surface` commands a display script has (**exists**,
`viewer/src/display_script.cpp`), the plan of 2026-12-14's one canvas.

`UiEvent` *(proposed)*: `Name`, `Value` (the button's value as text),
`Number?` (as a number), `Values` (the form's fields by name), as a train
display's click carries them.

**A form** (a document the server opens at a player): `Player`, `Model`
(its changes go to the player's document), `OnEvent: Event<(name, values)>`
(planned), `Closed: Event<()>` *(proposed)*, `Close()` (planned). The
document lies in the mod's `client/` or `shared/` and came with the mod's
download; the server sends which document, its model and the model's
changes. A player who leaves closes it.

**A screen** on a cab or a car: `Model`, `On`, `Draw`, `Close()`. Drawn at
the client. *(Proposed, from decision 5:)* declared by a train plugin on the
server, its model is part of the car's state and goes to the train's crew,
as a DLL's display values will (`train-displays.md`, "In a network game");
declared by a client mod, its model is filled there from the car's
replicated fields. Its buttons are the cab's controls: they go to the
server as the player's hands, checked against his control rights. In the
world the same is the component `UiScreen` (`Document`, `Surface`, `Size`,
`Rate`; planned).

For all of them (planned): the theme `/openrts/theme.rcss` (not built
yet); fonts with Cyrillic; texts through the mod's `tr`; input to the
game's ImGui windows first, then the documents, then the game; Esc closes
the top window; no code in documents; images by links only while the
player's «Картинки из сети» is on. A document's text wraps at the window's
edge or scrolls, never runs past it (the game's rule).

### 6.11 `render` (the client; stage 3 the debug part, stage 6 the rest)

| Member | Signature | Phase | Status |
|---|---|---|---|
| `obj.Visual`, `car.Visual` | `Offset`, `Rotation`, `Scale`, `Visible`, `Node(name)` | own | planned (`obj.Visual`); `Scale`, `Node` *proposed* |
| `render.Light` | `(at: Object, options: { Offset?, Colour?, Intensity?, Range?, Enabled?, Seconds? }?) -> LightHandle`; `at` an object, a car or a `Vector` | own | planned ("a temporary light"); form *proposed* |
| `render.MaterialParam` | `(target: Object, name: string, value: number) -> ()`; a car as the target, a `vector` as the value too | own | planned ("material parameters"); name *proposed* |
| `render.Line`, `render.Text` | `(from: Vector, to: Vector, colour?, seconds?)`, `(at: Vector, text, colour?, seconds?)` | own | planned ("debug lines and labels") |
| `render.Camera` | `{ Position: Vector, Forward, Up, Fov }` | read | planned ("the camera (read)") |
| `render.Target`, materials' WGSL, post effects | | | planned, stage 6 (`scripting.md`, "Drawing for mods") |

A server's mods get documents and the canvas only; shaders and post effects
come only from mods the player installed (planned). The graphics limits are
in §1.6.

### 6.12 `sound` (the client; stage 3)

| Member | Signature | Status |
|---|---|---|
| `sound.At` | `(target: Object, path: string, options: { Volume?, Loop?, Range? }?) -> SoundHandle`; a car as the target too | planned ("at an object"); names *proposed* |
| `sound.AtPoint` | `(point: Vector, path, options?) -> SoundHandle` | planned ("at a point") |
| `sound.Play` | `(path, options?) -> SoundHandle` | planned ("2D") |
| `SoundHandle` | `Playing`, `Volume`, `Stop()` | *proposed* |

Files through the VFS, from the mod's folders.

### 6.13 `input` (the client; stage 3)

| Member | Signature | Status |
|---|---|---|
| `input.Bind` | `(id: string, key: string, label: string, handler: () -> ()) -> Binding` | planned (in `scripting.md`'s example) |
| `input.Unbind` | `(id: string) -> ()` | *proposed* |
| `input.ObjectUnderCursor` | `() -> Object?` | planned |
| `input.CarUnderCursor` | `() -> Car?` | *proposed* |

A binding is listed in the game's key settings with its label (Russian
first); the player may change its key there. Ids are the mod's own, as
`net`'s names.

## 7. Train plugins: the `Cab` / `Engine` / `Loco` context (stage 5)

The plan (`roadmap.md`, "Lua plugins"; `scripting.md`, "Who may change
what"): a car's logic in Luau in the style of `ts.h`, one Luau thread per
car, the train wires between cars; the shared modules (`util`, `time`) are
theirs too. Named in the `.eng` as a native plugin is:

```
EngExtended ( ORTSTrainPlugin ( "logic.luau" ) )
```

chosen by the extension, read through the VFS (planned). The native
plugins' C ABI it maps onto **exists**: `include/openrts/plugin/train_plugin.h`,
`trainplugin/src/native_plugin.cpp`.

**Where it runs** *(from decision 5 and step 3)*: on the server, in its
car's island, in the trains' phase; from step 4 in its train's own VM. It
writes its own island's state (§2.3), reads its car and its train; `Track`
gives what lies ahead from the tick's snapshot. Its sounds, messages and
displays go to the train's crew with the car's state. The crew's hands reach
it as `OnSwitchRequest` only when the member has the control right on that
control's equipment (§3.4). Over its budget it skips the step; an error
falls back to the car's default module, as a failed Luau distributor falls
back to the built-in one *(proposed)*.

| Name | What | C ABI (**exists**) | Status |
|---|---|---|---|
| `OnInit()` | the locomotive starts | `create` | planned |
| `OnStep(dt)` | every step (`StepRate` sub-steps when asked) | `step` | planned |
| `OnSwitchRequest(name, from, to) -> boolean` | a crew member asks to move a control; false refuses (CanSwitch) | `control_request` | planned |
| `OnSwitched(name, previous)` | a control got there (Switched) | `control_changed` | planned |
| `OnSave() -> any`, `OnLoad(data)` | a saved game, a joiner, a hot reload | none yet ("the C ABI needs `save` / `load`") | planned |
| `Cab:Switch(name) -> number` | a control's state, by the `.sd`'s name | `find_control`, `control` | planned |
| `Cab:SetSwitch(name, state)` | moves it, no request | `set_control` | planned |
| `Cab:Display(name).Value`, `.State` | a gauge or a lamp | `find_indicator`, `set_indicator` | planned (`Value`); `State` *proposed* |
| `Engine.Force`, `BrakeForce`, `TrainPipeRate`, `MainReservoirRate`, `IndependentBrake`, `Equalising`, `EpValue`, `Sanding`, `Pantographs`, `MainSwitch`, `BrakeSystems`, `Emergency` | what it gives the physics | `OrtsTrainOutputs` | planned (`Engine.Force`, `TrainPipeRate`); the rest *proposed* by the struct |
| `Loco.Time`, `Speed`, `Acceleration`, `BrakePipe`, `BrakeCylinder`, `MainReservoir`, `Independent`, `LineVoltage`, `LineFrequency`, `Player`, `Flipped`, `Master` | what it reads, read only | `OrtsTrainInputs` | planned (`Loco.Speed`); the rest *proposed* by the struct |
| `Loco.Name`, `Kind`, `Engines`, `Axles`, `Mass` | the locomotive | `OrtsTrainSetup` | *proposed* |
| `Loco.LineCurrent` | the current it draws | none yet | planned |
| `Sound:Post(trigger, inCab?)` | an SMS trigger | `sound_trigger` | planned |
| `ShowMessage(text, kind?)` | a message to the crew | `message` | planned |
| `Param(name, fallback)` | an `EngineParameters` value | `parameter` | planned |
| `Debug(name, value)`, `print` | the "Scripts" window, the journal | `log` | planned |
| `Train:Wire(n)`, `Train:SetWire(n, value)` | train wires by their number on the train line; reads see the previous sub-step | none yet | planned (`Train:Wire`); `SetWire` *proposed* |
| `Track:Items(distance)` | signals, limits, platforms ahead | none yet | planned |
| `StepRate` | sub-steps a second it asks for | none yet | planned |
| `Engine.Reverse` | the reverser | none yet | planned (`roadmap.md`'s example) |

- Writing a read-only or unknown field is an error with the file and line;
  an unknown control name fails at load and lists the cab's names
  (`roadmap.md`).
- Plugins on wagons too, and a train's several plugins talking only by
  wires: planned (`roadmap.md`, "For a real circuit").
- A plugin cannot throw switches or command other trains: it is the car's
  brain, not a dispatcher.

## 8. Scripts that exist today

They are not mods and keep their names as built (`scripting.md`); a mod
can bring their files through the VFS as any mod does.

| Script | Its globals | Files |
|---|---|---|
| a brake distributor (`ORTSBrakeDistributor ( "x.luau" )`) | defines `step(c, dt)`; `c` the car's table (`pipe`, `zr`, `tc`, `state` …) | **exists**: `simulation/src/distributor.cpp`; sample `sdk/luau/vr292.luau` |
| a stock rule (`TRAINS/OPENRTS/STOCK/*.luau`) | defines `car(c)`; `c.distributor`, `compressor_on`, `compressor_off`, `compressor_capacity`, `draft_gear` | **exists**: `simulation/src/stock_rules.cpp`; pack `packs/stock` |
| a train display's script (`Script ( "x.luau" )`) | defines `Draw(display)`, `Event(display, name, value)`; gets `surface.*`, `CurTime()`, `TEXT_ALIGN_*`, `display.Width`, `Height`, `Name`, `Car` (a place in the train, §4.2), `display:Get`, `display:Set`; 20 ms a call | **exists**: `viewer/src/display_script.cpp`, `train-displays.md` |

## 9. Errors, versions, reloading

### 9.1 Errors

| Case | What happens | Message *(proposed wording)* |
|---|---|---|
| a Luau error in a call | the call stops; written once per mod and error with the file, line and stack; the "Scripts" window counts it | `mod station_auto: server/main.luau:42: …` |
| a gone handle | a Luau error | "the object is deleted" (planned) |
| a write on the client to the server's state | a Luau error | "Train.Name is the server's: ask the server through `net`" (planned hint) |
| a read-only member, an unknown field | a Luau error, the known names listed | "Doors has no field 'Opened'; it has: Doors, Groups, GroupsOpen" |
| a value of the wrong type or out of range | a Luau error | "DoorLamp.Blink: a number from 0 to 4 expected" |
| no permission in `mod.json5` | a Luau error | "the mod has no permission 'track' (mod.json5)" |
| a call on the wrong side | a Luau error | "trains.Couple is the server's" |
| no control right on the train | a refusal, `"rights"` | "train 2042: mod station_auto has no right to BrakeValve395" |
| a stale command | a refusal, `"stale"` | "train 2042 changed since (coupled): the command was made before" |
| a conflicting command | a refusal, `"conflict"` | "switch 12 was thrown this tick by the dispatcher" |
| the owner's rules | a refusal, `"rule"` | the console's text: "the junction is held by the route of train 25" |
| over a commands limit | a refusal, `"limit"`; a warning once | "mod station_auto: over 256 commands this tick" |
| a call over 200 ms | the call stops with an error | "the script ran past its time limit" (**exists**) |
| a mod over its tick budget | a warning in the journal, then the mod is paused; the admin resumes it | "mod station_auto: 3.1 ms a tick on average, paused" |
| a component's `Tick` fails | that component's `Tick` is not called again until a reload; the object goes on *(proposed)* | |
| a train plugin fails | the car goes on with its default module *(proposed)* | |
| a client event too big or too often | dropped before the handler, written in the journal | |

The engine's messages go through the game's `tr()`, Russian first, like
every journal line.

### 9.2 Versions of the API (decided 2026-12-14: versioned; the form *proposed*)

- **The version** is MAJOR.MINOR. A MINOR adds; a MAJOR removes something or
  changes what it means. The game's version is `util.ApiVersion`.
- **A mod states** the version it was written for: `api: "1.0"` in
  `mod.json5`; a bare number (`api: 1`, as in `scripting.md`) means
  `"1.0"`. `MOD.Api` gives it back.
- **On a mismatch:**
  - the same MAJOR, the game's MINOR the same or newer: the mod loads;
  - the same MAJOR, the mod's MINOR newer: not loaded, "the mod needs API
    1.3, this openRTS has 1.2: update openRTS";
  - an older MAJOR: loaded through the compatibility layer while the game
    keeps it (at least the previous MAJOR), with a line in the "Scripts"
    window; else not loaded, "the mod was written for API 1, this openRTS
    runs API 2 and 3: the mod needs an update";
  - a newer MAJOR: not loaded, "update openRTS".
  The server's list and the player's list show why a mod is not loaded.
- **Deprecation:** a member to go is marked deprecated in a MINOR and keeps
  working to the next MAJOR. Its first use per mod per session writes one
  line in the journal and the "Scripts" window, with the replacement; the
  types file marks it `@deprecated`. A renamed member keeps its old name as
  an alias until then (planned). A server's mods' list marks mods that use
  deprecated members.
- **Data:** `COMPONENT.Version` with `Migrate` for a component's fields; the
  engine's types the same in `describe` (`t.version`, `t.renamed`; `renamed`
  **exists**).
- The types file is made for each API version from the registry (planned).

### 9.3 Reloading (decided 2026-12-14)

A changed file reloads its whole mod on that side, at a boundary between
ticks (the server: after tick N's outputs, before tick N+1's inputs; the
client: between frames). If the new version fails to load, the old one
keeps running. The steps *(proposed)*:
1. **Compile** every file of the new version. An error: stop, the old
   version runs on.
2. **Save the old state**: `MOD.Save()` and each component's `Save()`, kept
   in memory. They only read; an error: stop, the old version runs on.
3. **Load the new version aside**: its main files run in a fresh
   environment; what they set up (connections, timers, key bindings,
   documents, lights, sounds, `net` events) is held, not live yet; then
   `MOD.Load(data)`; the new component classes are checked (fields valid,
   `Migrate` run on copies of the instances' fields). An error: the held
   things are dropped, the old version runs on, and the "Scripts" window and
   the journal say "the new version of station_auto did not load: …; the
   old one runs".
4. **Switch**: the old version's `MOD.Unloading`; its handlers, timers, key
   bindings, documents, forms, lights, sounds and view objects are cleared;
   the held ones go live; the component instances take the new classes, keep
   their declared fields (they live in C++) and get `Load(data)` and
   `Start`. An error in one instance's `Load` or `Start` stops that
   component's `Tick` (§9.1); the mod stays on the new version.
5. **Commands**: the old version's were applied in tick N; their
   `Finished` (due at tick N+1's slot) was the old code's and is dropped;
   the new code reads the result in the snapshot.
6. **On the server** the players get the new client parts by their hash and
   reload them the same way at their next frame boundary; a player whose
   client part fails to load keeps his old one, and the server's journal
   says so.

The server's console *(proposed)*: `mods` (id, version, API, side, time a
tick, memory, commands, errors), `mod reload <id>`, `mod pause <id>`, `mod
resume <id>`; the server window gets a tab «Моды» with the same.

## 10. Examples

In `sdk/mods/examples/`, each a manifest with commented files, using only
this reference:

| Mod | Shows |
|---|---|
| `station_auto` | a server mod: the dispatcher's automation for one station, for any train (`track.Next`, `track.QueueSegment`, `Command.Finished` with its refusal, `track.SegmentChanged`) and a form at the dispatchers (`ui.ShowTo`, `client/ui/panel.rml`) |
| `station_stats` | a server mod: statistics of stops and cargo by station (`trains.Stopped`, `Started`, `CargoChanged`), sent to the players by `net` (`shared/events.luau`), kept with `storage.Save`, written for an event's site with `storage.Server` |
| `station_board` | a client mod: a window with `station_stats`'s data (`ui.Open`, a data model, `input.Bind`, a dependency and `require("@station_stats/shared/events")`, `locale/ru.json5`) |
| `door_lamp` | a car component: the door warning lamp, decided on the server in the train's island, replicated (`Lit`), shown at the client (`render.Light`, `Visual:Node`); put on cars by the pack level (a stock rule) |
| `simple_loco` | a train plugin in the `Cab` / `Engine` / `Loco` style: main switch, pantograph, controller, reverser, a train wire |

## 11. Open questions

1. A train's owner: one owner, as in the decision's list, or several equal
   owners as the game has now (`Train::owners`)? The API gives
   `GetOwners()` (a list) until then.
2. A world object's fields written from the mods' slot are commands too
   (reading back gives the snapshot until the next tick): right for
   component authors, or should a world component's own fields be written at
   once?
3. Mods on a train with owners but nobody aboard (a player's train parked):
   no control without a grant from an owner or the admin (proposed), right?
4. The assistant's default rights: all of his cab's equipment, as a guest
   with "controls" has today, or a narrower list?
