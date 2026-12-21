# track

`local track = require("@openrts/track")`. The interlocking's API: the
dispatcher's (ДСП's, ДНЦ's) work, for any train, players' trains too. Both
sides read; commands on the server, permission `track`, applied in phase 4.
**Built**, except `LimitAt` and `Mileage` (*planned*: an error for now). In
single player only `Switch:Throw` works; the other commands are refused as
`"rule"`.

## The module

| Member | Signature | What |
|---|---|---|
| `Locate` | `(point: Vector) -> TrackPlace?` | the place on the track nearest a point |
| `Switch` | `(id: number) -> Switch?` | |
| `Switches` | `() -> { Switch }` | |
| `SwitchesNear` | `(point: Vector, radius: number) -> { Switch }` | |
| `Signal` | `(idOrName: number \| string) -> Signal?` | by id or by its name (литера) |
| `Signals` | `(filter: string?) -> { Signal }` | |
| `Stations` | `() -> { string }` | |
| `Routes` | `(station: string, filter: string?) -> { StationRoute }` | a station's routes |
| `Next` | `(train: Train, options: { Back: boolean? }?) -> { RouteChoice }` | the routes the train can take next |
| `QueueSegment` | `(train, route: StationRoute, options: SegmentOptions?) -> Command<Segment>` | queues a route for the train (a segment) |
| `Segments` | `() -> { Segment }` | every queued segment |
| `RouteTo` | `(train: Train, signals: { Signal \| string }) -> Command<nil>` | a route through these signals |
| `CancelRoute` | `(train: Train) -> Command<nil>` | |
| `LimitAt` | `(place: TrackPlace) -> number` | m/s, 0 none known; *planned* |
| `Mileage` | `(place: TrackPlace) -> (number, number)` | km and picket; *planned* |
| `Platforms` | `(station: string?) -> { Platform }` | |
| `PlatformAt` | `(place: TrackPlace) -> Platform?` | |
| `StationAt` | `(place: TrackPlace) -> string?` | |
| `SwitchChanged` | `Event<(Switch)>` | |
| `SignalChanged` | `Event<(Signal, string)>` | the signal, its old aspect |
| `SegmentChanged` | `Event<(Segment)>` | |

`SegmentOptions`: `Back?`, `Hold?`, `Rear?`, `Priority?`.

## A switch

`Id` (opaque), `Branch`, `Branches`, `Locked` (by a dispatcher, against
players and mods), `Held` (by a route), `Occupied`, `Position: Vector`.
`Throw(branch) -> Command<nil>`, `Lock(locked) -> Command<nil>`. Refused
while occupied or held by a route, and while a dispatcher keeps it locked,
with the reason.

## A signal

`Id` (opaque), `Name` (its литера in the route database), `Aspect` (the
sigcfg name: `"STOP"`, `"STOP_AND_PROCEED"`, `"RESTRICTING"`,
`"APPROACH_1"`, `"CLEAR_2"`…), `Mode` (a `SignalMode`: `"manual"`,
`"open"`, `"auto"`), `Dispatcher` (its aspect a dispatcher's pick),
`Position: Vector`, `Place: TrackPlace`. Commands: `SetAspect(aspect)`,
`Open()`, `Auto()`, `Close()`, `Default()`, each `-> Command<nil>`. Their
logic stays the route's signal scripts'.

## Stations, routes, segments

- **A platform** (`Platform`): `Id`, `Name`, `Station`, `Length`, `Place`.
- **A station route** (`StationRoute`): `Id`, `Name`, `Station`, `From`,
  `To`, `Flags`, `Laid`.
- **A choice** of `Next` (`RouteChoice`): `Route`, `Back` (taken from its
  end), `Rear` (the train runs it rear first), `MainTrack`, `WrongTrack`,
  `TrackLength?` (m, onto a station track), `Distance` (m to its start).
- **A segment** (`Segment`): `Id`, `Train`, `Route`, `Back`, `Hold`,
  `Rear`, `Priority`, `State`, `Why?` (why it waits, as the consoles show
  it), `Cancel() -> Command<nil>`. `State` (a `SegmentState`):
  `"waiting"`, `"set"`, `"partial"` (set part of the way), `"occupied"`
  (the train on it), `"passed"`, `"cancelled"`.

Segments are a queue: the interlocking sets them by priority and queue, a
mod's as anyone's. A dispatcher's lock or another train's route refuses a
mod's command as it refuses a console's.

```luau
-- Set the next route for every train that comes within 2.5 km of a station.
local here = track.Signal("Н")
time.Step:Connect(function()
    for _, train in trains.Near(here.Position, 2500) do
        if #train:Segments() == 0 then
            local choices = track.Next(train)
            if choices[1] then
                track.QueueSegment(train, choices[1].Route)
            end
        end
    end
end)
```

The example `station_auto` does this fully, with refusals and a form for
the dispatchers ([examples](examples.md)).
