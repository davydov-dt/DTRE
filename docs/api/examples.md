# Examples

Whole mods with commented files, in `sdk/mods/examples/` of the openRTS
repository. Copy one into `MODS_OPENRTS`, add it to `[Mods]` in
`openrts.ini` (or start a server with `--mod <id>`) and change it. Most are
run by the tests (`openrts.mods`), so they work as written.

| Mod | Side | What it shows |
|---|---|---|
| `day_clock` | server | the clock runs faster at night: `time.Step`, `time.SetSpeed` and its `Finished`, `MOD.Settings`, `MOD.SettingsChanged`, `require` of `shared/clock.luau`, `trf` with `locale/ru.json5`; its count kept across a hot reload by `MOD.Save` and `MOD.Load` |
| `station_auto` | server | the dispatcher's automation for one station, for any train: `track.Next`, `track.QueueSegment`, `Command.Finished` with its refusal, `track.SegmentChanged`; a form at the dispatchers (`ui.ShowTo`, `client/ui/panel.rml`) |
| `station_stats` | server | statistics of stops and cargo by station (`trains.Stopped`, `Started`, `CargoChanged`), sent to the players by `net` (`shared/events.luau`), kept with `storage.Save`, written for an event's site with `storage.Server` |
| `station_board` | client | a window with `station_stats`'s data: `ui.Open`, a data model, `input.Bind`, a dependency and `require("@station_stats/shared/events")`, `locale/ru.json5` |
| `barrier` | both | a road barrier, a world object the server puts where the settings say (`world.Create` with `Model` and its component); its component `components/Barrier.luau` (`Fields`, `Relevance = "Near"`, `NetRate`, `Tick` on both sides, `FieldChanged`, `Save`/`Load`): closed on the server while a train is near, its arm swung at each player by `Visual` or `Visual:Node` |
| `door_lamp` | both | a car component, the door warning lamp, put on passenger cars by a stock rule (the pack level); its server part reads the car's `Doors`, its `Lit` is replicated; at a player two `render.Light`s blink on the car's sides |
| `simple_loco` | train plugin | a teaching plugin in the `Cab` / `Engine` / `Loco` style: main switch, pantograph, controller, reverser, a train wire, a toy brake valve and compressor, `OnSave`/`OnLoad`, `require` of `helpers.luau`. No real traction or brake model; no car of the game names it |
| `sepia_pass` | client | a mod's own WGSL pass over the picture (`render.PostEffect("Shader")`, `client/shaders/sepia.wgsl`), its strength a mod setting passed in `Params`; drawn only while the player's «Шейдеры модов» is on |

`CargoChanged` in `station_stats` does not fire yet ([trains](trains.md)),
so its cargo figures stay empty for now.
