# RTS scenarios (activities)

RTS's scenarios are `.act` files in a route's `RTS_ACT` folder, each with a
folder of its own files beside it (`RTS_ACT/<name>/`: consists, paths,
sounds). The format is RTS's own, not MSTS's activity format. Sources:
RTS's `activity.pdf` and `activity_WagonStateVariables.pdf` (in the `RTS`
folder of the 2026-11 build; the semantics below quote them),
`RTS\RTSFileReference.html` (comes with RTS) ("Activity"). openRTS reads it in
`formats/src/activity.cpp` (`formats::Activity`), puts the trains on the
track in `TrainView::start_activity` and runs the events in
`viewer/src/activity_view.cpp` (`ActivityView`, which sees the world
through `ActivityWorld`: the route scene's trains and signals, a test's
fake). The roadmap's step 7.

## What is read

All of the file: the header (name, description, start and end places,
start time, duration, season, weather, where the player starts), the
static objects (`StaticObjects`: a `SOUND` object is a `.sms` on a car),
the menus (`ActivityMenus`), the scenario's parameters
(`TrainsDistanceOfNoReturn`, `TrafficLimitsTable`, `GlobalBlockPoints`),
the services (type, path, `ServiceStarts`, `ServiceFlags`, block points,
trains with their consist, placement, start and remove times, speeds,
rates, efficiency, offset, flags, state, `WagonParameters`, the timetable:
`TrainSchedule`, `TrainTimetableTollerance`, `TrainCheckOpenedDoorsAtStop`)
and every event
(`GlobalEvents`, a service's `ServiceEvents`: id, activation level,
enabled, `Permanent`, conditions and outcomes, kept as written).

## Starting it

- **Choosing it.** The start menu lists the chosen route's scenarios
  (Single player, "Scenario") with where it starts and ends, the start time,
  duration, season, weather and description; a scenario chosen sets the
  trains, the start, the time, season and weather. The game takes
  `--activity <name>`; its time, season and weather unless `--time`,
  `--season`, `--weather` are given.
- **The scenario's own files.** A consist or a path is looked for in the
  scenario's folder first, then as usual.
- **The trains.** The player's service's train (the header's, else the
  first `PLAYER` service with a start time), driven, at its path's start
  (the last car's rear there; RTS UNKNOWN) or its `TrainPlacement`; every
  `STATIC` service's trains, the last car's rear at `PointStart`, the train
  towards `PointHeading` (activity.pdf: "a point setting the train's
  direction"); a service placed whole (`ServicePlacement`) gives its two
  points to its trains without a `TrainPlacement`, one with a `Path` and no
  points puts them at the path's start. Each train and each car keeps its scenario ID (the service
  and train it started in; a car's ID adds its consist UiD), as RTS's
  14-character wagon IDs `ssss-tttt-nnnn` name them. A train whose stock is
  missing is left out (the log names the car).
- **The player's path.** The player's train gets its service's path: the
  dispatcher reserves it and sets its junctions, the service's block points
  hold it (RTS); `AssignService` with `NewPathLoad` gives it another.
- **The state.** The player's train starts as its `TrainState` says (the
  locomotives' DLLs get it at `Init`): 0 cold, 1 on and standing, 2 / 3
  running. Without one RTS leaves 0 for a `PLAYER` service and gives a
  `TRAFFIC` one 2 (`0x471B9C`; activity.pdf says 1 for all but static
  trains, the code does not), and with 0 raises no pantograph (`0x4EF740`):
  Kuban's and Novokuznetsk's scenarios (none sets it) start with the
  locomotive cold, its pantographs down. `--start` overrides it.
- **The cars' state.** Each train's `WagonParameters ( n WagonGroup ( ... ) )`
  as it is placed (RTS `0x474590` reads it as `ModifyWagons`' groups,
  `0x4FA374` applies it): `Range ( a b )` the cars from 0 (the whole train
  by default); `PlaceDrag` chocks under the first car's front (1), the last
  car's rear (2) or both (3); `DisconnectTrainPipe`,
  `DisconnectChargingPipe`, `DisconnectEPCable`, `CloseEndValves` and their
  `Connect...` / `OpenEndValves` twins at those ends (1 the front, 2 the
  rear; the `Connect...` words are openRTS's, RTS has none); on every car
  of the group `HandbrakePercent`, `Cold`, `TrainPipePressure`,
  `ChargingPipePressure`, `BrakeCylinderPressure`, `AuxiliaryPressure`,
  `RaisePanto` / `LowerPanto` (bit n − 1 pantograph n) and `OpenDoors` /
  `CloseDoors` (1 the doors of GlobalID 1, 2 of GlobalID 2, 3 both). A
  consist's own `PlaceDrag ( n )` puts chocks under that car (`0x477928`).
  A standing train with a `TrainState` other than 0 has pantograph 1 up on
  its electric engines (`0x4EF740`). The other keys (sand, fuel, cargo,
  locked couplings, `AIControlled`) are named in the log, not run yet.
- **When a train comes.** Once a tick RTS puts down the trains whose
  `TrainStartTime` has come and whose `TrainRemoveTime` has not, of a
  service of any type (`0x4245AA`, CONFIRMED), so a standing train or a
  second engine of the player's may appear later; one without a
  `TrainStartTime` comes only by a `SpawnTrain`, or as the name an
  `AssignService` or a cut gives (openRTS put such traffic down at the
  start, and left the player's other trains out). A train is taken off at
  its `TrainRemoveTime` (`0x424CE3`): with `FORCE_REMOVAL` at once, else
  away from the player. `CHECK_PLAYER_APPROACH`: not put down within a
  tile of the player. With a `CRITICAL_TRAIN` whose stock is not installed
  RTS does not start the scenario (`0x471A91`); openRTS goes on without it and
  names it in the log (the player's own on the screen too).
- **Traffic.** The `TRAFFIC` services' trains start at their times and run
  as RTS's traffic: one body along their paths, RTS's controller, block
  points, removed at their ends (`docs/traffic.md`).
- **The player.** In the train the header names (its cab for `CABIN`),
  else on foot at `PlayerStartPosition` facing the cab car, else beside the
  cab car (RTS's default, `0x42F4A4`).
- **Loading.** The loading screen waits for the trains within 2 km of the
  player's; car shapes load once each for every train, at most 6 at once,
  the nearest first (Kuban's scenario 42 s to 6.4 s, Novokuznetsk's 88 s to
  15 s, about 12 s of it the route's own world).
- **Far trains.** Car shapes are loaded only for the trains within 4 km of
  the camera or of the player's train, and let go once no train within
  6 km uses them (the log: `trains: N shapes ... let go`); the player's
  train always keeps them. Novokuznetsk's scenario with its traffic had
  every train along the line loaded: 13.9 GB of textures (12.8 GB the
  trains') on a 16 GB card, the rest pushed into system memory (the
  process at 10 GB), a GPU frame of 70-150 ms; now 5.6 GB, 1.4 GB, 8 ms.
  The overlay shows the textures on the GPU and the trains' share.

## The events

The rules are RTS's own (`0x5C9DB4` runs an event, `0x5CC91C` the clocks and
pauses, `0x5C8C50` a train's events, CONFIRMED; compared word by word
2026-12-31).

An event is armed while it is enabled, not completed, its activation level
is above 0 and its service has a train in play (the player's start service;
one an `AssignService` gives the train; a service once its train is on the
track; global events always). Of any service, with a train in play or not, fire
`ActivityStarts`, `OnMenuSelect`, `OnCloseMessageBox`, `ActivateOnTime` and
`ActivateByTimer` (RTS `0x5C9C08`, `0x5CC91C`, CONFIRMED; an outcome of such
an event without a `TrainID` is for no train, `0x5C8254`): scenarios keep
their reports in services of their own, without a consist. openRTS passed
them over till 2026-12-27, and such a scenario stopped after its first
report. Once the trains
stand and the loading screen is gone, the `ActivityStarts` events run;
then every frame each armed event whose condition holds fires. A fired
event runs its outcomes in order at once, also those that fire another
event (`ActivateEvent`, `OnActivationLevel`, `OnStart`); `Suspend ( t )`
pauses it for t s of game time (t ≤ 0: 1 000 000 s, in effect till
`ActivateEvent`). A modal message holds the game till it is closed; the
outcomes after it do not wait. An event that has fired is completed:
`EnableEvent` does not bring it back, `ActivateEvent` runs it again, and
`SetEventCompletion` sets or clears the mark; `Enabled` is not touched. A
`Permanent` one is never completed (openRTS: again each time its condition
comes true; RTS on every pass it holds). `DisableEvent` drops the event's
pause. `( s -1 )` names all the events of a service. The log names every
event that fires (`activity: event <service>/<id> at <time>`).

The scenario goes on after `SuccessfullyCompleteActivity` and
`ActivityFailed`: a window says so, the events still run.

Conditions run:

| Condition | How |
|---|---|
| `ActivityStarts` | at the start |
| `OnStart` | when its service starts (the start's, one an `AssignService` or a cut gives, a train put on the track) |
| `OnMenuSelect ( MenuID MenuItemID )` | the item picked in the menu (F8); −1 any |
| `OnCloseMessageBox ( MsgID ButtonID )` | the message closed by that button |
| `PlayerBoardsTrain ( Area )` | the player in the train's cab (`CABIN`, `INTERIOR`, `SALON`; `EXTERIOR` not yet) |
| `ReachLocation ( Location Radius ReachWith SpeedNotAbove SpeedNotBelow )` | `ReachWith` (activity.pdf; `Reach` read too): `WAGON_FRONT` (the default: `0x5068C8`), `WAGON_BACK`, `WAGON_ANY`, `WAGON_NUM ( n )`, `WAGON_PLAYER` / `PLAYER_POSITION` (the player's car), any other word (`WAGON_ALL`) the first and the last car; `Radius` not above 0 is never reached (`0x5C430C`); a car is in the radius when any of it is, coupler to coupler (the points at signals are the signal's place on the track: a cab past it by its overhang has passed it); speeds in m/s |
| `CoupleCars ( ConjTrainID )` | the event's train and that one coupled |
| `ReachReversePoint ( PointID )` | the train reached reverse point `PointID` of its path (from 0; an `AssignService`'s path counts anew): the whole train stands on the track the point lies on, wherever on it, as RTS takes a player's reverse points (`paths.md`, "Reservations"; before 2026-12-25 within 30 m of the point), and goes on to the next leg |
| `WagonState` | see below |
| `OnActivationLevel ( WhenAbove ( a ) WhenBelow ( b ) )` | at every `SetActivationLevel` and `IncreaseActivationLevel` of it, above `a` or below `b` (the exams' failures: an event at level 0 set to 1) |
| `ReachVelocity ( SpeedNotAbove ( v1 ) SpeedNotBelow ( v2 ) )` | the train's speed at or below `v1` (0: standing; 0.01 m/s allowed) or above `v2`; either is enough |
| `ReachEndPoint ( Distance )` | the train at most so far from its path's end (0 by default: it stands there) |
| `StopAtStation ( StationNum )`, `DepartFromStation ( StationNum )` | the player's train: the boarding at that stop of its timetable (from 0, −1 any) begun, or over and the train gone |
| `UncoupleCars ( WagonRange ( StartNum EndNum ) WagonList ( … ) )` | the train cut in two: `StartNum` cars at its head (the head goes on as the train), or `EndNum` at its tail; the `WagonList` cars in the cut |
| `ActivateOnTime ( Time ( hh:mm:ss ) )`, `ActivateByTimer ( Time ( s ) )` | the time of day; seconds the event has been enabled (disabled, the count stands and goes on after; `Permanent`: round and round); a bare `( … )` is read too. Come due at a level not above 0, the event is disabled |

`WagonState` (activity.pdf 27): relations `Equal`, `NotEqual`, `Above`,
`AboveOrEqual`, `Below`, `BelowOrEqual` (static) and `IncPast`, `DecPast`,
`SetTo`, `SetNotTo` (dynamic: when the new value meets it and the last did
not), each `( Area Variable Idx SubIdx Value )`, all of them (`All`, the
default) or any (`Any`). Looked at only while the train's state is tracked
(`StartWagonStateTracking`) or once (`CheckWagonState`, the static ones).
The car: `WagonNum` (from the head from 0, negative from the tail) or
`WagonID`; without either the relations are checked for each car looked
at (activity.pdf 27: the tracking's or the check's `WagonRange` /
`WagonList`, else every car of the train) and the event comes when one
car meets them (openRTS took car 0 before: the exam's "moving on chocks"
looked at the locomotive only). The tracking's `Interval` is not kept:
openRTS looks every frame. Variables read (activity_WagonStateVariables): `BrakeCylinder`,
`Auxiliary`, `PipePressure` (SubIdx 0 the brake pipe, 1 the feed pipe),
`MainReservoir`, `IndependentBrake` (kgf/cm2), `Handbrake` (%),
`Velocity`, `Acceleration` (Idx 0 the magnitude, 1 towards the head, 2
towards the tail; m/s), `SMSStream` (the car's `CABIN` or `WAGON` sound:
SubIdx the stream, its value the trigger that last started a sound in it
+ 1 while the sound plays, 0 silent; PROBABLE: RTS's stream state, and
Kuban's scenario waits on `CABIN SMSStream 0 24 1` for the radio's call
to the station, stream 24 "Радиостанция", trigger 157), from the car's
DLL: `Panto` (`WAGON` the raised pantographs, `CABIN` the ones the cab
asks up; Idx 0 the bit mask, 1..8 one of them), `LocoState` (Idx 0 the
reverser, 1 `Power`, 2 the UR, 4 `ALSNOn`, 5 `Wheelslip`, 6
`ThrottlePosition`, 7 `MainSwitch`; 3, the battery charge, not yet),
`CABIN Switch` (Idx the switch; SubIdx −1 its State, 0 its SetState, 1
its frame); where the player is: `PlayerInArea` (Idx 2 the sound regions,
the cab's `InteriorArea`s; the value the area he is in, −5 not in this
car, −3 not in the object named, `CABIN` an engine's cab, `SALON` a salon,
`WAGON` its outside, −1 in none, −2 asked another type: the doors, planes
and ledges are not told apart yet; Idx 0 any type, 2000 + the area) and
`PlayerInChair` (Idx 1 a cab's `Chair`, 2 a salon's `Seat`; the value its
number, −4 not seated). With a SubIdx both give 0 / 1: in that one or
not. The Pavlovsk exam waits on `CABIN PlayerInArea 2 -1 0..2` and
`CABIN PlayerInChair 1 -1 0..1` for the engineer in the section;
`Drag` (the chocks: Idx 0 the bit mask, 1 under the front bogie, 2 the
rear, the train's way, as `PlaceDrag` and the car menu put them). The
others are not read yet (the log names them; the condition waits).

Outcomes run: `ShowMessage` (a window, `ShowModal` holding the game,
`Buttons` MB_OK / MB_OKCANCEL / MB_YESNO / MB_YESNOCANCEL, `Expires`,
`Colour ( AARRGGBB )` the text's: PROBABLE), `PostMessage` (the F11
window), `ShowHint` (`Expires`), `Suspend`, `SetMainMenu`
(the F8 menu; −1 none), `ShowActivityMenu`, `ModifyMenuItem ( MenuID
MenuItemID Visible Enabled )` (1 shown / allowed, 0 hidden / greyed, −1 as
it is; `0x5C3512`: `Enabled` 0 greys the item, though activity.pdf 41 has it
the other way round; kept in a saved game), `EnableEvent`,
`DisableEvent`, `ActivateEvent`, `IncreaseActivationLevel`,
`SetActivationLevel` (service −1 the global events, −2 the event's),
`SignalOverride` (the signal object standing at `Position`, all its heads:
`SignalMode`, `SetAspect`, `SetDrawState`; `Cancel` gives it back to its
script), `AssignService ( TrainID NewID NewType NewPathLoad )` (the train
is the new service's from then: its `OnStart`; its kind `NewType`, else the
service's; its path is touched only where `NewPathLoad` is written, the file
named there or, empty, the service's own; without `NewID` only the kind and
the path change), `UncoupleCars ( StartNum | StartID Reversed NewID NewType
ShutValves )` (`StartNum` cars stay at the head, negative counted from the
tail; the tail part goes, `Reversed ( 1 )` the head part, as the train
`NewID`; without `ShutValves` the player's train is braked by the open
pipe, another's cocks openRTS shuts), `RemoveTrain`,
`ApplyEmergencyBrake ( car s )` (the emergency valve of that car of the
player's train for s seconds), `SetSignalMode ( SHUNTING | NORMAL )` (the
signals ahead of the train as for a shunting move), `SetEventCompletion`,
`StartWagonStateTracking`, `CheckWagonState`,
`SendSoundTrigger ( ObjectNum TriggerID )` (the code to the scenario's
`SOUND` object on its car, heard as the cab's while the player is in that
car; object −1: the car's own sounds), `ModifyWagons` (its groups as a
train's `WagonParameters`, above), `ReleaseBlockPoint`,
`EnableBlockPoint`, `ModifyVelocity`, `WaitHere` (`docs/traffic.md`),
`SetDefaultUncouple ( NewID NewType MainWagon )` (a cut from the train
takes `NewID`, standing with `NewType ( STATIC )`; the part with
`MainWagon` keeps the train's id, else the driver's part),
`ChangeServiceStartupType ( NewStartupType TrainID ( s -1 ) )` (`NONE`
keeps service `s`'s trains not started yet back, `SINGLE` / `SERIAL`
lets them start at their times), `SetSpeedLimit ( v )` (m/s till the next
one, not positive none: the driven train's DLL and the speed panel take
it under the track's limit, traffic keeps under it; it goes with the
train through `AssignService`), `StartIgnoringSignals ( NORMAL )` /
`StopIgnoringSignals` and `StartIgnoringSpeedLimits` /
`StopIgnoringSpeedLimits` (traffic, 2026-12-25; `docs/traffic.md`),
`SuccessfullyCompleteActivity`,
`ActivityFailed`. An outcome's `TrainID`
names its train (default the event's).

`FailActivityOnPassingRedSignal`, `...PassingStopSignal`,
`...ForcingJunction`, `...CouplingBreak` and `...Derail` ( 1 ) of the
scenario: the player's train doing so opens the "failed" window with the
reason (`0x41B4F4`); the events go on. A junction is forced when another
train's route holds it (`0x47ECD0`).

The interface: messages in the middle of the screen; F8 the report menu
(the main menu: from the start the one marked `MainActivityMenu ( 1 )`,
then the one `SetMainMenu` sets; "Report: F8" at the top right while
there is one; Novokuznetsk's "Смена на Грузовом (Вторая Часть)" has its
first report, the brake test at Томусинская, only so: until 2026-11-21 F8
said there was nothing to report); F11 the scenario's window with everything said; hints at the
top. `--capture-ok` closes the messages and `--capture-report` picks the
report an event waits for (else each menu's first item) in an automated run
(with `--capture-board`, `OPENRTS_TEST_BOARD_AT=<s>` the second the player boards);
`OPENRTS_DRIVE=path:<m/s>` drives the player's train along its path once
they are in the cab, to signals at danger and up to cars it is to couple.
`openrts_activity_play_test <installation or folder> [name] [-v]` plays the
scenarios without a route, every train and signal made up: which events the
engine cannot get to.

## The timetable (F6)

A train's `TrainSchedule` lists its stops. Each `Station` has
`StationName`, `NumSkipped`, `NumPassengers`, `ArrivalTime`,
`DepartureTime` (without it the arrival), `AlignWhenStops` (traffic) and
`SuppressErrors`. RTS reads it with the train (`0x471B9C` → `0x4751E4`)
and openRTS keeps it in `simulation::Timetable`
(`simulation/timetable.hpp`). The player's train gets the timetable of
its train in the service whose path it has: the start's, or one that
`AssignService` gives. Both installed scenarios with timetables give it
that way: Novokuznetsk's "Скорый поезд 77" after the shunting, Kuban's
"Пассажирский поезд №310-1" once the engine is coupled to its cars.

- **The stops on the path** (`0x4755C8`, CONFIRMED). Each stop is the next
  platform the path passes after the stop before it: both ends are
  platform items, the station is the TDB's `Station` (any case), and
  `NumSkipped` such passes are left out first. A platform counts once on
  each track node. Its place is the end the train reaches last, where the
  head stops, and its length is the distance between the ends. A train
  starting on a platform gets it whole: the end behind the path's start
  still counts. The log names each stop with its place and boarding time,
  or says it is not on the path (RTS: message `0x4B` unless
  `SuppressErrors`). On the 2026-11 build Kuban's 310-1 finds all 5 stops
  on its 203 km path (Краснодар-1 at its second pass, `NumSkipped ( 1 )`)
  and Novokuznetsk's express all 4 (`tests/timetable_test.cpp` with the
  content).
- **F6** (`0x466F70`, CONFIRMED). With a timetable the panel shows "Train
  schedule. Service ..., train ..." and the time, then one row a stop:
  the station, the arrival as planned and as it was, the departure as
  planned and as it was, the distance.
  - The noted arrival is green when it is no later than the planned one
    plus the tolerance, else red. The tolerance is `TrainTimetableTollerance`,
    else the route's `TimetableTollerance` (`.trk`, `0x407588`), else 0.
  - The noted departure is green when it is no earlier than the planned
    one. While boarding, that cell shows "in ..." with the time left, in
    yellow.
  - The distance runs from the head to the stop's place, shown only for
    stops not left yet. It is red when the rear has passed the platform's
    end, white when the platform is ahead, green when the whole train is
    on it. A train longer than the platform is lime with its head within
    half a car of the end; anything else is yellow.
  - Under the table: "Passengers are boarding train", or, when standing
    green or lime at a stop not boarded yet, the key to press.
  - openRTS also shows the stops not found, in grey, and a last stop's
    00:00:00 departure as "-". Without a timetable F6 is the stations
    ahead, as before.
- **The boarding** (Ctrl+Num7, `0x424488`, CONFIRMED). In openRTS's key
  layout it is Ctrl+=. Standing (under 0.5 m/s) with some of the train on
  the platform of the first stop not left yet (`0x46AE0C`), the key starts
  the boarding and notes the arrival.
  - The time is the platform's `PlatformMinWaitingTime` ×
    `NumPassengers` / `PlatformNumPassengersWaiting`, or `NumPassengers`
    s when the platform has nobody waiting. That is 26 s for the express's
    stops (180 s × 1 / 7), 90 s at Староминская and 15 min at Краснодар-1
    for the 310th.
  - It is scaled by the train's passenger room over the room at the
    platform (`0x4FB1B4`): a car is at the platform when its centre is
    (PROBABLE: RTS asks `0x48F84C`). The room is each car's
    `PassengerCapacity`, 200 for a `Carriage` without it, 0 for anything
    else (`0x44247C`).
  - It counts down, and the boarding ends when the train moves (over
    0.5 m/s) or no room at the platform is open. The departure is noted
    then, and the stop is done if the time had run out. Otherwise it stays
    open and can be boarded again, its arrival noted anew.
  - With `TrainCheckOpenedDoorsAtStop ( 1 )` (train flag 0x2000) RTS
    counts only the doors on the platform's side (the side is UNKNOWN in
    openRTS). openRTS asks for a door side open on a train without DLLs
    (Y / U) and takes a DLL train's doors as open. No installed scenario
    sets it.
  - The messages: the boarding started with its time, over ("the train may
    leave"), stopped before it was over, no passenger car at the platform;
    standing ready at a stop, the key once.
  - `--capture-boarding` presses the key at 0.4 of `--capture-at` and
    prints the timetable when the capture ends.

## Faster time (2026-12-25)

As in RTS, by whether a scenario runs (single player; in a network game the
server's clock is everyone's):

- **In a scenario** Ctrl and + makes the whole game a step faster, Ctrl and -
  a step slower, from x1 to x48 (held: on and on): with the clock alone ahead
  the traffic and the timetable would fall apart.
- **Without one** the same keys wind the clock alone, 2.5 minutes a step: the
  sun, the light and the weather follow, the trains run as they did. The whole
  game faster is there in the clock's panel ("The whole game faster").

- **Keys:** Ctrl+Num+ and Ctrl+Num-; Ctrl+= and Ctrl+- on the top row, with
  openRTS's key layout Ctrl+Shift+= (Ctrl+= is the boarding there).
- **What goes faster:** the trains with their DLLs and brakes, the traffic,
  the signals, a stop's boarding, a pickup's loading, a scenario's `Suspend`,
  the clock with the day and the weather. Each is worked out in the same
  steps as at x1, only more of them a frame, so a train brakes and couples
  the same.
- **What does not:** the engineer's walk, the sounds, a message and a hint on
  the screen.
- **On the screen:** the clock in the corner with "x10", shown while time
  runs faster. The steps get 25 ms of a frame at most; a PC with no time for
  all of them goes slower than asked, and the clock says how fast:
  "x48 (x20)". The clock and the trains stay together.
- A saved game starts at x1.
- Automated runs: `OPENRTS_TEST_PACE=<n>[@<s>]`; with a sign (`+3@10`) so
  many presses of the keys.

In RTS (`rts1.exe`, CONFIRMED): the factor is `0x61D608`, 1..48 by 1, the keys
Ctrl+= and Ctrl+- (`0x4038A1`, `0x4038F8`), not in a network game. The main
loop runs the trains' step (`0x424488`) that many times with the frame's `dt`
and moves the clock by `dt` each time (`0x550DF4`, `0x44DCFC`), and turns the
clock on the screen on (`0x61D55C`). Without a scenario (`0x61D7CC` is 0) the
loop at `0x44DC43` instead adds 150 s to the clock for every frame = is held and
takes 150 s for -, 600 s with Shift, the trains not run; it does so only with
`timeacceleration` set (`0x5E1682`, the flag 2 of `0x61D568`). The scenario's tick (`0x530D4C`) comes once a frame
with the frame's `dt`; openRTS counts `Suspend` by the game's time instead.

## Not yet

- Traffic's rest (`docs/traffic.md`, "Not yet"): `SERIAL` starts,
  `AlternatePath`, the conditions
  `ReachBlockPoint`, `ApproachBlockPoint`, `ReleasedBlockPoint`, the
  traffic's orders in `WaitAtLocation`; the server running it.
- `TimetableCompleted`; the station conditions of trains the player does
  not drive; the traffic's stops (`AlignWhenStops`); `NewPathSeekNext`,
  `NewPathPointsPassed` (openRTS finds the train's place on the path by
  itself).
- `PreventRecoupling`, `LockCouplings`; `DeliverCars`, `PickupEvent`,
  `WaitAtLocation`, `RandomEvent`, `OnFinish`, `PlayerBoardsTrain (
  EXTERIOR )`.
- Of a `WagonGroup`: sand, fuel and water, cargo, `AIControlled`, the SME /
  HV cables, locked couplings, `EnableAutoOpenAtStop`; the other WagonState
  variables
  (switches, doors, lamps, couplings, pipes' flags...).
- Player tasks, saves, weather changes (`WeatherChange`), static objects
  other than sounds.
- With the sound off (`--no-sound`) no sound plays, so `SMSStream` stays 0
  and Kuban's scenario waits at its first call. An automated run makes the
  call with `--volume 0` and `OPENRTS_TEST_CAB_TRIGGER=<code>@<s>[,...]`:
  the code goes to the cab sound of the car driven from at that time after
  the train is placed, as its DLL would send it (the ЧС7's call to the
  station's ДСП is 157: its cab's stream 3, `SMSStream 0 3`).
  `OPENRTS_TEST_HELD_SIGNALS` logs every 5 s how many of the scenario's
  events have fired and which it waits for, the heads it holds
  (`SignalOverride`), how far the player's way is reserved, what stops it
  (a block point, a junction and the train holding it), and the next signal.

## Novokuznetsk's "Скорый поезд 77" (2026-11-10)

15 services (3 `PLAYER`, 1 `STATIC` with 54 trains, 11 `TRAFFIC`), 27
events, 8 menus: every report is a menu item (F8). Played through by
`tests/activity_run_test.cpp` on a made-up world (reports, the coupling,
the places): 22 messages, 13 signals held and 14 let go, the train
shunting → the express → Prokopyevsk's shunting, completed. In the game
(`--capture-board 0 --capture-ok --capture-report`): boarding gives the
first menu, the two first reports open the shunting signals found by their
positions. On the 2026-11 build all 55 trains to stand are made. Its 11
traffic trains start; started at 09:49 (`--time 09:49`), ЭП1 - 308 stands
at its block point till 09:50 (`ReleaseOnTime`), then runs on.

## Kuban's "Кубанский выльник" (2026-11-10)

23 services (2 `PLAYER`, 1 `STATIC` with 32 trains, 20 `TRAFFIC`), 42
events; the reports are the radio's call (`SMSStream`), the brake test the
last car's cylinder (`WagonState`), the inspector's end valves
(`ModifyWagons`), the station's voice lines `SendSoundTrigger` to the
scenario's `sounds-cab.sms` on the engine's two sections. Played through by
the test on a made-up world: 20 voice lines, 6 signals, 4 end valve moves,
completed. In the game: its sound objects hang on their cars, boarding arms
the radio's call. On the 2026-11 build all 33 trains to stand are made.
Its 20 traffic trains start at 03:00, each with its block point found on
its path; the ones without (ЭП1М Албаши, Сочи, ТКС...) run their paths at
up to 38 m/s, the others stand 10 m short of their points till the
player's events release them (23 `ReleaseBlockPoint`s in the scenario).
The whole update stays about 3 ms a frame.
