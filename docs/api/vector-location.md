# Vector and Location

Positions in the API are **the route's metres**: X east, Y up, Z north,
in double precision. Mods never have to work with tiles. All **built**.

## Why not Luau's `vector`

Luau's own `vector` is single precision (float32). Far from the origin its
step grows: 0.0078 m at 100 km, 1 m at 10 000 km. MSTS and RTS routes lie
on a world grid of tiles, often thousands of km from tile 0, so a position
there needs doubles. Hence `Vector`.

Luau's `vector` stays for what is local and small: offsets on an object or
a car, directions, normals, colours.

## `Vector`

An immutable value of three doubles. Every `Vector` is one allocation;
arithmetic makes a new one.

| Member | Signature | What |
|---|---|---|
| `Vector.new` | `(x, y, z) -> Vector` | makes one |
| `Vector.Zero` | `Vector` | (0, 0, 0) |
| `X`, `Y`, `Z` | `number` | read only |
| `Length` | `(self) -> number` | its length |
| `Distance` | `(self, other: Vector) -> number` | the distance to another |
| `DistanceXYZ` | `(self, x, y, z) -> number` | the same, without making a `Vector` |
| `Unpack` | `(self) -> (number, number, number)` | its three numbers |
| `Offset` | `(self, dx, dy, dz) -> Vector` | moved by so many metres |
| `Add` | `(self, v: vector) -> Vector` | moved by a local `vector` |
| `ToLocal` | `(self, origin: Vector) -> vector` | float32 metres from a nearby origin (1 mm within 8 km) |
| `+`, `-` | with another `Vector` | |
| `*` | by a number | |
| `==`, `tostring` | | |

**Keep hot work cheap.** Near one place, turn positions into float32
`vector`s from a nearby origin, which allocate nothing, and back:

```luau
local origin = car.Place.Position          -- read once, keep in a local
local v = other:ToLocal(origin)             -- a vector, no allocation
local back = origin:Add(v * 0.5)            -- a Vector again
```

Reading a position (`obj.Transform.Position`, `car.Place.Position`) makes a
`Vector`: keep it in a local rather than reading it again in a loop.

## `Location`

A tile of the world grid (2048 m) and the metres in it from its centre, as
RTS data has them (`.w` files, the track database).

| Member | What |
|---|---|
| `Location.new(tileX, tileZ, x, y, z)` | makes one |
| `TileX`, `TileZ` | whole numbers |
| `X`, `Y`, `Z` | metres from the tile's centre |

`world.ToLocation(p)` and `world.FromLocation(l)` convert
([world](world.md)). `net` and `storage` carry both types.
