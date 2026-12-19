--!strict
-- openrts.d.luau: type definitions of openRTS's mods API, for luau-lsp.
--
-- A DRAFT OF THE PLANNED API (docs/mods-api.md). Nothing in it is built
-- yet, except the display scripts' globals at the end (surface, CurTime,
-- the text alignments: viewer/src/display_script.cpp). The file the game
-- ships will be generated from the engine's registry of types
-- (docs/scripting.md, "Inside and the tools"), with every component's
-- fields; this one is written by hand to match docs/mods-api.md and changes
-- with it.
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
	-- The mod's state kept across a hot reload (set these to functions).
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

type VisualNode = {
	Visible: boolean,
	Offset: vector, -- local metres
	Rotation: vector, -- degrees
}

-- How an object or a car looks at this client: never sent, never saved.
type Visual = {
	Offset: vector, -- local metres
	Rotation: vector, -- degrees about x, y, z
	Scale: vector,
	Visible: boolean,
	Node: (self: Visual, name: string) -> VisualNode, -- a node of its shape
}

-- The engine's Transform component as Luau sees it.
type TransformComponent = {
	Position: Vector, -- the route's metres (a double position in the scene)
	Rotation: vector, -- degrees
	Scale: vector,
}

-- A world object. On the server, changes from the mods' slot are commands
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
	GroundHeight: (point: Vector) -> number,
	Raycast: (from: Vector, direction: vector, length: number) -> RayHit?,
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
-- snapshot until then); written by its own island's code (a car
-- component's Tick on the server), at once.
type Component = {
	Object: Object,
	Car: Car?, -- the car, for a component on a car
	Type: string, -- "Light", "barrier/Barrier"
	Enabled: boolean,
	FieldChanged: Event<(string, any)>, -- the field's name, its old value
	Set: (self: Component, fields: { [string]: any }) -> Command<nil>, -- [S] [→1] with its result
	GetTable: (self: Component) -> { [any]: any },
	-- A car component's word to its mod's server code (delivered at the next
	-- mods' slot as components.Emitted).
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
	Replicated: Replication?,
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
	-- Destroy(self), Save(self) -> any, Load(self, data),
	-- Migrate(self, fields, from)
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
}
type TypeDescription = {
	Name: string,
	Label: string,
	Fields: { FieldDescription },
	Methods: { string },
	Events: { string },
}

type ComponentsModule = {
	Types: () -> { string },
	Describe: (typeName: string) -> TypeDescription?,
	Emitted: Event<(Component, string, ...any)>, -- [S]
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
	Track: TrackId,
	Offset: number,
	Forward: boolean,
	Position: Vector,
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
	Place: TrackPlace,
	Visual: Visual, -- [C]
	Get: (self: Car, typeName: string) -> Component?, -- "Doors", "Lights", "Pantographs", "Cargo", "Brakes", a mod's
	Has: (self: Car, typeName: string) -> boolean,
	Components: (self: Car) -> { string },
	-- The instance level of its components: [S] [→3]
	AddComponent: (self: Car, typeName: string, fields: { [string]: any }?) -> Command<nil>,
	RemoveComponent: (self: Car, typeName: string) -> Command<nil>,
	ComponentLevel: (self: Car, typeName: string) -> ComponentLevel?,
	Loads: (self: Car) -> { Load },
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
	Version: number, -- its structure's: cars, kind, owners, crew
	Head: TrackPlace,
	Rear: TrackPlace,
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
	Place: (consist: string, at: TrackPlace, options: PlaceOptions?) -> Command<Train>, -- [S] [→3] "trains"
	Added: Event<(Train)>,
	Removed: Event<(Train)>,
	Coupled: Event<(Train, { Car })>, -- the train now, the cars taken in
	Parted: Event<(Train, Train)>, -- the train, the part that left it
	Stopped: Event<(Train)>,
	Started: Event<(Train)>,
	KindChanged: Event<(Train, TrainKind)>, -- the train, its old kind
	CrewChanged: Event<(Train)>, -- its owners, crew or control rights
	CargoChanged: Event<(Car, { Load }, { Load }, Player?)>, -- [S] before, after, who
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
	LimitAt: (place: TrackPlace) -> number, -- m/s, 0: none known
	Mileage: (place: TrackPlace) -> (number, number), -- km, picket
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
	Message: (self: Player, text: string, kind: MessageKind?) -> (), -- [S] "players"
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
-- ui (RmlUi)
------------------------------------------------------------------------

type UiEvent = {
	Name: string,
	Value: string, -- the button's value as text ("" when none)
	Number: number?, -- and as a number
	Values: { [string]: string }, -- the form's fields by name
}

type Element = {
	Id: string,
	InnerRml: string,
	SetClass: (self: Element, name: string, on: boolean) -> (),
	SetAttribute: (self: Element, name: string, value: string) -> (),
	Focus: (self: Element) -> (),
}

type Document = {
	Model: { [string]: any },
	Visible: boolean,
	On: (self: Document, event: string, handler: (UiEvent) -> ()) -> Connection,
	GetElementById: (self: Document, id: string) -> Element?,
	Show: (self: Document) -> (),
	Hide: (self: Document) -> (),
	Close: (self: Document) -> (),
	-- Drawn by code over the document, at its rate (the display scripts' canvas).
	Draw: ((surface: SurfaceLibrary, width: number, height: number) -> ())?,
}

type OpenOptions = {
	Model: { [string]: any }?,
	Visible: boolean?,
	Kind: ("window" | "panel" | "hud")?,
}

-- A document the server opened at a player.
type Form = {
	Player: Player,
	Model: { [string]: any },
	OnEvent: Event<(string, { [string]: string })>, -- the event's name, the form's fields
	Closed: Event<()>,
	Close: (self: Form) -> (),
}

type ScreenOptions = {
	Surface: string, -- the .sd's SCREEN display or a node of the shape
	Size: { number }, -- { width, height } in pixels
	Document: string?,
	Rate: number?, -- redraws a second at most
}

-- A screen on a cab or a car; a plugin's goes to the train's crew.
type Screen = {
	Model: { [string]: any },
	On: (self: Screen, event: string, handler: (UiEvent) -> ()) -> Connection,
	Draw: ((surface: SurfaceLibrary, width: number, height: number) -> ())?,
	Close: (self: Screen) -> (),
}

type UiModule = {
	Open: (path: string, options: OpenOptions?) -> Document, -- [C]
	Message: (text: string, kind: MessageKind?) -> (), -- [C]
	ShowTo: (player: Player, path: string, model: { [string]: any }?) -> Form, -- [S] [→5] "players"
	Screen: (car: Car, name: string, options: ScreenOptions) -> Screen,
}

------------------------------------------------------------------------
-- render, sound, input (the client's; limits in docs/mods-api.md §1.6)
------------------------------------------------------------------------

type LightOptions = {
	Offset: vector?, -- local metres from the object or car
	Colour: vector?,
	Intensity: number?,
	Range: number?, -- m
	Enabled: boolean?,
	Seconds: number?, -- gone by itself after so long; nil: until Destroy
}

type LightHandle = {
	Enabled: boolean,
	Colour: vector,
	Intensity: number,
	Range: number,
	Offset: vector,
	Destroy: (self: LightHandle) -> (),
}

type Camera = { Position: Vector, Forward: vector, Up: vector, Fov: number }

type RenderModule = {
	Light: (at: Object | Car | Vector, options: LightOptions?) -> LightHandle, -- 64 a mod
	MaterialParam: (target: Object | Car, name: string, value: number | vector) -> (),
	Line: (from: Vector, to: Vector, colour: vector?, seconds: number?) -> (), -- debug
	Text: (at: Vector, text: string, colour: vector?, seconds: number?) -> (), -- debug
	Camera: Camera,
}

type SoundOptions = { Volume: number?, Loop: boolean?, Range: number? }
type SoundHandle = {
	Playing: boolean,
	Volume: number,
	Stop: (self: SoundHandle) -> (),
}

type SoundModule = {
	At: (target: Object | Car, path: string, options: SoundOptions?) -> SoundHandle,
	AtPoint: (point: Vector, path: string, options: SoundOptions?) -> SoundHandle,
	Play: (path: string, options: SoundOptions?) -> SoundHandle, -- 2D
}

type Binding = { Id: string, Key: string, Unbind: (self: Binding) -> () }

type InputModule = {
	Bind: (id: string, key: string, label: string, handler: () -> ()) -> Binding,
	Unbind: (id: string) -> (),
	ObjectUnderCursor: () -> Object?,
	CarUnderCursor: () -> Car?,
}

------------------------------------------------------------------------
-- Train plugins (stage 5): globals of a plugin's VM only. A plugin runs
-- inside its train's island (phase 2) and writes that island's state at
-- once: Engine, the cab's displays, the train's wires.
------------------------------------------------------------------------

type CabDisplay = { Value: number, State: number }
type CabContext = {
	Switch: (self: CabContext, name: string) -> number,
	SetSwitch: (self: CabContext, name: string, state: number) -> (),
	Display: (self: CabContext, name: string) -> CabDisplay,
}

-- What the plugin gives the physics this step (OrtsTrainOutputs).
type EngineContext = {
	Force: number, -- N along the locomotive's front
	BrakeForce: number, -- N, dynamic brake
	TrainPipeRate: number, -- atm/s, > 0 feed, < 0 vent
	MainReservoirRate: number, -- atm/s
	IndependentBrake: number, -- atm, < 0 unchanged
	Equalising: number, -- atm, < 0 none
	EpValue: number, -- atm, < 0 none
	Sanding: number, -- 0 or 1
	Pantographs: number, -- bit n-1: pantograph n raised
	MainSwitch: number, -- 0 open, 1 closed
	BrakeSystems: number, -- 1 pipe, 2 EP, 4 second pipe
	Emergency: number,
	Reverse: number, -- the reverser: -1 back, 0 neutral, 1 forward (planned, no C ABI field yet)
}

-- What the locomotive reads (OrtsTrainInputs, OrtsTrainSetup).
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
	LineCurrent: number,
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
type TrackAhead = { Items: (self: TrackAhead, distance: number) -> { TrackItem } }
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
