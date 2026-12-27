# Your first mod

A small client mod: a key that shows how many trains are on the route.

## 1. The folder

Mods live in `MODS_OPENRTS` at the root of the RTS installation (beside
`ROUTES` and `TRAINS`). Make a folder whose name is the mod's id:

```
MODS_OPENRTS/hello_trains/
  mod.json5
  client/main.luau
  locale/ru.json5
```

## 2. The manifest: `mod.json5`

```json5
{
  id: "hello_trains",          // a-z, 0-9, _; the folder's name
  name: "Сколько поездов",
  version: "1.0.0",
  api: "1.0",                  // the API version it was written for
  description: "Клавиша показывает, сколько поездов на маршруте.",
  license: "GPL-3.0-or-later",
  permissions: [],             // reading the world and own keys need none
}
```

## 3. The code: `client/main.luau`

`client/` runs only at the player's. `main.luau` runs once when the mod
loads.

```luau
--!strict
local util = require("@openrts/util")
local trains = require("@openrts/trains")
local input = require("@openrts/input")
local ui = require("@openrts/ui")

util.Log.Info("loaded")

-- The key is listed in the "Scripts" window with this label; the player
-- may give it another key there.
input.Bind("count", "Ctrl+Shift+H", tr("count.key"), function()
    ui.Message(trf("count.text", #trains.All()), "hint")
end)
```

## 4. The texts: `locale/ru.json5`

Player-facing texts are Russian first. `tr` and `trf` take them from
`locale/<language>.json5`, then `locale/ru.json5`, then the key itself;
`trf` fills `{1}`, `{2}`…

```json5
{
  "count.key": "Сколько поездов на маршруте",
  "count.text": "Поездов на маршруте: {1}",
}
```

## 5. Switch it on

Tick the mod in the start menu's "Mods" tab, or add it to `openrts.ini` at
the installation's root:

```ini
[Mods]
1 = hello_trains
```

Start a single-player game and press Ctrl+Shift+H.

## 6. Watch it

Shift+Esc opens openRTS's full panel; its "General" tab has the
**"Scripts (mods)"** window. It shows every mod: whether it runs, its time,
memory, errors and `util.Debug` values; it pauses, resumes and reloads a
mod, and lists the mods' keys.

The mod reloads by itself when you save a file (the "Scripts" window has
the switch). A Luau error is written to the window and to `openrts.log`
with the file and the line; the game goes on.

## 7. Types in your editor

Install a Luau language server (luau-lsp) and give it
`sdk/mods/openrts.d.luau` from the openRTS repository as a definition
file. Then `trains.`, `ui.` and the rest are completed and checked, and
`--!strict` finds wrong types before the game does.

## Next

- A mod with a server side: the example `day_clock` speeds the clock up
  at night ([examples](examples.md)). In single player a mod's `server/`
  part runs too: the game itself runs the world there.
- On an openRTS server: `openrts-server --mod <id>` (or the "Скриптовые
  моды" field of the server's start form). The players download the mod's
  client parts when they join.
- [A mod's files](mod-files.md) and [a mod's life](lifecycle.md).
