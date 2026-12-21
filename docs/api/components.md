# components

`local components = require("@openrts/components")`. Both sides.
**Built**, except where marked.

A component is a piece of data and behaviour on a world object or a car:
the engine's (`Transform`, `Model`, `Light`…) or a mod's own, written in
Luau.

## The module

| Member | Signature | Side | What |
|---|---|---|---|
| `Types` | `() -> { string }` | both | every component type the scene knows |
| `Describe` | `(typeName: string) -> TypeDescription?` | both | a type's fields, methods and events |
| `Emitted` | `Event<(Component, string, ...any)>` | server | a word from one of the mod's own components (`Emit`) |

`TypeDescription`: `Name`, `Label`, `Fields` (each a `FieldDescription`:
`Name`, `Kind`, `Label`, `Unit`, `Min?`, `Max?`, `Choices?`, `Replicated`,
`ReadOnly`, `Spawn`: set only as the thing is made, as a car's shape in
`CarData`), `Methods`, `Events`. `FieldKind`: `"boolean"`, `"integer"`,
`"real"`, `"text"`, `"vector"`, `"position"`, `"choice"`, `"object"`,
`"asset"`, `"list"`, `"structure"`.

## A component's handle

`obj:Get("Light")`, `car:Get("barrier/Barrier")`:

| Member | What |
|---|---|
| `Object` | the object it is on (a car's: the car) |
| `Car` | the car, for a component on a car; nil for a world object's |
| `Type` | `"Light"`, `"barrier/Barrier"` |
| `Enabled` | may be written (a command on the server) |
| its fields | by PascalCase names, checked against the description; written on the server as commands |
| `Set(fields)` | `-> Command<nil>`: several fields in one command (server) |
| `FieldChanged` | `Event<(string, any)>`: a field's name and its old value |
| `GetTable()` | the handle's own table, per mod |
| `Emit(name, …)` | server, its class's mod only: a word to the mod's code (`components.Emitted`); 16 values, 256 a tick |

A handle finds `h.X` in this order: the methods, the engine's members
(`Id`, `Object`, `Transform`), the declared fields, the handle's own table.

## A component in Luau

A file of `components/` fills the global `COMPONENT`; its type is
`<mod id>/<file name>`. The short name works while one mod has it.

```luau
-- components/Barrier.luau: the type "barrier/Barrier"
COMPONENT.Label = "Шлагбаум"
COMPONENT.Relevance = "Near"
COMPONENT.Radius = 1500
COMPONENT.NetRate = 2
COMPONENT.Fields = {
    Open = { Default = true, Label = "Открыт", Replicated = true },
    Reach = { Default = 300, Label = "Опускается, когда поезд ближе", Unit = "м", Min = 50, Max = 2000 },
}

function COMPONENT:Tick(dt: number)
    if SERVER then
        -- decide; writing self.Open is a command
    else
        -- move the picture through self.Object.Visual
    end
end
```

`ComponentClass`:

| Member | What | Status |
|---|---|---|
| `Label` | the inspector's name, Russian first | built |
| `Fields` | name → `FieldSpec` | built |
| `Version` | the fields' version | built |
| `Base` | a parent component's name: its fields and methods (`self.Base.Tick(self, dt)`) | built |
| `Relevance` | `"Always"`, `"Near"`, `"Owner"`, `"Crew"`: which players get it | built |
| `Radius` | metres for `"Near"`; 2000 when not given | built |
| `NetRate` | its changes a second at most | built |

`FieldSpec`: `Default`, `Label?`, `Unit?`, `Min?`, `Max?`, `Choices?`,
`Asset?` (`"model"`, `"texture"`, `"sound"`, `"document"`), `Replicated?`,
`Kind?` (`"integer"`, `"object"`). `Replicated` (a `Replication`):
`true`, `"Owner"`, `"Crew"`, `"Others"`, `"Initial"`; not given: the
server's only.

The callbacks a class may define (`self` is the component):

| Callback | When | Status |
|---|---|---|
| `Start(self)` | after the fields are set | built |
| `Tick(self, dt)` | every step: on the server in the mods' slot (a car's: in its train's step later), on the client every frame | built |
| `FieldChanged(self, name, old)` | a field changed (on the client also what arrived) | built |
| `Destroy(self)` | before it goes | built |
| `Save(self) -> any`, `Load(self, data)` | its own variables across a hot reload | built; in a saved game *planned* |
| `Migrate(self, fields, from)` | the fields of an older `Version` (a scene's file, a reload to a newer `Version`), before they are set: `self` is the class, `fields` a table by the fields' names as the file had them (a vector as `{ x, y, z }`), `from` the version they had; change `fields` or return another table | **built** |

The engine's names (`Light`, `Transform`) cannot be taken. A scene file
keeps a mod's component in snake_case: `{ type: "barrier/Barrier", open:
false, reach: 300 }`.

## Components on cars

A car takes components as an object does: `car:Get`, `car:Has`,
`car:Components()` ([trains](trains.md)).

**The engine's car components**, read only: `car:Get("Doors")` and the
rest give a frozen table of the moment; read again for a later one.

| Name | Type | Members |
|---|---|---|
| `Doors` | `EngineDoors` | `Open`, `Right`, `Left`, `GroupsOpen` (bit 1 right, bit 2 left), `Doors` (each an `EngineDoor`: `Name`, `Group`, `Open` 0..1; at a player only) |
| `Lights` | `EngineLights` | `Lit` (by the `.eng`'s light number), `Shining` |
| `Pantographs` | `EnginePantographs` | `Wanted` (8), `Up` (8); an electric engine's only |
| `Cargo` | `EngineCargo` | `Loadable`, `LoadMass`, `MassLimit`, `FillPercent`, `Loads`; single player only |
| `Brakes` | | *planned*: nil for now |

**A mod's components on a car** come from four levels; a later level
overrides an earlier one:

| # | Level | Where | Status |
|---|---|---|---|
| 1 | the pack | a stock rule (`TRAINS/OPENRTS/STOCK/*.luau`): `c.components` | built |
| 2 | the car's definition | its `.eng` / `.wag`: `ORTSComponents ( Component ( "door_lamp/DoorLamp" Blink ( 2 ) ) SetComponent ( … ) RemoveComponent ( … ) )` | built |
| 3 | the consist | the consist's rules | *planned* |
| 4 | the car itself | `car:AddComponent`, `car:RemoveComponent`, field writes | built (not kept in saved games yet) |

`car:ComponentLevel(typeName)` (server) says which level decided it:
`"pack"`, `"definition"`, `"consist"`, `"instance"`. Its own class's mod
writes a car component's fields without the `world` permission.
