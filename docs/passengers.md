# Passengers: a plan

Status: **the people waiting on the platforms are built** (2026-12-31,
"What is built" below), with the figures other players of a network game are
drawn as; **the rest is a plan** (2026-12-19, the user's idea, written with
him): nobody walks, boards or is counted yet. It builds on the editor (`editor.md`), the mods' API
(`mods-api.md`, §3.9 "Events, not polling"), protocol v2
(`net-protocol-v2.md`), the reflection's per-car fields (a car's mass set
from code) and the native signalling's consoles (`native-signalling.md`).

## The idea in one paragraph

People come to a station from its entrances, walk along the routes the map
allows (stairs, bridges, subways), wait on the platform where their train
will stop, and board when the doors open: a suburban train's people just get
in, a long-distance train's conductor steps out first and checks tickets at
the door. What they do changes the game: a crowded stop takes longer (the
train graph shows the delay), the cars get heavier (the brakes feel it), and
a dispatcher who moves a train to another track sends its passengers across
the bridge.

## Two layers

A server with 64 players cannot send every walking person to everyone. So
the people are split into two layers.

### 1. The flow: on the server, counted, the truth

The server knows no single people, only numbers:

- per platform: how many wait, for which train, to which station;
- per car: how many ride, to where;
- per door at a stop: alighting first, then boarding, at a rate set by the
  platform's height (high / low), the door's width, the train's kind and the
  crowd.

What it gives the game:

- **Dwell time.** A stop lasts until the doors' exchange ends (and the
  conductor's check for long-distance trains); the graph (ГИД) sees the
  delay.
- **Mass.** Each car's load (people × a mean mass with luggage) goes into
  its mass through the reflection's per-car fields (`mods-api.md`, the
  reflection step 6): the physics and the brakes feel a full train.
- **Statistics** for the server's window and an event's site (counts by
  station and train).

On the wire only these numbers travel: the waiting count per platform and
train, the queue at each door, the boarding's progress, a car's load. That
is a few bytes per stop.

The server computes demand from the timetable and the trains' kinds: a
train's kind comes from its number (2001–2998 freight, 301–698 passenger,
6001–6998 suburban), its stops from the timetable or the ДСП's routes.
Demand per station follows a profile by the hour (the morning rush into the
city), set per station in the editor.

### 2. The crowd: at each client, drawn, cosmetic

Each client makes its own people to match the numbers, and only near its
camera. Far people are not simulated at all; a player who comes near gets
the crowd made at once in the state the numbers say.

So that **all players see the same people** (the same looks, nearly the same
places), the crowd is made from a shared seed, not sent:

- On joining, the server gives each client the session's seed.
- A person is a pure function of `(seed, station, train, index)`: the
  model, the clothes' colours, the luggage, the walking speed, the idle
  animation, the place he waits on the platform, the door he goes to. The
  same inputs give the same person on every client and on the server.
- His position is not stepped and sent but derived: the time he appeared
  (also from the seed and the counts) plus his path over the walking area
  (a deterministic path search, ties broken by id) plus his speed give where
  he is at any moment. A player arriving late sees the same person where
  the others see him.
- The only divergence is the local avoidance of other walkers, a cosmetic
  push of a few decimetres.
- Mods get the same tool: `util.SharedRandom(key, min?, max?, seed?)`, the
  same number on the server and every client for the same key in a session
  (`mods-api.md` §6.1, *proposed*). Garry's Mod has a function of this name
  for its prediction; ours is a hash of the session's seed and the key, with
  no state, so it costs nothing and never drifts.

Drawing: people with bones near the camera (built, `animation.md`); several
hundred walking ones farther off instanced, with vertex animation textures
baked from the same clips; the farthest as flat cards.

## What is built

**The people on the platforms** (2026-12-31; `viewer/src/platform_people.*`,
`people_places.*`). They stand and wait; no trains know of them.

- *Who and where* is a function of the route's name, the platform's marker in
  the track database and the person's number, so everybody in a game has the
  same people at the same places. The server knows nothing of them and
  nothing is sent.
- *The platform is found by its surface*, not taken from the marker: beside
  the marked stretch of track, 1.3–3.2 m from the axis, a level surface from
  0.15 m under the rail heads to 1.45 m over them, at least 1.4 m deep and going on along the
  track for 10 m. Where there is none (a marker with no platform, one that is
  the terrain) nobody stands.
- *A place is kept* when the surface goes on for 0.6 m round it, nothing
  stands in or right over the person, they are not shut in by walls (a
  kiosk), another person is 0.9 m off, and another track is not nearer than
  the marker's own: the two halves of an island platform have their people
  from their own tracks.
- *Alone, by twos and threes*; most look towards the track or along it. The
  clothes are of the season.
- *They live* (bones, `animation.md`): breathe, shift from leg to leg, look
  about; those with a phone read it and at times talk. What one does and when
  is by the person's own number, so no two do the same at once; it is not
  sent, so at two players a head may be turned at different moments.
- The world's objects round a platform are read off the frame when the camera
  comes within 420 m; a person is drawn up to 300 m.
- *Setting*: "People on the platforms" (`platform_people`): none, few (one a
  14 m of platform, 14 at most), many (one a 5 m, 45 at most); the few are the
  first of the many. By default few in openRTS's renderer, none in RTS's.

**The figures** (`tools/people`, the pack `packs/people`, `docs/vfs.md`) are
openRTS's own: solids put together, dressed, posed and painted by a script,
nothing of others' in them. A file has three levels of detail (5000, 1400 and
340 triangles), a picture of paint numbers and several sets of colours for
them, 18 bones, the clips and the name of the graph that plays them
(`packs/people/*.animgraph.json5`). The clips are made by the same script
(`tools/people/moves.py`): the feet of a gait are put on the ground and stay
there while the body goes over them. `python tools/people/make_people.py`
makes them again.

**Other players** (`viewer/src/player_figures.*`, `net/player_figures.hpp`;
`player_body`, `net-protocol-v2.md`): on foot a driver in a vest (in winter in
a coat) stands on the ground or a car's floor and lives as the platforms'
people do; sets off, walks, runs and stops as fast as they really go, the
legs along their way and backwards too, the head and the shoulders turned
where the player looks; at the desk it sits on the cab's seat and looks over
the dials. Up and down one looks is not sent, so the head only turns. The free
camera has no figure, the player's own is not drawn to them, nor is there one
at a train whose cab has no model. In both renderers. A player put on foot
beside a train stands on the platform there, not on the terrain under it.

## What the editor places

- **Walking areas** (a navigation mesh): polygons on the ground and on
  platforms with heights. Platforms of the track database (TDB platform
  items) make their areas themselves; the rest is drawn by hand.
- **Links between areas** with a cost: stairs, ramps, a footbridge, a
  subway, a level crossing for people. A car's open door is a temporary link
  while it is open.
- **Sources and sinks** with a weight and a profile by the hour: a square
  behind a fence, a station building, a bus stop, the foot of the stairs;
  where a map has nothing else, a spawn right on the platform.
- **Platforms tied to their tracks and their station**, so a passenger knows
  which platform his train's track is at (people "cleverer than a walking
  box").
- **Places to wait**: benches, shelters, a waiting room; each with the
  idles that fit.
- **Checks** in the editor's "Problems": a platform with no way to a source,
  a link that leads nowhere, a platform whose track has no stop.

## What passengers do

- **Before the track is known** they wait in the hall or the square.
- **The dispatcher's route sends them.** When the ДСП sets the receiving
  route to track 3, the station's announcement says so and the train's
  passengers go to platform 3. A train moved to another track sends them
  across the bridge, late passengers running. (The native consoles know the
  route; the old RTS signalling gives the track when the train is near.)
- **Suburban trains** (by number 6001–6998): people spread along the
  platform, thicker near the exits; the doors open, the alighting go out by
  a lane in the middle while the waiting stand to the sides of the door,
  then the waiting get in as a crowd.
- **Long-distance trains** (301–698): each passenger has his car and walks to
  it by the train's numbering, announced "from the head" or "from the tail";
  at the stop the conductor steps out of each car, the people line up at him,
  each ticket takes some 5–10 s, the conductor boards last.
- **Doors** come from the car's data: the side, the offset, the width, the
  floor's height. MSTS `.wag` files have no door positions: the consist
  editor sets them (its attach points), or they are read from the doors'
  animation in the shape. Doors open and close by the car's `Doors` (the
  door events exist for mods).
- **Waiting is not ticking** (`mods-api.md` §3.9): a waiting person costs
  nothing until an event (the route set, the doors opened) or his timer.

## Mods

The system is the game's own module with an API, so a mod can change the
rules (no conductors, turnstiles, another country's habits) without
re-making the crowd:

- events: a train's stop started and ended, the boarding started and ended
  at a car, the platform's track changed;
- the numbers: waiting per platform and train, a car's load, demand per
  station and hour (set by a server mod);
- the rules: the boarding rate per door, the conductor's check on or off,
  the line-up's shape.

## Stages

1. **Data**: doors on cars (the consist editor's attach points, or the
   shape's door animation), platforms tied to tracks and stations, sources
   with profiles.
2. **The flow on the server**: nobody drawn yet, but dwell time, mass, the
   graph's delays and the statistics work. Cheap, and useful for network
   games at once.
3. **Walking areas in the editor**: made from platforms, drawn by hand,
   links, checks.
4. **The crowd**: the shared seed, derived positions, vertex animation,
   instancing, far cards.
5. **Behaviour**: the conductor, the announcements from the dispatcher's
   route, the train's numbering, the line-up at doors.
6. **The mods' API** for passengers.

## Open

- The mean mass of a passenger with luggage per kind of train.
- How many passengers a station makes by the hour: a profile per station
  set by hand, or from the station's class.
- Seats: whether a car's seats limit boarding (a full suburban car still
  takes standing people).
