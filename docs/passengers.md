# Passengers: a plan

Status: **a plan only** (2026-12-19, the user's idea, written with him). No
code yet. It builds on the editor (`editor.md`), the mods' API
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

Drawing: instanced people with vertex animation textures (walk, several
idles, board, alight), several hundred near the camera; far ones as flat
cards. Skeletal animation is not in the renderer yet; vertex animation is the
first step and enough for crowds.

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
