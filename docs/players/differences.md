# How openRTS differs from RTS

The routes, trains and their DLLs are the same as in RTS and behave as
much as possible the same way. But some things in openRTS work otherwise
or are new. The main ones are below.

## Network play: the server runs the trains

- openRTS has **its own server**. It computes the players' trains itself,
  couples and uncouples them itself and moves abandoned cars. So every
  player sees the same consists, and trains do not pass through each
  other. A player is the driver at the controls of their train.
- **The dispatcher** works at a console: on the route's map in the
  server's window, or from another computer with a password
  ([for dispatchers](dispatchers.md)).
- **Chat and voice on the radio**, a radio call, talking aloud near other
  players. Two radio channels, the train and the station one. Each
  dispatcher has their own radio zones.
- You can join **without a train**: to look round or to be a driver's
  helper.
- openRTS also joins an **RTS server** (`rts_server.exe`), together with
  `rts1.exe` players.

Details: [network play](network.md) and [your own server](own-server.md).

## Brakes and air

- By default it has **openRTS's brakes**: the air runs along the brake
  pipe from car to car, the 483, 292 and 305 distributors work, and the
  valves and gauges behave as real ones. A long freight train brakes and
  releases gradually, as in life.
- **The brakes' condition** from 1 ("due for a major overhaul") to 10
  ("new from the works"): the worse, the bigger the leaks and the lower
  the pressure at the tail.
- **Brake shoes**: cast iron, composite, disc; they get wet, heat up and
  wear.
- **openRTS's couplers** (chosen in the brake settings): the СА-3
  automatic coupler with draft gears. With poor couplers and rough
  driving a coupling can break.
- The settings can go back to **"As in RTS"**: its air model and
  couplings.

Details: [In plain words: brakes](../plain/brakes.md).

## Its own КЛУБ, САУТ and САВПЭ

openRTS can run the КЛУБ-У, the САУТ and the speed recorder itself,
instead of the train's library. openRTS's САВПЭ announces the stops by
the train's place ("…, next …", "doors closing", "terminus"), and its
timetable is made right in the game: the "Train" window, or the "САВПЭ"
box in the start menu.

## On foot and at the cars

- Get up from the chair, walk through the cab and into the next section,
  step out through a door to the ground and climb into any cab of your
  train. Outside you can walk on steps, ladders, platforms and
  footbridges.
- **The car menu** (Num3 at a coupling or a bogie): end cocks, hoses,
  uncoupling, a chock, the hand brake, the release valve, the
  distributor's modes, changing the shoes.

## Weather and time

- **Thunderstorms:** lightning, its light, thunder.
- **Dynamic weather:** clouds, rain, snow and thunderstorms change by
  themselves, by the season's climate (Esc → "Environment"). Off, the
  weather stays as chosen, as in RTS.
- Raindrops on the cab's windows, snow in the wind.
- **The time of day** can go faster: x60, x600, x3600 (the trains still
  run at their own pace).

## Saves and situations

The game is saved whole (Esc → "Saves", F2) and starts again from the
same place, a scenario too. A **situation** remembers every train on the
route, to start with them again. In a network game your own train is
saved. Details: [in the game](in-game.md).

## The track map

On the track map (Ctrl+Alt+F7) you can put consists on the track, give
them routes, throw switches, add test trains with a simple driver. A
train put there can be driven by you from the keyboard.

## Graphics

By default the picture is **openRTS's** (since 2026-12-21; on graphics
built into the processor as in RTS): shadows, every lamp, soft shade in
corners, haze, HDR and physically based light; if you like, ray tracing,
DLSS. F10 switches to the picture as in RTS. Details:
[In plain words: graphics](../plain/graphics.md).

## Mods

openRTS's mods go next to the installation, in a folder of their own, and
do not touch RTS's files: remove a mod and everything is as it was.
Details: [In plain words: mods](../plain/mods.md).

## More

- Car bodies sway on their springs, each car with its own track errors;
  rail joints of 25 m rails and welded strings (or as in RTS, in the
  settings).
- A tank car is filled up to the weight it carries, not to the volume RTS
  counts for it: 68 t of water, not 112.
- Key hints at the bottom of the screen, the Esc menu, a gamepad.
- A benchmark in the start menu.
- "Playing openRTS" in the Discord profile, and joining a friend through
  Discord.

Next: [network play](network.md).
