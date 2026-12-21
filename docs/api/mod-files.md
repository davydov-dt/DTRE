# A mod's files

## The folder

```
MODS_OPENRTS/station_auto/
  mod.json5        the manifest
  shared/          runs on both sides
  server/          only where the world is run
  client/          only at the player's
  components/      the mod's components, one file each
  locale/ru.json5  the mod's texts for tr()
  ROUTES/, TRAINS/ … models, sounds, textures, as in a content mod
```

- A mod with `mod.json5` is a script mod. Its script folders are read from
  the mod itself; another mod cannot replace them. Its other paths join the
  game's files as any content mod's do.
- **Entry files:** `shared/main.luau`, `server/main.luau`,
  `client/main.luau`. Each runs once when its side loads the mod; other
  files are modules for `require`.
- Every file of `components/` is a component named as the file
  ([components](components.md)).
- A mod names its documents, sounds and images from the folder of its
  side: `ui.Open("ui/stats.rml")` in `client/main.luau` is
  `client/ui/stats.rml`, then `shared/ui/stats.rml`. A leading `/` is the
  game's root (`/openrts/theme.rcss`).

## Where mods are loaded from

| Where | What runs |
|---|---|
| `MODS_OPENRTS/<mod>/` or `<mod>.zip`, listed in `openrts.ini` `[Mods]` | the player's mods: in single player both sides, in a network game their client parts |
| a pack with `mod.json5` at its root (in `PACKS`, `PACKS/base`, `PACKS/patch`) | as above, without a `[Mods]` line |
| the server's list: `openrts-server --mod <id>` (repeated), or the start form's field | the server's mods: `server/` on the server; `shared/`, `components/`, `client/`, `locale/` and the files they use are downloaded by every player who joins |

- Downloaded parts are kept by their hash (`<user data>/server_mods/`) and
  fetched again only when they change. The player sees the server's mods in
  the "Scripts" window, and may ask to be asked first ("Ask before
  downloading the server's mods", off by default).
- A player's own mods run only their client parts on someone else's
  server.

## The manifest: `mod.json5`

JSON5, snake_case keys:

```json5
{
  id: "station_auto",            // a-z, 0-9, _; the folder's name
  name: "Автоматика станции",
  version: "1.0.0",
  api: "1.0",                    // the API version it was written for
  description: "…",
  license: "GPL-3.0-or-later",
  dependencies: { station_stats: "1.0.0" },   // id: the lowest version
  permissions: ["track", "players"],
  settings: {
    station: { default: "Ильская", label: "Станция" },
    distance: { default: 2500, label: "Задавать маршрут за, м до станции", min: 500, max: 10000 },
  },
}
```

### Settings

`settings` are read in Luau as `MOD.Settings`, with PascalCase names
(`night_speed` → `NightSpeed`). Each has a visible label. The player sets
his mods' settings in the "Scripts" window (the mod's settings window); the admin sets
a server mod's in the server's window or by the console's `mod set`.
`MOD.SettingsChanged` tells the mod.

### Permissions

They are shown to the player and the server's admin before the mod runs.
A call without its permission is a Luau error.

| Permission | Lets the mod | Shown as |
|---|---|---|
| `trains` | work the trains it has control rights on: controls, traffic, couple, cut, remove, names | «управлять поездами, на которые есть права» |
| `cardata` | change the cars' own data: `car:SetData`, `car:ResetData`, a train's draft in `trains.Spawning`; gives no control of trains | «менять данные вагонов: массу, тормозные силы, сцепки, мощность локомотива» |
| `track` | the dispatcher's work: switches, signals, routes and segments, for any train | «работа ДСП: стрелки, светофоры, маршруты» |
| `world` | create and destroy the world's objects, the weather, the season | «объекты мира, погода» |
| `time` | the time of day, the clock's pace, the pause | «время и пауза» |
| `players` | messages and forms to players | «сообщения и окна игрокам» |
| `files` | files in the server's folder of the mod (`storage.Server`) | «файлы на сервере» |
| `native` | load its own DLLs named in `native: [...]`: programs with full access to the computer ([below](#native-modules)) | «нативные модули (DLL): собственные программы мода с полным доступом к этому компьютеру» |

Reading the world, `net`, `storage.Save`, `storage.Player`, the client's
own windows, sounds and keys need none.

## `require`

| Form | Gives |
|---|---|
| `require("@openrts/<module>")` | an engine module: `util`, `time`, `world`, `components`, `trains`, `track`, `players`, `net`, `storage`, `ui`, `render`, `sound`, `input` |
| `require("./x")`, `require("../shared/x")` | the mod's own file, `x.luau` or `x/init.luau` |
| `require("@<mod id>/<path>")` | another mod's file, when that mod is in `dependencies` |
| `require("@native/<name>")` | the mod's own native module, a DLL ([below](#native-modules)) |

- A side reaches `shared/`, `components/` and its own folder, never the
  other side's.
- Each file runs once per state (a cache); a module must return a value; a
  cycle is an error that names it.

## Native modules

A mod may bring a DLL of its own and load it from Luau, as Garry's Mod's
binary modules are loaded:

```json5
// mod.json5
permissions: ["native"],
native: ["mylib"],   // native/server/mylib.win64.dll, native/client/mylib.win64.dll
```

```luau
local mylib = require("@native/mylib")   -- raises with the reason when it may not load
print(mylib.Greet("openRTS"))
```

**A native module is a program with full access to the computer.** openRTS
cannot check or stop it: one that hangs or crashes takes the game with it.
So it loads only when all of this holds:

| Rule | Where it is set |
|---|---|
| the mod was put in `MODS_OPENRTS` by hand (a mod from a pack is refused) | the player for his side, the admin on the server |
| nothing a server sent: the players' part of a mod carries no program, and a part with one is refused whole | always |
| "Mods' native modules" («Нативные модули модов») is on; off by default | the "Scripts" window; a server: `--native-modules`, `mod native on` |
| this very file is confirmed by its SHA-256; a rebuilt DLL is confirmed again | the "Scripts" window; a server: `--native-module <sha256>`, `mod native allow <sha256>`, `<data>/server/native_modules.txt` |

A server's mod whose client side needs a module looks for it only in the
player's own `MODS_OPENRTS/<mod id>/native/client/`; when it is not there,
the `require` raises «нужен нативный модуль …». The "Scripts" window and
the server's `mods` list every module with its file, its SHA-256 and its
state.

The DLL does not link Luau. It includes one header, `sdk/native/openrts_luau.h`
(pure C), exports `orts_luau_module`, and works through the host's table:
values, tables, its own functions and objects, errors, calls of Luau
functions, kept values, and the API itself (`import`, `get_member`,
`set_member`, `call_method`) with the mod's own rights, phases and command
policies. Native code is not interrupted and counts no operations: its
time is measured, and a call past the mod's real time watchdog pauses the
mod. The example: `sdk/native/examples/hello`. The whole of it:
[mods-api.md, "Native modules"](../mods-api.md#119-native-modules-built-2026-12-19).

## Texts

`tr(key)` and `trf(key, …)` take the mod's texts from
`locale/<language>.json5`, then `locale/ru.json5`, then the key itself.
Russian is the first language of openRTS: write `ru.json5` first. A
document uses the same texts as `{{'key' | tr}}`.

## Types for the editor

`sdk/mods/openrts.d.luau` declares every module, handle and global. Give
it to luau-lsp as a definition file. The engine's modules come by
`require("@openrts/<module>")`; an alias in the mod's `.luaurc` can point
the language server at stub files that return the module types.
