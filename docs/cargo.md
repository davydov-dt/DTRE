# Cargo and loading

openRTS loads cars at pickups as RTS does (its rules in
`reverse/cargo.md`): bulk loaders pour into the cars standing under
them, racks fill tanks, a trestle empties hoppers and gondolas, and
cranes put cargo objects on cars from their window. The car's mass
grows with its load, so the train feels it.

## Playing

- **Num3** on a pickup (off the cab, the pickup nearest the aim within
  30 m; a coupling or a bogie nearer the aim gets the car menu instead)
  switches it: off, ready, active, off. Ctrl+Num3 asks a rack or a
  trestle to unload. In openRTS's keys: ` and Alt+`.
- **A bulk loader** (PickupType 1–4, 6, 10) pours while a car's loading
  area (or intake point) stands under its point, the car within the
  pickup's SpeedRange (0: standing): at PickupSpeed m³/s, as long as the
  car has room and is under its weight limit; then the next car. A
  stream of the cargo falls from over the car and the pile grows in its
  area. "Ready" becomes "active" by itself over a car with areas. With
  several points it pours into a car at each ("Several points").
- **A rack** (5, 7, 16) fills a tank at a hundredth of its speed, as
  RTS, a tank at each of its points; Ctrl+Num3 drains them (then it is
  ready again, not filling them by itself).
- **Fuel and sand** (rts1.exe 0x4E59A0): a diesel rack (7) fills a
  diesel locomotive's tank at PickupSpeed l/s up to its `.eng`'s
  MaxDieselLevel (5000 l when none, as RTS's DLL host), a sand box (10)
  an engine's sand up to its MaxSandingTime; without a locomotive at it
  the rack fills a tank car and the sand box pours into a car as bulk.
  The fuel is the car's (`CarState::fuel_left`, kept in saves); the DLL
  reads it as `FuelAmount` and burns it at its `FuelConsuming`.
- **A trestle** (13) empties a loaded car standing over it at the car's
  DumpSpeed (else the pickup's), below its DumpMaxVelocity; one car at
  each of its points.
- **A crane or a platform** (12, 14, 15), active with a car standing in
  its area, opens the **"Load cargo"** window: the car (of those in its
  area), the loading area, how the load is placed (centre, front, back,
  manual: one item), centred across the car, the kind of cargo, the
  cargo (the pickup's CargoTable, else every cargo object and bulk kind
  of its loading types: one list for all, as RTS), its weight and how
  many, and what the car has; Load, Unload, Unload all. A load too heavy
  for the car or one that does not fit is refused with RTS's message.
  Closed, the crane is ready again.
- **Cargo information** in the car menu lists what the pickups loaded
  besides the consist's FreightAnim.
- **Sounds:** `pickup.sms` (the route's SOUND, else the global one) at
  the pickup within 300 m: "ready" and "off" when it is switched (diesel
  1 / 2, sand 11 / 12, bulk 21 / 22, liquid 31 / 32, gas 35 / 36), the
  loop while it works (fuel 3, sand 13, bulk falling 101, liquid 33, gas
  37, a trestle's dump 251; stopped by the next code), a crane's work done
  (221 boxes, 223 containers, 225 bulk, 227 stacks, 229 fridge; +1
  unloading); Variable1 the car's percent.
- Messages: the pickup ready / switched on / off, "too fast", "this car
  does not take this cargo", the car full, the pickup out of cargo.

## Several points

A pickup with several PickupPoints (Kuban's oil rack
`tsrSt_FuelPump001.sd`: six, three on each side of it) loads or unloads
several cars at once (2026-12-13; in RTS a car could be caught by two
points and fill twice as fast, or by none):

- **Each point serves one car at a time and each car one point**, even
  standing at two. Two pickups whose points reach one car (racks of
  repeated pieces, back to back, as on Kuban) give it to one of them: the
  one serving it already, else the first.
- **A point keeps its car** while the car stays in its reach or within
  0.5 m past it, across and along the car (no flicker at the edge), even
  moving too fast for a moment (it waits). It lets the car go when the car
  leaves that, is full (at a trestle: empty) or the pickup is switched off.
- **A free point takes** a car standing in its reach (not one only within
  the margin) that no point serves: the nearest first (from the point to
  the middle of the area, intake point or car it fills), then by the
  point's number and the car's id (its identity in the world, which goes
  with it through couplings and cuts). A point left without one takes a
  car another point took only for being nearer, when that point has a car
  of its own to take instead: as many cars served as can be. The same cars
  at the same points whatever order the trains come in.
- **Each point at its own rate**: PickupCapacity's second number
  (PickupSpeed) at every point, as RTS fills each car under a point at it
  (`reverse/cargo.md`); a rack a hundredth of it, a trestle the car's
  DumpSpeed. openRTS's `PointSpeeds` give each point its own.
- **The stock** (CargoTable's mass) is the pickup's, its points share it:
  when it runs out, the last of it is shared evenly (a car that takes less
  gets less, the others share the rest) and never more than there is; then
  the pickup says it is out of cargo.
- **The pickup's whole rate**: openRTS's `TotalSpeed`, none by default (the
  points' rates add up). When the points working would take more, they
  share it the same fair way. In PickupCapacity's rate units (a rack's
  hundredth applies to it too); unloading is shared alike.
- **Where these are given**: the shape's side file `<shape>.s.openrts` in a
  mod (RTS never reads it; the `.sd` stays as RTS reads it):

  ```
  OpenRTSShapeOverride ( 1
      Pickup ( TotalSpeed ( 50 ) PointSpeeds ( 6 25 25 25 10 10 10 ) )
  )
  ```

  or `ORTSPickupTotalSpeed ( 50 )` and `ORTSPickupPointSpeeds ( 6 25 ... )`
  in a shape's own ESD_Pickup_Object (a shape made for openRTS); the side
  file's over the `.sd`'s.
- The **"Cargo loading"** window lists each car under its pickup, with
  its point.
- **In a network game** a pickup still loads only the trains loaded on
  that computer ("Kept"), so each car is loaded by one computer; its load
  goes to the others whole (`0x461C`), not as an addition, and the
  server's industry statistics count each car's change once. A pickup's
  stock and state are still each computer's own. From step 3 of protocol
  v2 on (`net-protocol-v2.md`: all motion on the server, cargo with one
  writer), the server computes the pickups and the clients show them.

## Checking a route (Ctrl+Num*)

**Ctrl+Num*** (as in RTS; also the World tab's "Object bounds and loading
zones (Ctrl+Num*)" box) draws over the scene, within 500 m of the camera:

- **The objects' bounds:** the boxes of each object's `.sd`, green: its
  `ESD_Complex`'s boxes, `ESD_Complex_Box ( rx ry rz tx ty tz x1 y1 z1 x2
  y2 z2 )` (the box between the corners, turned by rx, ry, rz degrees and
  moved by tx, ty, tz), else its `ESD_Bounding_Box`: what the engineer on
  foot walks on or is stopped by. An object without them: its model's
  box, pale blue. The nearest 4000 boxes.
- **The pickups' reach**, by the rules the loading tests the cars with
  (`viewer/src/cargo_view.cpp`: `CargoView::update`, `CargoView::zones`),
  orange (a trestle's, which only unloads, magenta), with its type, UiD,
  cargo and rule over it:
  - a loader (1–7, 10, 11 without a PickupLength): each of its
    PickupPoints, numbered from 1, tied to every track whose axis passes
    within 3 m of it sideways (a car's test: the point within 3 m of the
    car's axis, over one of its loading areas, else its intake point, else
    the car): a line from the point to its place on the track, and a
    short gate across the track there;
  - a platform or a trestle (8, 13, 15 without a PickupArea, 16, any with
    a PickupLength): the same within 4.5 m, and the stretch of track a
    car's body must touch, PickupLength / 2 + PlacementMargin either way of
    the place;
  - a crane with a PickupArea: the area (its floor filled) and the 3 m
    over and under it that the car's middle (1.5 m over its origin) may be
    in; a crane without one: the ring of max(PickupLength / 2, 15 m) round
    it.
- **Warnings:** a point with no track within its reach is red, "not
  attached", with the ring of its reach: no car is ever loaded from it.
  Points whose places fall on one track nearer than their stretches plus
  1 m are yellow, "overlaps point N": one car stands under both (openRTS
  gives such a car to one of them, "Several points", so not faster; in RTS
  such points load a car twice as fast, the testers say).
- A legend with the counts at the bottom of the picture.

The environment variable `OPENRTS_OBJECT_BOUNDS=1` shows them from the
start (a check's capture, `--capture`).

The track is followed through the junctions as they are set. openRTS:
`viewer/src/object_bounds.cpp`; `viewer/src/track_attach.cpp` ties a point
to its places on the track.

## What it is made of

- The cars' loading: `TRAINS/TRAINSET/DEFAULT/RTSCargo.dat`, then
  `RTSCargoCustom.dat` (their `WagonType` blocks matched to the car's
  file by pattern or name, the first that matches).
- The cargo kinds: RTS's 24 built in (codes, densities, piles as
  `rts1.exe`), and openRTS's own from
  `TRAINS/TRAINSET/DEFAULT/openRTSCargo.dat` (its pack
  `PACKS/openrts-cargo.zip`; a mod may hold another): `Cargo ( ID ( ASH )
  Name ( "Ash" ) RussianName ( "Зола" ) Density ( 1000 ) Pile ( 0.3 )
  LoadingType ( PILE ) Texture ( oRTSCargo_ash ) )`. Thirteen come with
  openRTS: ash, clay, gypsum, shale, glass shards, wood chips, salt,
  ore-bearing rock, coke, slag, cast iron, sinter, oilcake (the testers'
  densities).
  A pickup and a CargoTable name such a kind by its ID, any case, as
  RTS's own (`CargoType ( ASH )`, `Item ( PILE ASH ASH -1 50000 )`); its
  number (from 1000) is openRTS's alone, no file uses it. A car takes it
  when its WagonType's LoadingType has the kind's (ASH is PILE): every
  RTSCargo.dat / RTSCargoCustom.dat WagonType with PILE and a
  LoadingArea; no list of kinds per car.
- A bulk cargo's texture: `GLOBAL/TEXTURES/<texture>1.ace`, else without
  the number, else `.png` / `.dds`; RTS's are `RTSCargo_coal1.ace` and
  the like. Without one a bulk cargo is drawn with RTS's gravel.
  openRTS's thirteen have theirs in the same pack (by razvalik, 512 x
  512, `packs/cargo/CREDITS.txt`); one of the same name in the
  installation or a mod replaces it.
- Cargo objects: `TRAINS/OBJECTS/RTSObjects.dat`, then the route's (one
  with the same ID replaces the global one); their shapes in
  `TRAINS/OBJECTS/CARGO`, `TRAINS/OBJECTS`, `GLOBAL/SHAPES`.
- Pickups: a world `Pickup` by its own fields (PickupType, SpeedRange,
  PickupCapacity), any other object by its `.sd`'s `ESD_Pickup_Object`
  (with its `.openrts` side file's rates, "Several points"). A pickup's
  stock is its CargoTable's mass of its cargo, else unlimited; its points
  share it.

## Drawing

- A pile is openRTS's own model (`renderer/cargo_shape.hpp`): a heap over
  the area's footprint, its slopes by the cargo's pile factor, the
  texture every 2 m; a little cargo heaps in the middle, more spreads to
  the walls and rises, a full car is heaped over the rim a little. A car
  without areas (a hopper, a tank) or an `Invisible` area shows none, as
  RTS.
- Cargo objects stand on the area's floor where they were placed, stacks
  one on another.
- The falling stream is a column of the cargo's texture from over the
  car down to the pile, turning a little each frame. A trestle's dump
  falls from the car's DumpPoints (else under its areas) to below the
  rails.
- **A crane** lowers each object it loads from 6 m over its place on a
  rope, one after another (stacks one by one), and lifts each it unloads
  away; a shape that names its `PickupCraneShapeNodes` moves them: the
  bridge along PickupCraneOriented's axis, the cabin across, the hook down
  from HookInitialHeight to the load (no route's shape has them yet).
- **A car's LoadingAnimation** (hatches, a dump car tipping) plays its
  nodes to their last frame (or AnimFrame) over AnimTime while the car
  is emptied at a trestle (LoadingUnloading 2) or filled (1), and back
  after (no RTSCargo.dat of the build has one yet).

## Kept

A saved game keeps each car's loads (`cargo=` lines of its train) and the
diesels' fuel. In a network game each car's loads go to the others as
`0x461C` (`net.md`, "Cargo"). A pickup switched on loads only the
trains loaded on that computer: the player's own, the one he is aboard
(an owner, helper or guest) and those nobody runs (STATIC, LOOSE); another
player's train or the server's traffic under it is left to whoever runs
it (2026-12-12: a hopper left on loaded another player's train, and its
window showed his car). The loads kept with a train on the server and on
each computer go with their cars at a cut and a coupling, keyed by the
car's new train and place (`net::cut_cargo`, `coupled_cargo`; 2026-12-12:
a loaded part cut off from another's train came up empty, and stayed so
in the train that took it in).

## Not yet

- Sockets (11).
- Industries that use what is brought and make products
  (`reverse/cargo.md`, stage 7).
