# trains

`local trains = require("@openrts/trains")`. Both sides; commands on the
server. **Built**, except `Place` (*planned*); `CargoChanged` never fires
yet and `Car:Loads()` is empty.

## The module

| Member | Signature | Side | What |
|---|---|---|---|
| `All` | `() -> { Train }` | both | every train |
| `Get` | `(number: TrainNumber) -> Train?` | both | by its number |
| `Near` | `(point: Vector, radius: number) -> { Train }` | both | trains near a point |
| `Car` | `(id: WagonId) -> Car?` | both | a car by its lasting id |
| `Couple` | `(first: Train, second: Train) -> Command<Train>` | server | phase 3, permission `trains` |
| `Place` | `(consist: string, at: TrackPlace, options: PlaceOptions?) -> Command<Train>` | server | *planned*; `PlaceOptions`: `Number?`, `Name?`, `Forward?` |
| `Added`, `Removed` | `Event<(Train)>` | both | |
| `Spawning` | `Event<(TrainDraft)>` | server | a train before it is built ([below](#before-a-train-is-built)) |
| `Coupled` | `Event<(Train, { Car })>` | both | the train now, the cars taken in |
| `Parted` | `Event<(Train, Train)>` | both | the train, the part that left it |
| `Stopped`, `Started` | `Event<(Train)>` | both | its speed fell below or rose above 0.1 m/s |
| `KindChanged` | `Event<(Train, TrainKind)>` | both | the train, its old kind |
| `CrewChanged` | `Event<(Train)>` | both | its owners, crew or control rights |
| `CargoChanged` | `Event<(Car, { Load }, { Load }, Player?)>` | server | before, after, who; *planned*: never fires yet |

In single player the client sees the scene's trains.

## A train

`TrainKind`: `"player"`, `"static"`, `"traffic"`, `"loose"`.

| Member | Type | What |
|---|---|---|
| `Number` | `TrainNumber` | its id, never reused |
| `Name`, `Notes` | `string` | as the dispatcher gave them |
| `Kind` | `TrainKind` | |
| `Speed`, `Length`, `Mass`, `Moving` | m/s, m, kg, `boolean` | |
| `Version` | `number` | its structure's version: cars, owners, crew; a command made before it changed is stale |
| `Head`, `Rear` | `TrackPlace?` | nil while it is not on the track |
| `Cars()` | `{ Car }` | head to rear; a fresh list |
| `GetOwners()` | `{ Player }` | |
| `GetCrew()` | `Crew` | below |
| `GetAuthority()` | `Authority` | who computes it: `{ Kind = "server" }` or `{ Kind = "host", Player }` |
| `CanControl(who, equipment)` | `boolean` | may a player or a mod (`MOD`) work that equipment |
| `GetControlPermissions()` | `{ [EquipmentId]: ControlRight }` | each `ControlRight`: `Roles`, `Players`, `Mods` |
| `Platform()` | `Platform?` | the platform it stands at |
| `Segments()` | `{ Segment }` | its route's queue ([track](track.md)) |

**Commands** (server; permission `trains` and the train's control rights
for the mod; a train with no owner and no crew gives them to mods):

| Member | Signature | Phase |
|---|---|---|
| `Hand` | `(self, control: string, state: number) -> Command<nil>` | 1 |
| `Go`, `Stop`, `Turn` | `(self) -> Command<nil>` | 1 |
| `SetTraffic` | `(self, options: TrafficOptions) -> Command<nil>` | 1 |
| `Cut` | `(self, before: Car) -> Command<Train>`: that car and those behind it leave | 3 |
| `SetKind` | `(self, kind: TrainKind) -> Command<nil>` (not `"player"`) | 1 |
| `SetName`, `SetNotes` | `(self, text: string) -> Command<nil>` | 1 |
| `Remove` | `(self) -> Command<nil>` | 3 |

`TrafficOptions`: `TopSpeed?` (m/s, 0: its own), `Up?`, `Down?` (m/s²),
`Couple?`. These do what the server console's `hand`, `traffic`, `cut`,
`kind`, `name`, `notes` and `remove` do. A missing permission is a Luau
error, missing rights a refusal `"rights"`.

## Owners, crew, authority, rights

These are four separate things:

- **owners**: the players the train belongs to (`GetOwners`);
- **the crew**: who works it now, the driver and the assistant
  (`GetCrew`);
- **the authority**: who computes it, the server or a player's game
  (`GetAuthority`);
- **control rights**: who may work each piece of its equipment
  (`CanControl`, `GetControlPermissions`). `EquipmentId` is a string:
  `"BrakeValve395"`, `"Controller"` or a cab control's `.sd` name.

`Crew`: `GetMembers() -> { CrewMember }`, `GetDriver() -> CrewMember?`
(at the leading cab's controls), `GetAssistant() -> CrewMember?`. A
`CrewMember`: `GetRole()` (`"driver"` or `"assistant"`, a `CrewRole`),
`GetPlayer()`, `GetCab()` (the car he works in).

## A car

`CarKind`: `"engine"`, `"passenger"`, `"freight"`, `"tender"`, `"other"`.

| Member | Type | What |
|---|---|---|
| `Id` | `WagonId` | its lasting number, kept across couplings, cuts and saves |
| `Train` | `Train` | |
| `Flipped` | `boolean` | |
| `File` | `string` | its `.eng` / `.wag` |
| `Name`, `Kind`, `Mass`, `Speed` | | `Mass` is 0 on the server for now |
| `Place` | `TrackPlace?` | on the server its `Position` only for now |
| `Visual` | `CarVisual` (client) | `Node(name)` only ([world](world.md#visual-how-it-looks-at-this-player)) |
| `Get`, `Has`, `Components` | | its components ([components](components.md#components-on-cars)) |
| `AddComponent`, `RemoveComponent` | `-> Command<Component>`, `-> Command<nil>` | server, phase 1: the instance level |
| `ComponentLevel` | `(self, typeName) -> ComponentLevel?` | server; nil at a player |
| `GetData` | `(self, path: string) -> any` | a value of the car's data as it has it now ([below](#a-cars-data)) |
| `SetData` | `(self, path: string, value) -> Command<nil>` | server, phase 1: the value for this car alone |
| `ResetData` | `(self, path: string?) -> Command<nil>` | server, phase 1: the file's value again; no path: all of them |
| `Loads` | `() -> { Load }` | `Load = { Cargo, Mass }`; an empty list until the cars' cargo reaches mods |

`TrackPlace`: `Track` (an opaque `TrackId`; 0 when not known), `Offset`
(metres along it), `Forward`, `Position: Vector?`.

### A car's data

What a car's `.eng` / `.wag` gives every car of that file — its mass, its
brake forces, its couplers, a locomotive's power — can be read, and set for
one car alone, from Luau. The fields are described once, as the types
`CarData` and `EngineData`: `components.Describe("CarData")` lists them
with their units and ranges. A path is the fields' names with a dot between
the levels; a list's item goes by its number from 1; a locomotive's own
fields start with `Engine.`:

```luau
local force = car:GetData("Brakes.MaxBrakeForce")   -- N
car:SetData("Brakes.MaxBrakeForce", force * 0.85)   -- this car alone
car:SetData("Couplings.2.BreakTension", 3e6)        -- its rear coupler
car:SetData("Engine.MaxPower", 2.4e6)               -- a locomotive's
car:ResetData("Brakes.MaxBrakeForce")               -- the file's again
```

- `GetData` gives the value the car has now: its own when one was set, else
  its file's. It works on both sides; a player's game reads what the server
  set. A name that is not there, or one the engine keeps to itself, raises.
- `SetData` is a command of the server's side, done in phase 1. It needs
  the permission `cardata` (its own: `trains` does not give it, and it
  gives no control of trains). The car gets its own copy of its file's
  data; the file and the other cars of it are untouched. The server's
  physics reads the value from the train's next step. A saved placement
  keeps it with the car.
- Every value is checked, and the error says what is wrong: its type; a
  number must be finite and within the field's range (`Describe` gives
  `Min` and `Max`; masses, forces, pressures are never negative); a list's
  item must be there (`Couplings.3` of two couplers raises).
- Fields marked `Spawn` in the description (the shape, the length, the
  axles, the brake equipment's kind, the lights, the sounds) are set only
  as a car is made: `SetData` raises on them on a car there is; set them
  in `trains.Spawning`. One value at a time: a whole list or structure is
  not set.
- When a train appears (`trains.Added`), it is built: set what may change
  on the fly then; for a train a player or a dispatcher puts, the event
  comes before the train's first step. Example:
  `sdk/mods/examples/car_tuning`.
- The players' games get the values (and which mod set each) with the
  car, a player who joins later too, and set them on their own copy of
  the train. The car's inspector (F5, a right click on a car) shows each
  changed field: its value in the file, the value in force, the mod.
- A locomotive run by a legacy DLL computes its traction and its devices
  from its own files: the `Engine.` values set here do not reach the DLL.
  The car's mass and the wagons' values do, since the server computes them.

### Before a train is built

`trains.Spawning` (server) fires before a train is built: the handler gets
its draft and changes its cars' data, fields marked `Spawn` too. Nothing is
a command here: the values are written at once, and the train is built of
what stands after every mod's handler.

It fires on a server and in single player alike: both make a train ready
with the same code, so a mod behaves the same in both. In single player it
fires for the start train as well, before the game's first frame; a mod
that listens connects its handler in its main file, as below.

```luau
trains.Spawning:Connect(function(draft: TrainDraft)
    for _, car in draft.Cars do
        if car.File:find("gondola") then
            car:SetData("Length", car:GetData("Length") + 0.4)  -- a Spawn field
            car:SetData("Mass", 23500)
        end
    end
end)
```

| `TrainDraft` | Type | What |
|---|---|---|
| `Number` | `TrainNumber` | the train number it will have |
| `Name` | `string` | its name, may be empty |
| `Kind` | `TrainKind` | `"player"`, `"static"`, `"traffic"`, `"loose"` |
| `Cars` | `{ CarDraft }` | head to rear |

| `CarDraft` | Signature | What |
|---|---|---|
| `Index` | `number` | its place in the train, from 1 |
| `Id` | `WagonId` | the id the built car will have (`trains.Car(id)` after `trains.Added`) |
| `File` | `string` | its `.wag` / `.eng`, `"folder\name.wag"` |
| `Flipped` | `boolean` | |
| `GetData` | `(self, path: string) -> any` | the value as it stands in the draft |
| `SetData` | `(self, path: string, value)` | written at once; needs `cardata`; raises with the reason when the value does not fit |
| `ResetData` | `(self, path: string?) -> boolean` | the file's value again; false: none was set |

- Mods are called in the load order; each sees what the ones before set.
- A wrong value raises at the write (wrap it in `pcall` to go on); the
  train is built without it.
- After the handlers the server builds the train. If it does not build as
  changed (too long for its place, into another train), it is built again
  without the mods' changes and the journal says so.
- The draft lives only inside the event: a `CarDraft` kept for later
  raises. Use `trains.Added` and `trains.Car(id)` from then on.
- The values are kept on the built cars as any set by `car:SetData`: the
  players get them, a saved placement keeps them.

```luau
for _, train in trains.All() do
    if train.Kind == "traffic" and not train.Moving then
        train:Go()
    end
end
```
