--!strict
-- openrts.d.luau: type definitions of openRTS's mods API, for luau-lsp.
--
-- THE API OF docs/mods-api.md, STAGE 1 BUILT (2026-12-18, mods/, its §1.8):
-- Vector, Location, Connection, Event, Command (no Result yet), Timer, the
-- globals (SERVER, CLIENT, IsValid, tr, trf, MOD, print, require), util,
-- time, world.ToLocation / FromLocation, components.Types / Describe and
-- the handles' fields. The rest is the plan of stages 2-6: a mod that
-- requires such a module gets the error "comes with stage N". The display
-- scripts' globals at the end exist too (surface, CurTime, the text
-- alignments: viewer/src/display_script.cpp). The file the game ships will
-- be generated from the engine's registry of types (docs/scripting.md,
-- "Inside and the tools"), with every component's fields; this one is
-- written by hand to match docs/mods-api.md and changes with it.
--
-- Decided 2026-12-14 (docs/mods-api.md, "Decided 2026-12-14"):
-- - server mods read an immutable snapshot of the previous tick and change
--   the simulation only by commands (Command<T>), checked for rights,
--   staleness and conflicts;
-- - a train's owners, crew (driver, assistant), authority and control
--   rights are separate (Train:GetOwners, GetCrew, GetAuthority,
--   CanControl);
-- - a hot reload reloads the whole mod between ticks;
-- - a car's components come from four levels (pack, definition, consist,
--   instance) and stay with its WagonId;
-- - public coordinates are the route's metres as Vector (three doubles),
--   with Location (a tile and the metres in it) for RTS data;
-- - no internal layout, pointers or array indices: lasting ids and handles.
--
-- Native modules (built 2026-12-19, docs/mods-api.md "Native modules"):
-- require("@native/<name>") gives what the mod's own DLL made in its
-- open(): a table of its functions, typed by the module's author (`any`
-- here). It raises with the reason when the module may not load.
--
-- Use (proposed): luau-lsp's "luau-lsp.types.definitionFiles" names this
-- file. The engine's modules come by require("@openrts/<module>") through
-- an alias in the mod's .luaurc ({ "aliases": { "openrts": "<sdk>/mods/
-- types/openrts" } }), whose stub files return the module types below
-- (`return (nil :: any) :: TrainsModule`).
--
-- Names: PascalCase in Luau; the files (scenes, mod.json5) keep snake_case.
-- Units: metres, seconds, m/s, kg, N, atm (kgf/cm²), degrees.
-- Sides: [S] the server's state only, [C] the client's only, else both.
-- Phases (server): [→1] [→3] [→4] a command applied in that phase of the
-- tick; [→5] sent to the players in the outputs phase.

------------------------------------------------------------------------
-- Ids: lasting ids only, never the engine's array indices
------------------------------------------------------------------------

type ObjectId = number -- a world object's, below 2^53 (docs/scene.md)
type WagonId = number -- a car's lasting number (TrainCar::lasting, the v2 car id)
type TrainNumber = number -- a train's number, never reused, below 2^32
type PlayerId = number -- the session's
type TrackId = number -- opaque: a piece of track; no arithmetic, not an index
type EquipmentId = string -- "BrakeValve395", "Controller", or a cab control's .sd name

------------------------------------------------------------------------
-- Coordinates (decided 2026-12-14; docs/mods-api.md, "Coordinates")
------------------------------------------------------------------------

-- A position in the route's metres: X east, Y up, Z north, in doubles.
-- Luau's own `vector` is float32 (0.0078 m steps at 100 km, 1 m at
-- 10 000 km from the origin), so a position is this userdata instead: an
-- immutable value, one allocation each. For hot work near one place, turn
-- positions into float32 `vector`s from a nearby origin (ToLocal) and back
-- (Add).
declare class Vector
	X: number
	Y: number
	Z: number
	function Length(self): number
	function Distance(self, other: Vector): number
	function DistanceXYZ(self, x: number, y: number, z: number): number
	function Unpack(self): (number, number, number)
	function Offset(self, dx: number, dy: number, dz: number): Vector
	function Add(self, v: vector): Vector -- a local offset in metres
	function ToLocal(self, origin: Vector): vector -- float32 metres from origin
	function __add(self, other: Vector): Vector
	function __sub(self, other: Vector): Vector
	function __mul(self, k: number): Vector
	function __eq(self, other: Vector): boolean
	function __tostring(self): string
end

declare Vector: {
	new: (x: number, y: number, z: number) -> Vector,
	Zero: Vector,
}

-- A tile of the world grid (2048 m) and the metres in it from its centre,
-- as RTS data has them (.w files, the track database, MstsLink).
declare class Location
	TileX: number -- whole
	TileZ: number -- whole
	X: number
	Y: number
	Z: number
end

declare Location: {
	new: (tileX: number, tileZ: number, x: number, y: number, z: number) -> Location,
}

------------------------------------------------------------------------
-- Common types
------------------------------------------------------------------------

type Connection = {
	Connected: boolean,
	Disconnect: (self: Connection) -> (),
}

-- An event: handlers are called in the order they connected. On the
-- server in the mods' slot of the inputs phase, on the client at the
-- frame's start.
type Event<T...> = {
	Connect: (self: Event<T...>, handler: (T...) -> ()) -> Connection,
	Once: (self: Event<T...>, handler: (T...) -> ()) -> Connection,
}

-- What a change of the simulation's state gives back at once (decided
-- 2026-12-14: no direct writes). Applied in its owner's phase of the same
-- tick, checked for rights, staleness and conflicts; Finished fires at the
-- next tick's mods' slot.
type CommandStatus = "queued" | "done" | "refused"
type Refusal = "rights" | "stale" | "conflict" | "rule" | "limit"
type Command<T> = {
	Status: CommandStatus,
	Refusal: Refusal?,
	Reason: string?, -- why it was refused, in the game's language (Russian first)
	Result: T?, -- what it made (a train placed, a segment queued, an object)
	Finished: Event<(boolean, string?, Refusal?)>, -- ok, reason, refusal
}

type Timer = {
	Active: boolean,
	Cancel: (self: Timer) -> (),
}

------------------------------------------------------------------------
-- Globals
------------------------------------------------------------------------

declare SERVER: boolean -- true in the server's state
declare CLIENT: boolean -- true in the client's state

-- A handle that still points at a living object, car, train, player...
declare function IsValid(value: any): boolean

-- The mod's own text in the player's language (locale/<language>.json5,
-- then locale/ru.json5, then the key itself); trf fills {1}, {2}, ...
declare function tr(key: string): string
declare function trf(key: string, ...: any): string

type ModSide = "server" | "client"
type ModInfo = {
	Id: string,
	Name: string,
	Version: string,
	Api: string, -- the API version mod.json5 states, "1.0"
	Side: ModSide,
	Settings: { [string]: any }, -- mod.json5's settings as the admin or player set them
	SettingsChanged: Event<(string)>, -- a setting's name
	Unloading: Event<()>, -- before the end or a reload's switch: write what is left
	-- The mod's state kept across a hot reload (set these to functions;
	-- mods-api.md §1.9, §9.3): Save on the running version, then Load(data)
	-- on the new one, both before the switch; an error in either keeps the
	-- old version running. Hand over plain values: the old version's
	-- functions stop working at the switch. `mod reload <id> fresh` calls neither.
	Save: (() -> any)?,
	Load: ((data: any) -> ())?,
}
declare MOD: ModInfo

------------------------------------------------------------------------
-- util
------------------------------------------------------------------------

type UtilModule = {
	-- Timers in the game's time; they stand while it is paused.
	After: (seconds: number, handler: () -> ()) -> Timer,
	Every: (seconds: number, handler: () -> ()) -> Timer,
	-- Journal lines with the mod's id; print() is Log.Info.
	Log: {
		Info: (...any) -> (),
		Warn: (...any) -> (),
		Error: (...any) -> (),
	},
	-- A live value in the "Scripts" window.
	Debug: (name: string, value: any) -> (),
	Json5: {
		Encode: (value: any, options: { Json: boolean?, Indent: boolean? }?) -> string,
		Decode: (text: string) -> any,
	},
	Units: {
		KmhToMs: (kmh: number) -> number,
		MsToKmh: (ms: number) -> number,
		AtmToMPa: (atm: number) -> number,
		MPaToAtm: (mpa: number) -> number,
	},
	ApiVersion: string, -- the game's API version, "1.0"
}

------------------------------------------------------------------------
-- time
------------------------------------------------------------------------

type TimeModule = {
	Now: () -> number, -- s of game time since the session began
	TimeOfDay: () -> number, -- s since midnight
	Paused: boolean,
	Speed: number, -- 1 .. 3600
	Step: Event<(number)>, -- [S] every tick, its length
	Frame: Event<(number)>, -- [C] every drawn frame, its real length
	PauseChanged: Event<(boolean)>,
	SetTimeOfDay: (seconds: number) -> Command<nil>, -- [S] [→1] permission "time"
	SetSpeed: (speed: number) -> Command<nil>, -- [S] [→1] permission "time"
	SetPaused: (paused: boolean) -> Command<nil>, -- [S] [→1] permission "time"
}

------------------------------------------------------------------------
-- world, objects
------------------------------------------------------------------------

type Season = "spring" | "summer" | "autumn" | "winter"
type WeatherKind = "clear" | "rain" | "snow" | "storm"
type Weather = { Kind: WeatherKind, Dynamic: boolean }
type RouteInfo = { Id: string, Name: string, Folder: string }

-- A node of a drawn model posed at this client (Visual:Node, built
-- 2026-12-18): in the node's own axes, after the shape's own matrix. One
-- handle a name (any case); a name the shape has not poses nothing. At
-- most 1024 at once a mod (a server's mod at a player: 512).
type VisualNode = {
	Name: string, -- as asked
	Visible: boolean, -- false: its own parts hidden, its children still shown
	Offset: vector, -- metres, within 1000
	Rotation: vector, -- degrees about x, y, z
	Scale: vector, -- 0 to 100 each
	Animation: number?, -- 0..1 of the node's own animation in the shape; nil: its rest
	Reset: (self: VisualNode) -> (), -- back to the shape's own pose (the handle gone)
}

-- How an object looks at this client: never sent, never saved.
type Visual = {
	Offset: vector, -- local metres
	Rotation: vector, -- degrees about x, y, z
	Scale: vector,
	Visible: boolean,
	Node: (self: Visual, name: string) -> VisualNode, -- a node of its model
}

-- A car's look at this client: its model's nodes only (the car itself is
-- drawn where the game puts it).
type CarVisual = {
	Node: (self: CarVisual, name: string) -> VisualNode,
}

-- The engine's Transform component as Luau sees it.
type TransformComponent = {
	Position: Vector, -- the route's metres (a double position in the scene)
	Rotation: vector, -- degrees
	Scale: vector,
}

-- A world object (stage 4, built 2026-12-18). On the server, changes from the mods' slot are commands
-- applied in phase 1 (writing Name or Active queues one too); reads give
-- the snapshot. On the client only its own view objects change, at once
-- (their commands are "done" straight away).
type Object = {
	Id: ObjectId,
	Name: string,
	Active: boolean,
	Parent: Object?,
	Transform: TransformComponent,
	Visual: Visual, -- [C]
	Changed: Event<(string)>, -- a component's type
	Destroying: Event<()>,
	Children: (self: Object) -> { Object },
	Get: (self: Object, typeName: string) -> Component?,
	Has: (self: Object, typeName: string) -> boolean,
	Add: (self: Object, typeName: string, fields: { [string]: any }?) -> Command<Component>, -- [→1]
	Remove: (self: Object, typeName: string) -> Command<nil>, -- [→1]
	Destroy: (self: Object) -> Command<nil>, -- [→1]
	AddTag: (self: Object, tag: string) -> Command<nil>, -- [→1]
	RemoveTag: (self: Object, tag: string) -> Command<nil>, -- [→1]
	HasTag: (self: Object, tag: string) -> boolean,
	Tags: (self: Object) -> { string },
	GetTable: (self: Object) -> { [any]: any }, -- the mod's own: written at once
}

type RayHit = {
	Position: Vector,
	Normal: vector,
	Distance: number,
	Object: Object?,
	Car: Car?,
	Terrain: boolean,
}

type CreateOptions = {
	Parent: Object?,
	Position: Vector?,
	Rotation: vector?, -- degrees
	Tags: { string }?,
	Components: { [string]: { [string]: any } }?, -- type -> its fields
}

type WorldModule = {
	Route: RouteInfo,
	Find: (id: ObjectId) -> Object?,
	FindByName: (name: string) -> { Object },
	WithTag: (tag: string) -> { Object },
	WithComponent: (typeName: string) -> { Object },
	InRadius: (point: Vector, radius: number) -> { Object },
	-- [S] [→1] a networked object of the world, permission "world";
	-- [C] an object of the view only, done at once.
	Create: (name: string, options: CreateOptions?) -> Command<Object>,
	ToLocation: (point: Vector) -> Location,
	FromLocation: (location: Location) -> Vector,
	ToLatLon: (point: Vector) -> (number, number),
	GroundHeight: (point: Vector) -> number?, -- nil off the terrain
	-- Stage 2 (2026-12-18): the terrain only (Object and Car nil); direction a vector or a Vector, length up to 10 km.
	Raycast: (from: Vector, direction: vector | Vector, length: number) -> RayHit?,
	Weather: Weather,
	Season: Season,
	WeatherChanged: Event<(Weather)>,
	SetWeather: (kind: WeatherKind, options: { Dynamic: boolean?, Seed: number? }?) -> Command<nil>, -- [S] [→1] "world"
	SetSeason: (season: Season) -> Command<nil>, -- [S] [→1] "world"
}

------------------------------------------------------------------------
-- components and the reflection
------------------------------------------------------------------------

-- A component's handle: the engine's members, then its declared fields by
-- name (PascalCase), then the handle's own table. A field written from the
-- server's mods' slot is a command applied in phase 1 (reads give the
-- snapshot until then). A car component's Tick runs in the mods' slot too
-- (built 2026-12-18); in its train's island with protocol v2's step 4.
-- Its own class's mod writes a car component's fields without "world".
type Component = {
	Object: Object | Car, -- a car's component: the car (its object is hidden)
	Car: Car?, -- the car, for a component on a car; nil for a world object's
	Type: string, -- "Light", "barrier/Barrier"
	Enabled: boolean,
	FieldChanged: Event<(string, any)>, -- the field's name, its old value
	Set: (self: Component, fields: { [string]: any }) -> Command<nil>, -- [S] [→1] with its result
	GetTable: (self: Component) -> { [any]: any },
	-- [S] A component's word to its mod's code (components.Emitted, the next
	-- mods' slot): its class's mod only, 16 values, 256 a tick a mod; at a
	-- player an error (built 2026-12-18).
	Emit: (self: Component, name: string, ...any) -> (),
	[string]: any,
}

-- "Owner": a car's: the train's owners; a world object's: the server only.
-- "Crew": a car's: the train's crew (proposed).
type Replication = boolean | "Owner" | "Crew" | "Others" | "Initial"
type FieldSpec = {
	Default: any, -- a Vector for a position field (kind "position")
	Label: string?,
	Unit: string?,
	Min: number?,
	Max: number?,
	Choices: { string }?,
	Asset: string?, -- "model", "texture", "sound", "document"
	Replicated: Replication?, -- not given: the server's only
	Kind: ("integer" | "object")?, -- a whole number; an object's id
}

-- The class a file of components/ fills (Garry's Mod's ENT).
type ComponentClass = {
	Label: string?,
	Version: number?,
	Base: string?,
	Fields: { [string]: FieldSpec }?,
	Relevance: ("Always" | "Near" | "Owner" | "Crew")?,
	Radius: number?, -- m, for "Near"
	NetRate: number?, -- changes a second at most
	-- Callbacks the class may define (self is the component):
	-- Start(self), Tick(self, dt), FieldChanged(self, name, old),
	-- Destroy(self), Save(self) -> any, Load(self, data) (across a reload).
	-- Migrate(self, fields, from): the fields of an older Version (a scene's
	-- file, a reload to a newer Version) before they are set; self is the
	-- class, fields a table by the fields' names as the file had them (a
	-- vector as { x, y, z }), from the version they had; it changes fields
	-- or returns another table.
	[string]: any,
}

-- In a file of components/ only.
declare COMPONENT: ComponentClass
-- The same class from any module, for the types in the editor.
declare function component(name: string): ComponentClass

type FieldKind = "boolean" | "integer" | "real" | "text" | "vector" | "position" | "choice" | "object" | "asset" | "list" | "structure"
type FieldDescription = {
	Name: string,
	Kind: FieldKind,
	Label: string,
	Unit: string,
	Min: number?,
	Max: number?,
	Choices: { string }?,
	Replicated: boolean,
	ReadOnly: boolean,
	Spawn: boolean, -- set only as the thing is made (a car's shape, length, axles)
}
type TypeDescription = {
	Name: string,
	Label: string,
	Fields: { FieldDescription }, -- without those the engine keeps to itself
	Methods: { string }, -- "Set", "Emit", a class's own functions, the type's described methods
	Events: { string }, -- "FieldChanged"; "Changed", "Destroying" for Describe("Object")
}

type ComponentsModule = {
	Types: () -> { string },
	Describe: (typeName: string) -> TypeDescription?,
	Emitted: Event<(Component, string, ...any)>, -- [S] its own components' words (Emit)
}

------------------------------------------------------------------------
-- trains: owners, crew, authority, control rights (decided 2026-12-14)
------------------------------------------------------------------------

type TrainKind = "player" | "static" | "traffic" | "loose"
type CarKind = "engine" | "passenger" | "freight" | "tender" | "other"
type Load = { Cargo: string, Mass: number } -- kg

-- A place on the track: an opaque piece of track and the metres along it,
-- facing along it or against it.
type TrackPlace = {
	Track: TrackId, -- 0: not known (a car's place on the server: its Position only, 2026-12-18)
	Offset: number,
	Forward: boolean,
	Position: Vector?,
}

-- Which of the four levels decided a car's component.
type ComponentLevel = "pack" | "definition" | "consist" | "instance"

type Car = {
	Id: WagonId, -- kept across couplings, cuts and saves
	Train: Train,
	Flipped: boolean,
	File: string, -- the .eng / .wag
	Name: string,
	Kind: CarKind,
	Mass: number,
	Speed: number,
	Place: TrackPlace?,
	Visual: CarVisual, -- [C]
	-- Its mods' components (built 2026-12-18), by a type's name without
	-- case, short while one mod has it. The engine's own, read only (stage
	-- 6, built 2026-12-18): "Doors", "Lights", "Pantographs", "Cargo" give
	-- a frozen table of the moment (types below), nil on a car without
	-- them; "Brakes" not yet (nil).
	Get: (self: Car, typeName: string) -> Component?,
	Has: (self: Car, typeName: string) -> boolean,
	Components: (self: Car) -> { Component },
	-- The instance level of its components: [S] [→1]; a class of another
	-- mod needs "world". Kept while the car is on the track (not in saves).
	AddComponent: (self: Car, typeName: string, fields: { [string]: any }?) -> Command<Component>,
	RemoveComponent: (self: Car, typeName: string) -> Command<nil>,
	ComponentLevel: (self: Car, typeName: string) -> ComponentLevel?, -- [S]; nil at a player
	-- Its data (built 2026-12-19): what the car's file gives every car of
	-- it, by the names of components.Describe("CarData") and "EngineData"
	-- with a dot between the levels ("Mass", "Brakes.MaxBrakeForce",
	-- "Couplings.2.BreakTension", "Engine.MaxPower"). GetData: the value
	-- the car has now (its own when one was set); raises on a name that is
	-- not there or is the engine's own. SetData [S] [→1] "cardata": for
	-- this car alone, read by the server's physics from the train's next
	-- step, kept with the car in a saved placement; the value is checked
	-- (its type, a number finite and within the field's Min and Max, a
	-- list's item there) and the call raises with the reason; raises on a
	-- field set only as the car is made (Spawn in its description: set
	-- those in trains.Spawning). ResetData [S] [→1] "cardata": the file's
	-- value again (no path: all of them).
	GetData: (self: Car, path: string) -> any,
	SetData: (self: Car, path: string, value: boolean | number | string) -> Command<nil>,
	ResetData: (self: Car, path: string?) -> Command<nil>,
	Loads: (self: Car) -> { Load }, -- an empty list until the cars' cargo reaches the mods
}

-- A train before it is built (trains.Spawning, built 2026-12-19): its
-- cars' data read and set at once, Spawn fields too. It lives only inside
-- the event: a CarDraft kept for later raises.
type CarDraft = {
	Index: number, -- its place in the train, from 1
	Id: WagonId, -- the built car's id
	File: string,
	Flipped: boolean,
	GetData: (self: CarDraft, path: string) -> any,
	-- "cardata". Written at once; raises with the reason when it does not fit.
	SetData: (self: CarDraft, path: string, value: boolean | number | string | Vector) -> (),
	ResetData: (self: CarDraft, path: string?) -> boolean, -- "cardata"; false: none was set
}

type TrainDraft = {
	Number: TrainNumber,
	Name: string,
	Kind: TrainKind,
	Cars: { CarDraft }, -- head to rear
}

type CrewRole = "driver" | "assistant"

type CrewMember = {
	GetRole: (self: CrewMember) -> CrewRole,
	GetPlayer: (self: CrewMember) -> Player,
	GetCab: (self: CrewMember) -> Car, -- the cab he works in
}

-- The players who work the train, from the game's owners and helpers
-- (docs/train-owners.md).
type Crew = {
	GetMembers: (self: Crew) -> { CrewMember },
	GetDriver: (self: Crew) -> CrewMember?, -- at the leading cab's controls
	GetAssistant: (self: Crew) -> CrewMember?, -- the driver's assistant in that cab
}

-- The host that computes the train: the server (from step 3, every train),
-- or an owner's openRTS while a train is still run there.
type Authority = { Kind: "server" | "host", Player: Player? }

-- Who may work a piece of equipment.
type ControlRight = {
	Roles: { CrewRole },
	Players: { Player },
	Mods: { string }, -- mod ids
}

type TrafficOptions = {
	TopSpeed: number?, -- m/s, 0: its own
	Up: number?, -- m/s²
	Down: number?, -- m/s²
	Couple: boolean?,
}

type Train = {
	Number: TrainNumber, -- its id
	Name: string,
	Notes: string,
	Kind: TrainKind,
	Speed: number,
	Length: number,
	Mass: number,
	Moving: boolean,
	Version: number, -- its structure's: cars, owners, crew (a command made before it changed is stale)
	Head: TrackPlace?, -- nil while it is not on the track
	Rear: TrackPlace?,
	Cars: (self: Train) -> { Car }, -- head to rear; a fresh list
	GetOwners: (self: Train) -> { Player },
	GetCrew: (self: Train) -> Crew,
	GetAuthority: (self: Train) -> Authority,
	CanControl: (self: Train, who: Player | ModInfo, equipment: EquipmentId) -> boolean,
	GetControlPermissions: (self: Train) -> { [EquipmentId]: ControlRight },
	Platform: (self: Train) -> Platform?,
	Segments: (self: Train) -> { Segment },
	-- [S] commands, permission "trains" and the train's control rights for
	-- the mod (on a train with no owner and no crew a mod has them):
	Hand: (self: Train, control: string, state: number) -> Command<nil>, -- [→1]
	Go: (self: Train) -> Command<nil>, -- [→1]
	Stop: (self: Train) -> Command<nil>, -- [→1]
	Turn: (self: Train) -> Command<nil>, -- [→1]
	SetTraffic: (self: Train, options: TrafficOptions) -> Command<nil>, -- [→1]
	Cut: (self: Train, before: Car) -> Command<Train>, -- [→3] that car and those behind it leave
	SetKind: (self: Train, kind: TrainKind) -> Command<nil>, -- [→1]
	SetName: (self: Train, text: string) -> Command<nil>, -- [→1]
	SetNotes: (self: Train, text: string) -> Command<nil>, -- [→1]
	Remove: (self: Train) -> Command<nil>, -- [→3]
}

type PlaceOptions = { Number: TrainNumber?, Name: string?, Forward: boolean? }

type TrainsModule = {
	All: () -> { Train },
	Get: (number: TrainNumber) -> Train?,
	Near: (point: Vector, radius: number) -> { Train },
	Car: (id: WagonId) -> Car?,
	Couple: (first: Train, second: Train) -> Command<Train>, -- [S] [→3] "trains"
	Place: (consist: string, at: TrackPlace, options: PlaceOptions?) -> Command<Train>, -- [S] [→3] "trains" (planned, not built)
	Added: Event<(Train)>,
	Removed: Event<(Train)>,
	-- [S] Before a train is built: the handlers change its draft (in the
	-- load order); the train is built of what stands after them, or
	-- without the mods' changes when it does not build with them.
	Spawning: Event<(TrainDraft)>,
	Coupled: Event<(Train, { Car })>, -- the train now, the cars taken in
	Parted: Event<(Train, Train)>, -- the train, the part that left it
	Stopped: Event<(Train)>,
	Started: Event<(Train)>,
	KindChanged: Event<(Train, TrainKind)>, -- the train, its old kind
	CrewChanged: Event<(Train)>, -- its owners, crew or control rights
	CargoChanged: Event<(Car, { Load }, { Load }, Player?)>, -- [S] before, after, who (planned: never fires yet)
}

------------------------------------------------------------------------
-- track: the interlocking's API (the dispatcher's work, any train)
------------------------------------------------------------------------

type Switch = {
	Id: number, -- opaque
	Branch: number,
	Branches: number,
	Locked: boolean, -- by a dispatcher, against players and mods
	Held: boolean, -- by a route
	Occupied: boolean,
	Position: Vector,
	Throw: (self: Switch, branch: number) -> Command<nil>, -- [S] [→4] "track"
	Lock: (self: Switch, locked: boolean) -> Command<nil>, -- [S] [→4] "track"
}

type SignalMode = "manual" | "open" | "auto"
type Signal = {
	Id: number, -- opaque
	Name: string, -- its name in the route database (литера)
	Aspect: string, -- "STOP", "STOP_AND_PROCEED", "RESTRICTING", "APPROACH_1", "CLEAR_2", ...
	Mode: SignalMode,
	Dispatcher: boolean, -- its aspect picked by a dispatcher
	Position: Vector,
	Place: TrackPlace,
	SetAspect: (self: Signal, aspect: string) -> Command<nil>, -- [S] [→4] "track"
	Open: (self: Signal) -> Command<nil>,
	Auto: (self: Signal) -> Command<nil>,
	Close: (self: Signal) -> Command<nil>,
	Default: (self: Signal) -> Command<nil>,
}

type Platform = { Id: number, Name: string, Station: string, Length: number, Place: TrackPlace }

type StationRoute = {
	Id: number, -- opaque
	Name: string,
	Station: string,
	From: string,
	To: string,
	Flags: number,
	Laid: boolean,
}

type RouteChoice = {
	Route: StationRoute,
	Back: boolean, -- taken from its end
	Rear: boolean, -- the train runs it rear first
	MainTrack: boolean,
	WrongTrack: boolean,
	TrackLength: number?, -- m, onto a station track ("[П]")
	Distance: number, -- m to its start
}

type SegmentState = "waiting" | "set" | "partial" | "occupied" | "passed" | "cancelled"
type Segment = {
	Id: number, -- opaque
	Train: Train,
	Route: StationRoute,
	Back: boolean,
	Hold: boolean,
	Rear: boolean,
	Priority: number,
	State: SegmentState,
	Why: string?, -- why it waits, as the consoles show it
	Cancel: (self: Segment) -> Command<nil>, -- [S] [→4] "track"
}

type SegmentOptions = { Back: boolean?, Hold: boolean?, Rear: boolean?, Priority: number? }

type TrackModule = {
	Locate: (point: Vector) -> TrackPlace?,
	Switch: (id: number) -> Switch?,
	Switches: () -> { Switch },
	SwitchesNear: (point: Vector, radius: number) -> { Switch },
	Signal: (idOrName: number | string) -> Signal?,
	Signals: (filter: string?) -> { Signal },
	Stations: () -> { string },
	Routes: (station: string, filter: string?) -> { StationRoute },
	Next: (train: Train, options: { Back: boolean? }?) -> { RouteChoice },
	-- [S] [→4] "track": for any train, players' trains too
	QueueSegment: (train: Train, route: StationRoute, options: SegmentOptions?) -> Command<Segment>,
	Segments: () -> { Segment },
	RouteTo: (train: Train, signals: { Signal | string }) -> Command<nil>, -- [S] [→4] "track"
	CancelRoute: (train: Train) -> Command<nil>, -- [S] [→4] "track"
	LimitAt: (place: TrackPlace) -> number, -- m/s, 0: none known (planned: an error for now)
	Mileage: (place: TrackPlace) -> (number, number), -- km, picket (planned: an error for now)
	Platforms: (station: string?) -> { Platform },
	PlatformAt: (place: TrackPlace) -> Platform?,
	StationAt: (place: TrackPlace) -> string?,
	SwitchChanged: Event<(Switch)>,
	SignalChanged: Event<(Signal, string)>, -- the signal, its old aspect
	SegmentChanged: Event<(Segment)>,
}

------------------------------------------------------------------------
-- players
------------------------------------------------------------------------

type Role = "player" | "helper" | "dispatcher" | "admin" | "observer" -- the session's
type MessageKind = "box" | "hint" | "line"

type Player = {
	Id: PlayerId,
	Nick: string,
	Role: Role,
	Connected: boolean,
	Seat: Car?, -- the car he is in
	Position: Vector?, -- where his camera is
	OwnedTrains: (self: Player) -> { Train },
	CrewTrain: (self: Player) -> (Train?, CrewRole?), -- the train he works, his role
	Message: (self: Player, text: string, kind: MessageKind?) -> (boolean, string?), -- [S] "players": sent at once, or why not
}

type PlayersModule = {
	All: () -> { Player }, -- [S]
	Get: (id: PlayerId) -> Player?, -- [S]
	ByNick: (nick: string) -> Player?, -- [S]
	Local: Player?, -- [C] this client's own player
	Joined: Event<(Player)>, -- [S]
	Left: Event<(Player)>, -- [S]
	RoleChanged: Event<(Player, Role)>, -- [S] the player, his old role
}

------------------------------------------------------------------------
-- net
------------------------------------------------------------------------

type NetEventOptions = {
	Unreliable: boolean?, -- "the latest wins": an older one on its way is dropped
	MaxSize: number?, -- bytes packed; default 16 KB, at most 64 KB
	MaxRate: number?, -- a second, from each player; default 20
}

-- Values: nil, booleans, numbers, strings, vectors, Vectors, Locations,
-- handles (sent as their ids, found again on the other side or nil),
-- tables of those.
type NetEvent = {
	Name: string,
	OnServer: Event<(Player, ...any)>, -- [S]
	OnClient: Event<(...any)>, -- [C]
	FireServer: (self: NetEvent, ...any) -> (), -- [C]
	FireClient: (self: NetEvent, player: Player, ...any) -> (), -- [S] [→5]
	FireAll: (self: NetEvent, ...any) -> (), -- [S] [→5]
	FireNear: (self: NetEvent, point: Vector, radius: number, ...any) -> (), -- [S] [→5]
}

type NetModule = {
	Event: (name: string, options: NetEventOptions?) -> NetEvent,
}

------------------------------------------------------------------------
-- storage (the mod's own: written at once)
------------------------------------------------------------------------

-- Values: nil, booleans, numbers, strings, vectors, Vectors, Locations,
-- tables of those; no handles (keep their Id).
type KeyStore = {
	Get: (self: KeyStore, key: string) -> any,
	Set: (self: KeyStore, key: string, value: any) -> (),
	Remove: (self: KeyStore, key: string) -> (),
	Keys: (self: KeyStore) -> { string },
}

type FileStore = {
	Read: (self: FileStore, name: string) -> string?,
	Write: (self: FileStore, name: string, text: string) -> (),
	Append: (self: FileStore, name: string, text: string) -> (),
	Remove: (self: FileStore, name: string) -> (),
	List: (self: FileStore) -> { string },
}

type StorageModule = {
	Save: KeyStore, -- [S] kept in the saved game
	Server: FileStore, -- [S] files in the server's folder of the mod, permission "files"
	Player: KeyStore, -- [C] the player's settings for this mod
}

------------------------------------------------------------------------
-- ui (RmlUi) -- built 2026-12-18 (stage 3, docs/mods-api.md §6.10)
------------------------------------------------------------------------

-- A click in a document: data-event-click="name(value)".
type UiEvent = {
	Name: string,
	Value: string, -- its first argument as text ("" when none)
	Number: number?, -- and as a number
	Values: { [string]: string }, -- the document's fields (input, select, textarea) by name
}

type Element = {
	ElementId: string, -- its id="..." (Id is the handle's own number)
	InnerRml: string, -- read and set
	SetClass: (self: Element, name: string, on: boolean) -> (),
	SetAttribute: (self: Element, name: string, value: string) -> (), -- never on*
	Focus: (self: Element) -> (),
}

type Document = {
	Id: number,
	Path: string,
	Model: { [string]: any }, -- a member set redraws what shows it
	Visible: boolean, -- read and set
	-- A click's handler by the name the markup calls; "Closed": the player
	-- closed its window (it is hidden, not gone: Show opens it again).
	On: (self: Document, event: string, handler: (UiEvent) -> ()) -> Connection,
	GetElementById: (self: Document, id: string) -> Element?,
	Show: (self: Document) -> (),
	Hide: (self: Document) -> (),
	Close: (self: Document) -> (),
	-- Drawing by code over the document (built 2026-12-18): kept until
	-- drawn anew; nil: none.
	Draw: (self: Document, draw: ((surface: Surface) -> ())?) -> (),
	IsValid: (self: Document) -> boolean,
}

type OpenOptions = {
	Model: { [string]: any }?,
	Visible: boolean?,
	Kind: ("window" | "panel" | "hud")?, -- panel: no title bar; hud: over the picture, takes no mouse
	Title: string?, -- the window's; nil: the document's <title>
	Size: { number }?, -- { width, height } in pixels; nil: the document's own (the theme: 480 px wide)
}

-- A document the server opened at a player (ui.ShowTo).
type Form = {
	Id: number,
	Player: Player,
	Path: string,
	Model: { [string]: any }, -- members set this tick go to him as one message
	OnEvent: Event<(string, { [string]: string }, string)>, -- the click's name, the form's fields, its value
	Closed: Event<()>, -- he closed it (the form is gone)
	Close: (self: Form) -> (),
	IsValid: (self: Form) -> boolean,
}

type ShowToOptions = {
	Title: string?,
	Closable: boolean?, -- false: only the mod closes it (default true)
	Size: { number }?,
}

type ScreenOptions = {
	Surface: string, -- the image of the car's shape (or its cab's) to draw over: "screen.ace"
	Document: string, -- its RML in the mod
	Size: { number }?, -- { width, height } in pixels (default 512 x 256)
	Rate: number?, -- redraws a second at most (0..240; 0: every frame)
	Model: { [string]: any }?,
}

-- A document on a car's image, drawn while the car is seen.
type Screen = {
	Id: number,
	Car: Car,
	Name: string,
	Model: { [string]: any },
	On: (self: Screen, event: string, handler: (UiEvent) -> ()) -> Connection,
	Close: (self: Screen) -> (),
	Draw: (self: Screen, draw: ((surface: Surface) -> ())?) -> (), -- over its document (built 2026-12-18)
	IsValid: (self: Screen) -> boolean,
}

-- The canvas a Draw's function gets (built 2026-12-18): the train
-- displays' `surface` (docs/train-displays.md, "The canvas"), in the
-- image's pixels, (0, 0) its top left; 1024 commands a drawing.
type Surface = {
	SetDrawColor: (r: number | Colour, g: number?, b: number?, a: number?) -> (), -- 0..255 each, or a Colour
	SetTextColor: (r: number | Colour, g: number?, b: number?, a: number?) -> (),
	Clear: (r: number | Colour, g: number?, b: number?, a: number?) -> (), -- the whole image in a colour
	DrawRect: (x: number, y: number, w: number, h: number) -> (),
	DrawOutlinedRect: (x: number, y: number, w: number, h: number, thickness: number?) -> (),
	DrawLine: (x0: number, y0: number, x1: number, y1: number, width: number?) -> (),
	DrawPoly: (points: { { x: number, y: number, u: number?, v: number? } }) -> (), -- convex, 3..64 points
	DrawCircle: (x: number, y: number, radius: number, thickness: number?) -> (),
	DrawFilledCircle: (x: number, y: number, radius: number) -> (),
	SetFont: (family: string, size: number?, bold: boolean?, italic: boolean?) -> (),
	SetTextPos: (x: number, y: number) -> (),
	DrawText: (text: string, align: number?) -> (), -- 0 left, 1 centred, 2 right of the text's place
	SetMaterial: (path: string) -> (), -- an image in the mod's client/ folder ("ui/dial.png")
	NoTexture: () -> (),
	DrawTexturedRect: (x: number, y: number, w: number, h: number) -> (),
	DrawTexturedRectUV: (x: number, y: number, w: number, h: number, u0: number, v0: number, u1: number, v1: number) -> (),
	DrawTexturedRectRotated: (x: number, y: number, w: number, h: number, degrees: number) -> (), -- x, y its centre
	SetScissor: (x: number?, y: number?, w: number?, h: number?) -> (), -- none: everywhere again
}

type UiModule = {
	Open: (path: string, options: OpenOptions?) -> Document, -- [C] 16 a mod (a server's mod: 8)
	Message: (text: string, kind: MessageKind?) -> (), -- [C] "box", "hint", "line"
	-- [S] permission "players": nil and why when he cannot take it (gone, an older openRTS, 32 open)
	ShowTo: (player: Player, path: string, model: { [string]: any }?, options: ShowToOptions?) -> (Form?, string?),
	Screen: (car: Car, name: string, options: ScreenOptions) -> Screen, -- [C] 8 a mod
}

------------------------------------------------------------------------
-- The engine's own components of a car, read only (stage 6, built
-- 2026-12-18): car:Get("Doors") and the rest give one of these, frozen, as
-- it is at that moment; read it again for a later one. Nothing of the
-- train's logic is changed through them. In a network game a player reads
-- what the server sends of the car's looks (built 2026-12-18), the server
-- its own registry with those looks over it.
------------------------------------------------------------------------

type EngineDoor = { Name: string, Group: number, Open: number } -- Open: 0 shut .. 1
type EngineDoors = {
	Open: boolean, -- a side's doors open
	Right: boolean,
	Left: boolean,
	GroupsOpen: number, -- bit 1 the right side, bit 2 the left
	Doors: { EngineDoor }, -- each door at a player; empty on the server (it keeps the sides)
}
type EngineLights = {
	Lit: { boolean }, -- by the .eng's light number (Lit[1] is light 1)
	Shining: number, -- how many are lit
}
type EnginePantographs = { -- an electric engine's only (nil on a diesel or a car)
	Wanted: { boolean }, -- 8: the driver's (or the plugin's) wish
	Up: { boolean }, -- 8: raised
}
type EngineCargo = { -- in single player only (the server and a network game's player: nil)
	Loadable: boolean,
	LoadMass: number, -- kg
	MassLimit: number, -- kg, 0 not given
	FillPercent: number,
	Loads: { { Cargo: string, Mass: number } },
}

------------------------------------------------------------------------
-- render, sound, input (the client's; limits in docs/mods-api.md §1.6)
-- built 2026-12-18: stage 3 Line, Text, Camera, sound, keys,
-- CarUnderCursor; stage 6 Light, ObjectUnderCursor; after stage 6
-- MaterialParam, PostEffect, Target (drawn by code; a scene's camera
-- into it not yet); PostEffect "Shader": a mod's own WGSL pass (§1.17;
-- materials' WGSL not yet)
------------------------------------------------------------------------

type LightOptions = {
	Offset: vector?, -- local metres from the object or car (on a car: x right, y up, z its front)
	Colour: Colour?, -- white when none
	Intensity: number?, -- 0..16 (1)
	Range: number?, -- m, 0.1..200 (10)
	Enabled: boolean?, -- true
	Seconds: number?, -- gone by itself after so long; nil: until Destroy
}

type LightHandle = {
	Enabled: boolean,
	Colour: vector,
	Intensity: number,
	Range: number,
	Offset: Vector,
	Destroy: (self: LightHandle) -> (),
}

type Camera = { Position: Vector, Forward: vector, Up: vector, Fov: number } -- Fov: vertical, degrees

-- A colour: "#rgb", "#rrggbb", "#rrggbbaa" or vector(r, g, b) from 0 to 1.
type Colour = string | vector

type RenderModule = {
	-- A point light without shadows, 64 at once a mod (a server's mod: 32);
	-- on an object or a car it moves with it and goes with the object.
	-- At: an object, one of its components, a car or a place.
	Light: (at: Object | Component | Car | Vector, options: LightOptions?) -> LightHandle,
	-- Debug: for `seconds` of real time (0: this frame), 4096 a frame a mod (a server's mod: 2048).
	Line: (from: Vector, to: Vector, colour: Colour?, seconds: number?) -> (),
	Text: (at: Vector, text: string, colour: Colour?, seconds: number?) -> (),
	Camera: Camera, -- nil before the first frame
	-- An object's or a car's colours at this player (64 at once a mod; a
	-- server's mod: 32): "Colour" multiplies its picture (0..16 each, a
	-- number its grey), "Emission" adds light (0..64 each); nil: as made.
	-- Several mods on one: colours multiplied, emissions added.
	MaterialParam: (target: Object | Component | Car, name: "Colour" | "Emission", value: (Colour | number)?) -> (),
	-- The picture's colour after the tone curve, 4 a mod; only from mods
	-- the player installed (a server's mod: an error), and only while his
	-- setting «Постэффекты модов» is on (on by default; nothing heavy: in
	-- the tone curve's own pass).
	-- "Shader": the mod's own WGSL pass after the tone curve (§1.17): its
	-- file the body of fn mod_shade(in: ModInput) -> vec4<f32>, checked
	-- when loaded (a failure: the handle's Error, nothing drawn); 4 a mod
	-- (a server's mod too). Drawn only while the player's «Шейдеры модов»
	-- (his mods) or «Шейдеры из модов сервера» is on, both off by default;
	-- off past 2 ms of the GPU 30 frames in a row.
	PostEffect: (kind: "Grade" | "Vignette" | "Shader", options: PostEffectOptions?) -> PostEffectHandle,
	-- An image of the mod's own, drawn by code and shown over models'
	-- images; 8 a mod (a server's mod: 4), 2048 px each way at most.
	Target: (name: string, options: TargetOptions?) -> Target,
}

type PostEffectOptions = {
	-- "Grade"
	Saturation: number?, -- 0..2 (1)
	Contrast: number?, -- 0.5..2 (1)
	Brightness: number?, -- 0..4 (1)
	Tint: Colour?, -- 0..2 each (white)
	-- "Vignette"
	Strength: number?, -- 0..1 (0.5)
	Radius: number?, -- 0.2..1.5 (0.8): where the darkening starts, from the centre to a corner
	Colour: Colour?, -- black when none
	-- "Shader"
	Shader: string?, -- its .wgsl file in the mod's client/ or shared/ (needed; read once)
	Params: { number | vector }?, -- up to 4: in.params[0..3] (a number is its x), within a million
	Enabled: boolean?,
}

-- Its fields read and set as the options; several grades multiply, the strongest vignette shows.
type PostEffectHandle = PostEffectOptions & {
	Kind: "Grade" | "Vignette" | "Shader",
	Error: string?, -- "Shader": why it is not drawn (its check, the GPU's, blocked, too slow); nil: drawn
	Destroy: (self: PostEffectHandle) -> (),
	IsValid: (self: PostEffectHandle) -> boolean,
}

type TargetOptions = {
	Size: vector?, -- width, height in pixels (512 x 512; 2048 at most)
	Rate: number?, -- redraws a second at most while shown (0..240; 0: every frame)
}

type Target = {
	Id: number,
	Name: string,
	Size: vector,
	Visible: boolean, -- read and set
	-- Its picture: kept until drawn anew; nil: black.
	Draw: (self: Target, draw: ((surface: Surface) -> ())?) -> (),
	-- Shown over the image `surface` ("screen.ace", its file name) of a
	-- car's model and its cab's, or of a world object's; 16 places at once.
	ShowOn: (self: Target, on: Car | Object | Component, surface: string) -> (),
	-- Off that image (none: off every image of it; nothing: off everything).
	Hide: (self: Target, on: (Car | Object | Component)?, surface: string?) -> (),
	Destroy: (self: Target) -> (),
	IsValid: (self: Target) -> boolean,
}

------------------------------------------------------------------------
-- anim (the client's; built 2026-12-31, docs/mods-api.md §1.21): a world
-- object whose model has bones, moved by an animation graph
-- (*.animgraph.json5, docs/animation.md)
------------------------------------------------------------------------

type AnimatorOptions = {
	-- Its graph, a file in the mod's client/ or shared/; nil: the one beside
	-- the model under its name (crane.glb: crane.animgraph.json5), else the
	-- model's first clip.
	Graph: string?,
	Seed: number?, -- what differs one from another; nil: the object's id
}

type AnimatorParameter = {
	Name: string,
	Type: "float" | "int" | "bool" | "trigger",
	Min: number?,
	Max: number?,
}

-- One an object, whoever asks; it goes with the object, and with its mod.
type Animator = {
	Object: Object,
	Ready: boolean, -- plays; false till the model and the graph are in
	Error: string?, -- why it does not play
	Clips: { string }, -- of the model; empty before Ready
	Parameters: { AnimatorParameter }, -- of the graph; empty before Ready
	-- A parameter's value (a bool's: true, false), kept till set again. One
	-- the graph does not have: an error (before Ready: a line in the log).
	Set: (self: Animator, name: string, value: number | boolean) -> (),
	Get: (self: Animator, name: string) -> (number | boolean)?,
	Fire: (self: Animator, trigger: string) -> (),
	-- The state a machine is in ("arm", one in another: "arm/out"); none
	-- named: the graph's first. nil: no such machine.
	State: (self: Animator, machine: string?) -> string?,
	-- An event of a clip or of the graph ("step"), told once a frame.
	On: (self: Animator, event: string, handler: (name: string) -> ()) -> Connection,
	Destroy: (self: Animator) -> (),
	IsValid: (self: Animator) -> boolean,
}

type AnimModule = {
	-- 256 at once a mod (a server's mod: 128).
	Of: (object: Object | Component, options: AnimatorOptions?) -> Animator,
}

type SoundOptions = {
	Volume: number?, -- 0..4 (default 1)
	Loop: boolean?,
	Range: number?, -- m it is heard to, 0..10000 (0: 200 m)
}
type SoundHandle = {
	Id: number,
	Playing: boolean,
	Volume: number, -- read and set
	Stop: (self: SoundHandle) -> (),
	IsValid: (self: SoundHandle) -> boolean,
}

type SoundModule = {
	-- nil and why when it does not play (the sound off, no such file); the
	-- mod's oldest stops when it has 32 playing (a server's mod: 16).
	At: (target: Car, path: string, options: SoundOptions?) -> (SoundHandle?, string?), -- follows the car
	AtPoint: (point: Vector, path: string, options: SoundOptions?) -> (SoundHandle?, string?),
	Play: (path: string, options: SoundOptions?) -> (SoundHandle?, string?), -- 2D
}

-- A key the mod asked for; the player may give it another in the Scripts window.
type Binding = {
	Id: number,
	Name: string, -- the id it was bound by
	Key: string, -- the key now ("Ctrl+Shift+I"), the player's if he gave one
	Label: string,
	Unbind: (self: Binding) -> (),
	IsValid: (self: Binding) -> boolean,
}

type InputModule = {
	-- id: [A-Za-z0-9_-.], 64 at most; key: "A", "F5", "Ctrl+Shift+I", "Num5"; 32 a mod (a server's mod: 16).
	Bind: (id: string, key: string, label: string, handler: () -> ()) -> Binding,
	Unbind: (id: string) -> (),
	-- The mods' world object nearest the mouse's ray (within 1.5 m, or 1.5 %
	-- of the distance), nil none or the mouse off the picture (stage 6).
	ObjectUnderCursor: () -> Object?,
	CarUnderCursor: () -> Car?,
}

------------------------------------------------------------------------
-- Train plugins (stage 5, built 2026-12-18): globals of a plugin's VM
-- only, one VM a plugin (8 MB, 0.2 ms a step on average). The car's .eng
-- names it: DTRETrainPlugin ( "logic.luau" ). It runs in its locomotive's
-- step where the train is driven (single player, a train run at the
-- player's); on the server with protocol v2's step 4. Loco and Engine are
-- read live (not cached at load).
------------------------------------------------------------------------

type CabDisplay = { Value: number, State: number, Name: string }
type CabContext = {
	Switch: (self: CabContext, name: string) -> number,
	SetSwitch: (self: CabContext, name: string, state: number) -> (),
	Display: (self: CabContext, name: string) -> CabDisplay,
}

-- What the plugin gives the physics this step (DtreTrainOutputs).
type EngineContext = {
	Force: number, -- N along the locomotive's front
	BrakeForce: number, -- N, dynamic brake
	TrainPipeRate: number, -- atm/s, > 0 feed, < 0 vent (RTS's air model)
	MainReservoirRate: number, -- atm/s
	IndependentBrake: number, -- atm, < 0 unchanged
	Equalising: number, -- atm, < 0 none: the pressure the driver's valve holds; openRTS's air (realistic) works the pipe by it, as by a DLL's
	EpValue: number, -- atm, < 0 none
	Sanding: number, -- 0 or 1
	Pantographs: number, -- bit n-1: pantograph n raised
	MainSwitch: number, -- 0 open, 1 closed
	BrakeSystems: number, -- 1 pipe, 2 EP, 4 second pipe
	Emergency: number,
	Reverse: number, -- the reverser: -1 back, 0 neutral, 1 forward (planned, no C ABI field yet)
}

-- What the locomotive reads (DtreTrainInputs, DtreTrainSetup).
type LocoContext = {
	Time: number,
	Speed: number,
	Acceleration: number,
	BrakePipe: number,
	BrakeCylinder: number,
	MainReservoir: number,
	Independent: number,
	LineVoltage: number,
	LineFrequency: number,
	Player: boolean, -- the C ABI's PLAYER flag
	Flipped: boolean,
	Master: boolean,
	Name: string,
	Kind: "electric" | "diesel",
	Engines: number,
	Axles: number,
	Mass: number,
}

type TrainWires = {
	-- Wires by their number on the train line (a physical numbering, not an
	-- index of the engine's).
	Wire: (self: TrainWires, n: number) -> number, -- as it was at the previous sub-step
	SetWire: (self: TrainWires, n: number, value: number) -> (),
}

type TrackItem = {
	Kind: "signal" | "limit" | "platform" | "milepost" | "crossing",
	Distance: number, -- m ahead
	Aspect: string?,
	Limit: number?, -- m/s
	Name: string?,
}
type TrackAhead = { Items: (self: TrackAhead, distance: number) -> { TrackItem } } -- an error until protocol v2's step 4
type PluginSound = { Post: (self: PluginSound, trigger: number, inCab: boolean?) -> () }

declare Cab: CabContext
declare Engine: EngineContext
declare Loco: LocoContext
declare Train: TrainWires
declare Track: TrackAhead
declare Sound: PluginSound
declare StepRate: number -- sub-steps a second the plugin asks for
declare function Param(name: string, fallback: number): number
declare function ShowMessage(text: string, kind: MessageKind?): () -- to the train's crew
declare function Debug(name: string, value: any): ()
-- What a plugin defines (each optional): OnInit(), OnStep(dt),
-- OnSwitchRequest(name, from, to) -> boolean? (false refuses),
-- OnSwitched(name, previous), OnSave() -> any, OnLoad(data). require() takes
-- the files beside the plugin.

------------------------------------------------------------------------
-- Display scripts (EXISTS: viewer/src/display_script.cpp; docs/train-displays.md)
------------------------------------------------------------------------

type Colour = { r: number, g: number, b: number, a: number? }
type SurfaceLibrary = {
	SetDrawColor: ((r: number, g: number, b: number, a: number?) -> ()) & ((colour: Colour) -> ()),
	SetTextColor: ((r: number, g: number, b: number, a: number?) -> ()) & ((colour: Colour) -> ()),
	DrawRect: (x: number, y: number, w: number, h: number) -> (),
	DrawOutlinedRect: (x: number, y: number, w: number, h: number, thickness: number?) -> (),
	DrawLine: (x0: number, y0: number, x1: number, y1: number, width: number?) -> (),
	DrawPoly: (points: { { number } }) -> (),
	DrawCircle: (x: number, y: number, r: number, thickness: number?) -> (),
	DrawFilledCircle: (x: number, y: number, r: number) -> (),
	SetFont: (family: string, size: number?, bold: boolean?, italic: boolean?) -> (),
	SetTextPos: (x: number, y: number) -> (),
	GetTextPos: () -> (number, number),
	DrawText: (text: string, align: number?) -> (),
	GetTextSize: (text: string) -> (number, number),
	SetMaterial: (path: string) -> (),
	NoTexture: () -> (),
	DrawTexturedRect: (x: number, y: number, w: number, h: number) -> (),
	DrawTexturedRectUV: (x: number, y: number, w: number, h: number, u0: number, v0: number, u1: number, v1: number) -> (),
	DrawTexturedRectRotated: (x: number, y: number, w: number, h: number, degrees: number) -> (),
	SetScissor: (x: number?, y: number?, w: number?, h: number?) -> (),
}

-- The table a display script's Draw(display) and Event(display, name, value) get.
type DisplayHandle = {
	Width: number,
	Height: number,
	Name: string,
	-- Its car's place in the train, 1 first. It predates the rule "no
	-- indices in the API"; when display scripts join the mods' API it
	-- becomes a car handle (proposed).
	Car: number,
	Get: (self: DisplayHandle, name: string) -> any,
	Set: (self: DisplayHandle, name: string, value: number | string | boolean) -> (),
}

declare surface: SurfaceLibrary
declare function CurTime(): number
declare TEXT_ALIGN_LEFT: number
declare TEXT_ALIGN_CENTER: number
declare TEXT_ALIGN_RIGHT: number
