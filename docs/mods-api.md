# The mods' API: a reference (stages 1–5 built, stage 6 in part, the rest planned)

Status (2026-12-18): stage 1, the base, is built (§1.8): mods load on the
server (`--mod <id>`) and in the game (`[Mods]`), with `require`, `MOD`,
`util`, `time`, events, commands, `Vector`, `Location`, the reflection's
core and handles, the sandbox and its limits, the "Scripts" window. Stage
2 the same day (§1.10): `trains`, `track`, `players`, `net`, `storage`,
`world`'s route, weather and ground. Stage 3 the same day (§1.11): `ui`
(windows, forms from the server, screens), `sound`, `input`, the debug
`render`, the server's mods' client parts downloaded by the players, and
the mods' messages over the network. Stage 4 the same day (§1.12): the
world's objects and the mods' components. Stage 5 the same day (§1.13):
train plugins in Luau and the cars' components. Stage 6 in part the same
day (§1.14): lights, the object under the mouse, the engine's own car
components read only, a debugger; the renderer's own for mods (render
targets, materials, post effects) is still a plan. The source of truth for the plan is `scripting.md`, "Mods and
their API (planned, 2026-12-05)" and its subsections; this document turns
it into a reference with signatures and examples, and fits it to the
server's state ownership of protocol v2's step 3 (`net-protocol-v2.md`,
"State ownership"). The Russian copy is `docs/ru/mods-api.md`.

What is marked how:
- **built 2026-12-18**: stages 1–5 and part of 6, in `mods/` and `trainplugin/` (§1.8–§1.14);
- **exists**: in the code now, with its file;
- **planned**: named in `scripting.md` or `roadmap.md`, not built;
- **decided 2026-12-14**: the user's decision on this document's questions;
- *proposed*: planned work whose name or shape this document suggests. Not
  decided; the open questions are at the end.

The example mods are in `sdk/mods/examples/` ("Examples" below), the draft
types file is `sdk/mods/openrts.d.luau`. `day_clock` (stage 1),
`station_stats` (stage 2), `station_board` (stage 3), `barrier` (stage 4)
and `simple_loco` (stage 5) run in the tests; `door_lamp` (stages 5 and
6) compiles there, `station_auto` waits for its form's blanks.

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
  native/server/, native/client/   its own DLLs (§1.19): installed by hand only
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
| `cardata` | change the cars' own data (§1.18): `car:SetData`, `car:ResetData`, a train's draft in `trains.Spawning`; no control of any train comes with it | «менять данные вагонов: массу, тормозные силы, сцепки, мощность локомотива» |
| `track` | the dispatcher's (ДСП, ДНЦ) work through the interlocking: switches, signals, routes and segments, for any train (decided 2026-12-14) | «работа ДСП: стрелки, светофоры, маршруты» |
| `world` | create and destroy the world's objects, the weather, the season | «объекты мира, погода» |
| `time` | the time of day, the clock's speed, the pause | «время и пауза» |
| `players` | messages and forms to players | «сообщения и окна игрокам» |
| `files` | files in the server's folder of the mod (`storage.Server`) | «файлы на сервере» |
| `native` | load its own DLLs named in `native: [...]` (§1.19): programs with full access to the computer; only from a mod installed by hand, with natives turned on and the file confirmed | «нативные модули (DLL): собственные программы мода с полным доступом к этому компьютеру» |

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
| `MODS_OPENRTS/<mod>/` or `<mod>.zip`, enabled in `openrts.ini` `[Mods]` | the player's mods: in single player both sides, in a network game their client parts | **built 2026-12-18** (`mods/src/catalog.cpp`, `viewer/src/game_mods.cpp`); the folder's name is the mod's `id` |
| a pack with a `mod.json5` at its root | as above | **built 2026-12-18**: a pack (a `.zip` among openRTS's own packs, in `PACKS/base` or `PACKS/patch`) with one is a player's mod with no `[Mods]` line |
| the server's own list | the server's mods: their `server/` on the server; `shared/`, `components/`, `client/`, `locale/` and the files they use downloaded by each player who joins | `--mod <id>` (repeated) **built 2026-12-18**: found in `MODS_OPENRTS` (or `--mods-folder`) or among the packs, run on the server; the players download and run their parts (**built 2026-12-18**, §1.11); the server window's start form waits |

- Downloaded parts are kept by their hash and fetched again when they change
  (**built 2026-12-18**: `<user data>/server_mods/<hash>.zip`). The player
  sees the server's mods in the "Scripts" window (**built 2026-12-18**).
- A player's own mods keep only their client parts on someone else's server
  *(proposed)*: their `server/` runs only where the player runs the world.
- `require("@openrts/<module>")` gives an engine module;
  `require("@<mod id>/<path>")` another mod's file when that mod is among
  the dependencies; `require("./x")`, `require("../shared/x")` the mod's
  own files (Luau's require by path). All through the VFS, from the mod's
  own folders. **Built 2026-12-18**: `.luau` or `<folder>/init.luau`; a side
  reaches `shared/`, `components/` and its own folder, never the other
  side's; each file once per state (a cache), a cycle is an error naming
  it; a module must return a value. A module of a later stage
  (`@openrts/trains` …) is the error "comes with stage N".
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

The VM **exists** (`script/src/luau.cpp`, `include/openrts/script/luau.hpp`);
the mods' states are built the same way, with limits of their own
(`mods/src/host.cpp`, **built 2026-12-18**):
- Luau's safe libraries only (`math`, `string`, `table`, `bit32`, `utf8`,
  `buffer`, `vector`, `coroutine`, `debug.info` and `traceback`, `os` time
  only); no `io`, files, processes;
- the libraries' globals frozen (`luaL_sandbox`), the script's globals in a
  table of its own (`luaL_sandboxthread`); no `getfenv` and `setfenv` (the
  user, 2026-12-18: a mod reaches no other code's environment, and Luau
  keeps its fast globals);
- a time limit on every call, 200 ms by default (`Vm::set_time_limit`); a
  loop that never ends is stopped with an error. Luau looks at it on every
  call, return and loop round; the clock is read every 64th time (a read
  costs more than such a round), and once the time is out at every one, so
  a loop that catches the error with `pcall` stops too;
- Luau's native code (**built 2026-12-18**, `Luau.CodeGen`): every chunk a
  mod, a train plugin or a script loads is made into machine code where
  the CPU supports it (x64, arm64), the functions Luau thinks worth it.
  `OPENRTS_LUAU_NATIVE=0` turns it off for the process, `=all` makes every
  function native. The time limits work the same; a function given a
  breakpoint (§1.14, the debugger) goes back to the interpreter.

Measured 2026-12-18 (`openrts_mods_test --bench`, 9800X3D, ns a call,
interpreter / native): a C++ function from Luau 11.5 / 11.6, a method by
`__namecall` 14 / 15, a mod's module function 12.4 / 11.2, `lua_pcall` of
a Luau function from C++ 20 / 18, `script::Vm::call` 49 / 46, a
`time.Step` handler 89 / 91. Calls across the border are the same with
native code; pure Luau is not: 10 million rounds of `math.sqrt`, `*`, `%`,
`+` take 88 / 25 ms in a bare state and 122 / 30 ms in a mod, a sieve of
Eratosthenes to 2 million 33 / 22 ms. Before the clock was read every 64th
time, a mod paid a clock read at every round: a module function cost 31
ns, a handler 125 ns, the same loop 306 ms.

A misbehaving mod holds up neither the server's tick, the frame nor the
other mods (checked 2026-12-18, `openrts.mods`, "misbehaving mods"; the
mods run on the tick's and the frame's thread, so "holds up" means: no
longer than one call's limit, once). Measured with the call's limit at
50 ms: an endless loop, one inside `pcall`, a coroutine, an `xpcall`'s
handler, a `table.sort` comparison, a `__tostring`, a timer, and a string
pattern that backtracks without end (`string.find` over 5000 `a` with
`a*` fifteen times) are each stopped at 50 ms, the mod paused, the next
ticks 2 µs as before, the other mods stepping every tick; deep recursion
ends in an error in 1.5 ms; a hung `time.Frame` costs one frame of 53 ms;
a mod filling its memory stops within 4 KB of its limit, one allocation of
1 GB is refused without being made, and a mod making 30 MB of garbage a
tick beside a full one stays at 5 MB; 10 000 `print`s write 200 lines to
the journal.

Every mod has limits on CPU, memory, commands, the network, storage and
graphics (decided 2026-12-14). The values are *proposed* unless marked;
the rows marked **built** work for mods from 2026-12-18 (`mods::Limits`,
`include/openrts/mods/host.hpp`):

A script's work is held to three budgets, each for its own purpose
(2026-12-19; mods and train plugins alike):

1. **Operations** — the safe points Luau passes in the script's code: a
   call, a return, a loop's round. They are *counted*, not timed, so the
   count is the same on any computer at any load (for the same openRTS
   version). Only this budget decides what the game does next: a call
   stopped, the rest of a tick's work left for the next tick, a car's
   `Tick` or a plugin's step skipped. The simulation's course never
   depends on how fast the processor is. A tight empty loop passes some
   400 million operations a second on a 2024 desktop processor; ordinary
   code, with real work between the safe points, tens of millions.
2. **The processor's time** of the game's thread in the script's code:
   the load the script puts on the computer. Time the system gave to
   other programs is not counted. Over it: a warning, then the mod is
   paused (a client's throttled, a plugin stopped). A guard, not part of
   a normal run: a script within its operations does not come near it on
   a computer the game runs well on. On Windows it is an estimate: the
   thread's cycle count (`QueryThreadCycleTime`) divided by the cycles a
   millisecond takes, measured once at the start. Microsoft warns that
   cycles are not time (the count depends on the processor and its
   frequency), so it is good to a few percent, no better. `GetThreadTimes`
   was measured and not used: it moves in steps of 15.6 ms, and a
   script's call takes microseconds. Elsewhere: the thread's own clock.
3. **Real time**: a watchdog for one call that hangs (a second and more).
   It catches what the first two cannot see in time.

| Limit | Value | On going over |
|---|---|---|
| **CPU:** one call | 10 million operations (**built** 2026-12-19 for mods: a handler, a timer, a `require`d file; counted, see above) | the call stops with an error; a loop in `pcall` is stopped too; the mod is paused at once (run again it would hold every tick or frame up as long); the admin or the player resumes it |
| a mod's main file | 50 million operations (**built**) | the mod is not loaded |
| one call that hangs (the watchdog) | 5 s of real time for a mod, 2 s for a train plugin (**built** 2026-12-19) | the call stops with an error; the mod is paused, the plugin stopped |
| a mod's processor time a tick on the server | 2 ms on average over 5 real seconds (**built**; the processor's time since 2026-12-19) | a warning, then the mod is paused; the admin resumes it (`mod resume <id>`, the "Scripts" window) |
| a mod's operations in one tick | 500 000 (**built** for timers, `time.Step` and components' `Tick`s; counted) | the rest of its slot's work this tick waits for the next tick; written in the journal |
| a car's components' or a train plugin's operations | 10 000 a car (a plugin's step) on average (**built** 2026-12-19: over the last 64 ticks, a car's components together; a plugin's steps; counted) | it skips that step; the train goes on (`roadmap.md`, "Lua plugins"); the "Scripts" window counts them |
| a train plugin's processor time | 0.2 ms a step on average: a warning; 5 ms: stopped (**built** 2026-12-19) | a line in its journal; far over it the plugin stops and the car's default module drives it |
| a mod's `Component:Emit` | 256 a tick, 16 values each (**built** 2026-12-18) | an error in the call |
| a client mod's processor time a frame | 1 ms on average (**built**) | a warning, then its `Tick`s, timers and `time.Frame` run every other frame; back to every frame under half the limit; still over it every other frame: paused (2026-12-18) |
| **Memory:** a mod's state on each side | 64 MB (**built**: Luau's memory categories, one a mod) | an error in the call that asked for more. Over half of it the mod helps the collector along, 16 times the work it allocates (Luau collects nothing when memory runs out, and its pace follows the whole state: one mod's large live data left another's garbage past its limit) |
| a mod's timers and event handlers at once | 4096 each (**built** 2026-12-18) | an error in the call that made one more; a cancelled timer or a disconnected handler frees its place |
| a mod's lines to the journal | 50 a second, 200 at once (**built** 2026-12-18; its "Scripts" window keeps its last 64 all the same) | not written; one line tells how many once it may write again |
| a train plugin's VM | 8 MB, a call 1 million operations, its start 50 million (**built** 2026-12-19: one VM a plugin) | the plugin stops; the car's default module drives it (§1.13) |
| a train plugin's messages, lines, sounds | 5 messages a second (10 at once), 50 lines a second (200 at once), 64 sounds a step (**built** 2026-12-18) | not sent; the journal says how many |
| **Commands:** a mod's commands a tick | 256 (**built**) | refused as `"limit"`, a warning once |
| on one thing a tick | one: the later replaces the earlier (§2.5; **built**) | |
| a mod's queued segments | 64 (**built** 2026-12-18) | refused as `"limit"` |
| a mod's world objects | 10 000 (**built** 2026-12-18: those asked this tick counted) | refused as `"limit"` |
| **Network:** `net` events | `MaxSize` and `MaxRate` per event; defaults 16 KB and 20 a second from a player, at most 64 KB (**built** 2026-12-18) | dropped before the handler, written in the journal; a bigger one fired is an error |
| a mod's sending to one player | 64 KB a second (**built** 2026-12-18: all the mods together) | the excess waits, 4 MB at most; an unreliable event keeps only its latest |
| world objects to one player | 512 KB a second (**built** 2026-12-18: all the mods' objects together) | the rest wait for the next ticks and go with their latest values |
| **Storage:** `storage.Server` | 16 MB a file, 256 MB a mod (**built** 2026-12-18) | the write is refused with an error |
| `storage.Save`, `storage.Player` | 4 MB, 1 MB (**built** 2026-12-18) | the write is refused with an error |
| **Graphics** (client, a mod): lights | 64 (**built** 2026-12-18) | `render.Light` gives an error |
| animated objects (`anim.Of`) | 256 (**built** 2026-12-31) | an error |
| sounds at once | 32 (**built** 2026-12-18) | the oldest stops |
| open documents, screens | 16, 8 (**built** 2026-12-18) | an error |
| debug lines and labels | 4096 a frame (**built** 2026-12-18) | the rest are not drawn; the journal says so every 60 frames |
| keys bound | 32 (**built** 2026-12-18) | an error |
| a document's image | 4096 × 4096 (**built** 2026-12-18) | not drawn bigger |
| render targets (after stage 6) | 8 and 256 MB of GPU memory | an error |
| a server's mods at a player | half of each graphics limit (**built** 2026-12-18: 8 documents, 4 screens, 16 sounds, 2048 debug shapes, 16 keys, 32 lights, 128 animated objects) | as above |
| **Forms** (the server): a mod's open forms | 256 (**built** 2026-12-18) | `ui.ShowTo` gives an error |
| a player's open forms | 32, the document and the model 256 KB each, a reply 64 fields of 4 KB, 20 replies a second (**built** 2026-12-18, `server/src/forms.cpp`) | `ShowTo` gives `nil` and why; a reply over them is dropped |
| a document or a model member | 256 KB (**built** 2026-12-18) | an error |

Files only through `storage`, the network only through `net`'s events. A
mod has no HTTP *(proposed: none planned)*. The "Scripts" window shows each
mod's time, memory, commands and graphics against its limits (time, memory,
timers, handlers and errors **built** 2026-12-18).

### 1.7 Stages

The parts of this reference by `scripting.md`'s stages:

| Stage | What of this reference |
|---|---|
| 1. The base | mods and sides, loading, `require`; `MOD`, `util` (log, timers, JSON5, units), `time`, events, commands; `Vector`, `Location`; the reflection's core and handles; limits; the "Scripts" window; the types file |
| 2. Trains, track, players, `net`, `storage` | `trains` (owner, crew, rights), `track`, `players`, `net`, `storage`, `world`'s route, weather and ground (**built 2026-12-18**, §1.10); server mods are useful at once (the dispatcher's automation, statistics, an event's site) |
| 3. The client and RmlUi | `ui` (windows, forms from the server, screens), `sound`, `input`, the debug `render`, downloading the server's mods' client parts (**built 2026-12-18**, §1.11) |
| 4. Objects and components | `world`'s objects, `components`, `COMPONENT`, the four levels of a car's components, Luau components in the editor, their fields replicated (**built 2026-12-18** but a car's components, §1.12) |
| 5. Train plugins | the `Cab` / `Engine` / `Loco` context; the cars' components in the common form (**built 2026-12-18**, §1.13, but level 3 and plugins on the server's trains) |
| 6. More | a wider `render` (render targets, materials, post effects: the plan of 2026-12-14), a debugger, an MCP command (**built 2026-12-18** in part, §1.14: `render.Light`, `input.ObjectUnderCursor`, the engine's car components read only, the debugger and its one-request form; the renderer's own for mods and the MCP tool not yet) |

They come after the editor (`roadmap.md` §9: mods' stages 1–2 are item 6
there). By then step 3 of protocol v2 is in, which is why this reference
follows its ownership model.

### 1.8 Stage 1 as built (2026-12-18)

The code: `include/openrts/mods/` (`manifest.hpp`, `catalog.hpp`,
`host.hpp`) and `mods/src/` (`manifest`, `catalog`, `host`, `library`,
`values`, `handles`); the server's session (`server/src/session.cpp`); the
game (`viewer/src/game_mods.cpp`); the tests (`tests/mods_test.cpp`, ctest
`openrts.mods`: the mods load headless on both sides); the example
`sdk/mods/examples/day_clock`.

- **Where mods run.** The server: `openrts-server --mod <id>` (repeated),
  its console's `mods` (each mod's version, state, time a tick, memory,
  timers, errors) and `mod pause <id>`, `mod resume <id>`. The game: the
  `[Mods]` mods with a `mod.json5` and the packs with one; in single player
  both sides, the server side's commands changing the game's clock, its
  pace and the pause; in a network game the client side alone. The
  "Scripts" window: the General tab of the panel, the button «Скрипты
  (моды)»; each mod's state and why it stands, its time, memory, timers,
  handlers, errors (each once, with a count), `util.Debug`'s values, its
  last lines, a button to pause it and to resume it.
- **The manifest** as §1.2. The `id` is the folder's name (a zip's without
  `.zip`); `api` checked as §9.2 (no compatibility layer yet: an older
  MAJOR is not loaded); dependencies with their lowest versions, a cycle or
  a missing one stops those mods. The settings take their defaults; the
  admin's and the player's own values come with §1.9.
- **The states.** One Luau state per side; each mod's files run on a thread
  of their own, each file in an environment of its own over the mod's
  (globals of one file are not another's: share through `require`). The
  globals of §5 (`component` and `COMPONENT` since stage 4, §1.12);
  `print` writes `Log.Info`; `tr`/`trf` read `locale/ru.json5`, then the
  player's language over it. A mod's `components/` run before its main
  files (stage 4, §1.12).
- **The tick** on the server (§2.2): before it, what a person changed (the
  console's `pause`, `speed`, `time`) is told to the mods, so a person's
  change wins (§2.5); the mods' slot: last tick's `Command.Finished`,
  `MOD.SettingsChanged`, `time.PauseChanged`, timers, `time.Step` (not while
  paused); then phase 1 applies the commands. Phases 3 and 4 get commands
  with stage 2 (trains, track); the slot's `net` events and components'
  `Tick` with their stages. The client: timers, then `time.Frame`, each
  frame.
- **Commands** as §2.4 and §2.5: the permission checked when made (a Luau
  error), staleness by the target's version, the first source in a tick
  wins and the same value is done with no change, within a mod the latest
  wins, 256 a tick; `Finished` at the next slot in the order decided. A
  command its phase never applied is refused `"rule"` at the next slot.
- **Handles** (§4.2) over the kinds the engine registers (`ModHost::
  add_handle_kind`; the tests register the scene's lights): `Id`,
  `GetTable()`, the declared fields by their PascalCase names, checked by
  type, `Min`, `Max` and a choice's names; a write on the server is a "set
  field" command applied in phase 1, on the client a server's field is the
  error "… is the server's: ask the server through net"; a gone object's
  handle gives "the object is deleted"; `IsValid`.
- `components.Types` and `components.Describe` list the scene's component
  types (`Transform`, `Model`, `Light`, `MstsLink` …; not the editor's own).
  `world.ToLocation` and `world.FromLocation` use §4.3's formula; the rest
  of `world` and the modules of stages 2–6 are the error "comes with stage
  N".
- **Not in stage 1**: the players downloading the server's client parts
  (stage 3). The hot reload, `mod reload`, the server window's tab «Моды»
  and the settings' window came the same day (§1.9).
- **Measured** (`openrts_mods_test --bench`, Release): `Vector` as a
  userdata against a table with a metatable (§4.3); handles' `__index` in C
  against one written in Luau (§4.2).

### 1.9 The rest of stage 1 as built (2026-12-18)

The code: `ModHost::reload`, `ModHost::changed_on_disk` (`mods/src/host.cpp`),
`script_stamp`, `apply_saved_settings`, `save_settings`
(`mods/src/catalog.cpp`), `Setting::fits`, `Setting::parse`
(`mods/src/manifest.cpp`), the panel both windows draw
(`include/openrts/mods/panel.hpp`, `mods/src/panel.cpp`, the library
`openrts_mods_ui`); the server's session and window, the game's
`viewer/src/game_mods.cpp`; the tests in `tests/mods_test.cpp`
(`test_reload`, the example's reload).

- **The hot reload** follows §9.3 for what stage 1 has (no components, no
  client parts sent yet): at a boundary between ticks (the server) or
  frames (the game) the mod's files are read again (mod.json5, `api`, its
  dependencies already loaded before it and new enough), every script
  compiled, `MOD.Save()` called on the running version, the new version's
  main files run aside in the old one's place in the load order, then
  `MOD.Load(data)`. Only then the switch: the old version's
  `MOD.Unloading`, its handlers, timers and undecided commands dropped, the
  new version live; a full collection after it. Any error before the
  switch (a syntax error, an error in a main file or in `MOD.Save` or
  `MOD.Load`, a call past its operations, a missing dependency): the new
  version is dropped and the old one runs on; the window and the journal
  say "the new version did not load: …; the old one runs".
  - The new version is counted in the old one's memory limit while both
    exist (§1.6: a mod of 10 MB reloads beside its old 10 MB; after the
    switch only the new one counts).
  - The settings the admin or the player chose are carried over where the
    new mod.json5 still has the setting and the value still fits it.
  - The mods that depend on the reloaded one are reloaded with it, in
    load order (their `require` of its `shared/` files read again, the new
    ones). The set switches as one (the user, 2026-12-18): when any of
    them fails to load, none switches, the mod and every dependent run on
    their old versions, and each says "not reloaded: …; the old version
    runs" with the one that failed and why.
  - **Single player** reloads both sides of a mod as one (the user,
    2026-12-18): the server side's and the client side's new versions (and
    their dependents') are made aside on both; all switch when every one
    loaded, else none does, and the old versions run on both sides, each
    told which side failed ("on the players' side mod X did not load: …").
    No mix of old and new is left.
  - A function of the old version kept somewhere (another mod's table, a
    value in `MOD.Save`'s data) raises "mod X was reloaded: this function is
    its old version's" when called after the switch.
  - `mod reload <id> fresh`: without `MOD.Save` and `MOD.Load` (a mod whose
    `MOD.Save` always fails can still be replaced).
  - A paused mod is reloaded and runs (the reload is its fix).
- **The watch.** On by default in the game and on the server, as in
  Garry's Mod (the user, 2026-12-18): their mods' files looked at once a
  second of real time, a changed mod reloaded at the next frame's or
  tick's start. The game's checkbox «Перезагружать мод, когда меняются его
  файлы» turns it off and remembers it (viewer_state.ini's `mods_watch`);
  the server's `mod watch on|off` or the same checkbox on its «Моды» tab
  for this run, and `--no-mod-watch` or the start form's «Перезагружать
  скриптовый мод, когда меняются его файлы» (remembered with the form) for
  every start. A folder mod's stamp covers mod.json5, `locale/`,
  `shared/`, `server/`, `client/`, `components/` (names, sizes, times); an
  archive's is the zip's own. A version that failed is not tried again
  until the files change again.
- **The server's console**: `mod reload <id> [fresh]`, `mod settings <id>`
  (each setting, its value, label and mod.json5's default), `mod set <id>
  <setting> <value>` (checked against the setting's kind, `min` and `max`;
  yes/no also as да/нет, on/off), `mod watch on|off`; the answer is also in
  the journal. A setting's change is journaled with the mod, the setting,
  its old and new value and who changed it («консоль сервера», «окно
  сервера»): "мод day_clock: настройка night_speed изменена с 10 на 25
  (кем: консоль сервера)".
- **Remote consoles** (ДСП, ДНЦ from another computer, the dispatcher's
  password): `mods` lists the mods; every `mod …` command is refused ("the
  server admin's: not from a dispatcher's console") and the refusal is
  journaled with the nick and the line. The user (2026-12-18): the mods'
  settings only for the server's administrative authority, none for
  ordinary dispatchers; the server has no admin login yet (its console and
  its window are the admin's), so none is given from afar until one is
  decided.
- **The server window**: its start form's field «Скриптовые моды» (the ids
  by spaces, remembered with the form; `--mod` fills it); the tab «Моды»:
  each mod's state, time a tick, memory, timers, handlers, errors,
  `util.Debug`'s values and last lines (the panel the game's window has),
  the buttons «Приостановить мод», «Снова запустить мод», «Перезагрузить
  мод», «Настройки мода (N)», and the watch's checkbox.
- **The settings' window**: each mod with settings gets the button
  «Настройки мода (N)» that opens its window (the button then reads «…:
  закрыть»): each setting with its label and what it takes («число от 1 до
  60», «да или нет», «текст»), a checkbox for yes/no, a field for numbers
  and texts (a value that does not fit is refused under it, the old one
  stays), mod.json5's default under a changed one with «Вернуть значение
  по умолчанию». A change reaches the mod as `MOD.SettingsChanged` at the
  next tick (frame).
  - The server keeps the admin's values in
    `<data>/server/mod_settings/<id>.json5`, the game the player's in
    `<user data>/mod_settings/<id>.json5` (single player: both of the game's
    sides take them). Only values that differ from mod.json5's defaults are
    written; none: the file is removed. Read at the start over the
    defaults; a value that no longer fits is told in the journal and the
    default kept. Never among a mod's own files (`storage.Server`'s folder
    is the mod's).
- **Checks**: `--capture-scripts` opens the game's «Скрипты (моды)» window
  and every settings' window in a capture; `OPENRTS_SERVER_TAB=mods` the
  server window's tab.

### 1.10 Stage 2 as built (2026-12-18)

`trains`, `track`, `players`, `net`, `storage` and `world`'s route, weather
and ground work on both sides: on the server for every train of the
session, in single player for the trains of the scene. The code:
`include/openrts/mods/world_data.hpp` (what a mod reads, the same on both
sides), `mods/src/world_modules.cpp` (the modules, the handles, the
events, the commands' checks), `mods/src/net_storage.cpp` (`net`,
`storage`), `mods/src/engine_world.cpp` (the library `openrts_mods_engine`:
switches, signals, platforms and station routes read from `simulation/`'s
`TrackNetwork`, `SignalSystem` and `StationRoutes`, which the server and
the game already have), the server's `server/src/session_mods.cpp`
(`ModServer`, over `GameServer` and the route), the game's
`viewer/src/game_mods_world.cpp` (`GameModWorld`, over the scene's trains,
track and signals). The tests: `openrts.mods` ("stage 2"), the example
`station_stats` runs there (§10).

- **Handles.** Eight kinds, registered on each side: `Train` (by the
  server's train number), `Car` (its `WagonId`), `Player`, `Switch` (its
  junction in the track database), `Signal` (its signal item), `Segment`,
  `Platform` (the lower of its two items), `StationRoute`. The ids are
  opaque (§4.2). A handle whose thing is gone stays a handle:
  `IsValid` says, its members are an error.
- **Reads** come from the world as it was at the start of the slot (the
  server) or the frame (the game), each kind read once and only when a
  mod asks (`WorldData`). `Train.Version` mixes its cars, owners and crew
  (not its kind: a mod's own `SetKind` does not make its next `Cut` of the
  same tick stale).
- **Events** come from comparing that world with the last slot's, only
  for what some mod listens to; in the order trains, track, players,
  weather; in the slot after the change. A mod loaded or reloaded gets no
  events for what was there before it (`Added` only for trains that came
  later). `Stopped` and `Started`: its speed under or over 0.1 m/s.
- **Commands** are checked as §2.4 says: the permission (an error),
  then the train's rights for the mod (a refusal `"rights"`; a mod has
  all of them on a train with no owner and no crew, none on another until
  an owner's grant exists), the version (`"stale"`), the ledger
  (`"conflict"`), 64 queued segments a mod (`"limit"`). On the server they
  are applied before the server's tick, in phases 1, 3 and 4, through what
  the console does: `Go`, `Stop`, `Turn`, `SetTraffic` (`traffic`),
  `SetKind`, `SetName`, `SetNotes`, `Cut`, `trains.Couple`, `Remove`,
  `Hand` (the control's number for now: its names come with stage 5),
  `Switch:Throw` (refused while a dispatcher holds the switch locked),
  `Switch:Lock`, the signals' commands, `track.QueueSegment` (its
  `Result` the new `Segment`), `track.RouteTo` (signals or their names),
  `track.CancelRoute`, `world.SetWeather`, `world.SetSeason`. A refusal
  carries the server's reason, in Russian first.
- **Single player** (the game's server side) does `Switch:Throw`,
  `SetWeather` and `SetSeason`; the trains' and the routes' commands are
  refused as `"rule"`: "single player does not do it yet: the server
  does". Its own train is owned and driven by player 1, "the player"; the
  other trains are static or traffic as the scene has them. In a network
  game the client's mods read no trains yet (they come with the network's
  replication to the mods).
- **Players** (the server): the connected users; `Role` dispatcher,
  helper or player; `Seat` and `Position` nil on the server (it has no
  cameras); `Message` the console's `say`. In single player
  `players.Local` is player 1, and `Message` goes to the journal.
- **The world:** `Route` (`Id`, `Name`, `Folder`: the route's folder),
  `Weather` (`Kind`, `Dynamic`), `Season`, `WeatherChanged`,
  `SetWeather`, `SetSeason`, `GroundHeight` (the terrain's heights; the
  server loads them at the first call), `Raycast` (the terrain only, up
  to 10 km; `Object` and `Car` nil), `ToLatLon` (by where the
  route is on the globe: its own point, or MSTS's map).
- **`net`**: an event's name on the wire is `<mod>/<name>`; the values
  are packed in a binary form of their own (§4.6; a handle as its kind
  and id). Checked before the handler: `MaxSize` (16 KB by default, at
  most 64 KB), `MaxRate` (20 a second from a player by default), values
  that unpack; at most 4096 waiting, 256 events a mod. Sending to a player:
  64 KB a second for all the mods together; the rest waits (4 MB at
  most), an unreliable event keeps only its latest. In single player the
  two sides talk inside the program; between a server and its players
  through protocol v2 revision 3's `mod_event` and `mod_event_latest`
  (**built with stage 3**, §1.11).
- **`storage`**: `Save` is the file `<mod>.json5` beside the route's
  placements on the server (`<data>/server/<route>/mods/`), written with
  every autosave and at the stop; in single player
  `<user data>/mods/save/<route>/`, every 60 s and at the exit. `Server`
  is the folder `<data>/server/mods/<mod>/` (single player
  `<user data>/server/mods/<mod>/`), its files written by a thread of
  their own, off the tick. `Player` is `<user data>/mods/<mod>.json5`,
  written at most every 2 s. The limits of §1.6 are checked when the value
  is set or the text written (an error), counting what still waits to be
  written; 64 MB waiting at most.
- **A mod that abuses them** (checked, `openrts.mods`, "misbehaving
  mods"): 16 events of 60 KB to everyone every tick and a hundred 2 MB
  writes: 117 KB sent in a second, over 160 writes refused, no tick longer than
  8 ms, the calm mod beside it stepping every tick.
- **Not yet:** `trains.Place`, `track.LimitAt`, `track.Mileage` (an
  error: planned); `trains.CargoChanged` may be connected to but never
  fires, `car:Loads()` is empty (the cars' cargo does not reach the mods
  yet); a car's components are stage 4.
- **The track** is read from `simulation/`'s `TrackNetwork`, the route's
  track database, on both sides. The editor's new track model will have
  to give the same `TrackPlace`, `Switch` and `Signal` once routes are
  made in it; `TrackId` and the other ids are opaque so that mods need not
  change then.

### 1.11 Stage 3 as built (2026-12-18)

`ui`, `sound`, `input` and the debug part of `render` work in the game;
`ui.ShowTo` on the server and in single player's server side. The code:
`include/openrts/mods/view.hpp` (what the modules ask of the game, `View`,
and of the server, `Forms`), `mods/src/view_modules.cpp` (the modules,
the handles `Document`, `Screen`, `Form`, `Element`, `SoundHandle`,
`Binding`), `viewer/src/mod_ui.cpp` (`ModUi`, the game's side),
`server/src/forms.cpp` (`FormService`), `mods/src/bundle.cpp` (the
players' parts), the server's `server/src/session.cpp` and the game's
`viewer/src/game_mods.cpp` (the messages, the downloads, the server's mods'
host). The tests: `openrts.mods` ("stage 3", "forms", "station board",
"misbehaving mods"), `openrts.server` ("mods messages"),
`openrts.net_v2` (the messages' fields).

- **Documents.** `ui.Open(path, options)` reads the RML from the mod: a
  path with `/` first from the mod's root, else from `client/`, then from
  `shared/`; 256 KB at most. They are drawn by the RmlUi of the trains'
  displays (`train-displays.md`), each into an image of its own size, and
  shown in the game's windows: `Kind = "window"` (a title bar; its close
  button hides it and fires the document's `"Closed"`; `Show` opens it
  again), `"panel"` (no title bar, first at the top right), `"hud"` (over
  the picture, takes no mouse; placed by its own `left`, `top`, `right`,
  `bottom`). The windows' places are kept between runs (by the mod and the
  document). `Title` (else the document's `<title>`), `Size` (else the
  document's own). Too big for the screen, the window scrolls.
- **The theme** `/openrts/theme.rcss` is linked first unless the document
  links it itself: the game's dark look, the elements' display (RmlUi has
  none of its own), buttons, fields, tables, scroll bars; a window 480 px
  wide by default, a HUD 320 px and translucent, a screen black. The
  document's own `body { }` after it wins. Fonts: Arial, Segoe UI,
  Consolas, Times New Roman (Windows'), Cyrillic in all.
- **The data model** is the document's `data-model="model"`: each member
  of `Model` is a variable (a number, a string, a boolean, an array for
  `data-for` with `.size`, a table's members by name). `doc.Model.X = v`
  sends that member (256 KB at most) and redraws what shows it.
  `{{'key' | tr}}` gives the mod's text (`locale/`, the player's language
  over Russian).
- **Clicks:** `data-event-click="name(value)"` (or any `data-event-*`)
  calls the handler `doc:On("name", fn)` with `UiEvent`: `Name`, `Value`
  (the first argument as text), `Number` (as a number), `Values` (the
  document's `input`, `select` and `textarea` by their `name`, 64 of 4 KB
  at most). A field typed into takes the keyboard from the game.
- **Elements:** `GetElementById(id)` gives an `Element` (nil: none):
  `ElementId`, `InnerRml` (read and set; its new `data-event-*` work),
  `SetClass(name, on)`, `SetAttribute(name, value)` (never `on…`),
  `Focus()`. `Element.Id` is the handle's number, as every handle's.
- **Screens:** `ui.Screen(car, name, { Surface, Document, Size, Rate,
  Model })` draws the document over the image `Surface` (its file name,
  `"screen.ace"`) of the car's shape and its cab's, while the car is
  drawn, at most `Rate` times a second (0: every frame); `Size` 512 × 256
  by default, 4096 at most. Clicks on a screen come with stage 5's cab.
- **Forms:** `ui.ShowTo(player, path, model, { Title, Closable, Size })`
  (the server, permission `players`) opens the document at the player:
  `form_open` with its text and model (protocol v2 revision 3); `nil` and
  why when he cannot take it (gone, an older openRTS, 32 open). Members of
  `form.Model` set in a tick go to him as one `form_model`. His clicks come
  as `form.OnEvent(name, fields, value)`, his closing (`Closable`, true by
  default) as `form.Closed` (the form is gone then); `form:Close()` closes
  it. The server checks his replies (only his own forms, 20 a second).
  The server's own code opens a document the same way
  (`FormService::open_own`): the dispatcher's blanks will (decided
  2026-12-18, `native-signalling-implementation.md`, "Forms"). Its links
  (style sheets, pictures) are read from the mod's downloaded part. In
  single player the game's server side opens forms in the game itself.
- **`ui.Message(text, kind)`:** `"box"` a window with «Понятно, закрыть
  сообщение», `"hint"` a line at the top for 6 s, `"line"` the journal.
- **Sound:** `sound.Play` (flat), `sound.At(car, …)` (follows the car),
  `sound.AtPoint(vector, …)`: a file of the mod (WAV, OGG, FLAC, MP3) in
  the game's mixer as "the world's sounds"; `Volume` 0..4, `Loop`, `Range`
  (0..10 000 m, 200 by default; heard to it, fading); the handle's
  `Playing`, `Volume` (set), `Stop()`. `nil` and why when the sound is off
  (`--no-sound`) or the file is not read. The mod's 33rd stops its oldest.
- **Keys:** `input.Bind(id, key, label, fn)` (`"A"`, `"F5"`, `"Num5"`,
  `"Ctrl+Shift+I"`, `"Space"`): the handler runs at the frame after the
  press, not while a field or a game window has the keyboard. The
  "Scripts" window lists the keys, «Клавиши модов»: the player gives one
  another («Назначить другую клавишу», kept in `viewer_state.ini` as
  `mod_key_<mod>/<id>`) or takes the mod's back. A key the game answers
  itself stays the game's (decided 2026-12-18: a mod's key on B must not
  release the brakes along with its own action): its own keys in the key
  layout chosen (`viewer/src/game_keys.cpp`, most whatever the modifiers,
  as the game reads them) and the player's cab's keys (AssignKey). The
  mod's handler does not run on it, the journal says so once, the window
  marks it «Занята игрой: …» and takes no game key as a new one. A
  locomotive's DLL that reads a key its cab does not list is not known.
  `Binding`: `Name` (the id), `Key` (now, the player's
  if he gave one), `Label`, `Unbind()`. `input.CarUnderCursor()`: the car
  whose centre is nearest the mouse on the screen, within some 12 m of it.
- **The debug render:** `render.Line(from, to, colour, seconds)`,
  `render.Text(at, text, colour, seconds)` (a colour `"#rgb"`,
  `"#rrggbb"`, `"#rrggbbaa"` or a vector 0..1; `seconds` of real time, 0:
  this frame) drawn over the picture; `render.Camera`: `Position`,
  `Forward`, `Up`, `Fov` (vertical, degrees), nil before the first frame.
- **The server's mods' client parts:** the server bundles each of its mods
  (every file but `server/` and the content folders `routes/`, `trains/`,
  `global/`; 64 MB and 8192 files at most) into
  `<data>/server/mod_bundles/<id>.zip`, named in the list by its xxh3-128.
  A player whose openRTS speaks revision 3 gets `mod_list` as he comes,
  asks for what he lacks (`mod_ask`, `mod_part` of 64 KB, 8 on their way,
  2 MB a second a player at the server), checks the hash, keeps it in
  `<user data>/server_mods/<hash>.zip`, and runs those parts in a host of
  their own with half the graphics limits (their `storage.Player` in
  `<user data>/mods/servers/`). A mod reloaded on the server with other
  files sends the list again; the game makes that host anew once the new
  parts are in. The "Scripts" window shows the downloads and those mods.
  With the setting «Спрашивать перед скачиванием модов сервера» (the
  panel's General, off by default; decided 2026-12-18) the game first
  shows their list with the sizes («уже есть» for those kept) and waits
  for «Скачать» or «Отказаться» while something is to be downloaded;
  refused, none of them runs here (the server's forms still open: they
  come whole in its messages).
- **`net` over the network:** `mod_event` (reliable, in order) and
  `mod_event_latest` (an unreliable event: the sender keeps only its
  latest; it goes over the same connection). A player's own mods have no
  server side in a network game: their `net` reaches nothing there.
- **A mod that abuses them** (checked, `openrts.mods`, "misbehaving
  mods"): a client mod opening 64 documents, playing 200 sounds, binding
  100 keys and drawing 10 000 lines a frame keeps 16 documents, 32 sounds,
  32 keys and 4096 lines, its frames at most 1.1 ms; a server's mod gets
  half of each. A server mod opening 300 forms and setting their models
  every tick: 256 open, 245 refused, one model message a form a tick, no
  tick over 5 ms.
- **Checks without a person:** `OPENRTS_MODS_CLICK=<seconds>:<x>:<y>`
  makes the game click the screen at that point once, that many seconds
  after its start, through ImGui as the mouse would (the windows' order
  minded): with `--capture` it checks a mod's window and a form's reply
  (done so 2026-12-18 on a server with a mod of its own).
- **Not yet:** ~~`Document.Draw` and `Screen.Draw`~~ (built 2026-12-18,
  §1.16), clicks on screens (stage 5), ~~`render.Light`,
  `render.MaterialParam`, `input.ObjectUnderCursor`, `render.Target`~~
  (built 2026-12-18, §1.14, §1.16). A HUD's translucent edges are drawn a little darker (ImGui blends
  the image as not premultiplied).

### 1.12 Stage 4 as built (2026-12-18)

The world's objects and the mods' components work on the server, in the
game and in single player; the editor's catalog of the classes is there
for the editor to take. The code: `include/openrts/mods/objects.hpp`
(`DrawnObject`, `ComponentCatalog`), `mods/src/object_modules.cpp` (the
classes, the objects, their handles, the callbacks, the replication),
`viewer/src/mod_objects_view.cpp` (the drawing), the game's
`viewer/src/game_mods.cpp` and the server's `server/src/session.cpp`
(the message). The tests: `openrts.mods` ("stage 4", "misbehaving mods"
(10) and (11)).

- **Classes.** Each file of `components/` (`components/Barrier.luau`) is
  a class named as the file: `<mod id>/Barrier`, its short name while one
  mod has it, else the error lists those who do. The files run before the
  main files, `COMPONENT` in their environment; `require` of the file
  gives the class; `component(name)` gives one from any file. The
  engine's names (`Transform`, `Model`, `Light`, …) cannot be taken. A
  field's kind comes from its `Default`: `true`/`false`, a number (`Kind =
  "integer"` for a whole one, `Kind = "object"` for an object's id), a
  text (a choice with `Choices`, an asset with `Asset`), a `vector`, or a
  `Vector` (a position, kept in doubles). `Min`, `Max`, `Choices` are
  checked on every write. The fields go in their names' order, a `Base`'s
  first. A field and a method of one name is an error.
- **`components.Describe`** gives a class's `Label`, its fields as the
  engine's and its `Methods`.
- **Objects.** `world.Create(name, { Parent, Position, Rotation, Tags,
  Components })` on the server is a command of phase 1 (permission
  `world`), its `Result` the object; on the client it makes an object of
  the player's own view at once, never sent. `world.Find(id)`,
  `FindByName`, `WithTag`, `WithComponent`, `InRadius(vector, metres)`.
  An object's `Name` and `Active` (writing is a command on the server),
  `Parent`, `Transform` (`Position` a `Vector`, `Rotation` degrees,
  `Scale`), `Children()`, `Get`, `Has`, `Add(type, fields)`, `Remove`,
  `Destroy()`, `AddTag`, `RemoveTag`, `HasTag`, `Tags()`, `GetTable()`,
  the events `Changed` (a component's type) and `Destroying`. On the
  client, `Visual` (`Offset`, `Rotation`, `Scale`, `Visible`, and
  `Node(name)` since §1.15) moves only its drawing; on the server it is an
  error.
- **The engine's components on objects** are the scenes' (`scene.md`):
  `Model { File }` is drawn by the game (any model it reads, loaded off
  the frame's thread, culled as the road traffic is): a path in the game's
  files (`ROUTES/…/SHAPES/x.s`), or `@<mod id>/<path>` for one of the
  mod's own (its folder; at a player, the server's mod as he downloaded
  it), its textures beside it; `Light` is kept and sent but not drawn yet
  (stage 6).
- **A component's handle:** `Object`, `Type`, `Enabled`, `Base`, its
  fields by name, its class's methods (`b:Toggle()`), `Set(fields)` (one
  command), `FieldChanged`, `GetTable()`. On the server a field written
  is a command applied in phase 1; the reads give the old value until
  then.
- **Callbacks:** `Start(self)` the slot (the client: the frame) after it
  was made, its fields set; `Tick(self, dt)` on the server after
  `time.Step` (not on pause), on the client after `time.Frame`, only for
  classes that have one, under the limits of `Step` and `Frame`;
  `FieldChanged(self, name, old)` the slot after the change, on the client
  also for what arrived; `Destroy(self)` before it goes (the object's
  `Destroying` first); `Save(self)` and `Load(self, data)` across a
  reload.
- **Replication** (`world_objects`, protocol v2 revision 3, its body a
  JSON5 text the mods' host packs): after the tick, each player gets what
  is new to him whole and the changes of what he has; the objects before
  the mods' `net` events. An object's root decides: `Relevance =
  "Always"` (the default), `"Near"` (`Radius`, 2000 m when not given; it
  leaves him 10 % farther out; a player whose place is not known gets
  all), `"Owner"` or `"Crew"` (not sent: a world object's owner is the
  server). Looked at again once a second; changes go at once. A field
  with `Replicated = true` or `"Others"` is sent, `"Initial"` only with
  the whole object, the rest (and `"Owner"`, `"Crew"`) never. `NetRate`
  holds an object's changes to so many a second (the latest values). A
  message is 256 KB at most, a player gets 512 KB a second.
- **At a player** the server's objects are its: a write is an error («ask
  the server through net»); the mod's classes run on them there too (its
  `components/` are in its players' part). The server gone, its objects
  go; the server's mods' host made anew keeps them; refused, they are
  still drawn.
- **A reload** rebinds the components to the new classes: the old
  `Save`, then the new `Load` (else `Start`); the objects stay. A mod
  that fails leaves the server's objects standing (its components idle);
  a client mod's own objects go with it.
- **The editor:** `mods::ComponentCatalog(mods)` runs only the classes
  (`SERVER` and `CLIENT` false) and `register_types(registry)` adds them
  to the scenes' types, so a scene file keeps `{ type: "barrier/Barrier",
  angle: 45, … }` and reads it back. Its place in the editor's inspector
  is the editor's.
- **`sound.At(object, …)`** plays at the object's place as it is then.
- **Checked** (`openrts.mods`): a component's endless `Tick` stops at the
  call's limit, its mod paused, the other mods stepping on; a mod asking
  for 4000 objects a tick has 10 000, the rest refused as `"limit"`, its
  ticks at most 40 ms; a player is sent 512 KB of them a second.
- **Not yet:** ~~a car's components and `Component:Emit`~~ (stage 5,
  §1.13); ~~`Migrate` (an older `Version`'s fields)~~ (**built
  2026-12-19**, §6.4); saving the world's
  objects in a saved game (`storage.Save` meanwhile); ~~`Visual:Node`~~
  (§1.15); ~~drawing a `Light`; `input.ObjectUnderCursor`~~ (stage 6,
  §1.14).

### 1.13 Stage 5 as built (2026-12-18)

Train plugins in Luau and the cars' mod components. The code:
`include/openrts/trainplugin/script_plugin.hpp` and
`trainplugin/src/script_plugin.cpp` (the plugins),
`trainplugin/src/native_plugin.cpp` (loading by the extension, the
fallback, saved games), `viewer/src/train_view.cpp` (a plugin attached to
the player's locomotive), `viewer/src/game_mods.cpp` (its section in the
"Scripts" window); `mods/src/object_modules.cpp` (the cars' components),
`formats/src/rolling_stock.cpp` (`ORTSComponents`),
`simulation/src/stock_rules.cpp` (`c.components`),
`mods/src/engine_world.cpp`, `server/src/session_mods.cpp` and
`viewer/src/game_mods_world.cpp` (the levels given to the mods). The
tests: `openrts.mods` ("stage 5": the plugins, the misbehaving plugins,
`simple_loco`, the cars' components, the misbehaving ones, the levels'
sources).

**Train plugins** (§7):
- Only where a car's `.eng` names one: `DTRETrainPlugin ( "logic.luau" )`,
  as a native plugin is named; the extension `.luau` chooses Luau, the
  file is read through the VFS (a mod's folder, a pack). A car without it
  runs as before.
- One VM a plugin, sandboxed as the mods' are (Luau's safe libraries, the
  globals frozen); `require` takes the files beside the plugin (no `..`,
  `/`, `:` or `@`). Its memory 8 MB (over half of it the collector is
  helped along); each call 1 million operations; its file and `OnInit`
  50 million (§1.6: counted, not timed).
- `Loco` and `Engine` are read anew on every access: the plugin is
  compiled with them as mutable globals (Luau would otherwise read
  `Loco.Speed` once, at load). `Engine`'s values stay from step to step;
  `IndependentBrake`, `Equalising` and `EpValue` start at -1 (none),
  `BrakeSystems` at 1.
- `StepRate`: at most 16 sub-steps a step.
- **The pipe and the two air models:** openRTS's air (the game's brakes
  setting, realistic) works the pipe by `Engine.Equalising`, the pressure
  the driver's valve holds, as it does a DLL's; `Engine.TrainPipeRate`
  counts in RTS's air model. A plugin gives both to work under either
  (`simple_loco` does).
- **Checked in the game** (2026-12-18, a scratch copy of an electric
  locomotive's `.eng` without its DLL, `--mount`): the plugin steps; its
  brake handle takes the pipe from 5 to 3.5 atm and back, its compressor
  fills the main reservoir; a file broken while driving is refused with its
  line and the old version drives on; the mended file is read anew with
  its `OnSave` data.
- Its budget: the steps' average (over the last 64) over 10 000
  operations skips the next steps (the car keeps the last outputs) until
  it comes down. Operations are counted, so the same steps are skipped on
  any computer; the processor's time is watched apart (a warning in its
  journal over 0.2 ms a step on average, stopped over 5 ms).
- An error, its memory full or a call over its time stop the plugin: the
  car's default module drives the car (in the game the keyboard), the
  crew gets «Поездной плагин … остановлен: …», the journal the error with
  its stack.
- Its file (or one it `require`s) changed: the old version's `OnSave`, the
  new one started, `OnLoad`. A broken new file leaves the old version
  running and says why.
- A saved game keeps `OnSave`'s data (numbers, texts, `true`/`false` and
  tables of them; 64 KB) with the car's state; `OnLoad` gets it back.
- `ShowMessage` 5 a second (10 at once), `print` 50 lines a second (200 at
  once), `Sound:Post` 64 a step.
- The "Scripts" window's section "Train plugins (Luau)": each plugin's
  file and locomotive, its state, its step's time against the limit, its
  memory, steps, skipped steps, reloads, its error, `Debug`'s values and
  its last lines.
- **Where it runs:** where the game steps the car (single player; a train
  the player's openRTS runs). A train the server runs (the default since
  v0.74.0) runs no plugin yet: the server's trains take plugins with
  protocol v2's step 4.
- Not yet: `Track:Items` (an error until step 4), `Engine.Reverse`,
  `Loco.LineCurrent`, plugins on wagons, a crew member's control rights
  before `OnSwitchRequest` (only the cab's player moves controls today).

**The cars' mod components** (§6.4):
- Level 1, the pack's: a stock rule's `c.components`, each rule seeing the
  list the rules before it left. An entry is a type's name, `{ Type =
  "door_lamp/DoorLamp", Blink = 2 }` with fields, or `{ Type = "…",
  Remove = true }`.
- Level 2, the car's file: `ORTSComponents ( Component (
  "door_lamp/DoorLamp" Blink ( 2 ) Offset ( 1.45 3.1 0 ) ) SetComponent (
  "x/Y" Field ( v ) ) RemoveComponent ( "x/Y" ) )` in its `.eng` or
  `.wag` (or its openRTS companion), in the file's order.
- Level 3, the consist's: not yet (it waits for the consist editor).
- Level 4, the instance: `car:AddComponent(type, fields?)` and
  `car:RemoveComponent(type)`, commands of phase 1 on the server; the
  first gives the component as its `Result`. A class of the mod's own
  needs no permission, another mod's needs `world`.
- Types and fields are matched without case (RTS reads a car's file in
  lower case); a type's short name works while one mod has it. Per type
  the latest level that adds or removes it decides; `SetComponent` only
  sets fields of a component a level before added; each field takes the
  latest level's value, else the class's `Default`. A field the class
  lacks or a value that does not fit: the journal once, the default kept.
  A type no running mod has: the journal once; the component comes when a
  mod brings the class (loaded or reloaded later).
- The server resolves a car when it first sees it on the track (the cars
  looked at 4 times a second, at once when the trains were read anyway);
  its components go when it leaves the track.
- Each component is on a hidden object of its own: the world's queries
  (`world.Find`, `WithComponent`, …) leave it out; its `Car` and `Object`
  give the car. `car:Get`, `Has`, `Components`, `ComponentLevel`
  (`"pack"`, `"definition"`, `"consist"`, `"instance"`; nil at a player).
- `Tick` in the mods' slot (on the server after `time.Step`, at a player
  after `time.Frame`); a car's components over 10 000 operations a tick
  on average (over the last 64) skip ticks until it comes down; the "Scripts" window
  counts them per mod. With protocol v2's step 4 the server's part moves
  into its train's island.
- A car component's fields are written by its own class's mod without the
  permission `world` (commands of phase 1 on the server).
- `Component:Emit(name, …)` on the server: a word to its mod's code,
  `components.Emitted` with (the component, the name, the values) the next
  slot; only its class's mod emits, 16 values, 256 a tick a mod (an error
  past it); at a player an error.
- Replication as world objects' (§1.12), the record naming its car:
  `"Near"` by the car's place, `"Owner"` to the train's owners, `"Crew"`
  to its crew, `"Always"` to all. At a player the replica answers
  `car:Get`, with the fields marked `Replicated` only (decided: the rest
  stay on the server).
- Not kept in a saved game (decided: a mod makes what it needs again from
  `storage`; levels 1–3 are resolved again on loading, the instance's
  additions and removals are lost). Not yet: the engine's car components
  for mods (`Doors`, `Lights`, `Pantographs`, `Cargo`: stage 6, §1.14;
  `Brakes` not yet), level 3. (`Migrate`: **built 2026-12-19**, §6.4.)

### 1.14 Stage 6 as built (2026-12-18)

Lights, the object under the mouse, the engine's own car components read
only, and a debugger. The code: `mods/src/view_modules.cpp`
(`render.Light`, `input.ObjectUnderCursor`), `mods/src/object_modules.cpp`
(the engine's components of a car), `mods/src/world_modules.cpp` (a car's
frame), `mods/src/debugger.cpp` (the debugger), `mods/src/panel.cpp` (its
section in the "Scripts" window), `viewer/src/viewer_scene.cpp` (the
lights drawn), `viewer/src/mod_ui.cpp` (the mouse's ray),
`viewer/src/game_mods_world.cpp` and `server/src/session_mods.cpp` (a
car's state given to the mods), `server/src/session.cpp` (the console).
The tests: `openrts.mods` ("stage 6"). No network message changed.

**Lights** (§6.11):
- `render.Light(at, options)`: a point light without a shadow, drawn as the
  game's own lamps are (the cars' and the route's sphere lights). `at`: a
  world object, one of its components (its object), a car or a `Vector`.
- On an object its `Offset` turns with the object. On a car x is the car's
  right, y up, z its front: the heading from its neighbours' places, or the
  train's head and rear, kept level.
- Options: `Offset`, `Colour` (as `render.Line`'s), `Intensity` 0–16 (1),
  `Range` 0.1–200 m (10), `Enabled`, `Seconds` (gone by itself after so
  long). The handle reads and sets the same and has `Destroy()`.
- 64 at once a mod (a server's mod at a player: 32); one more is an error.
  A light goes with its object, its mod (unloaded or reloaded) and its
  `Seconds`.
- Not yet: materials in WGSL. ~~`render.MaterialParam`, `render.Target`,
  post effects~~: built 2026-12-18 (§1.16); ~~post effects in WGSL~~:
  built 2026-12-18 (§1.17). ~~`Visual:Node` and `Scale`~~: built
  2026-12-18 (§1.15).

**The object under the mouse** (§6.13): `input.ObjectUnderCursor()` gives
the mods' world object nearest the mouse's ray from the camera, within
1.5 m or 1.5 % of its distance (0.5–5000 m). It is nil when there is none
or the mouse is off the picture. Objects are found by their place, not by
their model's triangles.

**The engine's own components of a car** (§6.4; the coordinator's
decision of 2026-12-18):
- `car:Get("Doors")`, `"Lights"`, `"Pantographs"` and `"Cargo"`, by a name
  without case, give a frozen table of that moment, read only; `car:Has`
  says whether the car has it. The tables are in the types file:
  `EngineDoors`, `EngineLights`, `EnginePantographs`, `EngineCargo`.
- `Doors`: `Open`, `Right`, `Left`, `GroupsOpen`, and `Doors`, each
  `Name`, `Group`, `Open` (0–1).
- `Lights`: `Lit` by the light's number, `Shining`.
- `Pantographs`: `Wanted` and `Up`, 8 each.
- `Cargo`: `Loadable`, `LoadMass`, `MassLimit`, `FillPercent`, and
  `Loads`, each `Cargo`, `Mass`.
- Where they come from:
  - in single player, the car's own components and cargo in the game;
  - on the server, the looks it sends the players: which sides' doors are
    open, the pantographs, the lights; no per-door list and no cargo
    (refined in §1.15: its own registry first);
  - ~~at a player in a network game, nil for now~~: built 2026-12-18
    (§1.15), from what the server sends of the car's looks.
- Nothing new in the trains' logic: only what is already there. `Brakes`
  not yet.

**The debugger**:
- Breakpoints that do not stop the game: Luau's own (`lua_breakpoint`) in
  the mods' files. The mods are compiled with their lines and their locals'
  names (Luau's debug level 2).
- Each pass of a breakpoint counts and keeps the stack (12 frames, "file:
  line in function") and the innermost frame's locals (48, as text;
  `__tostring` is never called).
- At most 64. A line without code takes the next line that has some.
- Set from three places:
  - the "Scripts" window: in each mod's section a file, a line and «Поставить
    точку останова на эту строку»; each breakpoint with its passes, stack
    and locals, and «Снять точку останова»;
  - the server's console: `mod break <id> <file> <line>`, `mod unbreak <id>
    [<file> <line>]`, `mod breaks`. A remote console's `mod …` is still
    refused;
  - `ModHost::command`, one JSON5 request and answer for a tool:
    `{command: "status"}`, `"breakpoints"`, `"break"` (`mod`, `file`,
    `line`), `"unbreak"` and `"run"` (`mod`, `code`). The last three only
    where changes are allowed; a read-only caller gets `status` and
    `breakpoints`.
- In the game `GameMods::command` passes such a request to the player's
  mods, or to the server's with `side: "server"`.
- ~~Not yet: the MCP tool itself~~: built 2026-12-18 (§1.15). A
  breakpoint that pauses a mod (stepping) is not made: a paused mod on the
  server would hold the world's tick (the coordinator's decision of
  2026-12-18); maybe later, in single player only.

### 1.15 After stage 6 (built 2026-12-18)

Three parts after stage 6: the MCP tool, the engine's car components at a
player in a network game, and a model's nodes posed by a mod. The tests:
`openrts.mods` ("visual nodes", the barrier example both ways). No network
message changed.

**The MCP tool `mods`** (`editor/src/host.cpp`, one member of the editor's
bridge, `Bridge::mods`): the request of §1.14 (`command`: `status`,
`breakpoints`, `break`, `unbreak`, `run`; `side`, `mod`, `file`, `line`,
`code`) passed to `GameMods::command`. A read-only endpoint gets `status`
and `breakpoints` only. The game's only MCP endpoint is the editor's
(`--editor --mcp-port`); the player's mods run there while it plays.

**The engine's components at a player in a network game** (the
coordinator's decision of 2026-12-18: from what the server sends of the
car's looks; nothing new in the trains' logic):
- A network game's cars are the server's by their lasting numbers
  (`WagonId`, §4.2): `trains.All()`, `car.Id`, `train:Cars()` at a player
  give the server's trains and numbers from the trains' structures it
  sends; their places are those of the local trains of the same cars.
- `Doors`: the doors of the car's model with the sides the server says are
  open; `Lights`: the car's lights by its file, lit as sent;
  `Pantographs`: an electric engine's only (a diesel's or a car's are nil
  on both sides), wanted and up as sent. No cargo there.
- A train the player drives or helps on is `Kind` `"player"` and its head
  car is his `Seat`, also while the server runs it.
- On the server the car numbers are the lasting ones too (they were the
  server's registry ids before). It reads its own registry first (the
  doors' sides, the pantographs, the lights it runs), then the looks a
  player sends over them; a light list by the car's file, all out, when it
  has none yet. A per-door list stays the player's (the server reads no
  models).

**A model's nodes** (§6.11; `mods/src/view_modules.cpp`,
`viewer/src/mod_objects_view.cpp`, `viewer/src/train_view.cpp`):
- `obj.Visual:Node(name)` and `car.Visual:Node(name)` (the player's only)
  give a `VisualNode` handle for the model's node (matrix) of that name,
  any case; the same handle each time for a name. A name the model has not
  poses nothing.
- Its fields: `Offset` (metres in the node's axes, within 1000), `Rotation`
  (degrees about x, y, z), `Scale` (0–100 each), `Visible` (false hides the
  node's own parts, its children still show), `Animation` (0–1 of the
  node's own animation in the shape, nil its rest pose), `Name`; `Reset()`
  gives the node back to its shape.
- Applied after the node's own matrix (and its animation's pose): it turns
  about the node's own pivot, so a barrier's arm swings at its hinge. The
  game's own poses of a car (wheels, bogies, doors, pantographs) come
  first, a mod's after them.
- `car.Visual` has `Node` only: a car is drawn where the game puts it.
  `obj.Visual.Scale` (the whole model) was there since stage 4.
- 1024 posed nodes at once a mod (a server's mod at a player: 512); one
  more is an error. A node goes with its object or car, its mod and
  `Reset()`. Never sent, never saved.
- The barrier example swings the whole model, or with the setting `arm`
  only that node of a barrier with its post.

### 1.16 Drawing for mods (built 2026-12-18)

The renderer's own for mods, the part without shaders of their own (the
plan of 2026-12-14, `scripting.md`, "Drawing for mods"): an object's or a
car's colours, the picture's colour, and images drawn by code. Nothing
heavy: no extra pass of the scene. The tests: `openrts.mods` ("render
mods", "targets"). No network message changed.

**`render.MaterialParam(target, name, value)`**: an object's (or a
component's) or a car's colours at this player.
- `"Colour"` multiplies its picture (0–16 each; a number is its grey),
  `"Emission"` adds light (0–64 each, linear); `nil` gives it back.
- Several mods on one: colours multiplied, emissions added.
- 64 objects and cars at once a mod (a server's mod: 32).
- Drawn by both renderers: the slot travels in the instance's flags, the
  colours in the frame's uniform (64 slots a frame).

**`render.PostEffect(kind, options)`**: the picture's colour after the
tone curve, in that pass's own shader.
- `"Grade"`: `Saturation` 0–2, `Contrast` 0.5–2, `Brightness` 0–4 (the
  exposure), `Tint` 0–2.
- `"Vignette"`: `Strength` 0–1, `Radius` 0.2–1.5, `Colour`.
- The handle reads and sets them, with `Enabled`, `Kind`, `Destroy()`.
- Grades multiply; the strongest vignette shows. 4 a mod.
- Only from mods the player installed: a server's mod gets an error.
- The player's setting «Постэффекты модов: цвет и виньетка» (General, on
  by default) turns them off.
- The frame drawn through the tone curve only (`--hdr` or the new
  renderer). Measured 2026-12-18 at 1280 × 720 without DLSS, TAA and
  TAAU: the tone pass 0.014 ms without, 0.018 ms with a grade and a
  vignette.

**`render.Target(name, { Size, Rate })`**: an image of the mod's own.
- 512 × 512 by default, 2048 px each way at most; 8 a mod (a server's
  mod: 4).
- `target:Draw(function(surface) ... end)` draws it with the train
  displays' canvas (`train-displays.md`, "The canvas"): `SetDrawColor`,
  `DrawRect`, `DrawText`, `DrawTexturedRectRotated`, `SetScissor`... and
  `Clear(colour)`. Images come from the mod's `client/` folder.
- The drawing is kept until drawn anew; 1024 commands a drawing.
- `target:ShowOn(car or object, "screen.ace")` shows it over that image
  of the model (a car's and its cab's), 16 places a target. `Hide(...)`
  takes it off; `Destroy()` ends it.
- Redrawn at most `Rate` times a second while shown; a drawing changed is
  shown at once.
- `Document:Draw` and `Screen:Draw` draw over a document the same way.
- **Planned (put off 2026-12-18): a scene's camera into a target** (a
  rear-view camera, a station's CCTV). It needs a second view of the scene
  in the frame, as a headset's eye; the frame it is drawn in costs about
  twice as much. The conditions if it is built:
  - the player's choice, off by default;
  - 512 × 512 at most, 10 times a second at most;
  - no effects of its own: the sun's shadows and the lamps' clusters are
    the main view's, no AA, no post effects.

### 1.17 Mods' shaders: passes over the picture (built 2026-12-18)

The accepted plan of 2026-12-18 (items 1–5) for post effects: a mod's own
WGSL pass over the picture. Materials' shaders are not built yet (below).
The tests: `openrts.mods` ("shader check", "shader guard", "post
shaders"). No network message changed: a server's mods' shaders come in
their client parts' bundle as any other file.

**`render.PostEffect("Shader", { Shader = "shaders/x.wgsl", Params = {...} })`**:
a full-screen pass of the mod's own, after the tone curve and before the
panels.
- The file (in the mod's `client/` or `shared/`) is only the body of
  `fn mod_shade(in: ModInput) -> vec4<f32>`. The game writes the rest:
  the bindings, the inputs, the vertex shader.
- `in.uv` (0–1, (0, 0) the top left), `in.pixel` (the pixel's centre),
  `in.size` (pixels), `in.time` (seconds), `in.params[0..3]`.
- `Params`: up to 4 numbers or vectors, each one `vec4<f32>`, within a
  million.
- `picture(uv)` reads the picture so far (after the tone curve and the
  passes before). The body returns the colour, 0–1; its alpha is ignored.
- The handle: `Kind` ("Shader"), `Shader`, `Params` (set any time),
  `Enabled`, `Error` (nil, or why it is not drawn), `Destroy()`.
- Limits: 4 passes a mod at once (a server's mod too), 16 shader files a
  mod, 16 passes a frame in all. The player's mods' come first, in their
  order, then the server's.

```wgsl
// shaders/sepia.wgsl, Params = { 0.9 }
let c = picture(in.uv).rgb;
let g = dot(c, vec3<f32>(0.299, 0.587, 0.114));
return vec4<f32>(mix(c, vec3<f32>(g * 1.07, g * 0.74, g * 0.43), in.params[0].x), 1.0);
```

**Checked when loaded**, before anything reaches the GPU:
- 64 KB at most.
- No `@` (the bindings and attributes are the game's) and no `var<...>`
  (only the function's own variables).
- No `struct`, `fn`, `ptr`, `override`, `enable`, `requires`,
  `diagnostic`, `alias`. No storage, atomics, workgroup memory, barriers,
  `textureStore` or `discard`.
- Loops only as `for (var i = A; i < B; i++)` (also `<=`, `i += 1`,
  `i = i + 1`): whole numbers, at most 64 times, the counter not changed
  or pointed at inside. `loop` and `while` are refused.
- At most 16 texture reads and 4096 expressions a pixel, the loops'
  times counted.
- Then the GPU's own check (naga), as its pipeline is made off the
  frame's thread.
- A failure gives its line and reason in the mod's journal (the «Скрипты»
  window), in the log and in the handle's `Error`. The mod runs on; the
  picture is drawn without that pass.

**The player's settings** (General):
- «Шейдеры модов: свои проходы по картинке»: the player's own mods'
  shaders, off by default.
- «Шейдеры из модов сервера»: a server's mods' shaders, off by default.
  While it is off they are not loaded (a line in the log says so).
- A server's shader keeps its first hash for the session: a changed text
  under the same path is refused.

**Against a GPU hang**:
- Before a new shader's first frame, its hash and its mod are written to
  `<user data>/mods/shader_marker.txt`. After 300 frames, or at a normal
  end, the line is taken out.
- A crash or a lost GPU (the game's exit code 11) leaves the line. At the
  next start the hash goes into `shader_blocklist.txt` beside it: that
  shader is not drawn, and a box names the mod to the player. Taking its
  line out of the blocklist turns it on again.
- Each pass is timed by the GPU's timestamps (where the GPU has them).
  Over 2 ms for 30 frames in a row, it is off until the game starts
  again; the mod's journal and the log say so.
- The log gets each pass's average time a frame every 600 frames.
  `OPENRTS_MOD_SHADER_MS` changes the 2 ms (for checks).
- Not drawn in a headset, with HDR output or in the editor's material
  view.

Measured 2026-12-18 at 1280 × 720 without DLSS, TAA and TAAU: a sepia
with 5 reads a pixel takes 0.010–0.015 ms of the GPU a frame.

**Not yet: materials' shaders** (a mod's `mod_shade` for a model's
material slot, plan item 1). They need the model renderers' pipelines
made per mod shader, in both renderers and every variant (shadows,
alpha, MSAA).

Decided 2026-12-18: materials' shaders wait until the reflection is
finished (methods, events, versions). They will come as an API of their
own for materials, not as a post pass: it fits the PBR materials
(`pbr-materials.md`), the shadows and the renderers' variants, and is
made so that later changes of the renderer don't break mods' shaders.

**HDR output (a limit for now).** With HDR output mods' passes are not
drawn: they take the picture after the tone mapping, as it goes to an
ordinary display. Later, decided 2026-12-18: two kinds of passes, before the tone
mapping (linear HDR, the scene's colour space and format stated) and
after it (the display's picture), each with its input's colour space and
format named in the API.

### 1.18 A car's data from Luau (built 2026-12-19)

What a car's `.eng` / `.wag` gives every car of that file can be read and
set for one car alone from Luau: a train appears, and a mod sets what its
rule says. The reference is `api/trains.md`, "A car's data"; the example
`sdk/mods/examples/car_tuning`.

- **One description.** The car's definition (`formats::WagonDefinition`
  and its `EngineDefinition`) is described with the reflection as the
  types `CarData` and `EngineData` (`simulation/car_data.hpp`; with them
  `CouplingData`, `FrictionData`, `BrakeData`, `LightData`,
  `LightStateData`, `LineVoltageData`). `components.Describe("CarData")`
  lists the fields with units and ranges. The consist editor is to edit a
  car by the same description. The fields have no labels yet: they and
  their Russian come with the editor.
- **Two kinds of fields.** *On the fly*: the mass, the wheel radius, the
  couplers' numbers, the resistance, the adhesion, the draft gear, the
  derailment limits, the brake forces, rates and pressures, the loaded and
  empty masses, a locomotive's power, forces, speed, current, sanding,
  reservoir and compressor numbers, its line current limits. The
  simulation reads them from the car's definition at every step. *Only as
  the car is made* (`Spawn` in the description): the names, the kind, the
  shape, the size, the axles, the frame springs, the brake equipment's
  kind, the shoes, the distributor, the sounds, the interior, the lights,
  the cables, a locomotive's kind, notches, pantographs and line voltages:
  the simulation and the players' games build things from them once.
  *The engine's own* (`internal`): the legacy DLL's and the train plugin's
  names, the cab and its files: not shown to mods at all.
- **The car's own copy.** `car:SetData(path, value)` is a command of the
  server (the permission `cardata`, phase 1). The car's first value makes
  it a copy of its file's definition (`simulation::CarDataStore`, by its
  `WagonId`); its train is pointed at the copy and reads it from its next
  step; the file's definition, shared by the other cars, is never written.
  `car:ResetData` gives the file's values back. No formula of the trains'
  physics changed: only where a car's values are read from.
- **Rights** (2026-12-19). A permission of its own, `cardata`, and the
  server's side. A car's data is the world's rule for the car, not a
  control of its crew's: `cardata` gives no control of any train, and
  `trains` does not give it (a mod that drives trains cannot make them
  lighter). The train's control rights (§3.4) are not asked for: the rule
  holds for a player's train as well. Reading (`GetData`) needs nothing.
- **Every value is checked** before it is written, with the reason told:
  its type (a number, a text, yes/no, one of a choice's names), a number
  finite (no NaN, no infinity) and within the field's least and most
  (masses, forces, pressures and volumes are never negative; a mass is at
  least 1 kg), a list's item there (`Couplings.3` of a car's two couplers
  is refused). In Luau the call raises at once (`CarData.Mass: 1 or more
  expected, 0 given`); the server checks again as it sets the value (a
  saved placement's line, a draft), and its refusal says the same.
- **Who set what.** Each set field keeps the mod that set it (none: a
  saved placement). The car's inspector (F5, a right click on a car)
  shows a table when the car has any: the field, its value in the file,
  the value in force, who set it. It goes to the players with the values.
- **When: before the train is built, `trains.Spawning`** (2026-12-19).
  The server and single player make a train ready the same way, in one
  function both call (`mods::spawn_train`, `mods/train_spawn.hpp`): each
  car gets what its placement kept, the mods have their say, the train
  is built, and if it does not build as the mods changed it, it is built
  again without their changes. The server calls it from `add_train` once
  the cars have their numbers, single player as it makes a train (the
  start train, a train put by Track control, an activity's, a saved
  game's); a test puts one mod and one draft through both and compares
  the trains (`tests/train_spawn_test.cpp`).
  The handler gets the train's draft: `Number`, `Name`, `Kind`, `Cars`;
  a draft's car has `Index`, `Id` (its `WagonId` to be), `File`,
  `Flipped`, and `GetData`, `SetData`, `ResetData` that work **at once**
  (no command: there is no train yet) and take `Spawn` fields too (a
  car's length, its model, its brake equipment). The mods are called in
  the load order, each seeing what the ones before set. A wrong value is
  refused at the write with its reason (the call raises; `pcall` it to go
  on), and the train is built without that value. Then the server checks
  the draft by building it: a train that does not build as changed (it
  no longer fits its place, it runs into another train) is built again
  **without the mods' changes**, and the journal says so; a train that
  does not build from its files either is refused as before. The draft
  lives only inside the event: its cars kept for later raise.
- **When: as it appears, `trains.Added`.** Kept as it was: it comes at
  the mods' slot, before the tick's world steps: for a train put by a
  player or a dispatcher (network messages are handled before the slot)
  the values set in the handler are there before its first step. A train
  the server made during its own step may have made one step with its
  file's values. `Spawn` fields are refused there: the train is built.
- **Saved.** A placement keeps what is set with the car (`data` line,
  `placements.md`); a train put from it gets it back before it is built.
  Single player does not keep them across a restart: the mod sets them
  again when the train appears.
- **Single player** (2026-12-19). `trains.Spawning` fires there too, for
  every train the game makes. For that the game's server-side mods start
  before the first train is made (while the route loads), not at the
  first frame; the players' side still starts at the first frame. What
  differs from the server, by how the game works: a train is checked by
  building it; whether it fits its place is checked only where the place
  is known as the train is made (a train put by Track control), since
  the start train and an activity's trains are placed afterwards. A
  preview of a train to be put does not ask the mods. In a network game
  the server asks; the player's game builds from the files and takes the
  server's values (below).
- **At the players** (2026-12-19). What is set travels on the car as the
  engine's component `CarDataSet` (the values and who set them) through
  the components' own path (the changed fields only, §6.4), to every
  player. `car:GetData` in a player's mod reads the server's values. The
  player's game sets the same values on its own copy of the train
  (`GameModWorld::server_car_data`, by the car's `WagonId`), `Spawn`
  fields too: a train his computer computes (he drives it and the server
  lets his game run it) runs on the same numbers as the server's, and
  the car's inspector shows them. **A player who joins later** gets every
  car's whole set with the world's objects, as any component new to him;
  a train that comes into his game later gets its values as soon as it is
  on the track there (checked in `openrts.mods` and
  `openrts.game_car_data`). A server with no mods' parts for the players
  sends them all the same. The game's picture and sounds do not use them.
- **Where it works.** In the trains the server computes (the default), in
  the trains a player's game computes in a network game, and in single
  player. A locomotive run by a legacy DLL computes its traction and
  devices from its own files: `Engine.` values do not reach it (the DLL
  is not touched); the car's mass does, and so do the wagons' values.
- **With the experimental pneumatics of parts** (off by default) a car
  that gets its own data keeps the train's air scheme as it is: the
  scheme knows the car by its identity, not by its definition's address
  (2026-12-19). A brake held at that moment stays as it was (checked in
  `openrts.car_data` against a train left alone, at once and 20 s later:
  the pipe, the cylinders, the ЗР, the РК, the 483's inner chambers and
  pistons). What the scheme takes from the description only when it is
  built (the car's length, a locomotive's main reservoir volume) are
  `Spawn` fields; another kind of distributor has the scheme built again
  around that car.

### 1.19 Native modules (built 2026-12-19)

A mod's own DLL that its Luau code loads, as Garry's Mod's binary modules
are: `require("@native/mylib")`. The DLL may hold anything, for example a
RISC-V emulator: for the API it is an ordinary DLL.

**A native module is a program with full access to the computer**: the
files, the network, everything the player can do himself. openRTS does
not check what it does and cannot stop it: a module that hangs hangs the
game, one that crashes crashes it. So the rules are Garry's Mod's: the
person puts the DLL on his own computer himself, and a server never sends
one.

- **The files.**
  - `mod.json5`: `native: ["mylib"]` names the modules the mod may load,
    and `permissions` has `"native"` (shown as «нативные модули (DLL):
    собственные программы мода с полным доступом к этому компьютеру»). A
    manifest that names a module without the permission is refused; the
    id `native` is taken.
  - The file: `<mod>/native/server/mylib.win64.dll` for the server's
    side, `<mod>/native/client/mylib.win64.dll` for the player's
    (`.linux64.so` on Linux later). The same DLL may lie in both.
  - In Luau: `local mylib = require("@native/mylib")`: the value the
    module's `open` gave (a table of functions). It raises with the
    reason when the module may not load; `pcall` it to go on without.
- **What lets a module load: all of it.**
  1. The mod is in `MODS_OPENRTS`, put there by hand: the player for his
     side, the admin on the server. A mod from a pack is refused.
  2. **Nothing a server sent is ever loaded as a program.** The players'
     part of a mod is made without `native/` and without any file that
     begins as a program does (a Windows DLL or EXE, an ELF, a Mach-O);
     a part that came with one all the same is refused whole ("The
     server's mod … is left out: its part holds a program"). A server's
     mod whose client side needs a native module looks for it only in
     the player's own `MODS_OPENRTS/<mod id>/native/client/`; when it is
     not there, the client side says plainly «нужен нативный модуль
     mylib: с сервера он не скачивается никогда; установите мод … с
     этим модулем сами» and goes on without it (or does not load, if it does not
     `pcall` the `require`).
  3. The setting **"Mods' native modules"** («Нативные модули модов») is
     on. It is off by default. The game: the "Scripts" window. A
     dedicated server: the key `--native-modules`, the start form's
     checkbox, the console's `mod native on|off`.
  4. **This very file is confirmed by its SHA-256.** The game: the
     "Scripts" window lists every module the mods name, with its file,
     its hash and its state; "Confirm this file…" asks once more with
     the warning above, then remembers the hash. A dedicated server: the
     console's `mod native allow <sha256>` and the window's button, which
     add the hash to `<data>/server/native_modules.txt` (read at every
     start), or the key `--native-module <sha256>` (each key one, for
     that run). A rebuilt DLL is another file: it is
     confirmed again.
- **A file that is no library.** Before the system is asked to load it,
  the loader looks at the file itself: the headers of a library of this
  platform (on Windows: MZ and PE, a 64-bit image of this processor, a
  DLL and not a program), and that every section's bytes are in the file
  (a copy or a download broken off is "the file is cut short"). Such a
  file is refused with that reason and is never copied or loaded. A file
  that passes and that the system still cannot load (damaged inside, a
  DLL it needs is missing) gives the system's error code in the mod's
  error: the load runs with the system's own error windows turned off
  for it, so no "Bad Image" window waits on the screen. The copy is
  written whole and closed before it is loaded.
- **What the player and the admin see.** The "Scripts" window and the
  server's "Mods" tab and `mods` (`mod native`) list each module: the mod,
  the name, the file, the SHA-256, and its state: loaded; confirmed, not
  loaded; not confirmed; natives off; not there; refused, with the
  reason. A module the mod has for the other side only (no file on this
  one) is not a line of this side's list until the mod asks for it; a
  server's mod's module is always listed, so the player sees what to
  install.
- **The DLL does not link Luau.** Its only export is
  `const DtreLuauModule* dtre_luau_module(uint32_t host_api_version)`,
  which gives `{size, api_version, open(host, state), close(state)}`.
  `open` gets the host's table of C functions, versioned as the train
  plugins' is (`include/openrts/plugin/train_plugin.h`): every struct
  begins with its size and grows only at its end, so a module built
  against an older header keeps working, and a module of a newer API is
  refused with a plain line. The table (`sdk/native/openrts_luau.h`,
  header-only, pure C):
  - values on a stack: nil, booleans, numbers, strings, `Vector`,
    buffers, tables (fields, indices, any key, a walk), functions;
  - C functions given to Luau (`push_function`), with a pointer of the
    module's own;
  - the module's own objects (`push_userdata`): a type with a name
    (`typeof` gives it) and a finalizer, a table of methods
    (`object:Method()`);
  - errors: a function raises a Luau error by `return host->error(...)`;
    no host function unwinds through the DLL, each gives 0 and
    `last_error()` says why;
  - calling Luau functions (`call`), keeping values between calls
    (`ref`, `push_ref`, `unref`);
  - **the reflection, by the same doors as Luau**: `import("trains")` is
    the mod's `require("@openrts/trains")`; `get_member`, `set_member`,
    `call_method` read a described field, set it, call a described
    method or connect an event, with the same permissions, sides, phases
    and command policies as from Luau. A native module gets nothing a
    Luau mod could not get through the API (outside the API it can do
    anything, being a program);
  - the journal (`log`), the game's time (`time`), a real clock
    (`clock`), the folder the module is installed in (`folder`).
- **Time.** A native call is not interrupted and counts no operations
  (the deterministic budget counts Luau's code only). Its time is
  measured: a call that ran past the mod's real time watchdog (5 s) has
  the mod paused when it returns, and its processor time counts in the
  mod's load like any other. That is all openRTS can do: **a native
  module can hang or crash the game.**
- **Hot reload.** The DLL is loaded from a copy
  (`<temporary folder>/openrts-native/<process>/`), so the mod's own
  file stays free to be rebuilt while the game runs. A reload of the mod
  loads the new file (confirmed again when its bytes changed), then
  closes the old one: its objects are finalized, its `close` is called,
  the library is unloaded and its copy removed. A function of a closed
  module still held somewhere raises "native module … is closed". Copies
  of games that ended are swept at the next start (a game still
  running keeps its folder).
- **Unloading.** When the mod is closed or reloaded; turning the setting
  off loads no new module and leaves a loaded one until its mod reloads.
- **The SDK.** `sdk/native/openrts_luau.h`; the example
  `sdk/native/examples/hello` (pure C, its own `CMakeLists.txt`, a mod
  around it in `mod/`): strings, tables, an object with methods and a
  finalizer, a kept Luau function called back, `components.Describe`
  from C, a function connected to `time.Step`. It is built with the
  tests, and `tests/native_module_test.cpp` loads it through the mods
  host: its functions; the refusals (natives off, the file not
  confirmed, another file confirmed, no permission, not named, a mod
  from a pack, no file, a server's part with and without the player's
  own copy); the broken files, with the system's error windows left on
  (a text file, an empty one, a DLL cut in half and cut to its headers,
  an EXE, another processor's DLL, a DLL damaged inside); the players' part without programs;
  the reload from the copy; the time of a native call.
- **In the code.** `mods/src/native_modules.cpp` (the table, the rules,
  the life of a module), `ModHost::set_native`, `native_modules()`
  (`mods/host.hpp`), `mods/bundle.hpp` (`program_bytes`,
  `executable_in`), `core/sha256.hpp`.

### 1.20 A module out of the process (plan 2026-12-19, not built)

The same DLL run in a process of its own, `openrts-native-host.exe`,
beside the game, with the calls passed through queues in shared memory.
The mod chooses: `native: [{ name: "mylib", process: "own" }]`; the
default stays in the game's process, as §1.19.

What it is for, in a line each: emulation of a real on-board computer's
architecture; an own КЛУБ, САУТ or МПСУ; physical desks over USB;
third-party physics libraries; external dispatcher programs; other
programming languages.

- **The transport.** Two single-producer single-consumer queues in a
  shared memory block for each module (the game → the module, the
  module → the game), with an event to wake the other side. The module's
  DLL is the same file with the same export: the host process gives it
  the same table, whose functions are messages to the game instead of
  direct calls.
- **Calls.** A call from Luau may be **synchronous** (the game waits for
  the answer, under a timeout), **asynchronous** (the call returns at
  once; the answer comes as an event at the mod's next slot) or
  **batched** (many small calls and their answers in one message a
  tick, which is what a device emulator stepping with the train wants).
  The module's calls back into the API are batched the same way and run
  in the game at the mod's slot, with the mod's rights.
- **The protocol's version.** The two processes say their protocol
  version and the table's API version as they connect; a mismatch is a
  plain refusal, not a guess. The messages are length-prefixed and
  versioned by appending, as the table's structs are.
- **Timeouts, reconnection, state.** A synchronous call past its timeout
  fails with an error in Luau and the module is marked not answering; a
  process that died is started again (a few times, then the mod is
  paused with the reason). So that a restart is not a loss, the module
  may hand its state to the game (`save` → bytes, kept by the host) and
  gets it back in the new process (`load`), as a mod's `MOD.Save` /
  `MOD.Load` do on a reload.
- **Limits.** Memory and processor time of the module's process are
  limited by a Job Object on Windows (cgroups on Linux), with the
  numbers in the mod's settings as the admin or player allows; over the
  limit the process is ended and the mod told.
- **Files, devices, the network.** A policy for each module, shown to
  the player with the permission: which folders it may read and write,
  whether it may open devices (USB, serial ports) and the network. The
  policy is applied as far as the system lets a process be restricted,
  and is told honestly where it is only a declaration.
- **What it protects from, honestly.** A separate process keeps the game
  alive through most crashes and hangs of a DLL, and lets its memory and
  time be limited. **It is not a sandbox.** A Job Object alone is no
  security boundary: the module's process still runs as the player, with
  his files and his network. A real sandbox needs much more (a
  restricted token, an app container, a filtered system call surface,
  and its own review). So a module out of the process is installed
  **only by hand** too: downloading it from a server is not opened by
  this stage.
- Compiled code that could come from a server is another idea
  (§12.1, a sandbox the game owns).

### 1.21 Models with bones: `anim` (built 2026-12-31)

A world object whose model has bones (a glTF with a skin) is moved by an
**animation graph**, a file `*.animgraph.json5`: states, transitions, blends,
layers (`animation.md`). The game plays it; the mod sets its parameters,
pulls its triggers, hears its events. The tests: `openrts.mods` ("anim",
"water_crane").

- **With no script**: a graph beside the model under its name (`crane.glb`,
  `crane.animgraph.json5`) is played by itself, with its parameters'
  defaults; with no graph the model's first clip.
- **`anim.Of(object, { Graph, Seed })`** gives the object's `Animator`, on
  the player's side only (on the server an error). `Graph`: a file in the
  mod's `client/` or `shared/`; none: the one beside the model. `Seed`: what
  differs one from another by chance; none: the object's id. One an object,
  whoever asks: a second mod gets the same handle, unless it wants another
  graph (an error).
- `Set(name, number or boolean)`, `Get(name)`, `Fire(trigger)`: at once, as
  the object's `Visual`. A name the graph does not have is an error that
  lists those it has. Before the model is read nothing is known yet: any name
  is taken, a wrong one goes to the log.
- `State(machine?)`: the state a machine is in (`"arm"`; one inside another:
  `"arm/out"`), as the last frame had it.
- `On(event, handler)`: an event of a clip or of the graph (`enter`, `exit`),
  told in the client's frame after the one that drew it; at most 64 of one
  object a frame.
- `Ready`, `Error`, `Clips`, `Parameters`, `Object`, `Destroy()`,
  `IsValid()`. The animator goes with its object and with its mod.
- 256 objects at once a mod (a server's mod: 128). No permission: it is the
  player's own view and nothing of it is sent.
- **Nothing is replicated by it.** What all players must see alike is a
  field of the object's component (`Replicated`), and `FieldChanged` sets
  the parameter: the example does so.
- Its time goes on out of view too, so its events come; the bones are not
  worked out then.
- `Visual`'s offset, turn and scale work on such a model; `Visual:Node` does
  not (its joints are the graph's), nor do screens over its images.
- The graph's file is read again as it changes, without a reload of the mod.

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
- **A mod sees its own changes at once** (decided 2026-12-19, not built
  yet). After `obj.Name = "x"` or `time.SetSpeed(10)`, the same mod reads
  `"x"` and `10` in the same tick: the snapshot with its own pending
  commands laid over it. Other mods still read the plain snapshot, so the
  order and the same result on any number of threads (§2.5) stay as they
  are. If the command is refused, the value is back to the true one in the
  next tick and `Finished` says why. Which commands count *(proposed)*:
  those that set a value outright — fields, names and notes, time, pace,
  pause, weather. Not those with a process behind them: a switch's throw,
  a route, a coupling, a train's motion, a new object (`world.Create`
  keeps giving a `Command<Object>`).
- **No direct write into the simulation's state.** Every change is a
  command:
  - a method that changes something gives back a `Command` (§4.5):
    `train:Go()`, `switch:Throw(1)`, `track.QueueSegment(…)`,
    `world.Create(…)`, `time.SetSpeed(2)`;
  - writing a field through a handle in the mods' slot (`obj.Name = "x"`,
    `comp.Open = true`) queues a "set field" command, applied in phase 1 of
    the same tick; until then other mods reading it get the snapshot's
    value, the mod that wrote it its own (above). To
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
  the crew with the car's state. Built 2026-12-18 (§1.13): where the game
  steps the car; on the server with step 4.

### 3.8 The editor

Stage 4: a mod's components are in the editor's "Add component" and its
inspector, with their labels and units, their fields checked by the same
description (`editor.md`, 3.1, **exists** for the engine's components). The
editor's MCP tools (`object_set` …, **exists**) set a mod component's fields
the same way.

**The catalog of components** *(planned 2026-12-19, after the reflection)*:
the editor's "Assets" window lists the component classes the loaded mods
registered (`components/`) beside the engine's: each with its model, its
category and its fields edited through the reflection, so a mod's object (a
kiosk, a barrier, a sign) is placed on the map with the mouse like a static
model.

### 3.9 Events, not polling: the activity of objects (planned 2026-12-19)

What costs is not how many objects a route has but how many of them work
every tick. A kiosk does nothing 99 % of the time; a mod that asks every
object "anything new?" every frame makes the whole server slow (a mod of
another game with a whole metro asking every tick is the example to avoid).
So the API is built for events, and the docs and the examples teach them
first:

- **Events by default.** A component without `Tick` takes no part in the
  update loop at all: it lives on events (its fields changed, a player came
  near or left, a train arrived, a switch was thrown, a timer), and each
  thing a mod would otherwise poll has an event. `Tick` is the exception,
  asked for in the class.
- **Activity classes**, set in the class (`COMPONENT.Activity`), each a
  setting a server may tighten: `"always"` (every tick: rare, costly),
  `"periodic"` (every N seconds), `"event"` (the default: events and
  timers only), `"near"` (ticks only while a player is within its radius;
  events still come).
- **The server's and the client's activity apart.** Nobody near stops only
  what is drawn and heard on the clients; the server's economy, automation
  and infrastructure (a station's automation, an industry, a crossing) go on
  with no player in the world.
- **Unloading**, only when the class allows it (`COMPONENT.Unload = "far"`):
  with no player near, the object's state is saved (its `Fields`, its
  timers with the time left, its lasting id) and the object leaves the VM;
  it is restored when a player comes near (`OnLoad`), with the time its
  timers waited counted. The server's side unloads only objects whose
  activity does not need the world (a kiosk, not an industry).
- **Hysteresis** of the radii: an object loads within R and unloads only
  beyond R plus a margin (by default 20 %, at least 100 m), so an object at
  the edge is not made again and again.
- **The cost in sight.** The "Scripts" window and the server's window list
  the components by their time a tick and the number awake; a class whose
  `Tick` runs often and changes nothing gets one line in the journal ("Tick
  ran 600 times and changed nothing: use events"). The examples have no
  polling.
- **One VM of the world per side stays.** Splitting the world into regions
  with their own VMs waits until profiling shows one VM is too slow; then
  large regions (some 4×4 MSTS tiles), objects crossing them by
  `OnSave`/`OnLoad` as cars cross trains (`net-protocol-v2.md`, step 4).
  Heavy mods first get their own VM as parallel mods (same place).
- **What is there already, and the next small step** (2026-12-19). The
  described events (§6.4, `t.event`) cost nothing while nobody listens: a
  thing's event is made when a mod first asks for it. A field's change is
  an event already (`FieldChanged`, `Object.Changed`). Next: "a player came
  near / went away" for an object (`Object.PlayerNear`, `PlayerFar`, the
  player's handle with them), fired from the relevance code that already
  decides what a player is sent (`Near` and its radius with the margin
  above), so a mod never measures distances itself. Not built.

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
  hides such fields from Luau (`CarDoor::index` is the shape's door order):
  the `Meta` flag `internal`, **built 2026-12-19** (§6.4).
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
- **Built 2026-12-18** (`mods/src/handles.cpp`): (1) `GetTable`, (2) `Id`,
  (3) the declared fields, (4) the own table; one handle per object in each
  state (a weak cache). The handle's `__index` is C, by measurement:
  1000 handles read 100 times (`Range` and `Id`), 12.5–12.9 ms, about
  63 ns a read with the field's place cached; an `__index` written in Luau
  costs about 33 ns a call before it does anything (a plain table behind
  it), so C stays. A handle's own table is per mod: two mods' variables on
  the same object never meet.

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
no double vector of its own, so `Vector` is a userdata (chosen at stage 1
by measurement, 2026-12-18, `openrts_mods_test --bench`: 200 000 rounds of
`+`, `*`, `X + Y + Z` and `Length()` take 29–30 ms as a userdata and
74–79 ms as a table with a metatable; reading `X`, `Y`, `Z` a million times
60–65 ms against 25 ms; `Unpack()` a million times 57 ms against 90 ms.
Making and adding vectors is the common work, so the userdata). It is an
immutable value:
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
written and the next handler is called; the connection stays. **built 2026-12-18**
(`mods/src/library.cpp`); a connection belongs to the mod that made it and
goes with it.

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
**built 2026-12-18**: the table is read only; `Result` comes with the commands that
make something (stage 2).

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
| `SERVER`, `CLIENT` | `boolean` | both | **built 2026-12-18** |
| `IsValid(value)` | `(any) -> boolean` | both | **built 2026-12-18** |
| `MOD` | `ModInfo` | both | **built 2026-12-18** |
| `Vector`, `Location` | constructors and types (§4.3) | both | **built 2026-12-18** |
| `tr(key)`, `trf(key, …)` | `(string) -> string` | both | **built 2026-12-18** |
| `component(name)` | `(string) -> ComponentClass` | both | planned |
| `COMPONENT` | `ComponentClass` | both, in `components/` files | planned |
| `print(…)` | writes `util.Log.Info` | both | **built 2026-12-18** |
| `require(path)` | engine modules, the mod's and its dependencies' files | both | **built 2026-12-18** (§1.4) |

`MOD` (**built 2026-12-18**; `Save` and `Load` are kept for the hot reload, which waits):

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
`storage`, `render`, `ui`, `sound`, `input`, `anim`. There is no `scene` module in
Luau: the C++ module `scene` (**exists**, `include/openrts/scene/`) holds the
objects `world` hands out.

### 6.1 `util` (both; stage 1)

| Member | Signature | Side | Phase | Status |
|---|---|---|---|---|
| `After` | `(seconds: number, handler: () -> ()) -> Timer` | both | own | **built 2026-12-18** |
| `Every` | `(seconds: number, handler: () -> ()) -> Timer` | both | own | **built 2026-12-18** |
| `Timer:Cancel()`, `Timer.Active` | | both | own | **built 2026-12-18** |
| `Log.Info`, `Log.Warn`, `Log.Error` | `(...any) -> ()` | both | own | **built 2026-12-18** |
| `Debug` | `(name: string, value: any) -> ()` | both | own | **built 2026-12-18** (the "Scripts" window) |
| `Json5.Encode` | `(value: any, options: { Json: boolean?, Indent: boolean? }?) -> string` | both | read | **built 2026-12-18** |
| `Json5.Decode` | `(text: string) -> any` | both | read | **built 2026-12-18** |
| `Units.KmhToMs`, `MsToKmh`, `AtmToMPa`, `MPaToAtm` | `(number) -> number` | both | read | **built 2026-12-18** (1 atm = 0.0980665 MPa, kgf/cm²) |
| `ApiVersion` | `string`: the game's API version, `"1.0"` | both | read | **built 2026-12-18** |
| `SharedRandom` | `(key: string, min: number?, max: number?, seed: number?) -> number`: the same number on the server and every client for the same key and seed in a session (a hash of the session's seed, given at joining, and the key; no state); a real in [0, 1) without bounds, an integer in [min, max] with them | both | read | *proposed* 2026-12-19 (`passengers.md`: the same people at every player) |

- Timers run in the game's time *(proposed)*: they stand while it is paused;
  on the server in the mods' slot, on the client in the frame. `Every`
  never fires twice in one tick to catch up.
- `Log` writes a journal line `mod <id>: <text>` (`openrts.log`, the
  server's journal) and the "Scripts" window.
- Errors: a negative or NaN time.
- `Json5.Encode` **built 2026-12-18**: keys sorted, a table with keys 1..n an array,
  an empty table `[]`; `Vector` and `Location` as objects of their
  fields, a Luau `vector` as an array; a cycle, a function or a userdata
  is an error. `Json = true` writes strict JSON, `Indent = true` two
  spaces.

### 6.2 `time` (both; stage 1)

| Member | Signature | Side | Phase | Status |
|---|---|---|---|---|
| `Now` | `() -> number` (s since the session began) | both | read | **built 2026-12-18** |
| `TimeOfDay` | `() -> number` (s since midnight) | both | read | **built 2026-12-18** |
| `Paused`, `Speed` | `boolean`, `number` (1..3600) | both | read | **built 2026-12-18** |
| `Step` | `Event<(dt: number)>` | S | ev, mods' slot | **built 2026-12-18**; `dt` in the game's seconds |
| `Frame` | `Event<(dt: number)>` | C | ev, frame | **built 2026-12-18**; `dt` in real seconds |
| `PauseChanged` | `Event<(boolean)>` | both | ev | **built 2026-12-18** |
| `SetTimeOfDay`, `SetSpeed`, `SetPaused` | `(number) -> Command<nil>`, `(number) -> Command<nil>`, `(boolean) -> Command<nil>` | S | →1 | **built 2026-12-18**; the console's `time`, `speed`, `pause` (**exists**, `server/src/console.cpp`); permission `time` |

- On the client `Now` and `TimeOfDay` are the server's clock as the client
  estimates it (protocol v2, "One clock").
- In single player **built 2026-12-18**: a pause by the menu or the loading is a
  pause for the mods too; a change the player makes (Pause, the panel's
  clock) wins over a mod's command of the same frame.

### 6.3 `world` (both, changes on the server; stage 2 for the route and the weather, stage 4 for objects)

**Built 2026-12-18** (§1.10): `Route`, `ToLatLon`, `GroundHeight`
(`number?`: nil off the terrain), `Raycast` (the terrain only; `direction`
a `vector` or a `Vector`), `Weather`, `Season`, `WeatherChanged`,
`SetWeather`, `SetSeason`; with stage 1's `ToLocation`, `FromLocation`.
The objects: stage 4, **built 2026-12-18** (§1.12).

| Member | Signature | Side | Phase | Status |
|---|---|---|---|---|
| `Route` | `{ Id: string, Name: string, Folder: string }` | both | read | planned ("the route") |
| `Find` | `(id: ObjectId) -> Object?` | both | read | **built 2026-12-18** (§1.12) |
| `FindByName` | `(name: string) -> { Object }` | both | read | **built 2026-12-18** (§1.12) |
| `WithTag` | `(tag: string) -> { Object }` | both | read | **built 2026-12-18** (§1.12) |
| `WithComponent` | `(typeName: string) -> { Object }` | both | read | **built 2026-12-18** (§1.12) |
| `InRadius` | `(point: Vector, radius: number) -> { Object }` | both | read | **built 2026-12-18** (§1.12) |
| `Create` | `(name: string, options: CreateOptions?) -> Command<Object>`: on the server a networked object; on the client an object of the view only, its command done at once | both | S →1, C own | **built 2026-12-18** (§1.12); permission `world` on the server |
| `ToLocation`, `FromLocation` | `(Vector) -> Location`, `(Location) -> Vector` | both | read | **built 2026-12-18** (§4.3) |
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
| `Id` | `ObjectId` | both | read | **built 2026-12-18** (§1.12) |
| `Name`, `Active` | `string`, `boolean` | both; changed on the server | read / →1 | **built 2026-12-18** (§1.12) |
| `Parent` | `Object?` | both | read | **built 2026-12-18** (§1.12) |
| `Children` | `(self) -> { Object }` | both | read | **built 2026-12-18** (§1.12) |
| `Transform` | the `Transform` component; `Position: Vector`, `Rotation: vector`, `Scale: vector` | both | read / →1 | **built 2026-12-18** (§1.12) (the C++ `Transform`, double position) |
| `Get`, `Has` | `(self, typeName) -> Component?`, `-> boolean` | both | read | **built 2026-12-18** (§1.12) |
| `Add` | `(self, typeName, fields?) -> Command<Component>` | S (C: its own view objects, at once) | →1 | **built 2026-12-18** (§1.12) |
| `Remove` | `(self, typeName) -> Command<nil>` | S (C: its own) | →1 | **built 2026-12-18** (§1.12) |
| `Destroy` | `(self) -> Command<nil>` | S (C: its own) | →1 | **built 2026-12-18** (§1.12) |
| `AddTag`, `RemoveTag`, `HasTag`, `Tags` | | both; changed on the server | →1 | **built 2026-12-18** (§1.12); a tag 1 to 64 bytes |
| `Changed`, `Destroying` | `Event<(typeName)>`, `Event<()>` | both | ev | **built 2026-12-18** (§1.12) |
| `GetTable` | `(self) -> table` | both | own | **built 2026-12-18** (§1.12) |
| `Visual` | `Visual` | C | own | **built 2026-12-18** (§1.12): `Offset`, `Rotation`, `Scale`, `Visible`; `Node` (§1.15) |

- The world's objects belong to the session; a server mod changes them by
  commands applied in phase 1 (§2.3). On the client a write to a world
  object's field is the error "<Type>.<Field> is the server's: ask the
  server through `net`".
- `Visual` (**built 2026-12-18**; never sent): `Offset`, `Rotation`
  (degrees), `Scale`, `Visible` (local `vector`s), and `Visual:Node(name)`
  for a node of the object's or car's model (`Offset`, `Rotation`, `Scale`,
  `Visible`, `Animation`, `Reset()`; §1.15).
- The engine's components (**exist**, `include/openrts/scene/components.hpp`):
  `Transform` (`Position`, `Rotation`, `Scale`), `Model` (`File`), `Light`
  (`Colour`, `Intensity`, `Range`, `HalfAngle`, `Kind`), `MstsLink`
  (`TileX`, `TileZ`, `Uid`); the converter's MSTS components
  (`assets/src/world_scene.cpp`). Their Luau handles: **built 2026-12-18**
  (§1.12), by the reflection.

### 6.4 `components` and the reflection (both; stages 1 and 4)

The description of types **exists** in C++ (`include/openrts/reflect/reflect.hpp`):
`Type<T>` with `name`, `field`, `choice`, `property`, `renamed`;
`type_of<T>()`; a member's `get` and `set` by `reflect::Value`; `Meta` with
`label`, `unit`, `min`, `max`, `colour`, `replicated`, `asset`, and
(**built 2026-12-19**) `initial`, `internal`; `t.method`, `t.event`,
`t.version` with `t.migrate`; the Luau handles made from it.

**The description beyond fields (built 2026-12-19).** What a type can do,
tell and how its files age is described where its fields are, once:

- **Methods** (`t.method`). `h:Name(...)` on a handle finds the methods of
  its kind's description, then of its own type's, then the kind's own code.
  A method has a side (`both`, `server`, `client`) and a phase (`read`,
  `command`), checked in one place before the call:
  - a method called **by values** is a C++ function (a member function, or
    a function with the object first) whose parameters and result are single
    values (numbers, `boolean`, texts, vectors, an object's id, an asset's
    path; a trailing parameter may be optional). Its arguments are checked
    as a field's value is. A `read` one answers at once. A `command` one is
    a field's write in all but name: on the server a `Command` applied in
    phase 1 (the kind's permission unless the thing is the mod's own; stale
    when the thing is gone; a method answering `false` is a `"rule"`
    refusal); at a player an error for the server's state, done at once for
    his own thing. Several commands of one method on one thing in one tick
    go by the method's **policy** (decided 2026-12-19):
    - `ordered` (the default): all of them are done, in the order they were
      made, none replaces another and none is a conflict —
      `inventory:AddItem("ticket"); inventory:AddItem("shawarma")` adds
      both, `account:Deposit(100); account:Deposit(200)` is 300;
    - `replace`: for setters (`SetPosition`), as a field's write (§2.5):
      within a mod the later call replaces the earlier (its `Refusal` is
      `"conflict"`); between mods the first wins, the same arguments are
      done with no change, others are a `"conflict"`;
    - `merge`: joined by the method's own rule. In the description for
      later; no method has a rule yet, and until one does such commands
      are done as `ordered` ones;
  - a method that takes or gives handles and tables is **bound by the
    host** (`ModHost::bind_method`): the description has its name, side,
    phase and signature, the host its body. `Object`'s (`Children`, `Get`,
    `Has`, `Add`, `Remove`, `Destroy`, `AddTag`, `RemoveTag`, `HasTag`,
    `Tags`), every component's (`Set`, `Emit`) and `Visual:Node` are
    described so; their names, arguments and behaviour are as before.
    `Set` and the object's commands are `replace`: each keeps one command
    for a thing and what of it it changes (the component's type, the tag),
    so `AddTag("a"); AddTag("b")` are both done and nothing is lost; `Emit`
    is `ordered`.
- **Events** (`t.event`). `h.Name` of a described event is that thing's
  own event (`Connect`, `Once`), made when first read and dropped with the
  thing; the engine fires it by the description (`ModHost::fire_event`), at
  no cost while nobody listens. `Object.Changed`, `Object.Destroying` and a
  component's `FieldChanged` are described so. An event is how a mod learns
  of a change: nothing here needs polling (§3.9).
- `components.Describe(name).Methods` and `.Events` list both (a
  component type's with what every component has: `Set`, `Emit`,
  `FieldChanged`; a class's with its Luau functions).
  `components.Describe("Object")`, `("Component")`, `("Visual")` describe
  the handles' kinds themselves.
- **Versions** (`t.version(n)`, `t.migrate(from, step)`). A type whose
  files changed in a way `renamed` cannot say gets the next version and a
  step from the last one. The members of a type above version 1 are written
  with `version: n` first (a type of version 1 writes none: its files are
  as they were); reading an older version runs the steps in order on a copy
  of the members (JSON5, as written) before they are read; a newer
  version's members are read as far as this build knows them, with a
  warning, and a scene keeps such a component whole, as it keeps a type it
  does not know. The same for scenes, project files and what a save holds
  of described types. `COMPONENT.Version` and `Migrate` are this for a
  mod's class (below).
- **`internal`** (`Meta`). A field the engine keeps to itself (an index in
  a shape's list, a track database node) is saved and edited as any other
  and is not Luau's: not read, not written, not in `Describe` (§4.2). So
  marked: `CarDoor.index`, `LightRunner.state`, `ModelLamp.index`,
  `TrackConversionNote.tdb_node`, `SignalLink.junction`, the track items'
  `item`.
- **Replication** (`Meta.replicated`, `Meta.initial`). What a player is
  sent of a component is read from its description by one path for the
  engine's types and the mods' classes, world objects and cars' components
  alike: every replicated field when the component is new to him, then
  only the fields changed since (an `initial` one only the first time). The
  scene's components (`Transform`, `Model`, `Light`, `ModelLamp`,
  `MstsLink`) have all their fields replicated; a class says it per field
  (`Replicated`). The message and its form are unchanged.

| Member | Signature | Side | Phase | Status |
|---|---|---|---|---|
| `components.Types` | `() -> { string }` | both | read | **built 2026-12-18**: the scene's types |
| `components.Describe` | `(typeName: string) -> TypeDescription?` | both | read | **built 2026-12-18** |
| `components.Emitted` | `Event<(Component, string, ...any)>` | S | ev | **built 2026-12-18** (§1.13): its own components' words |
| `component(name)` | `(string) -> ComponentClass` | both | own | **built 2026-12-18** (§1.12) |

`TypeDescription`: `Name`, `Label`, `Fields` (each `Name`, `Kind`,
`Label`, `Unit`, `Min?`, `Max?`, `Choices?`, `Replicated`, `ReadOnly`),
`Methods`, `Events` (lists of names, PascalCase; **filled 2026-12-19**
from the description). `Kind` is the reflection's: `boolean`, `integer`,
`real`, `text`, `vector`, `choice`, `object`, `asset`, `list`, `structure`;
and `position` *(proposed, §4.3)*.

**A component's handle:**

| Member | What | Status |
|---|---|---|
| `Object` | the object it is on (a car for a car's) | **built 2026-12-18** (§1.12, §1.13) |
| `Car` | the car, for a component on a car | **built 2026-12-18** (§1.13); nil for a world object's |
| `Type` | `"Light"`, `"barrier/Barrier"` | **built 2026-12-18** (§1.12) |
| `Enabled` | may be written (a command from the mods' slot) | **built 2026-12-18** (§1.12) |
| its fields | by PascalCase names, checked against the description (type, `Min`, `Max`, a choice's names); written from the mods' slot as commands (§2.3), from its own island's code at once | **built 2026-12-18** for the mods' slot (handles, §4.2); a car's by its own class's mod without `world` (§1.13); islands' code with protocol v2's step 4 |
| `Set(fields)` | `-> Command<nil>`: several fields in one command, with its result | **built 2026-12-18** (§1.12) |
| `FieldChanged` | `Event<(name: string, old: any)>` | **built 2026-12-18** (§1.12) |
| `GetTable()` | the handle's own table | **built 2026-12-18** |
| `Emit(name, …)` | a component's word to its mod's server code | **built 2026-12-18** (§1.13): the server, its class's mod |

**A component in Luau** (`COMPONENT`, a file of `components/`; stage 4).
From `scripting.md`; what is added here is marked:

| Member | What | Status |
|---|---|---|
| `Label` | the inspector's name, Russian first | **built 2026-12-18** (§1.12) |
| `Fields` | name → `{ Default, Label?, Unit?, Min?, Max?, Choices?, Asset?, Replicated?, Kind? }` | **built 2026-12-18** (§1.12); `Kind`: `"integer"`, `"object"` |
| `Version`, `Migrate(self, fields, from)` | the fields of an older scene or save, before `Start` | `Version` **built 2026-12-18** (§1.12); `Migrate` **built 2026-12-19** (below) |
| `Base` | the parent component's name: its fields and methods (`self.Base.Tick(self, dt)`) | **built 2026-12-18** (§1.12) |
| `Relevance` | `"Always"`, `"Near"`, `"Owner"`, `"Crew"` | **built 2026-12-18** (§1.12) for world objects (`"Owner"`, `"Crew"`: not sent); a car's (§1.13): the train's owners, its crew |
| `Radius` | metres for `"Near"` | **built 2026-12-18** (§1.12): 2000 m when not given |
| `NetRate` | changes a second at most | **built 2026-12-18** (§1.12) |
| `Start(self)` | after the fields are set | **built 2026-12-18** (§1.12) |
| `Tick(self, dt)` | every step: on the server in the owner's phase (a world object's: the mods' slot; a car's: its island in phase 2); on the client every frame. Only components with a `Tick` are called | **built 2026-12-18** (§1.12); a car's (§1.13) in the mods' slot until step 4 |
| `FieldChanged(self, name, old)` | on the server when the change is applied; on the client also for what arrived | **built 2026-12-18** (§1.12) (the slot after) |
| `Destroy(self)` | before it goes | **built 2026-12-18** (§1.12) |
| `Save(self) -> any`, `Load(self, data)` | its plain variables in a saved game and across a reload | **built 2026-12-18** (§1.12) across a reload; a saved game not yet |

- A component's type is `<mod id>/<Name>`; the short name works while one
  mod has it, else the error lists those who do. The engine's names
  (`Light`, `Transform`) cannot be taken (settled).
- The scene's file keeps it in snake_case: `{ type: "barrier/Barrier", open:
  false, speed: 0.8 }` (**built 2026-12-18**: `ComponentCatalog`, §1.12).
- **`Version` and `Migrate`** (**built 2026-12-19**). A class above
  `Version = 1` writes `version: n` with its fields. When fields of an older
  version are read (a scene's file; a reload to a newer `Version`, the
  fields as a file would have them), the class's `Migrate(self, fields,
  from)` is called once, before they are set and before `Start`: `self` is
  the class (no instance yet), `fields` a table of what the file had by
  the fields' Luau names (a vector as `{ x, y, z }`; names the class no
  longer has are there too), `from` the version it had (1 when it wrote
  none). It changes `fields` in place or gives another table; what it
  leaves is then read by the class's `Fields` (a value that does not fit
  keeps the default, a name not known is kept aside with a warning).
  Without a `Migrate`, or when it fails (the mod's error), the fields are
  read by their names as they are. `Version` is the class's own at any
  version: a class with a field named `Version` does not load (it would
  clash at the mod's first update). What the server sends is never
  migrated.

  ```luau
  COMPONENT.Version = 3
  function COMPONENT:Migrate(fields, from)
      if from < 2 then fields.Angle = (fields.Turn or 0) * 2; fields.Turn = nil end
      if from < 3 then fields.Title = fields.Name; fields.Name = nil end
  end
  ```
- **Replication** (`scripting.md`, "Replication", proposed there after
  Unreal): `Replicated = true`, `"Owner"`, `"Others"`, `"Initial"`. Under
  protocol v2 the owner of every state is the server (a car's: its train's
  island); *(proposed:)* for a car component `"Owner"` means the train's
  owners and a new `"Crew"` its crew (what the cab's instruments need), and
  for a world object `"Owner"` means nobody but the server. The state is
  sent whole when an object becomes relevant, then its changes; a field
  holds a state, never a trigger; within one send only a field's latest
  value.

**Components on cars.** A car looks as an object does (`car:Get("Doors")`).
The engine's car components **exist** in C++
(`simulation/src/car_reflect.cpp`): `CarDoors`, `CarLights`,
`CarPantographs`, `CarCargo`. In Luau they go by short names (**built
2026-12-18**, §1.14, as frozen tables): `Doors` (`Open`, `Right`, `Left`,
`GroupsOpen`; `Doors`: each `Name`, `Group`, `Open`; the shape's door
index stays internal), `Lights` (`Lit`, `Shining`), `Pantographs`
(`Wanted`, `Up`), `Cargo` (`Loads`, `Loadable`, `FillPercent`,
`LoadMass`, `MassLimit`); `Brakes` is planned. For a mod they are read
only: a car's state changes by its modules and by the commands of §2.

**Where a car's mod components come from** (decided 2026-12-14: four levels
and one override order; the files' forms and the rules' details
*proposed*):

| # | Level | Where it is written | Status |
|---|---|---|---|
| 1 | the pack's configuration | a pack's or mod's rules for many cars: the stock rules (`TRAINS/OPENRTS/STOCK/*.luau`), their `c.components` | **built 2026-12-18** (§1.13) |
| 2 | the car's definition | its `.eng` / `.wag`: `ORTSComponents ( Component ( "door_lamp/DoorLamp" Blink ( 2 ) ) SetComponent ( … ) RemoveComponent ( … ) )` | **built 2026-12-18** (§1.13) |
| 3 | the consist's rules | the consist: per entry or by a filter over its cars (form *proposed*: an openRTS addition to the `.con` or the consist editor's data, which waits) | decided; not yet |
| 4 | the instance | one car by its `WagonId`: commands (`car:AddComponent`, `car:RemoveComponent`, field writes), the editor, a dispatcher | **built 2026-12-18** for the commands (§1.13) |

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
- **Resolved** when a car is made (placed, a consist loaded; built: when
  the server first sees it on the track). From then the
  instance holds its components and their fields: they stay with the car
  across couplings and cuts (cars move between islands with their state,
  ownership requirement 5) and in saves, by its `WagonId`.
- **A saved game loaded** (not yet: the instance is not saved; levels 1–3
  are resolved again): levels 1–3 are resolved again from today's files
  (an updated pack applies), then the saved instance on top: its own
  additions and removals, every component's saved fields and `Save` data.
  A component whose mod is missing keeps its saved data as it was and is
  written back unchanged (as scenes keep unknown components, `scene.md`);
  it comes back with its mod.
- `car:ComponentLevel(typeName) -> "pack" | "definition" | "consist" |
  "instance"` tells which level decided it (**built 2026-12-18**, the
  server).
- **Built 2026-12-18:** `SetComponent` only sets fields of a component a
  level before added; types and fields are matched without case.

### 6.5 `trains` (both, commands on the server; stage 2)

**Built 2026-12-18** (§1.10): all below but `Place` and `Visual` (stage
3); a car's components (`Get`, `Has`, `Components`, `AddComponent`,
`RemoveComponent`, `ComponentLevel`) with stage 5 (§1.13); `CargoChanged` never
fires yet and `Loads` is empty. `Head`, `Rear` and a car's `Place` may be
nil; on the server a car's `Place` has its `Position` only and its `Mass`
is 0. `Version` is its cars', owners' and crew's.

| Member | Signature | Side | Phase | Status |
|---|---|---|---|---|
| `All` | `() -> { Train }` | both | read | planned; name *proposed* |
| `Get` | `(number: number) -> Train?`: by its train number | both | read | planned |
| `Near` | `(point: Vector, radius: number) -> { Train }` | both | read | *proposed* |
| `Car` | `(id: WagonId) -> Car?` | both | read | *proposed* |
| `Couple` | `(first: Train, second: Train) -> Command<Train>` | S | →3 | planned ("coupling"); the console's `couple` (**exists**) |
| `Place` | `(consist: string, at: TrackPlace, options: { Number?, Name?, Forward? }?) -> Command<Train>` | S | →3 | *proposed*; the console's `place` (**exists**) |
| `Added`, `Removed` | `Event<(Train)>` | both | ev | planned ("events"); names *proposed* |
| `Spawning` | `Event<(TrainDraft)>`: a train before it is built; its cars' data read and set at once, `Spawn` fields too (§1.18) | S | ev | **built 2026-12-19**; setting needs `cardata` |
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
| `Get`, `Has`, `Components` | as an object's; `Components` gives the components | both | read | **built 2026-12-18** (§1.13): a mod's; the engine's own read only with stage 6 (§1.14) |
| `AddComponent`, `RemoveComponent` | `(self, typeName, fields?) -> Command<Component>`, `(self, typeName) -> Command<nil>`: the instance level (§6.4) | S | →1 | **built 2026-12-18** (§1.13) |
| `ComponentLevel` | `(self, typeName) -> string?` | S (nil at a player) | read | **built 2026-12-18** (§1.13) |
| `GetData` | `(self, path: string) -> any`: a value of the car's data (`"Mass"`, `"Brakes.MaxBrakeForce"`, `"Engine.MaxPower"`), its own when set | both | read | **built 2026-12-19** (§1.18) |
| `SetData`, `ResetData` | `(self, path, value) -> Command<nil>`, `(self, path?) -> Command<nil>`: for this car alone; back to its file's | S | →1 | **built 2026-12-19** (§1.18); `cardata` |
| `Loads` | `(self) -> { Load }`, `Load = { Cargo: string, Mass: number }` | both | read | *proposed* |
| `Visual` | `Node(name)` only (§1.15) | C | own | **built 2026-12-18** |

- Who: every control command needs the permission `trains`, the server, and
  the train's control rights for the mod (§3.4); a missing permission is a
  Luau error, missing rights a refusal. The island checks the rest (a
  control the cab lacks, a speed out of range) and refuses with the reason.
- Pressures: through `car:Get("Brakes")` *(planned component)*: `Pipe`,
  `Cylinder`, `Auxiliary`, `MainReservoir`, `Equalising` in atm, as the
  displays' variables name them (`train-displays.md`, **exists** there).

### 6.6 `track` (both, changes on the server; stage 2)

**Built 2026-12-18** (§1.10): all below but `LimitAt` and `Mileage`. On
the server every command; in single player `Switch:Throw` only (the rest
refused as `"rule"`). `Switch:Throw` is refused while a dispatcher holds
the switch locked.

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

**Built 2026-12-18** (§1.10): all below. On the server `Seat` and
`Position` are nil; `Message` returns whether it was sent and why not.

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

**Built 2026-12-18** (§1.10): all below, with the checks and the budget;
in single player the two sides talk inside the program, on a server the
network has no message for it yet (the journal says so once).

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

**Built 2026-12-18** (§1.10): all below, where the files are and when they
are written.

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

RmlUi documents in RML and RCSS (settled 2026-12-05), drawn by the trains'
displays' RmlUi (`viewer/src/train_displays.cpp`,
`viewer/src/rml_render.cpp`, `train-displays.md`). **Built 2026-12-18**
(§1.11).

| Member | Signature | Side | Phase | Status |
|---|---|---|---|---|
| `ui.Open` | `(path: string, options: { Model?, Visible?, Kind?, Title?, Size? }?) -> Document` | C | own | **built 2026-12-18**; `Kind` `"window"`, `"panel"`, `"hud"` |
| `ui.Message` | `(text: string, kind: MessageKind?) -> ()` | C | own | **built 2026-12-18**: `"box"`, `"hint"`, `"line"` |
| `ui.ShowTo` | `(player: Player, path: string, model: table?, options: { Title?, Closable?, Size? }?) -> (Form?, string?)` | S | own | **built 2026-12-18**; permission `players` |
| `ui.Screen` | `(car: Car, name: string, { Surface, Document, Size?, Rate?, Model? }) -> Screen` | C | own | **built 2026-12-18** (a client mod's; a train plugin's with stage 5) |

**A document** (**built 2026-12-18**): `Model` (a Luau table the document
binds: `doc.Model.Speed = 72` redraws only what shows it), `Path`,
`Visible` (set), `On(event, handler: (UiEvent) -> ()) -> Connection`
(`"Closed"`: the player closed its window), `GetElementById(id) ->
Element?` (`ElementId`, `InnerRml`, `SetClass`, `SetAttribute`, `Focus`),
`Show()`, `Hide()`, `Close()`, `Draw(function(surface) ... end)`
(**built 2026-12-18**, §1.16): drawing over the document with the
`surface` commands a display script has, kept until drawn anew.

`UiEvent` (**built 2026-12-18**): `Name`, `Value` (the button's value as
text), `Number?` (as a number), `Values` (the document's fields by name),
as a train display's click carries them.

**A form** (a document the server opens at a player, **built
2026-12-18**): `Player`, `Path`, `Model` (its changes go to the player's
document, one message a tick), `OnEvent: Event<(name, values, value)>`,
`Closed: Event<()>`, `Close()`. The document lies in the mod's `client/`
or `shared/` and came with the mod's download; the server sends the
document's text, its model and the model's changes. A player who leaves
closes it. The server's own forms (the dispatcher's blanks, later) are
the same message.

**A screen** on a car (**built 2026-12-18** for a client mod's): `Car`,
`Name`, `Model`, `On`, `Close()`; drawn at the client over the image
`Surface`. *(Proposed, from decision 5:)* declared by a train plugin on the
server, its model is part of the car's state and goes to the train's crew,
as a DLL's display values will (`train-displays.md`, "In a network game");
declared by a client mod, its model is filled there from the car's
replicated fields. Its buttons are the cab's controls: they go to the
server as the player's hands, checked against his control rights. In the
world the same is the component `UiScreen` (`Document`, `Surface`, `Size`,
`Rate`; planned).

For all of them: the theme `/openrts/theme.rcss` (**built 2026-12-18**);
fonts with Cyrillic; texts through the mod's `tr` (`{{'key' | tr}}`); the
mouse to the game's ImGui windows first, then the documents, then the
game; no code in documents (`on…` attributes refused); images by links
only while the player's «Картинки из сети» is on (planned: none are read
now). A document's text wraps at the window's edge or scrolls, never runs
past it (the game's rule).

### 6.11 `render` (the client; stage 3 the debug part, stage 6 the lights, the rest later)

| Member | Signature | Phase | Status |
|---|---|---|---|
| `obj.Visual`, `car.Visual` | `Offset`, `Rotation`, `Scale`, `Visible`, `Node(name)`; a car's `Node` only | own | **built 2026-12-18** (§1.12, §1.15) |
| `render.Light` | `(at: Object, options: { Offset?, Colour?, Intensity?, Range?, Enabled?, Seconds? }?) -> LightHandle`; `at` an object, a component, a car or a `Vector` | own | **built 2026-12-18** (§1.14) |
| `render.MaterialParam` | `(target: Object \| Component \| Car, name: "Colour" \| "Emission", value: Colour \| number \| nil) -> ()` | own | **built 2026-12-18** (§1.16) |
| `render.Line`, `render.Text` | `(from: Vector, to: Vector, colour?, seconds?)`, `(at: Vector, text, colour?, seconds?)` | own | **built 2026-12-18** |
| `render.Camera` | `{ Position: Vector, Forward, Up, Fov }` | read | **built 2026-12-18** (nil before the first frame) |
| `render.PostEffect` | `(kind: "Grade" \| "Vignette" \| "Shader", options?) -> PostEffectHandle` | own | **built 2026-12-18** (§1.16, §1.17); Grade and Vignette the player's mods only, Shader behind the player's settings |
| `render.Target` | `(name: string, { Size?, Rate? }?) -> Target` (`Draw`, `ShowOn`, `Hide`, `Destroy`) | own | **built 2026-12-18** (§1.16); a scene's camera into it not yet |
| post effects' WGSL | `render.PostEffect("Shader", { Shader, Params? })` | own | **built 2026-12-18** (§1.17) |
| materials' WGSL | | | planned (§1.17, "Not yet") |

A server's mods get documents and the canvas; their shaders are drawn only
while the player's «Шейдеры из модов сервера» is on (off by default,
§1.17), and the built-in post effects come only from mods the player
installed. The graphics limits are
in §1.6.

### 6.12 `sound` (the client; stage 3)

| Member | Signature | Status |
|---|---|---|
| `sound.At` | `(target: Car, path: string, options: { Volume?, Loop?, Range? }?) -> (SoundHandle?, string?)` | **built 2026-12-18** for a car; an object with stage 4 |
| `sound.AtPoint` | `(point: Vector, path, options?) -> (SoundHandle?, string?)` | **built 2026-12-18** |
| `sound.Play` | `(path, options?) -> (SoundHandle?, string?)` | **built 2026-12-18** (2D) |
| `SoundHandle` | `Playing`, `Volume` (set), `Stop()` | **built 2026-12-18** |

Files from the mod's folders (as `ui.Open`'s paths), through the game's
mixer.

### 6.13 `input` (the client; stage 3)

| Member | Signature | Status |
|---|---|---|
| `input.Bind` | `(id: string, key: string, label: string, handler: () -> ()) -> Binding` | **built 2026-12-18** |
| `input.Unbind` | `(id: string) -> ()` | **built 2026-12-18** |
| `input.ObjectUnderCursor` | `() -> Object?` | **built 2026-12-18** (§1.14) |
| `input.CarUnderCursor` | `() -> Car?` | **built 2026-12-18** |

A binding is listed in the "Scripts" window, «Клавиши модов», with its
label (Russian first); the player may change its key there (**built
2026-12-18**). A key the game uses itself stays the game's (§1.11). Ids
are the mod's own, as `net`'s names.

### 6.14 `anim` (the client)

| Member | Signature | Status |
|---|---|---|
| `anim.Of` | `(object: Object \| Component, options: { Graph: string?, Seed: number? }?) -> Animator` | **built 2026-12-31** (§1.21) |
| `Animator:Set`, `:Get` | `(name: string, value: number \| boolean) -> ()`, `(name: string) -> (number \| boolean)?` | **built 2026-12-31** |
| `Animator:Fire` | `(trigger: string) -> ()` | **built 2026-12-31** |
| `Animator:State` | `(machine: string?) -> string?` | **built 2026-12-31** |
| `Animator:On` | `(event: string, handler: (name: string) -> ()) -> Connection` | **built 2026-12-31** |
| `Animator` | `Object`, `Ready`, `Error`, `Clips`, `Parameters`, `Destroy()`, `IsValid()` | **built 2026-12-31** |

## 7. Train plugins: the `Cab` / `Engine` / `Loco` context (stage 5)

The plan (`roadmap.md`, "Lua plugins"; `scripting.md`, "Who may change
what"): a car's logic in Luau in the style of `ts.h`, one Luau thread per
car, the train wires between cars; the shared modules (`util`, `time`) are
theirs too. Named in the `.eng` as a native plugin is:

```
EngExtended ( DTRETrainPlugin ( "logic.luau" ) )
```

chosen by the extension, read through the VFS (**built 2026-12-18**,
§1.13). The native
plugins' C ABI it maps onto **exists**: `include/openrts/plugin/train_plugin.h`,
`trainplugin/src/native_plugin.cpp`.

**Where it runs** *(from decision 5 and step 3; built 2026-12-18 where the
game steps the car, §1.13)*: on the server, in its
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
| `OnInit()` | the locomotive starts | `create` | **built 2026-12-18** |
| `OnStep(dt)` | every step (`StepRate` sub-steps when asked) | `step` | **built 2026-12-18** |
| `OnSwitchRequest(name, from, to) -> boolean` | a crew member asks to move a control; false refuses (CanSwitch) | `control_request` | **built 2026-12-18** (only `false` refuses) |
| `OnSwitched(name, previous)` | a control got there (Switched) | `control_changed` | **built 2026-12-18** |
| `OnSave() -> any`, `OnLoad(data)` | a saved game, a joiner, a hot reload | the host's own (no C ABI change) | **built 2026-12-18** for a saved game and a hot reload |
| `Cab:Switch(name) -> number` | a control's state, by the `.sd`'s name | `find_control`, `control` | **built 2026-12-18** |
| `Cab:SetSwitch(name, state)` | moves it, no request | `set_control` | **built 2026-12-18** |
| `Cab:Display(name).Value`, `.State`, `.Name` | a gauge or a lamp | `find_indicator`, `set_indicator` | **built 2026-12-18** |
| `Engine.Force`, `BrakeForce`, `TrainPipeRate`, `MainReservoirRate`, `IndependentBrake`, `Equalising`, `EpValue`, `Sanding`, `Pantographs`, `MainSwitch`, `BrakeSystems`, `Emergency` | what it gives the physics | `DtreTrainOutputs` | **built 2026-12-18** |
| `Loco.Time`, `Speed`, `Acceleration`, `BrakePipe`, `BrakeCylinder`, `MainReservoir`, `Independent`, `LineVoltage`, `LineFrequency`, `Player`, `Flipped`, `Master` | what it reads, read only | `DtreTrainInputs` | **built 2026-12-18** (`Acceleration` from the speed's change) |
| `Loco.Name`, `Kind`, `Engines`, `Axles`, `Mass` | the locomotive | `DtreTrainSetup` | **built 2026-12-18** |
| `Loco.LineCurrent` | the current it draws | none yet | planned |
| `Sound:Post(trigger, inCab?)` | an SMS trigger | `sound_trigger` | **built 2026-12-18** (64 a step) |
| `ShowMessage(text, kind?)` | a message to the crew | `message` | **built 2026-12-18** (5 a second) |
| `Param(name, fallback)` | an `EngineParameters` value | `parameter` | **built 2026-12-18** |
| `Debug(name, value)`, `print` | the "Scripts" window, the journal | `log` | **built 2026-12-18** |
| `Train:Wire(n)`, `Train:SetWire(n, value)` | train wires by their number on the train line; reads see the previous sub-step | none yet | **built 2026-12-18** for the plugin's own train (64 wires) |
| `Track:Items(distance)` | signals, limits, platforms ahead | none yet | planned: an error until protocol v2's step 4 |
| `StepRate` | sub-steps a second it asks for | the host's own | **built 2026-12-18** (16 a step at most) |
| `Engine.Reverse` | the reverser | none yet | planned (`roadmap.md`'s example) |

- Writing a read-only or unknown field is an error with the file and line;
  an unknown control name fails at load and lists the cab's names
  (`roadmap.md`).
- Plugins on wagons too, and a train's several plugins talking only by
  wires: planned (`roadmap.md`, "For a real circuit").
- Threads: the trains' VMs on a worker pool, a VM through couplings and
  cuts (OnSave/OnLoad, coroutines end), OnConsistChanged, a total scripts'
  budget, deterministic commands, and parallel mods after step 4 —
  net-protocol-v2.md, step 4 (proposed, 2026-12-19).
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
| a gone handle | a Luau error | "Light 7: the object is deleted" (**built 2026-12-18**) |
| a write on the client to the server's state | a Luau error | "Train.Name is the server's: ask the server through net" (**built 2026-12-18**) |
| a read-only member, an unknown field | a Luau error, the known names listed | "Doors has no field 'Opened'; it has: Doors, Groups, GroupsOpen" |
| a value of the wrong type or out of range | a Luau error | "DoorLamp.Blink: a number from 0 to 4 expected" |
| no permission in `mod.json5` | a Luau error | "the mod has no permission 'track' (mod.json5)" (**built 2026-12-18**) |
| a call on the wrong side | a Luau error | "trains.Couple is the server's" |
| no control right on the train | a refusal, `"rights"` | "train 2042: mod station_auto has no right to BrakeValve395" |
| a stale command | a refusal, `"stale"` | "train 2042 changed since (coupled): the command was made before" |
| a conflicting command | a refusal, `"conflict"` | "switch 12 was thrown this tick by the dispatcher" |
| the owner's rules | a refusal, `"rule"` | the console's text: "the junction is held by the route of train 25" |
| over a commands limit | a refusal, `"limit"`; a warning once | "mod station_auto: over 256 commands this tick" (**built 2026-12-18**) |
| a call over its operations (10 million) | the call stops with an error, the mod is paused (**built 2026-12-19**) | "the script ran past its operations limit"; "mod station_auto: ran past its operations limit (10000000 in one call), paused" |
| a call that hangs (5 s of real time) | the same | "the script hung: it ran past its real time limit"; "mod station_auto: hung: one call ran past 5000 ms of real time, paused" |
| a mod over its tick budget | a warning in the journal, then the mod is paused; the admin resumes it | "mod station_auto: 3.1 ms of the processor a tick on average, paused" (**built 2026-12-18**) |
| a component's `Tick` fails | that component's `Tick` is not called again until a reload; the object goes on *(proposed)* | |
| a train plugin fails | the car goes on with its default module *(proposed)* | |
| a client event too big or too often | dropped before the handler, written in the journal | |

The engine's messages go through the game's `tr()`, Russian first, like
every journal line. **built 2026-12-18**: a Luau error is written once per mod and
text, then counted (the "Scripts" window, the console's `mods`).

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
  engine's types the same in `describe` (`t.version` with `t.migrate`,
  `t.renamed`): **built 2026-12-19** (§6.4).
- Threads: the trains' VMs on a worker pool, a VM through couplings and
  cuts (OnSave/OnLoad, coroutines end), OnConsistChanged, a total scripts'
  budget, deterministic commands, and parallel mods after step 4 —
  net-protocol-v2.md, step 4 (proposed, 2026-12-19).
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

The server's console: `mods` (id, version, API, side, time a tick,
memory, commands, errors), `mod reload <id>`, `mod pause <id>`, `mod resume
<id>`; the server window gets a tab «Моды» with the same. **built
2026-12-18**: all of it, with `mod reload <id> fresh`, `mod settings`, `mod
set`, `mod watch` and the game's reload button (§1.9). Steps 1–5 are built
for what stage 1 has; the components' part of steps 2–4 comes with stage
4, step 6 with stage 3.

## 10. Examples

In `sdk/mods/examples/`, each a manifest with commented files, using only
this reference:

| Mod | Shows |
|---|---|
| `station_auto` | a server mod: the dispatcher's automation for one station, for any train (`track.Next`, `track.QueueSegment`, `Command.Finished` with its refusal, `track.SegmentChanged`) and a form at the dispatchers (`ui.ShowTo`, `client/ui/panel.rml`) |
| `station_stats` | stage 2 (runs in `openrts.mods`): a server mod: statistics of stops and cargo by station (`trains.Stopped`, `Started`, `CargoChanged`), sent to the players by `net` (`shared/events.luau`), kept with `storage.Save`, written for an event's site with `storage.Server` |
| `station_board` | stage 3 (runs in `openrts.mods`): a client mod: a window with `station_stats`'s data (`ui.Open`, a data model, `input.Bind`, a dependency and `require("@station_stats/shared/events")`, `locale/ru.json5`) |
| `barrier` | stage 4 (runs in `openrts.mods`): a road barrier, a world object the server puts where the settings say (`world.Create` with `Model` and its component), its component `components/Barrier.luau` (`Fields`, `Relevance = "Near"`, `NetRate`, `Tick` on both sides, `FieldChanged`, `Save`/`Load`): closed on the server while a train is near, the arm swung at each player by `Visual`: the whole model, or with the setting `arm` that node (`Visual:Node`, §1.15) |
| `water_crane` | §1.21 (runs in `openrts.mods`, its model and graph in `openrts.anim`): a water crane beside the track, a glTF model with bones of the mod's own and its graph; the server turns it out while a train stands within its reach (a replicated field), each player's game plays that (`anim.Of`, `Set`, `Fire`, `On`) |
| `door_lamp` | stages 5 and 6: a car component, the door warning lamp, put on passenger cars by the pack level (a stock rule); its server part reads the car's `Doors` and its `Lit` is replicated; at a player two `render.Light`s blink on the car's sides. A model's lamp glass can be posed or hidden by `Visual:Node` now (§1.15); the example has none |
| `car_tuning` | a car's data (§1.18; runs in `openrts.mods`): when a train appears (`trains.Added`), the freight wagons get a share of their file's brake force and the locomotives stronger couplers, by the settings (`car:GetData`, `car:SetData`); no polling |
| `simple_loco` | stage 5 (runs in `openrts.mods`): a teaching train plugin in the `Cab` / `Engine` / `Loco` style: main switch, pantograph, controller, reverser, a train wire, a toy brake valve and compressor, `OnSave`/`OnLoad`, `require` of `helpers.luau`; no real traction or brake model, and no car of the game names it (a car's `.eng` or companion opts in with `DTRETrainPlugin`) |
| `sepia_pass` | §1.17 (its shader checked in `openrts.mods`): a client mod's own WGSL pass over the picture (`render.PostEffect("Shader")`, `client/shaders/sepia.wgsl`), its strength a mod setting passed in `Params`; drawn only while the player's «Шейдеры модов» is on |
| `day_clock` | stage 1 only (runs in `openrts.mods`): a server mod that speeds the clock up at night (`time.Step`, `time.SetSpeed` with `Finished`, `MOD.Settings`, `MOD.SettingsChanged`, `require` of `shared/clock.luau`, `trf` with `locale/ru.json5`); its hour and count kept across a hot reload by `MOD.Save` and `MOD.Load` (§1.9) |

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
5. ~~The mods' `net` between a server and its players needs a network
   message of its own.~~ Added with stage 3 (2026-12-18) to protocol v2's
   revision 3, which is not released yet: `mod_event` and
   `mod_event_latest` (`net-protocol-v2.md`).

## 12. Ideas (not planned)

### 12.1 Compiled mods in a sandbox (2026-12-19)

Luau mods may come from a server; native modules (DLLs) never do, the
player installs them himself. A third way between them: code compiled from
C, C++, Rust or another language, run inside a sandbox the game owns, so
that it sees only its own memory and what the host gives it. Such code could
be downloaded from a server as Luau is, at near-native speed.

- **WebAssembly** is the likely choice for it: every common language builds
  for it, the sandbox is its design (memory bounds, no access but the
  imports), runtimes embed in C++ with limits on time (fuel, epochs) and
  memory, and it runs the same everywhere, which a server wants. A runtime
  with an interpreter and a compiler (WAMR, wasmtime) keeps the cost of a
  call from Luau small. The host gives it the same functions as the native
  modules' table (§1.19), the reflection included.
- **A RISC-V machine** (the user's RVVM fork with its JIT, as in his
  Garry's Mod emulator, or a user-mode emulator) is the other way: it runs
  real compiled firmware or a whole operating system with devices. That is
  more than a mod format needs and fits better as a native module (installed
  by hand, in or out of the process): a cab device's computer emulated
  with its own architecture.
- Nothing here is decided; it waits until the native modules (§1.19,
  built) and their out-of-process stage (§1.20, a plan) are used.
