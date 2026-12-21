# Types and handles

## Names and units

- **PascalCase** in Luau for methods, fields and module functions
  (`obj:Get("Light").Range`, `world.Find`); **snake_case** in files
  (`mod.json5`, scenes): `half_angle` ↔ `HalfAngle`, abbreviations as words
  (`Id`, `TcMax`).
- **Units:** metres, seconds, m/s, kg, N, atm (kgf/cm²), degrees.
  `util.Units` converts km/h and MPa.

## Ids

The API never shows the engine's internal layout, pointers or array
indices. A mod names things by lasting ids and handles only.

| Thing | Its id |
|---|---|
| a world object | `ObjectId`: a whole number below 2^53 |
| a car | `WagonId`: its lasting number, kept across couplings, cuts and saves |
| a train | `TrainNumber`: its number, never reused, below 2^32 |
| a player | `PlayerId`: the session's |
| a piece of track | `TrackId`: opaque, no arithmetic, not an index |
| switches, signals, station routes, segments, platforms | opaque numbers, stable for the same build of the route |
| equipment | `EquipmentId`: a string, `"BrakeValve395"`, `"Controller"` or a cab control's `.sd` name |
| a component type | `"<mod id>/<Name>"` or the engine's name |

Lists the API gives (`train:Cars()`) are fresh Luau arrays in a stated
order (head to rear); a place in such a list is not an id.

## Handles

An object, a component, a car, a train, a signal, a player are **handles**
(userdata) by their id.

- One handle per thing in each state: `==` and table keys work.
- A gone thing's handle gives the error "the object is deleted";
  `IsValid(h)` tells beforehand.
- `h.X` is found in this order: the methods, the engine's members (`Id`,
  `Object`, `Transform`), the declared fields, the handle's own table
  (`GetTable()`). A script's variable hides neither a method nor `Id`.
- A handle's own table is per mod: two mods' variables on one object never
  meet.

## Values that cross

`net` events and `storage` take nil, booleans, numbers, strings, Luau
vectors, `Vector`s, `Location`s and tables of those (keys strings or 1..n;
no cycles, no functions). `net` also takes handles: sent as their ids,
found again on the other side, nil there when gone. `storage` takes no
handles: keep the `Id`.

## Texts

Player-facing texts are Russian first. `tr(key)` gives the mod's text in
the player's language: `locale/<language>.json5`, then `locale/ru.json5`,
then the key itself; `trf(key, …)` fills `{1}`, `{2}`… A document takes the
same as `{{'key' | tr}}`. The lines a mod writes to the journal go as
written; the engine's own messages to mods (errors, refusals) are
translated like every journal line.

## Versions

- The API's version is MAJOR.MINOR (`util.ApiVersion`, now `"1.0"`). A
  MINOR adds; a MAJOR removes something or changes what it means.
- A mod states the version it was written for: `api: "1.0"` in
  `mod.json5` (`api: 1` means `"1.0"`); `MOD.Api` gives it back.
- The same MAJOR and the game's MINOR the same or newer: the mod loads.
  The mod's MINOR newer: it is not loaded, "update openRTS". An older
  MAJOR: loaded through a compatibility layer while the game keeps one (at
  least the previous MAJOR), else not loaded. A newer MAJOR: not loaded.
- A member to go is marked deprecated in a MINOR and keeps working until
  the next MAJOR; its first use per mod writes one line with the
  replacement.
- A component's fields: `COMPONENT.Version` and `Migrate`.

## The type names

The file `sdk/mods/openrts.d.luau` names these types; the pages describe
them where they are used:

| Types | Page |
|---|---|
| `ModInfo`, `ModSide` | [globals](globals.md) |
| `Event`, `Connection`, `Command`, `CommandStatus`, `Refusal`, `Timer` | [events, commands, timers](events-commands.md) |
| `Vector`, `Location` | [Vector and Location](vector-location.md) |
| `UtilModule` | [util](util.md) |
| `TimeModule` | [time](time.md) |
| `WorldModule`, `RouteInfo`, `Season`, `WeatherKind`, `Weather`, `Object`, `TransformComponent`, `Visual`, `VisualNode`, `CarVisual`, `RayHit`, `CreateOptions` | [world](world.md) |
| `ComponentsModule`, `Component`, `ComponentClass`, `FieldSpec`, `Replication`, `FieldKind`, `FieldDescription`, `TypeDescription`, `ComponentLevel`, `EngineDoor`, `EngineDoors`, `EngineLights`, `EnginePantographs`, `EngineCargo` | [components](components.md) |
| `TrainsModule`, `Train`, `TrainKind`, `Car`, `CarKind`, `Load`, `TrackPlace`, `Crew`, `CrewMember`, `CrewRole`, `Authority`, `ControlRight`, `TrafficOptions`, `PlaceOptions` | [trains](trains.md) |
| `TrackModule`, `Switch`, `Signal`, `SignalMode`, `Platform`, `StationRoute`, `RouteChoice`, `Segment`, `SegmentState`, `SegmentOptions` | [track](track.md) |
| `PlayersModule`, `Player`, `Role`, `MessageKind` | [players](players.md) |
| `NetModule`, `NetEvent`, `NetEventOptions` | [net](net.md) |
| `StorageModule`, `KeyStore`, `FileStore` | [storage](storage.md) |
| `UiModule`, `Document`, `Element`, `UiEvent`, `OpenOptions`, `Form`, `ShowToOptions`, `Screen`, `ScreenOptions`, `Surface` | [ui](ui.md) |
| `RenderModule`, `LightOptions`, `LightHandle`, `Camera`, `Colour`, `PostEffectOptions`, `PostEffectHandle`, `TargetOptions`, `Target` | [render](render.md) |
| `SoundModule`, `SoundOptions`, `SoundHandle` | [sound](sound.md) |
| `InputModule`, `Binding` | [input](input.md) |
| `CabContext`, `CabDisplay`, `EngineContext`, `LocoContext`, `TrainWires`, `TrackAhead`, `TrackItem`, `PluginSound` | [train plugins](train-plugins.md) |
| `SurfaceLibrary`, `DisplayHandle` | [display scripts](display-scripts.md) |
| `ObjectId`, `WagonId`, `TrainNumber`, `PlayerId`, `TrackId`, `EquipmentId` | this page |
