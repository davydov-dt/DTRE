# world

`local world = require("@openrts/world")`. Both sides; changes on the
server. **Built**: the route, the ground, rays (the terrain only), the
weather and the season; the world's objects.

## The module

| Member | Signature | Side | What |
|---|---|---|---|
| `Route` | `RouteInfo`: `{ Id, Name, Folder }` | both | the route |
| `Find` | `(id: ObjectId) -> Object?` | both | an object by its id |
| `FindByName` | `(name: string) -> { Object }` | both | objects by name |
| `WithTag` | `(tag: string) -> { Object }` | both | objects with a tag |
| `WithComponent` | `(typeName: string) -> { Object }` | both | objects with a component |
| `InRadius` | `(point: Vector, radius: number) -> { Object }` | both | objects near a point |
| `Create` | `(name: string, options: CreateOptions?) -> Command<Object>` | both | server: a networked object of the world, phase 1, permission `world`; client: an object of this player's view only, done at once |
| `ToLocation` | `(point: Vector) -> Location` | both | metres → a tile and metres in it |
| `FromLocation` | `(location: Location) -> Vector` | both | and back |
| `ToLatLon` | `(point: Vector) -> (number, number)` | both | latitude and longitude |
| `GroundHeight` | `(point: Vector) -> number?` | both | the ground's height there; nil off the terrain |
| `Raycast` | `(from: Vector, direction: vector \| Vector, length: number) -> RayHit?` | both | the first hit along a ray, up to 10 km; the terrain only for now (`Object` and `Car` nil) |
| `Weather` | `Weather`: `{ Kind, Dynamic }` | both | `Kind`: `"clear"`, `"rain"`, `"snow"`, `"storm"` |
| `Season` | `Season` | both | `"spring"`, `"summer"`, `"autumn"`, `"winter"` |
| `WeatherChanged` | `Event<(Weather)>` | both | the weather changed |
| `SetWeather` | `(kind: WeatherKind, options: { Dynamic: boolean?, Seed: number? }?) -> Command<nil>` | server | phase 1, permission `world` |
| `SetSeason` | `(season: Season) -> Command<nil>` | server | phase 1, permission `world` |

`CreateOptions`: `Parent: Object?`, `Position: Vector?`, `Rotation:
vector?` (degrees), `Tags: { string }?`, `Components` (a type → its
fields).

`RayHit`: `Position: Vector`, `Normal: vector`, `Distance`, `Object?`,
`Car?`, `Terrain: boolean`.

```luau
local cmd = world.Create("Шлагбаум", {
    Position = Vector.new(1000, 0, 2000),
    Rotation = vector.create(0, 90, 0),
    Components = {
        Model = { File = "barrier/arm.s" },
        ["barrier/Barrier"] = { Reach = 300 },
    },
})
cmd.Finished:Once(function(ok)
    if ok then print("placed", cmd.Result.Id) end
end)
```

## An object

A handle to a world object. On the server its changes are commands applied
in phase 1 and reads give the snapshot; on the client only the player's
own view objects change, at once.

| Member | Signature | What |
|---|---|---|
| `Id` | `ObjectId` | a whole number below 2^53, lasting |
| `Name` | `string` | written on the server: a command |
| `Active` | `boolean` | written on the server: a command |
| `Parent` | `Object?` | |
| `Children` | `(self) -> { Object }` | |
| `Transform` | `TransformComponent` | `Position: Vector`, `Rotation: vector` (degrees), `Scale: vector` |
| `Get`, `Has` | `(self, typeName) -> Component?`, `-> boolean` | a component ([components](components.md)) |
| `Add` | `(self, typeName, fields?) -> Command<Component>` | adds a component |
| `Remove` | `(self, typeName) -> Command<nil>` | removes one |
| `Destroy` | `(self) -> Command<nil>` | removes the object |
| `AddTag`, `RemoveTag` | `(self, tag) -> Command<nil>` | a tag is 1 to 64 bytes |
| `HasTag`, `Tags` | `(self, tag) -> boolean`, `(self) -> { string }` | |
| `Changed` | `Event<(string)>` | a component changed; its type |
| `Destroying` | `Event<()>` | the object goes |
| `GetTable` | `(self) -> table` | the mod's own table on it, written at once; two mods' tables never meet |
| `Visual` | `Visual` (client) | how it looks at this player, below |

On the client a write to a world object's field is the error "<Type>.<Field>
is the server's: ask the server through `net`".

## `Visual`: how it looks at this player

Never sent, never saved: each player's game moves its own picture.

| Member | What |
|---|---|
| `Offset` | `vector`, local metres |
| `Rotation` | `vector`, degrees about x, y, z |
| `Scale` | `vector` |
| `Visible` | `boolean` |
| `Node(name)` | a node of its model, a `VisualNode` |

A `VisualNode` poses one node of the drawn model, in the node's own axes:

| Member | What |
|---|---|
| `Name` | as asked (any case); a name the shape has not poses nothing |
| `Visible` | false: its own parts hidden, its children still shown |
| `Offset` | `vector`, metres, within 1000 |
| `Rotation` | `vector`, degrees |
| `Scale` | `vector`, 0 to 100 each |
| `Animation` | `number?`: 0..1 of the node's own animation in the shape; nil: its rest |
| `Reset()` | back to the shape's own pose |

At most 1024 nodes at once a mod (a server's mod at a player: 512). A car's
`Visual` has `Node` only ([trains](trains.md)): the car itself is drawn
where the game puts it.

## The engine's components of objects

`Transform` (`Position`, `Rotation`, `Scale`), `Model` (`File`), `Light`
(`Colour`, `Intensity`, `Range`, `HalfAngle`, `Kind`), `MstsLink`
(`TileX`, `TileZ`, `Uid`), and the components the route converter makes.
`components.Types()` lists them all, `components.Describe` tells their
fields.
