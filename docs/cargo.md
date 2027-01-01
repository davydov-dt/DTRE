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
  ready again, not filling them by itself), whatever is in them. Without
  a CargoType it pours, as RTS: 5 water, 7 diesel, 16 oil.
- **Fuel and sand** (rts1.exe 0x4E59A0): a diesel rack (7) fills a
  diesel locomotive's tank at PickupSpeed l/s up to its `.eng`'s
  MaxDieselLevel (5000 l when none, as RTS's DLL host), a sand box (10)
  an engine's sand up to its MaxSandingTime; without a locomotive at it
  the rack fills a tank car and the sand box pours into a car as bulk.
  The fuel is the car's (`CarState::fuel_left`, kept in saves); the DLL
  reads it as `FuelAmount` and burns it at its `FuelConsuming`.
- **A trestle** (13) empties a loaded car standing over it at the car's
  DumpSpeed (else the pickup's), below its DumpMaxVelocity; one car at
  each of its points. Any cargo, unless its file names its own ("A
  trestle for given cargoes").
- **A crane or a platform** (12, 14, 15), active with a car standing in
  its area, opens the **"Load cargo"** window: the car (of those in its
  area), the loading area, how the load is placed (centre, front, back,
  manual: one item), centred across the car, the kind of cargo, the
  cargo (the pickup's CargoTable, else every cargo object and bulk kind
  of its loading types: one list for all, as RTS), its weight and how
  many, and what the car has; Load, Unload, Unload all. A load too heavy
  for the car or one that does not fit is refused with RTS's message.
  Closed, the crane is ready again.
- **Cargo information** in the car menu lists the car's loads (a pickup's,
  the consist's) and the cargo fastened to it, each once.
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

## A trestle for given cargoes

**openRTS's own** (2026-12-29, a tester's request): an unloading trestle
(PickupType 13) may take only the cargoes its file names. RTS reads no cargo
for it and empties any car of bulk; without these lines openRTS does the same.

In the shape's `.sd`, in `ESD_Pickup_Object`, one cargo:

```
PickupType ( 13 0 )
CargoType ( SAND )
```

or several:

```
PickupType ( 13 0 )
CargoTable (
	Item ( PILE SAND SAND )
	Item ( PILE GRAVEL GRAVEL )
)
```

- A cargo is named by its ID, any case: RTS's or openRTS's own
  (`SUGARBEET`). A name that is no poured cargo is left out and told in the
  log; with none known left the trestle takes everything.
- A car with another cargo is not unloaded: "Only this is unloaded here:
  sand". Of a car with two cargoes only the named one goes.
- A car loaded by its file whose cargo nobody has named is unloaded.
- Destinations: a car with another cargo does not go there, by hand neither;
  the named cargoes count over the track label's words. With a trestle of no
  list beside it at the same place, the place takes everything, as before.
- It is the shape's: one for all its copies on the route. Another cargo needs
  a copy of the shape under another name.
- Racks and cranes read no such list.

openRTS: `Pickup::takes` (`simulation/src/cargo.cpp`), `Industry::takes_only`;
`tests/cargo_sim_test.cpp`, `industry_test.cpp`.

## A car's weight limit

RTS caps a car's load by its WagonType's `MaximumWeight` (kg per m³ of its
Size box). The installation gives one to hoppers, gondolas and dump cars and
to no tank car: RTS fills a tank by its volume alone, `Capacity` of the Size
box, and that box holds the frame and the bogies too. `rzFr_Tanker-0007e`,
67 t by the plate on its side, took 112 t of water (testers, 2026-12-26).

**Here openRTS departs from RTS** (2026-12-26). The content keeps a freight
car twice, empty and loaded: two files of one folder that differ in the last
letter, `rzFr_Tanker-0007e.wag` (24 t) and `rzFr_Tanker-0007f.wag` (92 t). A
car poured into (its WagonType takes PILE, LIQUID or GAS) with no
`MaximumWeight` of its own takes no more than its loaded pair carries, the
difference of the two masses: 68 t.

- **What it goes by:** the two files, not the car's name or type; their
  masses with their companions (`.rtswag`, a mod's `.wag.openrts`). A
  `MaximumWeight` in RTSCargo.dat or RTSCargoCustom.dat comes first: a pack
  can so give its cars any limit. No pair: as in RTS.
- **A pair that is not the car full** gives none: one whose load is under
  half of the empty car's own mass (a refrigerated section's machinery car
  has 10 t on 52.5, a flat car with a bulldozer 6.4 on 21), or over five
  times it (a mistake in a file). The cars poured into have from 0.7 (tanks
  for liquefied gas) to 3.6 of their mass.
- **Cars only a crane loads** (flat, covered, refrigerated) keep having
  none: a cargo object is put whole, with a mass of its own, and their loaded
  file is one cargo of many. The installation's refrigerated cars, 31 t by
  their pairs, would refuse the meat (49 t) and the furniture (45 t) of its
  RTSObjects.dat. An object for tank cars (there the ammonia, 57.5 t) is held
  to the limit as one put on a gondola is to its own: "Wagon maximum weight
  limit reached" on a tank that carries less.
- **The volume stays RTS's.** The car is full when the first of the two is
  reached: the pickup says so and goes to the next car, the percent is 100,
  the car's destination changes. "Cargo information" of a full
  `rzFr_Tanker-0007e`: 100 %, 68 t, 68 of 112.36 m³.
- **A load over the limit is kept**: a save's or a placement's from before,
  a consist's own, an older openRTS's in a network game. Its percent is over
  100, no pickup adds to it, any unloads it.
- **In a network game** the player's openRTS loads the car by their files, the
  server counts it as loaded by its own, both by this rule. openRTS 0.79.0
  and older fills by the volume on any server, and what it sends is kept; a
  server of 0.79.0 or older sees such a tank as partly filled, and its
  destination stays "Loading" though it is full.

In the installation it is 50 tank cars, from 22.7 t (`zdsFr_Tanker-0006e` to
`-0010e`) to 73.9 t (`mdd_tanker-010e`), and no other car
(`openrts_loaded_pair_test <installation>` lists them). openRTS:
`formats::loaded_pair_load`, `WagonDefinition::pair_load`,
`simulation::CarCargo::mass_limit`; `tests/loaded_pair_test.cpp`.

## Loaded from the start

A consist's cars can come loaded, and the pickups work that load as any
other (2026-12-25): a trestle or a crane takes it off, a loader or a crane
adds to it. RTS's own fields say so, in the `FreightAnim` block of the
car's entry in the `.con`; nothing of openRTS's is written there, and RTS
reads the file as before:

```
Wagon (
    WagonData ( mdd_Gondola-0001e tsrFr_Gondola )
    FreightAnim (
        FreightAnimCargoType ( COAL )
        FreightAnimMass ( 45t )
        FreightAnimVolume ( 40 )
    )
    UiD ( 1 )
)
```

- **A bulk or liquid kind** (`FreightAnimCargoType`: RTS's names, or
  openRTS's own from openRTSCargo.dat, `ASH`) goes into the areas a loader
  fills, each its share by its room; `FreightAnimContainerID` (from 1)
  names one of them. A car without areas (a hopper, a tank) holds it as a
  whole.
- **A cargo object** (`CargoObjectID`: its ID in RTSObjects.dat) stands
  where `FreightAnimPosition` puts it, or, without a position, where a
  crane would (the middle of the area). `FreightAnimCargoID` is only the
  load's own number on the car, not what it is.
- **The mass and the volume** are the block's. One of a bulk load's two
  missing comes from the other by the kind's density; an object without a
  mass weighs what RTSObjects.dat says. A mass over the car's limit is kept
  (RTS weighs the car so); no loader adds to it until the car is under the
  limit again.
- **Drawn** as any load: a pile, the object's shape. The block's own
  `FreightAnimShape` is not drawn beside it; only where the load shows
  nothing (a hopper's, a tank's) it is, until the car is empty.
- **Fastened as before**, not worked by pickups: a block with neither a
  kind nor an object, whatever its mass; mail, food, luggage and metal
  given by the kind alone (no pickup pours them); a kind or an object the
  car's LoadingTypes do not take; a car no WagonType matches; a cargo of
  neither mass nor volume; an unknown name. When the block names a cargo,
  the log says why, once for a car's file and cargo.
- **A saved game's and a placement's loads win**: a train put from them is
  loaded as it was saved, a car emptied before stays empty.
- **In a network game the server loads the car**, when it makes the train
  from the consist (its window and command line, the generator), for its
  own and the players' trains alike; every computer gets the load with the
  train (`0x461C`). A consist sent by its cars from a console or the game's
  map (`0x45F3`, `server.md`) brings its blocks that name a cargo with each
  car, and the server loads the car by them just as from a consist of its
  own; a train put from a console's placement brings the loads the
  placement kept. That needs both ends of 2026-12-25 or newer (protocol v2
  revision 5): with an older server or an older console the cars come
  empty, as before.

The rules are `simulation::CarCargo::take_consist_load`'s
(`tests/consist_cargo_test.cpp`).

## The loaded file's own cargo

**RTS has nothing of this** (openRTS, 2026-12-27). The installation's
consists are made of loaded files, `…f.wag`, the pair of the empty `…e.wag`
("A car's weight limit"): their cargo is in the mass and the shape alone, and
no WagonType matches such a file (RTSCargo.dat names the empty ones). RTS and
openRTS 0.80.0 and older cannot unload it: the car is loaded for ever. Now
such a car has **a cargo of its own, the difference of the two files'
masses**, and the pickups work it:

- **Whose:** only of a car that has a pair which is the car full (the weight
  limit's rule: half to five times the empty one's mass). No pair, one no
  lighter, little cargo in it: as before. The car's WagonType is its empty
  file's; when that has none either, no pickup works the car.
- **Untouched, nothing changes:** the car's mass is its file's to the
  kilogram, and with it the brakes, the load-sensing valve and how the train
  runs.
- **Unloading:** a trestle (13) empties it, a liquid rack drains it
  (Ctrl+Num3), a crane takes it off whole. The car's mass goes down with the
  cargo. Partly unloaded, it weighs what is left and looks loaded.
- **Emptied, it becomes its empty file:** the mass, the resistance, the brake
  shoes' force, the force that throws it off the rails and the shape are the
  `…e.wag`'s. The length, the couplers and the rest stay, so the cars in the
  train do not move; the shape changes only where the two are one car by size
  (the length within 10 cm, the wheel within 3 cm, as many wheels), else the
  loaded one stays.
- **Then it is loaded as an empty one:** any cargo that suits, up to the
  pair's load (or `MaximumWeight`). While some of its own cargo is in it, up to
  what the file carries, whatever its WagonType bears: a loaded file is full. A
  crane puts nothing on top.
- **Which cargo it is** the file does not say: "cargo not named". Any
  unloading pickup that works such a car takes it: a trestle from a car for
  bulk, a liquid rack from a tank car, a crane from its cars. The car goes to
  be unloaded, at the nearest that suits.
- **To name it** choose it as the consist is put: the list "cars'
  cargo" on the server window's map, on the game's map and in the
  console's "New train". One cargo for all the loaded cars of the train it
  suits, "not named" by default; or "a mix", each loaded car one of the kinds
  it takes. The field "cars" beside it: empty or 0 all of them, N the first N
  from the head that take the cargo, the rest not named. A named one is as any
  cargo of that kind: its name in "Cargo information", the loading window, the
  train sheet and the cargo statistics, its own places to be unloaded. Group
  by group: the train sheet, its cars chosen and the cargo's name or its ЕТСНГ
  code written.
- **A mix is picked once,** where the consist is put, by the train's number
  and the car's place in it (`simulation::name_own_cargoes`): the same train
  gets the same cargoes. The server and the players get each car's kind as if
  it had been chosen by hand, so nothing is new in the network.
- **A consist's `FreightAnim` cargo** on such a car adds to its own, as it
  always weighed (the file's mass and the block's).

**Kept** with the car's loads: in a saved game as the line `own=`, in a
placement and in `0x461C` as a tail after the loads (`net.md`). An untouched
car writes nothing: the file itself says it is loaded. openRTS 0.80.0 and
older skips the tail and the line: the car is loaded for it as its file says,
as before, its mass not doubled; to what it sends of a car's loads the server
adds what it knows of the car's own. Old saves and placements read as they
were: the car is loaded. In one train with such a player an unloaded car
weighs for him as a loaded one; the train's physics are the engineer's
computer's (or the server's).

The server runs its own trains with that mass (until 2026-12-27 a pickup's
cargo did not weigh in a train the server itself ran).

openRTS: `WagonDefinition::own_load`, `empty_pair`, `formats::pair_forces`,
`empty_pair_fits`, `simulation::CarLoad::whole`, `CarCargo::own_left`,
`mass_over_file`, `kept`; `tests/loaded_pair_test.cpp` (with an
installation's path it lists all such cars), `server_test.cpp`.

## Destinations

A freight car has a destination: where it goes to be loaded or unloaded
next, "Loading at: Карьер, track 3". openRTS chooses it when the car
appears and again each time its work is done, so a train goes round:
empty to the quarry, loaded to a trestle, empty to the quarry again.
There is no stock, money or job behind it.

**Where it is seen:** the car menu's "Cargo information", the train's
window (F5: the train's places with their cars; a car a row), for a
dispatcher the list of the line's trains in `openrts-arm`, the server's
window ("Trains") and its console command `destination` (`server.md`).
A route without pickups has no destinations and shows nothing of them;
neither has a single player's scenario, whose work its author set.

**By hand.** In single player the list in "Cargo information": the
places that can work the car now, the best first, for the one car or the
whole train; "Nowhere"; "Chosen by openRTS". In a network game the host
(the server's window and console), a ДСП or ДНЦ from his seat and a
dispatcher's console by the command `destination`; a player only sees it. The place set by hand stays until the car is worked
there, then the choice is openRTS's again; "Nowhere" stays until taken
back.

**The places** come from the route itself: a pickup and the siding it
reaches, named by the siding's label. «Карьер п.3 (погр. щебня)» is the
place «Карьер», track 3, which loads; pickups of one station and purpose
are one place («пути 1–4»). A trestle or a crane names no cargo in its
file, and a rack's is often not the label's, so the label's word decides
what is unloaded there: «зерно» is RTS's grain and openRTS's wheat, rye, barley,
corn and peas, «элеватор» these, bran and the two seeds, «комбикорм» the
cereals, the meal and the bran. Not places for cars: locomotives' equipping and
fuel, depots, washing, platforms, main tracks. A pickup by a track whose
label says no work is taken only when nothing surer suits.
`openrts-industry-check <installation> <route>` prints a route's places.

**The choice** (`industry::next_action`, `choose`): an empty car is to be
loaded, a loaded one unloaded; a bulk car counts as loaded when it is
full, one loaded by a crane after its first object. Of the places that
can work the car by its RTSCargo.dat type and its cargo the nearest
along the track, whichever way the switches lie; within 200 m of each
other, the one fewer cars go to. To be loaded, first of the places whose
cargo another place of the route unloads: Kuban loads sand at three and
unloads it at none. A train's cars alike go to one place. A
place named for another cargo is never chosen, only given in the list
("named for another cargo"). A car nothing suits has no destination,
unless the map has a way off it.

**Off the map** (2026-12-31; a network game). Where the server has points
where trains leave (`server.md`), each of their names is a destination
too, "Off the map: Новороссийск", last in the list. A freight car nothing
more can be done with goes to the nearest by itself: one no place loads
or unloads, one whose cargo nobody takes, a covered car the game has no
cargo for. Loaded or unloaded on the way after all, it is given the next
place as any other. Set by hand, it goes there whatever is done with it.
**At random** (`destination random on`, off by default): a car just
loaded or unloaded goes to any place that can work it (not one named for
another cargo) or to any exit, all alike likely, instead of the nearest;
cars already on their way keep theirs. An older openRTS shows a car sent
off the map as having no destination.

**Kept** with the car: through couplings and cuts, in a saved game
(`destination=` lines), in a placement (`placements.md`), on the server
by its lasting number. Sent as `car_destinations` (`net.md`) to clients
of revision 5; an older one shows none. A car whose load another program
sent in a form openRTS does not read has none but the one set by hand. A
car loaded at a terminal that alone could unload it has none until it is
unloaded.

openRTS: the library `industry/` (`openrts/industry/*.hpp`),
`server/src/car_destinations.cpp`, `viewer/src/car_works.cpp`;
`tests/industry_test.cpp`, `car_destinations_test.cpp`,
`car_works_test.cpp`.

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
`viewer/src/object_bounds.cpp`; `simulation/src/track_attach.cpp` ties a point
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
  LoadingType ( PILE ) Texture ( oRTSCargo_ash ) )`. Thirty-eight come with
  openRTS (the testers' densities): twenty-eight poured, ash, clay, gypsum,
  shale, glass shards, wood chips, salt, ore-bearing rock, coke, slag, cast
  iron, sinter, oilcake and, since 2026-12-29, iron ore pellets `PELLETS`,
  rubble stone `STONE`, sugar beet `SUGARBEET`, beet pulp `BEETPULP`, limestone
  `LIMESTONE`, cement clinker `CLINKER`, and nine of grain: `WHEAT`, `RYE`,
  `BARLEY`, `CORN`, `PEAS`, `OILMEAL` (oilseed meal), `BRAN`, `SUNFLOWER`
  (its seeds), `RAPESEED`. RTS's own `GRAIN` stays as it was, for the content
  that names it and for a grain loader with no cargo named. Nine
  liquids (LIQUID, since 2026-12-27), `KEROSENE`,
  `BITUMEN`, `LIQUIDNITROGEN`, `METHANOL`, `RESIN`, `VEGETABLEOIL`, `SYRUP`,
  `MILK`, `WINE`; and a gas (GAS), `AMMONIA`. The liquid racks (5, 7, 16) fill
  tank cars with a LIQUID or a GAS and drain them. A kind's number is its
  place in the file and goes into saves and over the network: new ones are
  added at its end, and the server and the players have the same file.
  A pickup and a CargoTable name such a kind by its ID, any case, as
  RTS's own (`CargoType ( ASH )`, `Item ( PILE ASH ASH -1 50000 )`); its
  number (from 1000) is openRTS's alone, no file uses it. A car takes it
  when its WagonType's LoadingType has the kind's (ASH is PILE): every
  RTSCargo.dat / RTSCargoCustom.dat WagonType with PILE and a
  LoadingArea; no list of kinds per car.
- A bulk cargo's texture: `GLOBAL/TEXTURES/<texture>1.ace`, else without
  the number, else `.png` / `.dds`; RTS's are `RTSCargo_coal1.ace` and
  the like. Without one a bulk cargo is drawn with RTS's gravel.
  openRTS's own poured ones have theirs in the same pack (512 x 512, from a
  community pack for gondola cars: `packs/cargo/CREDITS.txt`); one of the same name in the
  installation or a mod replaces it.
  A second name in `Texture ( oRTSCargo_wheat RTSCargo_grain )` is what is drawn
  while there is no file of the first: the nine of grain have no textures of
  their own yet and look like RTS's grain.
- Cargo objects: `TRAINS/OBJECTS/RTSObjects.dat`, then the route's (one
  with the same ID replaces the global one); their shapes in
  `TRAINS/OBJECTS/CARGO`, `TRAINS/OBJECTS`, `GLOBAL/SHAPES`.
- Pickups: a world `Pickup` by its own fields (PickupType, SpeedRange,
  PickupCapacity), any other object by its `.sd`'s `ESD_Pickup_Object`
  (with its `.openrts` side file's rates, "Several points"). A pickup's
  stock is its CargoTable's mass of its cargo, else unlimited; its points
  share it.

## Tank cars by what they are for

**openRTS's own** (2026-12-28, a tester's request): in RTS any tank car
takes any liquid and any gas. Here a tank car may be for one sort of
cargo, and takes only what suits it:

| For | The word in the files | What it takes |
|---|---|---|
| oil products | `TANK_OIL` | oil, mazut, diesel, gasoline, kerosene, bitumen, resin |
| chemicals | `TANK_CHEMICAL` | chemicals, methanol, alcohol, resin |
| food | `TANK_FOOD` | vegetable oil, syrup, milk, wine, alcohol, water |
| water | `TANK_WATER` | water |
| gas | `TANK_GAS` | gas, ammonia, liquid nitrogen |

- What the installation's tank cars are for is in `openRTSCargo.dat`, the
  block `TankTypes`: `TankType ( WagonName ( Pattern ( "zdsFr_Tanker*" ) )
  LoadingType ( TANK_GAS ) )`, by the cars' own lettering and paint. The
  first that matches counts.
- **A tank car nothing is said of takes everything**, as in RTS.
- For a car of your own: a `WagonType` in `RTSCargoCustom.dat` with
  `LoadingType ( TANK_OIL )` in place of `LIQUID` and `GAS`.
- A cargo has the words beside its `LIQUID` or `GAS`: `LoadingType ( LIQUID
  TANK_FOOD )`. A liquid of your own without them goes only into tanks for
  nothing in particular; RTS's built-in ones openRTS has marked itself, by the
  table above.
- It is checked wherever the loading type was: the rack, a consist's cargo
  from the `.con` and the consist editor, the cargo given when a train is
  placed, the industries. A cargo a car already has (in a save) stays, and
  any rack drains it.

Code: `formats/src/cargo.cpp` (`CargoDescriptions::add_tanks`).

## The ЕТСНГ codes

**openRTS's own** (2026-12-27): the railways' cargo classifier, 5019 cargoes
with codes of six figures in 40 groups, the edition of 17.08.2022 the testers
gave. The dispatcher's train sheet writes and shows by it
(`native-signalling-implementation.md`, "The cars' windows"). It is a module
of its own, `etsng/` (`openrts/etsng/etsng.hpp`), built into the consoles and
the server: there is no file of it beside the programs.

- **The table** is `etsng/data/etsng.tsv`: the edition, then each group with
  its codes. A new edition: `python tools/etsng/make_etsng.py <table>
  <date>` from a text with tabs (the group, the code, the name), then a build.
  It puts back the zeros a spreadsheet drops before a code, checks the last
  figure of each by the first five, and writes nothing of a table with an
  error.
- **The search**: by the beginning of a code, or by words of the name in any
  order, whole or not, any case, ё or е. First the cargo called just so, then
  those that begin so, then the others.
- **The game's kinds:** 53 of the 62 have a code (`etsng.cpp`, `kind_codes`):
  coal is 161005, cement 281000. Where the classifier has no item of just that
  name, it is its "not named elsewhere": grain 018057, gravel 232431,
  oilseed meal 542224, bran 505032, rapeseed 021083 (the oil seeds').
  Limestone is the building one, 232130 (for fluxing it has its own, 291035).
  Without a code are ore (of what metal is not said), ore-bearing rock, resin, and what
  is no cargo of the classifier: electricity, mail, food, luggage, a message;
  a container goes by what is in it.
- A car's code comes from the server with its cargo
  (`signalling::PaperCar::code`); its group is by the code
  (`Classifier::group_of`), in the server and in a console alike.
- What the classifier does not say is not read into it: neither a cargo's
  danger nor its gauge nor a tariff. The pickups and the destinations do not
  know the codes.

Checked by `tests/etsng_test.cpp`: each code, the search, each kind's code.

## The stations' ЕСР codes

**openRTS's own** (2026-12-28, the testers' request; for the time being,
until the editor has a field of its own for it): a station's code is
written after its name on a platform's marker, in square brackets:
`Station ( "Берёзово [523108]" )`, four to six figures (1520,
1524 and 1435 are a gauge, no code). In the map editor it goes into the
platform's field "The station".

- A player sees the name without it: it is taken off as the track database
  is read (`formats::take_station_code`) and written back as it was.
- The wagon list shows it before the destination station, «523108
  Берёзово», among the cars and in the sums by destination. The station is
  found by its name, however the dispatcher has written it (case, spaces).
- No code: what is written stays, a name or a short form.
- One marker of a station is enough; where several have different ones, the
  first in the track database counts.
- The original RTS does not know the brackets and shows the name whole.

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

## Open stores

(2026-12-30, a tester's idea.) A map's author shows an open store of goods
with an ordinary transfer: its texture is named `orts_store_<cargo>`, its
place, turn and size are the store's ground. What lies there is seen, more or
less of it as the store is full. RTS draws such a transfer as any other.

- **The cargo** in the name, any case, the first of these that fits:
  - a bulk kind's ID, RTS's or openRTS's own (`orts_store_coal`,
    `orts_store_wheat`): a heap of openRTS's own, in the cargo's texture, as
    large as the ground, laid on the terrain;
  - a cargo object's ID or its model's name from `RTSObjects.dat`
    (`orts_store_brevna_1`): the model set out in rows;
  - any model's file name in the route's `SHAPES`, `GLOBAL/SHAPES` or
    `TRAINS/OBJECTS` (`orts_store_pallet`): set out in rows too. A model
    whose name holds a bulk kind as a word (`coal_heap2`), or of which only
    one fits the ground, is a heap: it is let down into the ground by what is
    missing.
- **Rows:** as many as fit the ground, along its sides, 0.15 m apart, by the
  model's bounding box in its `.sd` (`ESD_Bounding_Box`), else by the model
  itself (most cargo models name no box), 1000 pieces at most. As many high
  as the object's `Stackable`; `_x3` at the end of the name says it outright
  (`orts_store_pallet_x3`, 1 to 10). `_x1` keeps goods in one layer: nearly
  every object of the build's `RTSObjects.dat` allows three. The last come go
  first.
- **The texture** itself is the ground under the goods: any picture copied to
  the route's `TEXTURES` as `orts_store_<cargo>.ace`. Without the file the
  terrain is seen.
- **The stock** starts at 70 %. A car loaded within 500 m takes its tonnes
  from the nearest store of that cargo, one unloaded there adds them. A store
  nobody works at comes back to 70 % by itself (from empty to full it would
  take three hours). The stock is only seen: a pickup never runs out, as in
  RTS, unless it is a works' ("Works").
- **Kept:** in a saved game; in a network game the server keeps the stocks
  and tells the players (`server.md`, "Open stores").
- **Check:** `openrts-industry-check <root> <route>` lists the stores: how
  many pieces, the box, the tonnes when full, and which names say nothing the
  game has. The game and the server write the latter to their log.

Code: `industry/src/stores.cpp`, `assets/src/store_heap.cpp` (the heap's
form), `viewer/src/stores_view.cpp`; test `openrts.stores`.
`OPENRTS_TEST_STORES=<percent>` (automated runs): every store so full.

## Works

(2026-12-30, testers' wish.) A place of work can use what is brought to it
and make products: five cars of logs unloaded, four of lumber and one of wood
chips to be loaded. openRTS's own; RTS has nothing of the kind. A route whose
author and whose server's host name no works is as it was: every pickup
endless.

**The file.** The route's own `ROUTES/<route>/openrts_works.json5` (a mod may
bring it); in a network game the server's host adds, changes and removes works
in the server's window, and his replace all of the route's (`server.md`,
"Works").

```json5
{
  works: {
    "Лесозавод": {
      places: ["Калачи п.13 (погр. леса)"],
      recipes: [{ takes: { logs: 300 }, gives: { lumber: 240, woodchips: 60 }, minutes: 75 }],
      stock: { lumber: 120 },
    },
  },
}
```

- `places`: the route's places of work ("Destinations") by their key or as the
  programs show them; `openrts-industry-check <root> <route>` prints the keys,
  the server's `works places` both. Several places may be one works (the logs
  unloaded on one track, the lumber loaded on another); a place is of one works.
- `recipes`: tonnes taken and tonnes given, and the minutes for all of it;
  without them a car of 60 t takes a quarter of an hour. No `takes` is a quarry,
  no `gives` a power station. Several recipes work at once; a cargo two of them
  take goes to the first first.
- `stock`: what is there at first, tonnes; what is not named begins empty and
  is to be brought or made.
- A cargo is a bulk kind's ID (`coal`, `woodchips`), a cargo object's ID from
  `RTSObjects.dat`, or a group: the same goods in several models counted as one.
  openRTS's own groups are `logs`, `lumber`, `firewood`, `rails`, `wheels`,
  `flour` (`packs/cargo/GLOBAL/OPENRTS/INDUSTRY/cargoes.json5`); a route adds
  its own: `cargoes: { bricks: { name: "Кирпич", cargoes: ["..."] } }`.

**What happens.**

- A car unloaded at a works' pickup adds its tonnes to the stock, one loaded
  there takes them.
- **Its own cargoes only.** At a works' pickups nothing is loaded or unloaded
  but its raw material, its products and what `stock` names. A crane's list has
  no other cargo, a hopper of another does not pour, a trestle leaves it in the
  car, and the game says so. A locomotive gets its supplies as anywhere. A
  loaded file's own cargo that names no kind ("The loaded file's own cargo") is
  always taken; it counts as the raw material when the works takes only one.
- **The cars' destinations** go by the works: its raw material is taken to it,
  empty cars come for its products, a car with another cargo is not sent there,
  by hand neither. Raw material taken away or a product brought back: by hand
  only.
- The work goes on by itself, a little every second, for as long as every raw
  material is there; the products lie in the stock without a limit.
- A hopper or crane of a works loads its cargoes from the stock and stops when
  there is none; it goes on again from 5 t.
- While a works' pickup is switched on the window «Переработка» shows its raw
  material, its products, what it waits for and what is in stock.
- An open store of one of its cargoes within 500 m is as full as the stock.

**Kept:** in a saved game; in a network game by the server. A scenario has no
works. A name that means nothing leaves its works out, and the game's and the
server's log say why.

Code: `industry/src/works.cpp`, `viewer/src/works_view.cpp`; test
`openrts.works`.

## Kept

A saved game keeps each car's loads (`cargo=` lines of its train, a loaded
file's own cargo as `own=`) and the
diesels' fuel; a placement keeps the loads (`placements.md`, "The file"),
the single player's since 2026-12-25 as the server's. In a network game each car's loads go to the others as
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
