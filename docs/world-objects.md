# World objects and effects RTS builds itself

Forests, level crossings, pickups, road traffic, water, rain and snow, and
diesel smoke: the parts of a route that are not plain shapes. Everything below
was read from `rts1.exe` (an IDA copy, never the installed file) and is
CONFIRMED unless it says PROBABLE.

## World objects

The world loader `0x41B6D0` gives each object a kind (object `+89`): `Static`
0, `Gantry` 1, `Speedpost` 2, `LevelCr` 3, `Signal` 4, `Pickup` 5, `Telepole`
6, `TrackObj` 8, `Platform` 9, `Siding` 10, `Hazard` 11, `CarSpawner` 12,
`Forest` 13, `Dyntrack` 14, `CollideObject`, `Transfer`. openRTS reads
`Forest`, `LevelCr`, `Pickup`, `CarSpawner` and `Dyntrack` (drawn since
`v0.53.5`, `reverse/track.md`) besides the earlier ones
(`formats::WorldObjectKind`); `Hazard` (deer) is not done.

Across the installed routes:

| Route | Forests | Level crossings | Car spawners | Pickups | Water patches |
|---|---|---|---|---|---|
| Kuban | 184 | 25 | 187 | 0 | 1306 |
| Novokuznetsk | 6271 | 149 | 218 | 0 | 3079 |
| Kievskij hod | 1482 | 80 | 148 | 0 | 430 |
| Chernyshevsk | 0 | 160 | 88 | 0 | 7547 |
| Pavlovsk | 0 | 66 | 141 | 0 | 3546 |
| Uspensk | 8 | 30 | 121 | 39 | 2790 |

**Animated statics (2026-12-03):** an object whose `StaticFlags` has
`Animate` (`00080000`, MSTS's flag; Open Rails loops such a shape too)
plays its shape's first animation over and over at the shape's frame rate,
by the game's clock (it stops when the clock stands). The crossings'
flashing lights on Kuban, Chernyshevsk, ДЖД and Kievskij hod
(`R-rrcros_lighters.s`: 40 frames at 30 fps, placed as `Static`) stood
dark before (testers 2026-12-03). openRTS: `viewer/src/viewer_scene.cpp`.

RTS does the same (CONFIRMED 2026-12-27: `0x40B1DC` takes the flag,
`0x4B2B3C` adds the time x the frame rate and wraps at the frame count), but
**an animation of one frame does not play**: up to one frame `0x4AD23A` takes
frame 0. openRTS played those too, 30 swings a second, seen as gates opening
and closing slowly by themselves (the screen's frames against the 30 a
second): Pavlovsk's depot gates at Danilovo, `rm_vorota2_2.s` with the flag
(testers 2026-12-27). Of one frame are only gates and doors: `rm_vorota2_2.s`,
`rm_vorota3_2.s`, `rzduz_door*.s`, `rzduz_animdoor_gr.s` (Pavlovsk 29 objects,
Chernyshevsk 41, Stepy Priazovya 18, Novokuznetsk 4). They stand at frame 0,
which is not always the pose without the flag: `rzduz_door*.s` stand open
with it and shut without. Such gates are plain scenery: no train opens them,
in RTS or in openRTS; those that a train opens are `LevelCr` objects (below).
`renderer::rts::looped_frame`, `tests/rts_material_test.cpp`.

**Objects without a model (2026-12-20):** an object whose shape is found
neither in the route's `SHAPES` nor in `GLOBAL` is not drawn, by RTS or by
openRTS, and neither says so (testers: objects carried from one route to
another in TSRE came without their shapes). Once a route is loaded the
game walks all its tiles in the background and, if there are such objects,
writes `missing_models_<route>.txt` in its user data folder
(`%LOCALAPPDATA%\openRTS`) and one line in the log. For each model: how
many objects, the installed routes that have it, the textures it needs
from there that the route lacks, and the objects by tile, UiD and place
(the first 40). With none an old list of the route is removed.
`viewer/src/missing_models.*`.

## Forests

`Forest ( TreeTexture Area ScaleRange Population TreeSize )` (`0x41B6D0`):
`Area` defaults to 100 x 100 m, `Population` is capped at 10000, and the forest
is built only when `TreeTexture`, `ScaleRange`, `Population` and `TreeSize` are
all present. `0x4B3C40` builds it as a shape of its own:

- **Placement:** no random numbers. With W x D the area and t the tree width,
  x = z = W / 4 to start, a step of ((W / t + 1)(D / t + 1)) / N x t, and for
  each tree: wrap x past W - t / 4 (moving z on by x / W x t), keep x and z at
  least t / 4 (z gets t added), wrap z past D - t / 4; then x += i x step ±
  t / 2 and z += step ± t / 2, the sign alternating. All variables are floats
  (openRTS stores them as floats too, so the trees stand where RTS's do).
- **`ScaleRange` is not used:** every tree is `TreeSize` wide and tall.
- **A tree:** two crossed quads, both sides drawn (8 triangles), standing on
  the terrain at the tree's place (the height relative to the object).
- **Material:** `BlendATexDiff` alpha-tested, light material -9
  (Circumference: lit as facing up), UVs 0..1 across and 0.99..0 up, mip bias
  -3, the texture from the season's folder (alternative value 252).
- **Reach:** one distance level, 1500 m.
- **Turn:** only round the vertical. The loader sets QDirection's x and z
  to 0 for a forest (and for a `Transfer`), `0x41B6D0`: CONFIRMED. TSRE
  wrote Lviv's forest 253 of `w-005211+014832` as `( -0.999672 0 0 1 )`,
  not even a unit quaternion; openRTS drew it whole until 2026-11-15, its
  trees sheared up into the sky (testers). Now the reader keeps y and w
  alone, made a unit again.

openRTS: `renderer/src/forest_shape.cpp`, loaded as `<world>.<UiD>.forest`
like transfers, so seasons and hot reload work.

**openRTS: trees kept off tracks and roads** (2026-11-08, not RTS; Graphics,
"Keep trees off tracks and roads", on by default, 3 m). RTS plants over the
whole area without looking at the track, so a forest drawn over a line
stands on the rails. Novokuznetsk's 4054 (300 x 600 m, 500 trees 10 m
wide), the case this was made for, lay across the line only because the
world reader lost forests' `QDirection` until 2026-11-09 (Level crossings
below): turned its 113 degrees it lies beside the line. Its forests 20 and
34 (`w-002941+015035`) do reach a track.
- **The rule:** a tree is left out when its crown (half its width round its
  place) comes nearer than the distance to a track's edge (1.5 m from the
  axis, the route's `.tdb`) or a road's (3.5 m, the `.rdb`). The other trees
  stand where RTS puts them: the placement pattern goes on unchanged.
- **Axes:** curves in pieces of about 4 m, found through a 32 m grid
  (`renderer/forest_clearance.hpp`; the viewer's `route_way_axes` makes them
  when the route loads, before any forest is built).
- **A change** of the setting rebuilds the loaded forests.
- **Checked:** forest 20 of `w-002941+015035` keeps 491 of its 500 trees,
  none with its crown within 3 m of a track's edge
  (`openrts_alternative_texture_test`). The
  capture report's world line gives the trees planted and kept off.

## Level crossings

`LevelCr` (`0x41B6D0`): `LevelCrParameters ( time distance )` (25 s, 50 m),
`CrashProbability`, `LevelCrData ( flags tracks )`, `LevelCrTiming ( initial
serious anim )` (60, 60, 5 s), and `TrItemId ( 0 n )` for its track items,
`( 1 n )` for its road items (only items of kind 5, level crossing, are kept).
The dispatchers' station diagrams show the crossings by the same objects
(`signalling/route_crossings.hpp`) and their state by the same rule as the
game's, the approach sections below, for the trains' places on the server
(`signalling/crossing_watch.hpp`; docs/native-signalling-implementation.md,
"The diagram").

- **The trains (`0x508520`, each train's step):** from the front, the level
  crossing items up to 2000 m ahead get the distance and the time to arrive
  (distance / speed); the walk stops at the first item ahead when the train is
  not moving towards it. The same from the rear for items behind while it
  backs. Items under the train are always marked (negative distance).
- **The crossing (`0x422C18`, each frame while drawn):** closed when an item's
  time is below `LevelCrParameters`' time or its distance below its distance;
  warned when the time is below `LevelCrTiming`'s first value. The road items
  get warned + closed (0, 1, 2) for the cars.
- **The shape (`0x420E7C`):** nodes whose names start with `gate` swing to
  the closed frame (the last key) and back; nodes named `signal*` swing to and
  fro while warned. A gate swings for `LevelCrTiming`'s third value, a light
  for 2 s (CONFIRMED 2026-12-27: `0x448578` gives the node the frame rate x
  that time as its frame count, whatever the shape's own).
- **The bell:** `crossing.sms` (the route's `SOUND`, else the global one) at
  the crossing, trigger 3 when it closes or warns, 4 when it opens.

openRTS: `simulation/src/crossings.cpp` (the state), `viewer/src/crossing_view.cpp`
(the gates, lights and bell).

- **Two modes (2026-12-09):** "Level crossings" in the panel's General chooses
  openRTS's approach section (the default) or RTS's own logic from the route's
  `LevelCrParameters` and `LevelCrTiming` (remembered as `level_crossings`).
- **Approach section (openRTS mode, default):**
  openRTS does not close a crossing from the per-frame `distance / speed`
  above. Each crossing has a fixed approach section: the real notice time
  (`max(40 s, 0.72 * crossing length + 45 s)`), at the route's speed limit
  at the crossing, at least 50 m and at most 3 km. A train entering it lights
  the crossing at once; the barriers start lowering 14 s later (so a car
  already on its way can clear), and the crossing stays closed while any part
  of the train is in the section or on the crossing. It opens only after the
  train has left and an 8 s release delay has passed. A train that stopped
  after moving therefore keeps it closed; a train that has not moved since it
  appeared holds it only while standing on it (an activity's standing
  consist, a cut-off group, a train just placed or loaded must not close the
  crossing ahead for the whole session). A train heads another way only
  once it has gone 1 m that way (2026-12-27, both modes): stopped by the
  train's brake with the engine's own released, its front is thrown back 7 to
  16 cm at 0.17 to 0.34 m/s, and the crossing it had left closed for the whole
  stop; nor does a speed trembling about nought swing the gates. The first
  metre of a train that has not moved yet counts the same. The 14 s and 8 s
  are openRTS's
  defaults, not RTS's: TsSh-530-11 (9.4) requires the interval from the
  lights to the barrier and the short-loss-of-shunt protection to be measured
  and checked, but leaves their values to the crossing's project. The cars'
  stop line is 10 m before the crossing edge, not 10 m from its centre item;
  a car already on the crossing clears it, while a car between the stop line
  and the edge is held before the rails.

- **RTS mode (selectable 2026-12-09):** the logic above from `rts1.exe` with the
  route's own values: each step the front (or the rear, when backing) marks
  the crossing items up to 2000 m ahead with `distance / speed`; closed when
  that time is below `LevelCrParameters`' time or the distance below its
  distance, warned below `LevelCrTiming`'s first value. The gates swing for
  `LevelCrTiming`'s third value. A stopped train marks only the items under it,
  so it opens the crossing ahead, as RTS does; a train that has never moved
  marks nothing ahead either. Three deliberate differences of openRTS: the
  first metre another way does not count (above; it stands again below
  0.02 m/s, moves above 0.05), `closed` also reports `warned` (the route's usual warning time is
  longer than the closing one, so RTS has both anyway), and the road item's
  state follows the mode, so the cars stop differently (below).

- **By the server's interlocking (2026-12-28):** on a server that runs the
  signals by its interlocking (`--signalling-route`) neither mode counts for
  the crossings it has: they close and open as it says
  (`docs/native-signalling-implementation.md`, "Level crossings in the
  interlocking"), by the dispatcher's directives too, the same for every
  player and on the consoles (`CrossingSystem::set_commands`, by the
  crossing's rail items). Closing: the lights and the bell at once, the
  barriers after the 14 s; a train on the crossing keeps it closed whatever
  is told. Depot gates stay the mode's.
- **Two crossings of one UiD (fixed 2026-12-28):** a UiD is a tile's own, and
  the later of two crossings with the same one took the other's place
  (Novokuznetsk 6, Lviv 2, Chernyshevsk 1); each has the view's own number
  now.
- **Gates by any name (openRTS, 2026-11-09):** a crossing's shape with
  neither `gate*` nor `signal*` nodes swings every animated node as its
  gates, as MSTS and Open Rails do. Pavlovsk uses `LevelCr` for depot gates,
  `rm_vorota2.s` (nodes `Box`, `Box.1`: frame 0 across the track, frame 1
  turned 85 degrees, open); they stood shut while trains went through them.
  The route's later version names them `GATE1`, `GATE2`. RTS has no such
  fallback (CONFIRMED 2026-12-27): `0x420E7C` marks only the nodes named
  `gate*` and `signal*`, and `0x4B2CD6` moves only marked ones.
- **Turned as placed (fixed 2026-11-09):** the world reader took every
  field of a `LevelCr`, `Forest` or `CarSpawner` into the kind's own branch,
  `QDirection` too, and lost it: every crossing, forest and car spawner
  stood square to its tile (Pavlovsk's gates 20 degrees off the track, its
  `R-rrcros_1track_with_bar.s` 90 degrees). `QDirection` is read with the
  common fields now (`tests/world_parse_test.cpp`).

## Pickups

`Pickup` objects are drawn as their shape at rest. They load cars as RTS
does, as do objects whose `.sd` has `ESD_Pickup_Object` (`cargo.md`).
Their animation (`PickupAnimData`, filling a tender) is not done.

## Road traffic

`CarSpawner ( CarFrequency CarAvSpeed TrItemId TrItemId )` (30 s, 20 m/s, the
two road database items), the route's `carspawn.dat` (`0x492BE4`:
`CarSpawnerItem ( "shape.s" distance [CarSpread CarAcceleration ( a d )
CarMaxVelocity CarSoundFile] )`, defaults 5 m, 1, 0.5 / 1 m/s², 33 m/s) and
the road database `<route>.rdb` (the track database format).

- **Sending (`0x494B28`):** every CarFrequency x (0.6 .. 0.96) s a car leaves
  the first road item towards the second, unless the last one sent is within
  2 m of the start or closer than the two cars' distances. Its speed is
  CarAvSpeed, at most its type's CarMaxVelocity. PROBABLE: openRTS picks the
  type by CarSpread weighted against how many were sent (RTS mixes in the
  tick count).
- **Driving (`0x49396C`, `0x493FB8`):** within 100 m ahead a car follows the
  car in front, stops at a road level crossing when its road item's state is
  not zero (the warning lights alone hold it), and slows for curves: 7, 10, 12
  or 20 m/s for radii up to 50, 150, 250 and 500 m. The stop line is 10 m
  before the road item; a car more than 2 m past it drives on. It speeds up by
  its acceleration and brakes by its deceleration when its stopping distance
  reaches the obstacle. The wheels (every animated node) turn 10 frames a
  metre over a 20-frame cycle. It is gone past the second item.
- Not done: the cars' own sounds (`CarSoundFile`, none on the installed routes).

- **Facing:** a road vehicle's shape faces its −z, the reverse of rolling
  stock (PROBABLE: Open Rails builds the car's matrix from the point behind
  towards the one ahead, a wagon's the other way; openRTS placed them like
  wagons and they drove backwards until 2026-11-06).

openRTS: `viewer/src/road_traffic.cpp`, the crossing rule in
`viewer/src/road_crossing.cpp` (tested by `tests/road_crossing_test.cpp`).
A car standing at its line stays there (its braking of 0 no longer loses to
"nothing ahead", which let it start every other frame and creep past the
line in a few minutes).

- **RTS mode:** RTS's rule above as it is: any non-zero crossing state holds
  a car at the line 10 m before the road item. With the routes' usual
  20 m/s, the default 1 m/s² and the 100 m look-ahead a car cannot stop in
  time; it reaches the line still moving and stops there at once, up to 2 m
  past it.
- **Approach mode (2026-12-11):** the line is 10 m before the crossing's edge
  (the half width comes from its rail items). A car decides once, when it
  first sees the crossing lit before it: if it can stop at the line with its
  deceleration, it stops and stays while the barriers close; if it cannot,
  it passes, as a driver already on the way would. Both are forgotten when
  the crossing opens. A crossing it has decided to stop for counts at any
  distance, not only within 100 m, so it starts braking in time. Deciding
  every frame would not do: the cars brake at the last moment, so each would
  find itself too close and pass. A car held past the line (the lights came
  on there) stops before the rails with its deceleration; a car already on
  the crossing drives off even after the barriers close.

## Water

- **Where:** terrain patches with flag bits `0xC0` (`0x49B088`). Each gets a
  quad at the tile's water height there.
- **The height:** `terrain_water_height_offset` (token 251) holds the
  water's height at the tile's corners SW, SE, NE, NW (`rts1.exe` pairs the
  last two with the north edge, the first two with the south one). openRTS
  spreads them bilinearly from corner to corner, a corner given as 0 taking
  the SW one (a tile with only its first height set is level), as Open Rails
  does (`TerrainTile::water_height`; Open Rails' `TerrainFile.cs`,
  `Tiles.cs`, `Water.cs`, GPL-3.0); both waters, RTS's layers and openRTS's,
  take it (since 2026-11-20, the testers' request: sloped water instead of
  waterfalls and dams). RTS (`0x4A2A5C`) spreads them away from the first
  values rather than towards the others, so sloped water came out wrong and
  the route builders keep the four equal. Equal corners come out the same
  either way: every water tile of the installed routes has them equal; the
  three tiles with unequal ones (Novokuznetsk `-148c6e98`, `-148c6eac`,
  Pavlovsk `-109aa8b8`) have no water patches.
- **The layers (`world_water` in the environment, `0x55859C`):** each at its
  `world_water_layer_height` above the water, drawn in order right after the
  terrain (`0x408574`), depth test LEQUAL with writes; `BlendATex*` and
  `AddATex*` layers laid over by alpha, `Tex` / `TexDiff` opaque. RTS reads as
  many layers as the count says.
- **A layer's shader (`0x55BF50`):** `world_shader` is found by the text
  search (`0x4578C0`) from the end of the last frame read to the end of
  `world_anim_shader`, so at any depth. Novokuznetsk's `SummerClear.env` and
  `SummerSnow.env` close the frames block after the last layer's shader
  (`dots14.ace`). RTS still finds it there. openRTS read only direct
  children until 2026-11-08 and drew that layer as an opaque black quad over
  the water.
- **UVs (`0x4A2144`):** per patch, `uvtiles` repeats moved by `uvscroll` x time
  (wrapping past 1), or the frame's `uvstamp` with frames changing every
  `framelen`; a `world_water_layer_sky_reflection` layer's UVs follow the
  camera ((corner - eye) / 128 m).
- **Light:** as the terrain with the normal up (RTS `water.vert`).

openRTS: in `renderer/src/terrain_renderer.cpp` (`vs_water`, the terrain's
shading and effects).

### openRTS water (not RTS)

A Graphics setting, on by default (`native_water`); off, the layers above
are drawn as RTS draws them. In winter the layers stay, since routes lay ice
there.

- **Surface:** the same water patches as a grid of the terrain's samples
  (8 m), at the environment's topmost layer height, where RTS shows the
  water. Each corner knows the depth there (the water's height above the
  ground). The triangles are the terrain's, so the shore (depth 0) lies where
  the ground meets the water. Patches with ground above the water all over
  are left out.
- **Waves:** a tiling wave map made at start: 56 waves of whole cycles across
  it, wavenumbers 2–20, amplitude k^-1.6. Its mipmaps average the normals
  without renormalising them. Three octaves of it are used (37, 13 and 4.3 m,
  each moving its own way). Far off the water turns flat and its highlight
  wider (Toksvig), instead of sparkling. At a slant the mipmaps keep the
  ripples across the view, and the reflection jumped between a cloud and
  the blue from frame to frame at the horizon: an octave fades out as the
  water a pixel covers (the longer way) grows from its map's size / 64 to
  / 16, so the far water is a calm mirror of the sky (2026-11-09).
- **Reflection:** the sky as RTS draws it, drawn again into a 128 px cube map
  around the camera after each frame's main pass
  (`SkyRenderer::render_reflection_probe`). The water reads it by Fresnel
  (Schlick, 0.02). Without a sky, a gradient from the fog colour is used.
- **Sun:** a normalised Blinn-Phong highlight in the sun's shadow.
- **Colour:** the water's own colour, lit by the sun and the sky. The ground
  shows through by the light left along the view's path under the surface
  (0.8 per metre), and the water fades out over the last 0.35 m of depth
  towards the shore.
- **Order:** drawn after the opaque models, so what stands in the water shows
  through, and before the translucent ones (`TerrainRenderer::render_water`).
  Fog is the terrain's on the RTS path; aerial perspective is used on the
  experimental one.

## Rain and snow

`world_precipitation ( world_precipitation_type world_precipitation_density
world_precipitation_speed world_anim_shader )` (`0x55859C`; 1024 drops, 5 m/s
by default).

- **The drops (`0x41A318`):** in a box 50 m to each side and 30 m above and
  below the eye; each a vertical quad 4 m on a side facing the camera, falling
  at the speed, carried by the wind layers below their heights; out of the box
  sideways it comes back on the other side, below or above it it starts again
  near the top.
- **The frame:** the stamped frames by distance: 0 beyond 5 m, 2 within 5 m,
  3 within 2.5 m.
- **How many:** density x the precipitation amount (RTS: the start settings'
  `PrecipitationDensity`, 0..1) x the config's reduction. openRTS uses the
  full density whenever the environment (picked by the weather) has
  precipitation.
- **Sound:** the environment's, else `rain_ex.sms` / `snow_ex.sms`.

openRTS: `viewer/src/particle_effects.cpp` (`PrecipitationView`).

## Diesel smoke

`DieselSpecialEffects ( ExhaustN ( x y z  dx dy dz  width ) )` with RTS's
`Colour` (0xCF656577), `Density`, `Mass` (0.5..5), `Magnitude ( idle full )`
(default `DieselSmokeEffectInitialMagnitude` x 0.65 and
`DieselSmokeEffectMaxMagnitude`), `Rate ( idle full )` (default
`DieselSmokeEffect*SmokeRate`, the max x 0.01), `Dispersion` (at least 1),
`Texture` (default `GLOBAL\TEXTURES\t_diesel_smoke.ace`) (`0x44247C`).

- **What drives it:** a DLL's `ExhaustContr` (`RTSGetLocoObject` ot_exhaust:
  rate, magnitude, dispersion, mass, colour) when the engine has a DLL; else
  the `.eng` values at the engine's load (0.1 idling; up to 0.11 the idle
  values scaled down, then between idle and full). openRTS takes the
  throttle for the player's train without a DLL and, for traffic, RTS's
  seeming throttle from its acceleration (`docs/traffic.md`).
- **The puffs (`0x50D3B4`):** at the rate (more as the car runs and in the
  wind, so they keep together), pushed out along the nozzle, carried by the
  car's own speed that fades 8 % a second, rising as they thin, blown by the
  wind layers; each grows by its magnitude a second; its alpha goes from 0.7
  down as it outgrows its magnitude, and it is gone below 0.01. PROBABLE: the
  rise's third input taken as 0.1. A frame's last puff is not moved in the
  frame it is sent; one sent part of a frame earlier moves for that part.
- openRTS (2026-12-10, testers): a puff starts where the nozzle was when it
  left (until then every new puff went a whole frame with the car from
  where the nozzle is now, and the smoke came out ahead of the stack, the
  further the faster), and the car's speed goes in the still air in some
  0.3 s, not 8 % a second (`ExhaustSource::drift_time`): a running engine's
  smoke lies back from its stack instead of standing straight up over it.
  The snow off the wheels keeps RTS's fade.
- openRTS (2026-12-25): a car too far to be drawn sends no smoke (thirty
  TRAFFIC diesels all along the line took most of a frame). RTS counts the
  puffs by the frame's time: on a faster computer more of them, each living
  shorter; that is kept.
- **Drawn (`0x50E4F8`):** a camera-facing quad, half its size the puff's size x
  the nozzle width, coloured by the exhaust's colour and lit as facing up.

openRTS: `viewer/src/smoke_puffs.cpp` (`SmokePuffs`: the puffs),
`viewer/src/particle_effects.cpp` (`SmokeView`: drawn).

## Viewer

The panel's scene section turns road traffic, rain and snow, and diesel smoke
on and off (remembered). The capture report prints a `world:` line with the
water quads, forests, crossings (closed), pickups, car spawners and cars,
drops and smoke puffs around.

**Ctrl+Num*** (RTS's key for it; also the World tab's "Object bounds and
loading zones (Ctrl+Num*)" box), for checking a route: within 500 m of the
camera, each object's `.sd` boxes (`ESD_Complex`'s turned and moved
`ESD_Complex_Box`es, else its `ESD_Bounding_Box`: what the engineer on foot
walks on or is stopped by) in green, the model's box of an object without
them in pale blue, and every pickup's loading zone: each point with its
number and its place on the track, a point with no track within reach and
points falling on one place of the track in warning colours (`cargo.md`,
"Checking a route"). A legend at the bottom of the picture says the
colours. openRTS: `viewer/src/object_bounds.cpp`.
