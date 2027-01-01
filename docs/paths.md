# Paths, reservations, speed limits, Track control

Roadmap step 4 (`roadmap.md`). Status: implemented, 2026-11-01. A train can
follow a path: the dispatcher reserves and sets the junctions ahead of it,
signals clear along the reserved way, it can run as traffic (AI), and the
Track control window shows and edits all of this. Reverse notes:
`reverse/dispatcher.md` (Track control, the path module and junction
queues), `reverse/track.md` (junction release).

## Using it

```text
openrts_viewer --window --route D:\Games\MDDRTS\ROUTES\Kuban_RTS --consist <name> [--path <name>] [--track-control]
    Ctrl+Alt+F7   the Track control window (also a checkbox in the debug panel)
openrts-path-check <installation root> <route> <consist> [path... | #N...] [--seconds N] [--together] [--following M]
openrts-path-check <installation root> <route> x --replan        (each path planned from its ends, compared with the .pat)
openrts-path-check <installation root> <route> x --junction N    (a junction, its tracks and their signals)
openrts-track-check <installation root> [route...]    (now also: every .pat resolved, speed post directions)
```

**A path from the start menu** (`--path`): the train is put with its rear
at the path's start, the junctions under it set for the path first; since
2026-12-18 the path is also the train's route for the dispatcher, as an
activity's: it sets the junctions ahead and opens the signals as it
reserves the way; the player drives (testers: the first junctions stood
set elsewhere and the САВПЭ lost the train). Not in a network game (the
server's dispatcher sets the routes there).

**Information keys** (as RTS's, `reverse/dispatcher.md`; for the followed
train, else the driven one):
- **F5** — a page of the train's cars: the overall line (speed,
  acceleration, limit, next limit and its distance, kilometre) and per car
  its mass, pipe / auxiliary / cylinder pressures (with the realistic air a
  483's РК, the level it releases at), velocity, acceleration, forces,
  handbrake, an open release valve or emergency valve (the car menu's),
  wheel slide and wet or hot shoes (docs/train.md), derailment. A right
  click on a car's name offers its bogie or coupling towards the train's
  head or tail and opens that car menu, as a click on the bogie or the
  coupler does; it stays open however far the camera is, in the cab too; under the page a Σ row for the whole train (its
  mass, traction and brake force summed, the strongest coupler pull and
  squeeze with the joint's number: coupler forces are inner and cancel in a
  sum) and its grade and rolling resistance. The coupler column is the
  force the joint passes (`Train::joint_forces`): on the move what the cars
  behind it need by Newton; RTS's CF stops at the springs' full stretch
  (100 kN on a flat car, 20 on a gondola, the rest goes through the
  solver's rigid stop), so before 2026-11-13 a train pulling 250 kN showed
  a row of 100s; F5 again turns the page, past the last one
  it hides; **Shift+F5** the train as a whole (mass, length, passenger /
  freight cars, engines);
- **Ctrl+F5** — the kilometre and picket (from the nearest kilometre post
  behind, counting the way the posts ahead go), the limit now, the limits
  ahead within 10 km with their distances, the next signal;
- **Ctrl+F4** — the profile strip at the top (openRTS; the testers' request,
  2026-11-19): the track's height along the junctions as set, ahead and a
  little behind, a point every 10 m (20 m on spans over 5 km), slightly
  smoothed (`simulation/track_profile.hpp`); its grade by colour (rising
  warm, falling cool, level grey, stronger to 10 per mille) and the grade
  under the train ("Профиль = −0,4 ‰", from its rear to its front); under
  the line each element of one grade numbered in per mille with its sign
  (rising +) and its ends ticked, as on a regime map: the steps whose
  grades differ by 0.5 per mille or less make one element, and an element
  too short for its number at the span shown joins the neighbour nearer in
  grade (`TrackProfile::elements`); the
  kilometre posts, the speed limits ahead, the signals (their normal heads'
  lamp in the console map's palette, grey when that head lights nothing,
  2026-12-13; names on spans up to 5 km) and the stations; the
  neutral inserts of alternating current (2026-12-25, testers' request): the
  blue sign «Отключить ток» at the start, «Включить ток» at the end, a blue
  line between them, in the limits' row (a sign with no room there stands
  aside, a thin line to its place); the level crossings (2026-12-31,
  testers' request), a white cross on the line, by the track database's
  crossing items (`simulation::crossings_along`; a road of two lanes has two,
  drawn as one). The signs НТ, КТ («начало / конец торможения») and «С»
  (whistle) are not shown: on RTS's maps they are plain models, nothing in
  the map's data says what they are; a neutral insert is wire in no electrosection with alternating
  current on both sides of it, by the route's own files
  (`Electrification::neutral_inserts`); where the map's wire has no break,
  the insert is taken from the author's marks, a pair of sidings «%1
  Нейтральная вставка», by which САУТ and the САВПЭ announce it
  (2026-12-31); the train as a stroke
  of its length with its mass and cars. The wheel over it: 2, 5, 10, 20 km
  on the screen; a drag shifts it, a double click puts it back. Built again
  every second. The other panels keep below it; remembered as
  `profile_strip`. In a capture `--capture-profile` turns it on at 0.2 of
  `--capture-at`, and `--capture-ui` keeps the panels in the picture (they
  are left out otherwise);
- **F6** — the stations ahead with their distances: along the path, or
  along the junctions as set within 40 km; a platform named after its
  station shows only the rest ("о.п. ЗИП, п.I"). In a scenario whose
  train has a timetable, the timetable instead, as RTS shows it
  (`docs/activities.md`, "The timetable");
- **the panels can be dragged** with the left mouse button; each keeps the
  edge it is anchored to (Ctrl+F5 and F6 the right one) and its place is
  remembered in `viewer_state.ini`;
- **F5's cars** are a window of their own (2026-12-22, testers): moved by
  its title, resized by hand, collapsed by its arrow to a strip as wide as
  the title, and opened again at its size (as every collapsed window);
- **Ctrl+F7** — signal names from the route database (`<route>/<RouteID>.rtsdb`)
  within 150 m, 3 m above the signal, fading from 30 m on; Track control
  shows them next to the signals when zoomed in. A name belongs to one of
  rts_server.exe's signal objects (the TDB signal items of one place and
  way, `docs/reverse/dispatcher.md`, "Signal modes on the server"), as its
  console matches them (0x449C68): the units in order, each to the object of
  its own index standing at its Position, else to the object standing there.
  A mast with heads of both ways (a shunting signal and the white marker of
  the other way on one post) is two objects, and the second way's is kept
  20 m along the track: its unit stands there, 19–29 m from the signal (75–97
  % of the named units on the installed routes are at their item, these are
  the rest). The name goes to every item of its object, so to those heads
  only, and stands over the track beside its own mast (the two masts of a
  joint may stand crosswise, each beside the other's place; testers
  2026-12-28; a gantry of several names: over the object's place); a unit that finds
  no object (none within 3 m of its Position either: openRTS's place a little
  off RTS's) keeps its own position, as RTS draws it. Until 2026-12-13 the
  names went by the items' own places and else the nearest item within 30 m,
  and a moved object's name went to the next mast, nearer than its own
  (testers: on Uspensk М26 shown at М28's mast, М28 at М30's, Озёрное-II's
  М3 lost);
- Track control draws a mast with heads of both ways as two squares side by
  side, each in the colour of its own way's heads (before, the white
  marker's colour stood for the whole mast and its shunting signal looked
  gone), and each name by the track of the heads it belongs to; a signal's
  name in its window, tooltip and menus is its heads' names, different ones
  joined by " / ";
- **F7** — platform and siding names as RTS shows them: a thick line along
  the track between the two ends of each (blue platforms, yellow sidings) and
  the name on a post above its middle ("station (platform)"); and every car's
  number ("AAAA-BBBB-CCCC" as RTS writes it: the train, 0, the car's UiD in
  its consist) on the side facing the camera, 2.7 m from the end of the body,
  within 60 m;
- with Ctrl+F7 and with the service labels (L), every signal gets a line
  down to the place on the track its head stands for, with a short mark
  along the track pointing the way the head protects — which track a signal
  between two tracks governs;
- **Ctrl+Alt+F7** (as RTS) — Track control (also a checkbox in the panel and
  `--track-control`); **Ctrl+F6** saves a debug view (F6 alone is the
  stations panel).

**Track control** (RTS's in-game "RTS track control"):
- the route's real track from above on a light green background, as RTS
  draws it; wheel zooms about the cursor, right drag moves, a right click
  opens the menu for what is under the cursor, a left click selects;
- trains as their cars: magenta driven, blue traffic (AI), olive standing,
  red derailed; the selected train outlined, its path drawn: the reserved
  way green, the rest of the leg blue, later legs pale; W / R / E mark
  waiting, reverse and end points;
- junctions: orange reserved, red occupied, the set branch green when zoomed
  in; signals as squares in the colour of their aspect, each with a line to
  the place on the track its heads stand for and a mark there pointing the
  way the head protects (which track a signal between two tracks governs),
  and its name from the route database when zoomed in (a mast with heads
  of both ways as two squares, each way's colour and name its own); platforms as a thick
  blue line along the track between their two ends, sidings yellow, their
  names on a leader;
- the player (the camera) as a small figure with a cone the way it looks;
  "Teleport here" in the menu of a track point (eye height over the track,
  looking along it), a junction or an empty spot (over the ground, keeping
  the view direction) moves the camera there and stops following a train;
- station names as RTS writes them: black, larger text at the middle of each
  station's platforms; zooming out, only the stations with more platforms
  stay named (RTS's rule: items × 300 above its zoom, none past zoom 3500);
  "Stations" turns them off;
- the names kept apart (2026-12-21, testers: on a big route the trains'
  and the stations' names piled up): every name (the trains', the
  stations', the platforms' and sidings', the signals', the radio zones')
  has its own place, as above, and a few round its thing; one whose place
  another took goes to the next free one (beside it, then farther off with
  a thin line back to its thing), and with no room the least important is
  left out: the picked train's first, then the trains', the stations' (the
  bigger first), the platforms', the sidings', the signals', the radio
  zones'. A moved name stays where it went while that is free and goes
  back once its own place is clearly free, so the names do not jump as the
  map pans or zooms (`trackmap/label_layout.hpp`; the server's window the
  same). The names are drawn over the map's lines;
- menus:
  - **train:** jump to it (the camera follows it), drive it with the
    keyboard / run it as traffic (AI) / let it stand, create or edit its
    path, cancel the path, load a route path, save the path, uncouple, remove;
    "Uncouple cars": car 1 is the end with the train's label, each item
    says what stays and what goes ("before car 5: train 1–4, cut 5–12"),
    and the item under the cursor shows on the map: the cars cut off edged
    orange, a red bar across the coupling, the end cars numbered (testers
    2026-12-13: which end is car 1?);
    "Signals for this train": the mode its signals get (as they are, SHUNT,
    NORMAL — RTS's SetSignalMode) and whether it obeys shunting, distance and
    info signals;
  - **junction:** who reserves it; throw it (refused while occupied or
    held by a path); on the edited path, switch it at that pass;
  - **signal:** its heads (aspect, draw state, block_state, route_set, mode,
    whether overridden); per head an override (RTS SignalOverride): a mode
    (NORMAL, SHUNT, FAILED — dark, EXCL — left out of chains) and / or an
    aspect from its type, or clear it;
  - **track:** while editing, place the start, a point to pass, a waiting
    point (seconds), a reverse point, the end point; otherwise "path for the
    selected train to here"; put a consist here — from the content's list or
    with "Browse..." from any .con on disk (Windows' Open dialog; it starts
    in the folder the last one came from, kept in `viewer_state.ini` in the
    working directory; the cars still come from the content's TRAINSET);
    as the ТЧД console's train form, its type for the speed posts (by its
    cars, passenger, freight, other) and its state: running, on and standing
    (its DLLs' Init gets TrainState 1), or cold (TrainState 0: no air in the
    pipe, the reservoirs or the main reservoirs, the pantographs down), when
    the player takes it (`TrainView::spawn`; a network game's server places
    it as it does). Running but standing, its DLLs' `Init` sees it moving
    forward at 0.01 m/s (docs/reverse/train-dll.md: the ЭП1 readied no cab
    before 2026-11-18). With no train of the player's own, the first one put down
    becomes his and the camera stays the free one it was put down from
    (`OPENRTS_SPAWN_CHECK=<consist>` puts one down 3 s after the loading and
    logs what holds the keyboard; until 2026-11-18 the camera followed it
    from behind and could only turn);
  - **placing a consist** (after choosing it) shows a preview first:
    - every car at its true length, the front car orange with an arrow the
      way the train will face, engines pale orange; the front of car 0 at
      the clicked point, the cars behind it along the junctions as set (the
      way that fits is chosen at first);
    - drag a car with the left button to slide the consist along the track
      (it follows the set junctions, as the train would roll); a click on
      another track moves its front there, facing the same way on the screen
      as far as the track allows; arrows nudge it 1 m (Shift: 10 m);
    - Space turns it around on the same stretch (the front car goes to the
      other end); Enter or "Put it here" places it (as traffic or
      standing), Escape drops it; a right click on the preview offers the same;
    - a red outline: not enough track (it cannot be placed), or it runs into
      another train (within 1.6 m of one of its cars; it can still be
      placed);
  - **path point:** change the start direction, change a waiting time,
    remove the point;
- saved paths go to `user_paths/<route>/<name>.pat` in the user's openRTS
  folder (`%LOCALAPPDATA%\openRTS`; next to the program with `portable.txt`),
  never into the route, and appear in the path lists as `user/<name>`; the
  route's own `PATHS/*.pat` are listed too (a file that does not read as a
  path is left out). The start window's train path list has them too,
  after the route's own (2026-12-24, testers).

## Paths

`simulation/train_route` (`TrainRoute`, `PathPlan`):
- **Plan:** the start (node, offset, direction) and the points after it
  (pass, wait with seconds, reverse, end). The way to each point is the
  cheapest one, unless the point lists the junctions to pass (`through`,
  from a .pat) or the branch to take at facing junctions (`branches`, Track
  control's "switch junction").
- **Cheapest:** the length, plus 100 m for every facing junction taken off
  its MainRoute. With the bare shortest way a planned path out of
  Krasnodar-1 left by the diverging branch of junction 1416 onto the other
  track of the double line (marginally shorter); RTS's re-routing shows the
  same kind of mistake. Measured with `openrts-path-check --replan` (every
  installed .pat planned again from its ends only, compared junction by
  junction with the author's): 2 457 of 4 781 passes the same without the
  cost, 3 401 with 25 m, 3 409 with 100 m, 3 427 with 300 m; the rest are
  mostly station tracks the authors chose. Making track with signals only
  for the other direction dearer helped on Kuban and hurt on other routes,
  so it is not used.
- **Route:** legs of track; a reverse point ends a leg and the next one runs
  back. Each leg is a list of spans (a stretch of one vector node in the
  travel direction), the junctions passed (facing / trailing, the branch) and
  the marks, all by distance along the leg.
- **From a .pat** (as RTS loads it, `0x4886EC`, CONFIRMED): TrackPDPs of
  kind 2 are junctions (the junction node at that position, within 3 m,
  8 m as a fallback), others are points on the track; the first point is the
  start, the last the end; the start direction is the one that reaches the
  second point. Where a junction's branches both reach the next point (a
  passing loop with no point on it), RTS takes the last matching branch (its
  loop does not stop at the first match); openRTS does the same.
- **A point just past a switch** (2026-12-25): the branches are centimetres
  apart there, and the point goes to the one it lies on
  (`TrackNetwork::locate` works out the nearest place of each track before it
  compares them). Compared by samples every 2 m, 10–18 of 60 points 3–17 m
  past Pavlovsk's switches went to the other branch, and 13 of 60 paths begun
  7 m past one "did not connect"; now none.
- **A .pat made for another version of the route** (2026-12-25): it lists
  the junctions by their places, and a route laid anew since has some put in,
  moved or taken out. One that does not fit used to lose the whole path ("no
  junction at path point N", "the path's first leg does not connect"): a
  scenario's player got no way and its traffic stood at the start of theirs
  (testers). The places themselves still lie on the line, so such a path is
  laid over them (`PlanPoint::places`): the cheapest way that passes them in
  order, each as the tracks within 1.5 m of it (just past a switch both
  branches) or the junction within 3 m, one left out costing 500 m; at a
  junction the path's own branch is preferred. A path that fits is taken as
  written, as before. Measured on Uspensk, whose `.pat`s are of the January
  2025 track and whose track has since been relaid (17 to 44 of a path's
  switches moved 3–70 m): the ways come out the same to 1 m over 73–164 km,
  42 of 18 900 places every 25 m on another track than then, where a station
  was relaid. All 307 paths of ten RTS routes now resolve (303 without it),
  443 of 456 on three older ones (400), 77 of 79 on two MSTS routes (67).
- **A path that still does not fit** is refused, with the reason and how many
  of its places are off the way: when over a quarter of them are, or the way
  is over twice as long as the path. A start, a stop or a reverse point off
  the track is refused too. A scenario's traffic train then stands at its
  path's start without a way. The log says when a scenario's path was laid
  by its places.
- **Node flags** (wait / reverse, the wait in the high word) follow the MSTS
  convention as Open Rails reads it — PROBABLE: no installed path uses them.
- **To a .pat:** the start, every junction passed, every plan point; where
  RTS would read a junction's branch differently, a point on the branch
  taken is added, so RTS and openRTS read the file the same way.
- **Checked:** all 109 installed paths on the 7 routes resolve
  (`openrts-track-check`), about 4 800 junction passes.

## Reservations

`simulation/dispatcher` (RTS `0x48A0F8`, queues `0x48C7B8` / `0x48C924`,
release `0x48C85C`; `reverse/dispatcher.md`). Every step, after the trains
moved:
1. the train is found on its leg (both ends; the one further along leads);
   a train standing up to 50 m short of the leg's start on its track is on
   it too, its head that far before the start (openRTS, 2026-12-18:
   Track control's "Place start point here" a metre ahead of the train left
   the first junctions unset, testers); points to pass are marked as reached, waiting points once the driver has
   waited (or the train ran past), a reverse point ends the leg when the
   train stands within 30 m of it or over it, the end point finishes the
   path;
2. the junctions ahead are walked up to 3000 m (RTS walks the whole path;
   its priority test looks 5000 m / speed ahead):
   - a free junction is reserved and set for the train's branch (also
     trailing: set for the branch it arrives from);
   - one the train holds first is set for it (unless occupied);
   - one held by another train queues it; the reservation ends there,
     unless this train gets there more than 30 s earlier and the holder is
     beyond its stopping distance: then it takes the junction over (RTS
     `0x48C924`), and the holder's way ends there instead;
   - a junction occupied by another train and set the other way ends it;
3. a single line: a train does not reserve into a stretch between two
   junctions that another train holds or has reserved the other way, gives
   up the junction in front of such a stretch (another train may need it to
   clear the stretch), and stops one junction earlier when the train that
   blocks it will come through the stretch before the blocking junction;
4. reservations ahead that the way no longer reaches are given up; the
   train's tail releases the junctions it passes (the train does this, as
   before: `release_junction`, `ClearanceDist`).

**A player's reverse points** (2026-12-25; `Dispatcher::set_player_service`,
given to the path of a scenario's PLAYER service): the point is taken once
the whole train, both ends, is on the track (vector node) the point lies on,
wherever on it, as RTS takes them (activity.pdf, "Пути сервисов"). An engine
sent for its train has the cars before the point, over it or past it, and
could not run up to the point itself: held to the 30 m rule its way back
never began, and the exit signal the scenario told the player to wait for
stayed at danger (testers). openRTS also waits for the train to stand for a
second there (RTS's text does not ask for it); a train that ran off that
track without a stop has the point taken once it stands. The way back begins
wherever the train is on that track, also when it is wholly past the point.
Traffic trains run up to the point, as before.

A leg's end lying under the train (a reverse point the front has passed, the
path's end overrun): the head is past it and the same end still leads. Taken
for the head before, the rear of the train kept it on the leg.

The reserved way is the train's **movement authority**: signals beyond it
run with `enabled` 0 and stay at danger (RTS: heads beyond the train's path
or reservation end are not enabled), so a signal clears once the way is set
for the train. It is ahead of the end the path leads by
(`Dispatcher::reserved_way`: the metres and the end), which after a reverse
point is not the end the train last moved by (`signals.md`, "Which end"). A
junction reserved for a path cannot be thrown by hand
(`TrackNetwork::throw_junction`); trains without a path work as before (no
reservation, junctions as they are set).

A path that ends on a stub track (its last vector node runs on to a buffer
stop, at most 1500 m beyond the end point) holds the stub to the buffer:
nothing can come in behind the train there. MSTS paths end a few metres
short of the stop signal at the buffer; held, that signal runs enabled
(`T_Always_R` gives STOP_AND_PROCEED) and the signal before it lets the
train in. Before (2026-12-21) the entry to Pavlovsk's airport track stayed
red: the path ends 2.6 m before the buffer's signal.

## Speed limits

`simulation/speed_limits`; `formats::speed_post` reads SpeedpostTrItemData
as RTS does (`0x482680`, CONFIRMED): flag 2 a limit (with flag 1 the
restriction ends: the route's SpeedLimit from the .trk), the speed in km/h
or mph (flag 0x100), passenger / freight / both (0x20 / 0x40 / 0x80).
- **Direction** — PROBABLE, measured on the installed routes: the sign
  faces the heading 3/2 pi − angle and is for trains travelling against
  that facing. Warning boards come before the limit of their speed 11 times
  of 11, restriction ends after a limit for the same direction 193 times of
  209; the three other readings of the angle fail one test or both.
- **Which posts a train obeys** (CONFIRMED, static, 2026-11-06, `0x47F7B4`
  called by `0x47F7F0` from the look-ahead `0x508520` and others): by the
  train's category, train byte `+1`, the console's "Прочий" 0 /
  "Пассажирский" 1 / "Грузовой" 2. Category 0 obeys every post; a post for
  passenger trains (0x20) only category 1, one for freight (0x40) only
  category 2; a post for both, both. In a network game the client sets
  the category from the server only (`0x4607`, `0x4605`, `0x4C3DE0`); a
  player's `rts1.exe` sends `0x4605` only as a mini-server host (role 2,
  `0x4D249C`, after a split and a type change), so on a dedicated server
  the dispatcher sets it in "Редактирование поезда", traffic and players
  alike. Where single player takes it from is not traced yet. openRTS
  does the same with the server's category in a network game
  (`simulation::TrainCategory`, `SpeedLimits::applies`); in single player
  a train with no passenger cars is freight and any other passenger; a
  multiple unit's cars count as passenger cars (the stock rules'
  `passenger`, 2026-12-23). The Train window (F5) picks it there, under
  the limit: by its cars, passenger, freight or other, its posts at once
  (2026-12-23, testers); in a network game it only says the
  dispatcher's.
- **In force:** the nearest applicable post behind the train's front; a
  higher limit only once the rear has passed its post too.
- **Ahead:** the next applicable post within 3 km.
- **Without the route's +3 km/h** (openRTS, 2026-11-18, testers; the Train
  window's "Ограничения скорости без допуска маршрута +3 км/ч", off by
  default, remembered as `limits_without_tolerance`). Many routes give a
  limit 3 km/h over the order's: Pavlovsk's posts say 123, 103, 83, 63, 28,
  Kuban's 143, 123, 103, 83, Novokuznetsk's and Chernyshevsk's 43, 83, 93,
  103, ДЖД's 53, 23, 13; Lviv's are round (120, 100, 80). A real КЛУБ-У's
  electronic map has the order's 100 where these routes say 103. With the
  option a post's speed of 5n + 3 km/h is 3 less (`without_tolerance`:
  103 is 100, 28 is 25, 8 is 5), any other as it is, so a route with round
  limits does not change. It goes for every limit openRTS gives: the
  monitor, F5 and Ctrl+F5, the drivers and the traffic, the speed in force
  a DLL reads, and the speed posts of `RTSGetTrackItems`, from which a
  КЛУБ builds its map (`LegacyWorld::limits_without_tolerance`). Not a
  scenario's own limits. Test: `test_speed_limits` in `tests/path_test.cpp`.
  The installed `Brakes.dll` adds no tolerance of its own (seen in its
  runs): it keeps the limit RTS passes as `|limit| x 3.6` km/h (aux `+80`),
  makes the permitted speed of it (aux `+140`, or the braking curve's below
  it) and sets its whistle flag (aux `+8`, `0x10000000`) as soon as the
  speed is over it, by any amount. Before it (the whole km/h of the speed
  against the permitted speed): from 3 below it its display blinks, from 2
  below it sets a warning flag (aux `+8`, `0x800000`; testers hear a tone
  there); above it asks for vigilance (aux `+8` bit 8, its timer aux `+24`
  at 4.9 s), whistles at 5 s and, unanswered by 12 s, vents the pipe (ЭПК:
  `TrainPipeRate` -1.2). So the routes' +3 moves that zone up to the
  order's limit: at an order's 100 (the post's 103) it only blinks from
  100; with round posts (Lviv, or the option) it blinks from 97, sounds
  from 98 and whistles over 100. Its line of the next object shows a speed post's speed as
  `(int)(v x 3.6) + 1` (a float's 102.99999 of 103 shown right): where
  the float lands above, one more (100 and 140 as 101 and 141, 123 as
  124); left as it is (a DLL's own).

## AI trains

Since 2026-11-10 an AI train runs as RTS's traffic (`docs/traffic.md`):
one body along its path, RTS's controller (`simulation/traffic`), no
per-car physics. What follows is the earlier test driver,
`simulation/auto_driver` (`AutoDriver`, `path_orders`), kept in the code
and its tests but no longer used by the game: a driver working the
player's handles on the full physics.
- It works the player's handles: throttle notch by notch, the reverser
  while standing, the 395 valve (V until the equalising reservoir is down
  by 0.4–1.6 atm for the braking it needs, then III; II to release), the
  independent brake while standing.
- It stands at the end of its reserved way, at a waiting point (for its
  time), at a signal at danger (8 m short of each); it plans stops and the
  next lower limit with 0.35 m/s².
- Limits it keeps to: the speed post limit, the next signal's speed as a
  limit at that signal, and curves: 0.85 of the speed at which a car's
  m·v²/R reaches its DerailRailForce (the derailment rule), for the curves
  under the train and within braking distance ahead.
- **Checked** with `openrts-path-check`:
  - TestRoute_RTS, all 3 paths: every train arrives (58 km, 58 km, 47 km);
  - Kuban_RTS, all 12 paths alone (62–64 km each in 40 minutes);
  - four Kuban trains together, two opposing trains on one line, and a
    train following another 1.5 km behind (it stops at the signal before the
    occupied platform);
  - no derailment, no signal passed at danger, at most 6 km/h over a
    limit (at the post where a lower limit starts).

## Code

| Part | Where |
|---|---|
| .pat point kinds, node flags, writer; speed posts; .trk SpeedLimit | `formats/train_path`, `formats/track_database`, `formats/route_world` |
| plans, routes, .pat resolution and writing | `simulation/train_route` |
| reservations, authority | `simulation/dispatcher`, `TrackNetwork::cancel_reservation` |
| signals: authority, pass aspect | `simulation/signals` |
| speed limits | `simulation/speed_limits` |
| traffic: its controller and its orders | `simulation/traffic` (`docs/traffic.md`) |
| the earlier test driver | `simulation/auto_driver` |
| trains in the viewer: roles, spawning, paths | `viewer/train_view` |
| Track control | `viewer/track_control` |
| checks | `tests/path_test.cpp`, `tools/path-check`, `tools/track-check` |

## Not yet

- Station routes and interlocking as the dispatcher console sets them
  (route points, routes between them, route generation): step 6, with the
  console (`roadmap.md`).
- Signal modes and overrides (`SetSignalMode`, `SignalOverride`): set from
  Track control's train and signal menus; activities and the dispatcher
  console do not set them yet.
- Track control: the cargo layer (no data model yet; the electrification
  layer exists, `electrification.md`), the editor's three buttons, `Release
  block point` (the scenarios' block points run, `docs/traffic.md`).
- RTS's traffic priorities in the reservations (`0x48A0F8` time estimates)
  are only partly followed (the takeover rule).
