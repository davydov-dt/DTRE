# Timetables

Status: **built 2026-12-19, in the trainer only** (`openrts-arm`, the simulator
of its own process). The library is independent of the interlocking; the
game's server, the passengers (`passengers.md`) and the mods (`mods-api.md`)
do not use it yet. The Luau API at the end of this page is *proposed*, not
built.

## What it is

A timetable is a list of trains with their calls: where each stops and for
how long, where it passes, at what time of the clock. openRTS keeps
timetables in **a library of their own**, `openrts_timetables`
(`timetables/`, `include/openrts/timetables/`), and in **a file format of
their own**. The library knows nothing of signals, routes, track databases or
windows: it works on station names, distances along a line and whole
numbers. Everything else is a consumer of it:

| Consumer | What it does with a timetable | State |
|---|---|---|
| The trainer (`signalling/sim`, `openrts-arm`) | runs its trains by it, draws the plan on the train graph, warns of lateness and conflicts | built |
| The interlocking (`signalling/`) | nothing: it locks routes, it has no timetable | by design |
| The game's server | the trains it drives, the passengers' flow | not started |
| Passengers (`passengers.md`) | who waits for which train, where | not started |
| Mods | read a timetable, change it, react to lateness | proposed below |

Two libraries:

- `openrts_timetables`: the format, the checks, the train model, running
  times, conflicts, the forecast, the generator. Links `openrts_core` only
  (and the interface's texts).
- `openrts_timetables_rts`: the import from an RTS route's scenarios. Apart,
  because it reads the game's files (`openrts_formats`).

## The file

json5, `kind: "openrts-timetable"`, `format: 1`. Times are the clock of the
day, `"HH:MM"` or `"HH:MM:SS"`; a train that runs over midnight goes past
24:00 (`"24:35"`).

```json5
{
  kind: "openrts-timetable",
  format: 1,
  name: "Kuban_RTS: the trainer's timetable",
  route: "Kuban_RTS",
  // The line's stations in the odd direction's order.
  stations: ["Краснодар-1", "Краснодар-2", "Витаминкомбинат"],
  trains: [
    {
      number: "6001", category: "suburban", direction: "odd",
      length: 220, cars: 10, mass: 600, power: 4000, speed: 120,
      calls: [
        {station: "Краснодар-1", arrival: "08:00", departure: "08:01"},
        {station: "Краснодар-2", arrival: "08:09", departure: "08:10", track: "II"},
        {station: "Витаминкомбинат", pass: "08:20"},
      ],
    },
    {
      number: "2001", direction: "odd",
      calls: [
        {station: "Краснодар-1", pass: "09:00"},
        {station: "Краснодар-2", arrival: "09:10", departure: "09:20", stop: "technical", dwell: 300},
      ],
    },
  ],
}
```

A call is one of three kinds:

- **a pass**, `{station, pass}`: no stop;
- **a passenger stop**, `{station, arrival, departure}` (`stop: "passenger"`,
  the default);
- **a technical stop**, `stop: "technical"`: a crossing, an overtaking, a
  crew's change, a brake test.

`dwell` is the least time the train must stand, seconds; a late train does
not cut its stop below it. The first call of a train that starts at a station
has a departure alone, the last call of one that ends there an arrival alone.
`track` names the station's track by its number.

A train's `category` is `passenger`, `freight`, `suburban`, `shunting` or
`other`. Left out, it is told by the number, as the numbering of the CIS
railways has it:

| Numbers | Category |
|---|---|
| 301–698 | passenger |
| 2001–2998 | freight |
| 6001–6998 | suburban |
| any other | other |

An odd number runs the odd way, an even one the even way; `direction` says it
outright.

What a train is made of (`length` m, `cars`, `mass` t, `power` kW at the
wheels, `speed` km/h) is all optional: what is left out is the category's
usual.

`timetables::check` finds what is wrong in a file: a train with no calls, two
trains of one number, a time before the one before it, a call with no time, a
station the line has not, calls against the line's order, a stop shorter than
its least, a station no train calls at, a number that tells no category.

## The train model

A timetable needs to know how long a train takes between two stations. The
library counts it with a simple train (`running.hpp`), in whole numbers
(millimetres, mm/s, ticks of 0.1 s), so that the same run gives the same
answer everywhere:

```
acceleration = min(accel, power_per_tonne / v) − resistance(v) − g · grade
braking      = brake + g · grade          (never under 0.05 m/s²)
```

A train gathers speed by its tractive effort, limited by its power per tonne
at speed; it loses some to resistance, more on a rise. Before a lower limit
or a stop it slows down in time, counting on four fifths of its braking.

The categories' usual trains:

| Category | Greatest speed | Acceleration | Braking | Power | Length |
|---|---|---|---|---|---|
| passenger | 120 km/h | 0.45 m/s² | 0.60 m/s² | 4.4 kW/t | 420 m |
| freight | 80 km/h | 0.25 m/s² | 0.40 m/s² | 1.56 kW/t (6400 kW, 190 t + 72 t a car) | 850 m |
| suburban | 120 km/h | 0.60 m/s² | 0.70 m/s² | 7.0 kW/t | 220 m |
| shunting | 40 km/h | | | | |
| other | 80 km/h | | | | |

A train of the file with its own mass, cars or power has its own power per
tonne. This is a planning model, not the game's physics: the game's trains
(`simulation/`) are not touched by it.

A way between two stations is a `PathProfile`: its speed limits and grades by
distance. `timetables::run` runs a train along it; `run_norm` gives the
running time from axis to axis and what a start and a stop add.

## A line, conflicts, lateness, the forecast

`analysis.hpp` works on a `LineModel`: the stations in order with their
tracks, and for each stretch its number of tracks, its headway and its
running times by category and direction.

- **Conflicts** (`conflicts`): two trains on one station track at once; one
  after the other closer than the headway; an overtaking between two
  stations; two trains against each other on a single track; a thread
  quicker than the train can run.
- **Lateness** (`late_minutes`): whole minutes off the plan, by the clock's
  minutes, as a console shows them.
- **The forecast** (`forecast`): the rest of a train's thread from where it
  is now. A late train runs each stretch in its running time, stands no
  longer than it must and leaves no stop before its time.
- **The generator** (`generate`): a timetable made from the running times
  alone: suburban trains every hour, passenger trains every two, freight
  every hour, each way; passenger stops at the bigger stations,
  suburban ones at every platform, a freight train's technical stop about
  every 120 km. It is a start to edit, not a real timetable.

## Where an RTS route's timetable comes from

RTS routes have no timetable of their own. What was looked at:

- **Scenarios** (`RTS_ACT`, `ACTIVITIES`): a scenario's train may have a
  schedule (station, arrival, departure). `import_rts_activities` reads them.
  On Kuban two scenarios hold 168 trains and one of them has a schedule
  (train 310, five stations); it is imported.
- **TRAFFIC, SERVICES**: Kuban has neither folder.
- **The server's ДСП packages**: orders sent over the network while a
  session runs, not a stored timetable. Nothing to import.

So an RTS route's timetable is mostly made: the scenarios' trains first, the
rest by the generator from the route's running times, written to a file and
edited there.

## The trainer

### A route's speeds and grades

Opening a real route («Файл» → «Маршрут RTS…») reads, beside its track and
signals:

- **speed limits** from the route's speed posts, with what the game's own
  trains use (`simulation::SpeedLimits`): a post applies to the travel its
  sign faces and to the trains its flags name, the route's own limit holds
  where no post does. A station's side tracks are given 40 km/h where the
  posts leave more: RTS routes rarely post them;
- **grades** from the track's heights at the joints of its sections.

Both are kept by the edge of the interlocking's graph (`signalling::LineProfile`),
apart from the infrastructure and its hash: the interlocking needs neither.
On Kuban: 197 posts, limits from 25 to 143 km/h, grades up to 22.4 ‰, read in
about 25 ms.

A stretch's running times are counted from them with the categories' usual
trains (`sim::line_model`), along the stretch's track of the direction from
axis to axis, and rounded up to whole minutes: the rest is the train's
reserve. A trainer's own line keeps the running times of its file. The least
time between two trains one after the other is taken as 6 minutes.

### The file and the session

The route's timetable is `timetables/<route>.timetable.json5` (the route's
folder name in small letters, `kuban_rts.timetable.json5`) in the АРМ's
own folder (`%LOCALAPPDATA%\openRTS\arm`), never in the game's folder. Where
there is none it is made as told above and written there. It is read again
each time the route is opened, and by a button in «Вид» → «Расписание». A
file that does not read is left as it is; a timetable is made for the session
and the window says why.

The session starts ten minutes before the first train; «Расписание» starts it
anew from any time. A train whose first call is the line's first station
comes from the line's end in time to be there; any other stands on a track of
its first station from five minutes before it leaves. A train whose last call
has no departure ends its run there and is taken off the line.

### How the trains run

The scenario of a route has `dynamics: true`. Its trains then run as trains:
each by its own strength, under the line's limits over its whole length,
slowing in time for a lower one, feeling the grades; none leaves a stop
before its timetable's time. A scenario without `dynamics`, as every one
before, moves its trains as it always did, so the recordings made before play
to the same end.

Where nobody sits the trainer's automation sets the routes. In a scenario
with `dynamics` it does more than before, because a real route needs it:

- a route is set for the train that needs it and not kept, so a train on a
  side track can leave;
- a train with a technical stop is received on a side track that leads on,
  any other on the main track, or on a side track when the main one is
  taken: so a train is overtaken where the timetable says so;
- a big station's route signals are opened for the train before them;
- a stretch's track that both ways run on (a single track) gets its
  direction asked for the train that stands before it.

### The train graph

On the graph (ГИД) of a session with a timetable:

- **the plan**: each train's normative thread, thin, also of the trains that
  are not on the line yet;
- **the fact**: what each train did, as before;
- **the forecast**: dashed, from where the train is now through the stations
  ahead of it;
- **«+N мин»**: a running time over its norm, and a train held before a
  closed signal, as on the trainer's own lines; a real route now has running
  times, so it has these too;
- **forecast alarms**: a red ring where a train is expected five minutes or
  more late at its next stop, and where two trains will meet as they cannot
  (one station track, a single track against each other, an overtaking
  between stations). A click reads it in full.

A train's card has its «Расписание» block filled: the plan's arrival and
departure beside what the train did, and the minutes off.

The trainer's own lines have the same: their plan is counted from the
scenario's trains and the line's running times.

### What the route's data lacks

«Вид» → «Данные маршрута» lists what is missing or odd, and a line of the
journal says how much there is:

- speeds: no speed post on the route, no limit of the route's own, a stretch
  where no limit applies, pieces of the graph with no place on the track;
- grades: track with no heights, a grade steeper than 25 ‰ (worth a look),
  steps in the heights cut at 40 ‰, a rise a usual train does not get over;
- stations: no track with a number, tracks with no exit signal (their useful
  length is not known), tracks shorter than 100 m, no platform, a block
  signal inside a station's borders that belongs to no stretch and is never
  lit, a line's end no train can come from;
- timetable: a station no train calls at or passes.

A serious lack is one the trains cannot run right with; the rest are remarks.

### Recordings

The recording format is 3 (`signalling-recordings.md`). The rules' version is
still 12: nothing changes for a scenario without `dynamics`. A recording made
with `dynamics` names the profile it ran by and plays only on the same.

## Not done, and conditions

- The game's server does not read timetables. `--signalling-route` is **not**
  the default and this work does not switch it.
- **Before the switch to the new system the user checks the АРМ with the
  server over the network.** That check is the condition of the switch; it
  is not part of this work.
- Passengers, the mods' API and the server's own trains are not connected.
- The automation does not plan: it receives and sends the train that is
  there. It can deadlock two long trains at a small station.
- A block signal inside a station's borders is run past, not fixed in the
  line's derivation.
- The forecast does not know the signals: it is the timetable's arithmetic.
- No editor of a timetable in the program: the file is edited by hand.

## Luau API for timetables *(proposed, not built)*

For the server's mods, once the server holds a timetable. Names follow
`mods-api.md`; this section is to be linked from there, not copied.

A module `timetables`, with a capability `timetables` to change one (reading
needs none).

```lua
-- Reading.
local tt = timetables.Current()            -- the session's; nil: none
tt.name, tt.route, tt.stations             -- strings, the line's stations in order
for _, train in tt:Trains() do ... end
local train = tt:Find("6001")              -- nil: none
train.number, train.category, train.direction   -- "suburban", +1 / -1
train.composition                          -- {lengthM, cars, massT, powerKw, speedKmh}, nil where not given
for _, call in train.calls do
    call.station, call.kind                -- "pass" | "passenger" | "technical"
    call.arrival, call.departure           -- seconds of the clock, nil where none
    call.track, call.minDwell
end

-- How a train keeps it.
local state = tt:StateOf("6001")           -- nil: not in the timetable
state.status                               -- "waits" | "runs" | "gone"
state.lateMinutes                          -- whole minutes, above zero late
state.forecast                             -- the calls ahead with their expected times

-- The arithmetic, with no session.
timetables.CategoryOf("2001")              -- "freight"
timetables.RunningTime(tt, "Краснодар-1", "Краснодар-2", "freight")   -- seconds, nil: no stretch
timetables.Conflicts(tt)                   -- {{kind, a, b, station, to, at, seconds, text}, ...}
timetables.Check(tt)                       -- {{kind, error, train, station, text}, ...}

-- Events (mods-api.md §3.9: events, not polling).
timetables.Late:Connect(function(train, call, minutes) end)        -- a train is `minutes` behind at a call; fires when the minute changes
timetables.Departed:Connect(function(train, call, lateMinutes) end)
timetables.Arrived:Connect(function(train, call, lateMinutes) end)
timetables.ConflictAhead:Connect(function(conflict) end)           -- a forecast alarm appeared
timetables.Changed:Connect(function(tt) end)                       -- another timetable, or this one changed

-- Changing (capability "timetables"): commands, checked like every command (mods-api.md §4.5).
tt:SetCall("6001", "Краснодар-2", {departure = 8 * 3600 + 12 * 60})
tt:AddTrain({number = "6011", category = "suburban", calls = {...}})
tt:RemoveTrain("6011")
timetables.Load("events/saturday.timetable.json5")   -- from the mod's own folder
```

Open questions for the user:

1. Is the timetable one for the session, or one per dispatch section?
2. May a mod change a train's times while it runs (a delay announced), or
   only trains that have not started?
3. Do passengers (`passengers.md`) take the timetable or the forecast: do
   people come to the platform for the planned time or for the expected one?
4. Who makes the trains of a timetable on the server: the server itself, as
   the trainer does, or a mod through `trains.Spawning`?

## Tests

- `openrts.timetables`: numbers and categories, the file there and back and
  its errors, the checks, the train model, conflicts, the forecast, the
  generator.
- `openrts.content.timetables` (needs a game's folder): the import of
  Kuban's scenarios.
- `openrts.content.signalling_route`: Kuban's speeds and grades, its running
  times, a made timetable run for three hours in the trainer: no train over
  its limit, none away before its time, nine arrivals of ten within three
  minutes of the plan; a snapshot there and back.
- `openrts.signalling`, `openrts_signalling_replay`: the recordings made
  before play to their hashes under format 3; trains by a timetable on the
  first line with a limit and a rise (`test_dynamics`).
