# Weather and thunderstorms

RTS knows three weathers, the activity's and the server's `weather`: clear
(0), snow (1) and rain (2). They choose the environment file
(`SummerRain` ...), the seasonal and snow textures, the rain or snow
falling round the eye (`world_precipitation`, `PrecipitationView`), its
sound (`rain_ex.sms`, `snow_ex.sms`) and the cover of openRTS's own clouds
(clear 42 %, snow 95 %, rain 92 %; experimental-effects.md, "openRTS sky").
openRTS's dynamic weather (below) changes it by itself.

## Thunderstorm (openRTS's own, 2026-11-16)

A fourth weather, «Гроза»: rain with lightning. RTS has none; to RTS
programs it is rain. Testers asked for one ("а есть какие нибудь планы на
погоду? как в том же тме гроза оч красиво смотрелась"); a storm in other
simulators is mostly a strong light at night, here the lightning lights the
clouds round it from inside, the land, the rain and the cab, and its
channel is drawn to the ground.

Where it is chosen: the start menu's weather («Гроза»), the viewer panel's
(«Погода»), the Esc menu's «Окружение» (2026-12-18: the time of day, its
pace, the season, the weather, the dynamic weather and the lightning, in
the menu's rows; a tester could not find the time in the new menu),
`--weather storm` (the game and the viewer), and the server's
`--weather storm` (docs/server.md). A scenario's weather is RTS's (0..2).

What changes under it:
- **Clouds** (openRTS's sky): 97 % cover; the layer from 1.1 km above sea
  (or 500 m over the eye where the route lies high), 4.4 km thick instead
  of 2.2; its base darker, the light from below cut by 65 % (the land under
  a storm is in its shadow). The player's own cover («Облачность» with
  «Облачность по погоде» off) still wins.
- **Rain:** 1.7 times RTS's density of drops (`PrecipitationView`, up to
  twice).
- **Lightning**, below.

- **Thunder**, below ("Thunder").

### Where and when it strikes

`renderer::lightning_strikes(eye, time, rate)` (lightning.hpp) gives the
strikes alight at a moment. The land is cut into cells of 2 km and the time
of day into slots of 10 s; each cell strikes at most once a slot, its
chance, its place in the cell, its moment in the slot, its kind and
strength hashed from the cell and the slot (splitmix64, not the standard
library's distributions, which differ between compilers). So every client
of a network game sees the same strike at the same place and moment with
no package for it, as long as their clocks agree (the server's time).

The chance: `rate` strikes a minute within 12 km of the eye (6 by
default), spread over the cells there, times the storm's gathering at the
cell, `0.2 + 2.7 n^2` of a smooth value noise on a 16 km lattice drifting
6 m/s north-east (about 1 on average, 0.2..2.9): some minutes many strikes
on one side, then fewer. Over an hour at one place the count is within
0.35..2.2 times the rate (`openrts.lightning`).

A strike: 60 % to the ground, 40 % within the cloud; strength 0.5..1.5.

### A strike's light

`lightning_flash(strike, age)`, its life at most 1.2 s:
- **To the ground:** the stepped leader's faint glow (0.05) for 20..50 ms,
  then 1..4 return strokes (20 %, 30 %, 30 %, 20 %), each rising in 3 ms
  and dying in 18..40 ms, 35..125 ms apart, the first at the strike's
  strength, the others 0.4..0.85 of it; three in ten go on glowing at 0.22
  (a continuing current) for 80..200 ms. So most strikes flicker.
- **Within the cloud:** 2..6 softer pulses (0.3..0.75), 10 ms up, 30..80 ms
  down, 40..180 ms apart.

A frame shows a strike's brightest within its own span of the clock
(`lightning_flash_seen`, every 2 ms): taken at one instant, at 30 frames a
second most strokes fell between the frames (the first strike of a test
run showed 0.02 of its strength). None while the clock stands (a flash
would stay lit) nor in a time-lapse faster than 16 times.

### On the clouds

The strike most seen (its strength over `1 + (d / 4 km)^2`, kept between
its strokes) lights the clouds: a light 300 m inside the cloud's base over
the ground point (a strike to the ground) or at 40 % of the layer's height
(within the cloud). The clouds' march adds, at each step in a cloud,
`exp(-d / 1500 m) / (d^2 / 1e6 + 0.25) + 0.02 exp(-d / 8000 m)` of it, d
the step's distance to the light, through what lies in front, scattered out
like the sky's light: the cloud glows round the strike, brightest where it
is thick, a faint share far through the whole deck. That goes into a
texture of its own (R16F, half the view's size, `NativeSky`), for a light
of 1, and is built up over the frames like the clouds' (0.12 a frame) while
the strike is the same; a new strike starts it again. The sky adds it times
the flash's colour (0.80, 0.86, 1.0, linear) x its light x 0.6. Under RTS's
sky dome (openRTS's sky off) the clouds do not glow.

### On the scene

`ModelLighting::flash` (the encoding of `sun_ambient`) is added to the
ambient light of the shapes and the terrain, the haze's sky light (the
experimental path) and the rain's and smoke's sprites; not to what decides
the lamps by day, so the headlights do not dim in a flash. Its strength:
every strike's light times `1 / (1 + (d / 2.5 km)^2)` (one within the
cloud 0.6 of it), at most 1.5, times 0.45, times the flash's colour.

As much as the sky round the eye is open: none deep in a tunnel, less in a
cab. Each frame, under a storm, the occlusion probe tests 24 points on the
far plane over the whole view (6 across, 4 up) in the scene pass after the
opaque objects (before the glass): a point passes only where nothing is
drawn in front, the sky. A quarter of them open (a field, a cab's
windows a little less) takes the flash whole; the share is eased, up in
half a second, down in two.

### The channel

`lightning_channel(strike, height)`: from the cloud's base (250 m into it)
down to the ground point, the top leaning up to a quarter of the height
aside; midpoint displacement, 7 halvings (129 points), each middle pushed
aside by 13 % of its piece's length (less up and down); 3..7 branches from
the upper two thirds going down and out (6..28 % of the height, width 0.55,
brightness 0.2..0.5), half of them with a twig. The top's last eighth fades
into the cloud. The ground point's height is the land's there when it is
loaded, else the eye's less 2 m.

Drawn by `LightningRenderer` after the sky (before the openRTS water and the
glass): each piece a strip 1.5 px wide at its core (the main channel; at
least 1.2) with a halo six times as wide, added, depth-tested without
writing depth; a piece past the far plane is kept on it, in front of the
sky, behind whatever is drawn. Its light: 7 x the strike's light x
`exp(-d / 6 km)` (the rain's haze), in the frame's encoding (the HDR frame
keeps it over 1, and the bloom takes it on the experimental path).

### Thunder

`viewer::ThunderView`: each strike, once (by its id), is heard
distance / 343 m/s after it began (a strike within the cloud: from its
flash, the cloud's base above the eye), on the game's clock, so it waits
while the clock stands and comes sooner in a time-lapse. A clap for its
distance: near within 1.5 km, middle to 5 km, far beyond (a flash within
the cloud as if 2 km further: it rumbles); the clap of that kind picked by
the strike's seed among the kind's files in name order, so every player of
a game hears the same; pitch 0.94..1.06 by the seed. Volume: full within
600 m, then `(600 / d)^0.8` (1 km 0.66, 3 km 0.28, 12 km 0.09), times
`0.7 + 0.3 x strength`, a flash within the cloud 0.7 of it, times the share
of outside sound that reaches the listener (the cab's walls,
`TrainView::outside_gain`) and «Громкость грома». Panned from where it
struck (`VoiceSpace::panned`: direction only). A clap due over 20 s late (the
clock jumped) is dropped.

The claps are openRTS's own pack `openrts-thunder` (docs/vfs.md, "openRTS's
own packs"): `SOUND/OPENRTS/THUNDER/thunder_near_*.wav`, `thunder_mid_*`,
`thunder_far_*` (also `.ogg`, `.flac`, `.mp3`), loaded at the first clap. A
mod can replace them or add more of a kind. The pack's are cut from three
Freesound recordings by `tools/sound/make_thunder.py` (`packs/thunder`,
`CREDITS.txt`):

| Clap | From | Made |
|---|---|---|
| `thunder_near_1` | InspectorJ, "Thunder, Very Close, No Rain, C" (CC BY 4.0) | whole, 44.1 kHz |
| `thunder_near_2` | InspectorJ, "Thunder, Very Close, Rain, A" (CC BY 4.0) | 0.95..7.6 s, the rain faded out from 4.5 s, the hiss above 7 kHz off |
| `thunder_mid_1`, `_2` | the same two | below 1.2 kHz, the start softened (0.12 s), 22.05 kHz |
| `thunder_far_1`, `_2` | TSP-Talk, "Extreme Thunder Impact - Munich Trudering" (CC0) | 0.55..22 s and 5..30 s, below 450 Hz, rising over 0.5..0.6 s |
| `thunder_far_3` | InspectorJ's first | below 350 Hz, rising over 0.35 s |

Each mixed to one channel, its loudest second at -16 dBFS RMS (no peak above
-1 dBFS), 16-bit WAV. A test run (Kuban, night, four minutes): 30 strikes, 27 claps by its end, the claps
heard 4.2 s after one 1442 m away (near), 6.4 s after one at 2.2 km
(middle), 35 s after one at 12 km (far), at 0.5 in the cab.

### Settings

The viewer panel under «Погода» = «Гроза»: «Молний в минуту» (0..30, 6),
«Яркость молний» (0..3, 1) and «Громкость грома» (0..2, 1), remembered
(`lightning_rate`, `lightning_brightness`, `thunder_volume`); «Ударить
молнией впереди» strikes once to the ground straight ahead at «Расстояние
пробной молнии, м» (100..12000, 2000), this client only, to try the light
and the thunder at a distance (not while the clock stands or runs past
x16).

### Network

The login's weather byte stays RTS's: the server sends rain. An openRTS
server adds a byte to its answer to `openrts_hello` (docs/net.md): 1 when
the game is a thunderstorm. An openRTS player then plays it (with the rain
it was given). Older players read only the features.

**The server's weather while it runs** (2026-11-21, the organiser): the
server sets the game's weather at any time (its window's top bar, the
`weather` command) and sends it to its openRTS players and consoles with
`0x45FA` `openrts_weather` (`net::OpenrtsWeather`): one that stands
(clear, snow, rain, a thunderstorm), or the dynamic weather below, the same
for everyone by the server's seed, its settings and its clock (the game
seconds the cycle has run, kept by the server, stopped while paused, sent
again every 30 s; a player's cycle takes it and runs on). The start form's
"Динамическая (openRTS)" starts the game with it. RTS's players keep their
login's weather; the hello's thunderstorm counts only from a server that
sends no weather.

**The server's rain strength and wind** (2026-12-20, the user): the
server also sets how hard the rain and snow fall and the wind near the
ground for everyone (its window's "Время и погода" tab, a dispatcher's
console's "Погода", the `precipitation` and `wind` commands) and sends
them with `0x45D8` `openrts_weather_effects`
(`net::OpenrtsWeatherEffects`, 14 bytes: u8 the strength as the players'
"Сила дождя и снега", 0 as the weather .. 5 a blizzard; f32 the own
amount, 0.1–3; u8 the wind, 0 the route's environment's, 1 set; f32 its
speed, m/s, 0–40; f32 the bearing it blows from, degrees, 0 north, 90
east), a package of its own as `openrts_clock` (`openrts_weather`'s length
is fixed; an older openRTS drops a package it does not know, so it plays
on with its own settings). A later build may add fields after these; a
player reads what it knows. While connected to a server that sends it, a
player's own strength and wind are greyed out in the World tab, showing
the server's, with "В сетевой игре силу дождя и снега и ветер задаёт
сервер"; they come back as they were after the game. The server's choice
is kept in its `server_window.ini` (`precipitation`,
`precipitation_amount`, `wind`, `wind_speed`, `wind_from`) and the next
start begins with it; it goes out at a player's login with the weather
and the clock, and again at every change. With the server's dynamic
weather its strength works as a player's own does (below): the rain still
comes and goes by the weather.

## Dynamic weather (openRTS's own, 2026-11-18)

Testers' proposal: a weather that changes by itself, by the season, and
can be changed in the game. RTS keeps one weather for the whole game.
`viewer/src/weather_cycle.hpp`; the panel's «Динамическая погода» under
«Погода» (off by default: as RTS), remembered (`weather_dynamic` and the
settings below). Single player: in a network game the server's weather
stands.

**What a weather is** (`WeatherMix`): the clouds' cover (0..1), the
precipitation (0..1, rain, or snow in winter) and a thunderstorm's
strength (0..1). The scene makes of it:
- RTS's weather once 8 % falls (rain, or snow in winter), else clear: the
  environment file, the seasonal and snow textures, the falling drops and
  their sound, the rails by the weather. That switch is a step, as RTS's
  is when a scenario changes the weather; the rest comes gradually;
- the clouds' cover of openRTS's sky (the player's own cover, «Облачность
  по погоде» off, still wins), closed ahead of what falls (`sky_cover`): a
  change blends the clouds and the rain at one pace, so by the cover alone
  the rain would begin under some 40 % of clouds; the sky is most of the
  way grey (75 %) when it begins and all of it (rain 90 %, snow 95 %, a
  thunderstorm 97 %) at 12 % of the precipitation;
- the drops: 0.3 + 1.4 x the precipitation times RTS's density (a light
  rain 0.4, a downpour 1.7, a thunderstorm's as before), its sound 0.3 ..
  1.1 as loud;
- a thunderstorm (lightning, thunder) once its strength is 0.3 with rain;
  the clouds darken as it gathers (`NativeSkyFrame::storm`), the lightning
  strikes «Молний в минуту» x its strength.

**How it goes** (`weather_at(time, seed, settings, season)`): the game's
time cut into spells of «Погода держится» (10..240 game minutes, 45),
each beginning up to half a spell late and turning into the next over
«Сменяется за» (1..60, 12; at most half a spell), smoothly. A spell's
weather is drawn from the seed and its number (splitmix64, the same on
every compiler) by the climate: with the share «Доля времени с осадками»
it rains or snows (0.25..1 of it, the clouds 85..97 %), and of those rains
«Доля гроз среди дождей» are thunderstorms (0.6..1 strong, heavy rain,
97 %); else the clouds are about «Обычная облачность» (±30 %, 5..85 %).
Snow in winter, rain otherwise; no thunderstorms in winter. «По сезону»
(on by default) takes the season's climate instead of the sliders:

| Season | Usual cover | With rain or snow | Thunderstorms among the rains |
|---|---|---|---|
| winter | 70 % | 35 % (snow) | none |
| spring | 55 % | 30 % | 10 % |
| summer | 40 % | 25 % | 35 % |
| autumn | 70 % | 40 % | 5 % |

The same seed and time give the same weather, as the lightning does: a
server can later give every player the same weather with its seed and
clock alone. A new seed each run; «другая погода» draws another.

**Its clock** runs with the game's: stopped while it stands, 60 times as
fast at x60. The weather shown eases towards the cycle's over some 20
game seconds (also while the clock stands), so a slider moved by hand
does not make it jump. It starts from the weather chosen (the start menu,
a scenario, a save) and holds it a spell, then goes its own way.

**By hand:** «Сменить сейчас на» ясно (15 % clouds) / облачно (80 %) /
дождь or снег (60 %) / гроза: from what is shown to it over a change, held
a spell, then back to the cycle over another change. The panel shows the
weather now and when the next one begins to come.

**Saved games** keep its clock and seed (`weather_cycle=` in the header,
docs/saves.md): it goes on as it was.

**A run's cover** (`--cloud-cover <0..100>`): the clouds held at that cover
for the run, the weather's cover off; what the panel saved is left as it
was (render checks: overcast at 100 %, the stars hidden behind it).

Checked: `tests/weather_cycle_test.cpp` (the same seed and time, the same
weather; a summer week a second at a time changes at most 0.2 % a second,
rains 30 % of the time, storms 10 %, never snows; winter snows, never
rains or storms; a dry climate never rains, an all-wet one always; a
change by hand comes, holds and goes back). In the game
(`OPENRTS_WEATHER_CHECK`: on for the run, 600 times as fast, the weather
logged every game hour; Kuban, 30 game hours): clouds 12..97 %, rains of
1700..3300 drops, a thunderstorm of 0.91, the environment switched between
clear and rain again and again.

## Raindrops on the cab's glass (openRTS, 2026-11-22)

While it rains (not the snow) and the engineer is in a cab or salon, its
glass gathers drops (the panel's World tab: "Raindrops on the cab's glass",
on by default).

- **Which glass.** The blended surfaces of the room he is in
  (`ModelLighting::room`, the cab shape's box) near its walls and facing
  out: the windscreen and the side windows; the gauges' glass inside, and
  roof lights, stay dry (`rain_on_glass` in the models' shaders). The
  windscreen no further than 0.6 m from the box's front, a sloping one
  further, by its slope: the ЭП2Д's goes back by 0.9 m over its 1 m, and
  until 2026-12-29 snow lay on its lower half alone (testers). Where a
  model has no glass in an opening (the ЭП2Д's side windows) there is
  nothing for drops and snow to lie on.
- **Which glass, more.** Only large primitives (their box's middle extent
  at least 25 cm): a gauge's glass and its needle stay dry even close to
  the windscreen. Nor labels laid over a desk or a wall (a translucent
  primitive of lettering on an opaque surface, the VL82m's desk: testers):
  at the model's load (`mark_labels`, `renderer::lies_on_surface`) from up
  to 32 points of each large translucent primitive a segment 3 cm each way
  along its normal; most of them meeting the model's opaque triangles, it
  lies on a surface and takes no drops. A window has nothing behind it but
  its frame at its edges. Only the triangles the drops could be on vote:
  their texture lets the view through somewhere (an alpha of 0.9 or less,
  `formats::shows_through`) and they do not face up or down; all of them
  when none does. The ЧМЭ3's lettering on its back wall shares its
  primitive with small boxes opaque in its texture whose sides stand free:
  by all of its triangles only half lay on the wall, it was taken for glass
  and gathered snow on its plates (testers 2026-12-12). The other way, the
  ЭР2's vestibule doors' windows share theirs with a cover over the door's
  panel and were taken for labels.
- **The drops.** In four layers of cells (0.9–3.7 cm, turned against each
  other: no grid), the small ones the most, as many as the time since it
  was wiped and the rain's amount give: in a rain standing most of the
  glass is taken in half a minute, in a downpour in some fifteen seconds;
  more on the windscreen at speed, fewer on the side windows. Each a lens:
  as bright as what lies behind, its lower part lighter (the sky seen
  upside down, the fog's colour), its upper darker (the ground), a dark rim
  with a thin light line at its bottom, and the sky's highlight on its
  dome; there is no copy of the frame to refract, so that is the look of
  it, not the view bent. Over a thin uneven film of water that hazes the
  view. On the move they run up the windscreen
  and back along the side windows, drawn out the faster; standing they
  slide down. How far they have run is integrated each frame, so a change
  of speed carries them on from where they are.
- **Snow.** While it snows the glass gathers flakes instead: they stick
  where they hit and stay, fine flakes and clumps with ragged edges; on the
  move the windscreen takes them faster, the side windows slower. The
  wipers clear them the same way. Three layers (cells of 9, 16 and 38 mm,
  turned against each other), each flake anywhere in the middle 0.6 of its
  cell, the density patchy by a smooth noise of some 11 and 4 cm (0.35 ..
  1.45 of it): no rows to be seen (until 2026-11-23 two layers on one
  lattice, flakes in neat rows, testers). On the move it is pushed up the
  windscreen and back along the side windows, the clumps the most, drawn
  out into streaks (1 + up to 1.5 by the speed); standing it stays where
  it stuck. Its run is TrainView's, only while the train moves, a third of
  the water's pace (`snow_cover.yzw` of the frame). At night it stays a
  light grey (at least 0.22 of the sky's light), not black.
- **The wipers.** The cab's running FreeAnimations (the wipers the DLL
  starts, `CabView::wiper_points`, the animated nodes and all below them):
  their triangles where they are each frame, and the strips their edges
  swept since the last, are marked wiped in a 128 x 64 grid over the room's
  wall they are on (`TrainView::rain_glass`); there the drops start again
  from none, gathering slower the more there are. A blade at rest wipes
  nothing, and what it wiped stays wiped while it rests (a DLL's wipers
  running with pauses).
- **Cut, not taken whole.** A point's wipe is the newest of its four
  nearest cells that holds at least half their weight there
  (`rain_wipe_at`): between a wiped cell and one not, a smooth line half
  way. A cell of drops is drawn anew by the wipe at its middle, and each
  pixel of a drop is gone where the glass was wiped after that: a blade
  that touches a drop with its edge takes that part only, the rest stays
  cut along the blade's way (until the blade passes its middle). Behind a
  blade a thin streak of water, gone in a second.

## openRTS's rain and snow (2026-11-22)

RTS draws a few thousand flat sprites of its environment's texture. openRTS
(the World tab: "Rain and snow: DTRE's", on by default; off: RTS's
sprites) draws its own (`renderer::WeatherParticleRenderer`):

- **Made on the GPU.** 60 000 rain drops or 40 000 flakes at RTS's density
  (twice in a thunderstorm), each made in the vertex shader from its index
  and the clock in a box around the eye that wraps as it moves: the CPU
  keeps none, the field never ends.
- **Rain.** Thin streaks along each drop's speed against the camera's (a
  1/40 s exposure, at most 3 m): straight down standing, slanting into
  the train and longer as it runs. A streak far off thinner than a pixel
  stays one pixel, its light shrinking with it.
- **Snow.** Soft round flakes falling 0.7–1.4 m/s, each tumbling on its
  own, carried by the environment's lowest wind layer; on the move drawn
  out into streaks along their speed against the camera (a 1/60 s
  exposure, at most 0.8 m): at speed they fly at the eye.
- **Snow in the wind's eddies** (2026-12-08, the World tab: "Snow whirls in
  the wind's eddies", off by default; `--snow-eddies` for one run). Each
  flake keeps its place and speed on the GPU (a compute pass before the
  frame, `renderer/shaders/world/weather_flow.wgsl`; 32 bytes a flake) and
  follows the air where it is: the wind in gusts of up to 45 % (a 64 m
  noise carried with it), plus eddies some 8 m and 2 m across, as strong
  as 0.3 + 0.25 × the wind and 0.15 + 0.1 × the wind m/s, carried by the
  wind and drifting slowly so they change. The eddies are curl noise
  (`renderer::eddy_noise`: the curl of three repeating gradient noises in
  a 32³ texture), so the air neither gathers nor thins and the flakes do
  not clump. Each flake catches up with the air in 0.15–0.45 s (its own
  weight) and still tumbles a little: the flakes cross each other's paths
  and swirl instead of all sliding one way. The field is the world's (the
  box wraps round the eye as before; the scene's origin moving keeps them
  in place). Some 0.02 ms of the GPU at RTS's density on an RTX 4070 Ti
  SUPER (the GPU passes: "snow in the wind's eddies"); a blizzard's
  300 000 at the widest reach more. Off: the flakes made from their index
  and the clock, as above.
- **The air round the eye** (2026-12-08, the World tab: "The wind flows
  round the trains and shelters…", under the eddies and only with them,
  off by default; `--snow-volume` for one run, the eddies with it;
  `renderer::snow_wind_volume`, `include/openrts/renderer/snow_wind.hpp`).
  - *The volume.* 64 × 32 × 64 cells of 1 m round the eye (12 below it),
    wrapping as it moves (a cell keeps its texel while it stays inside; one
    coming in starts as the weather's air). Each frame on the GPU
    (`renderer/shaders/world/wind_volume.wgsl`): the weather's air pulled
    towards over 2 s, the wind slower near the surface below (a logarithmic
    profile over snow: half at 0.5 m, the whole at 10 m); still and solid
    under the shelters; inside a train's car moving with it, within 2 m of
    a moving car dragged along at 0.6 of its speed; carried by itself
    (semi-Lagrangian), then its pressure solved (16 Jacobi steps from the
    last frame's) and taken out, so the air flows round the cars and the
    shelters, neither gathering nor thinning. The cars: the trains' drawn
    cars in and near the volume (at most 32), their speed from their
    moves. Some 0.25–0.35 ms of the GPU on an RTX 4070 Ti SUPER ("the air
    round the eye").
  - *The shelters.* The still world (the ground, buildings, roofs,
    bridges, platforms' canopies; no trains) drawn from above round the eye
    into a 512² depth map (`ModelRenderer::cover_slot`, a shadow pass of
    the still casters, the objects out of view too), its topmost surface's
    height a texel, opened (`snow_cover.wgsl`: the least height round each
    texel, then the most of those) so wires, masts and lamps go and wide
    things stay. Drawn again when the eye has moved 12 m, the reach changed
    or 3 s passed; a few µs ("the snow's shelters").
  - *The flakes.* Each follows the volume's air near the eye (the
    weather's further out, blended over three cells at its edges). One
    that lands on the ground or a roof, falls under a shelter or into a
    car is caught and shown nowhere until it comes in again at the box's
    top, so none fall under a canopy or in a tunnel and the density stays
    as it was; behind a train or a building on the lee side fewer fall.
  - *Drifting snow* ("позёмка"): with snow lying and the wind past 4 m/s
    (fully from 11; `WeatherParticleRenderer::drift_strength`), without a
    snowfall too, grains hop along the surface within 0.4–2 m of it
    (`cs_drift`, after the flakes in their buffer; some 5 a square metre of
    the box), drawn as soft wisps 0.3–1.2 m long along their flight. Not
    in rain.
  - *The snow from under the wheels.* Instead of the puffs of "Snow from
    under the wheels" (the CPU's), each bogie of a running car and the
    leading car's front (ploughing it aside) throw up grains and soft puffs
    (one in four) on the GPU (`cs_powder`, a ring of 65 536;
    `TrainView::snow_dust_emitters`, the nearest 64 to the eye): 600 a
    second a bogie at full strength (from 10 km/h, fully from some 70, as
    much as the snow lying; half at "little"), carried by the same air, the
    puffs rising with the wake to the windows and thinning over 1–2.4 s,
    the grains settling.
  - `--wind <m/s>`: the wind near the ground this run (every layer of the
    environment's wind so strong, its direction kept); the clouds keep the
    weather's. A wind set by hand (below) or by the server is taken
    instead.
- **The lamps' beams.** The nearest four cones (headlights, searchlights,
  a mast's floodlight; `extra_light_cone`, reach at least 5 m) whose beam
  reaches the box light the drops and flakes inside them in their colour,
  brightest near the lamp, softly to the cone's edge and its reach
  (`PrecipitationView::set_lamps`): a snowfall white in the headlights at
  night. Since 2026-11-24 (testers: the flakes under a platform's lamp
  stayed dark) the lamps shining every way (spheres: platforms' lamps, a
  pantograph's arc) light them too, within their radius (at most 40 m),
  brighter towards the lamp; eight lamps and beams at most, the nearest.
  The air in the beams has a soft edge and a faint halo past it (the snow
  scattering the light again; from the cab the cone's side had stood as a
  hard line), and round a lamp shining every way a ball of lit air.
  Since 2026-12-05 a train's short beam (reach under 30 m) that the
  content puts more than a metre off the car (`ModelExtraLight::in_air`
  false) lights only surfaces, as in RTS: it is a buffer light's pool, not
  a lamp (the VL80s' "луч БФ", 10 m, at 4.9 m high and 6 m ahead of its
  cab, stood as two cones above the headlight; testers). Across TRAINSET
  such lights reach 10–15 m; the headlights' beams put ahead reach
  90–300 m and stay in the air.
- Both lit by the scene's light, fading in near the eye and out at the
  box's edge, hidden by the cab's walls and a tunnel's roof (depth-tested);
  none fall inside the cab the eye is in. Since 2026-12-09 none fall
  inside the trains' cars either (the nearest 8 drawn, by their boxes,
  fading in over 0.3 m outside them; not the car whose cab or salon the
  eye is in, its room's box stands for it): seen through the windows
  and passing out through the walls as the train ran, they were. None fall
  under the ground: its heights on a 32 × 32 grid over the box
  (`update_weather_ground`, whole steps, the new rows only), a drop 0.3 m
  under it hidden; no ground (a tunnel's mouth): none hidden. On the move
  the streaks fan out from the eye's line by how far aside they are, fully
  from 1.5 m (by the sign alone the snow split down the middle of the view,
  the seam going with the head). They stay in the world when the scene's
  origin moves.
- **Lit as the surfaces are** (2026-12-20; the experimental path with the
  linear HDR frame; RTS's path and the gamma frame keep the look above:
  the scene's light on a surface facing up and the beams, clamped to
  white; HDR off, the launcher's "HDR", is the gamma frame). The user
  (2026-12-20): at a snowy dawn the flakes stood dark against the
  bright sky ("like ash"), at night under yellow lamps the far ones were
  saturated yellow points ("like sparks") and the near ones grey blobs,
  and all the flakes looked alike. The drops and flakes now take
  SceneEffects' group (`WeatherParticleRenderer::render`'s `effects`,
  `renderer/shaders/world/weather_particles_lit.wgsl`) and are lit in the
  surfaces' units:
  - *How a flake scatters.* A flake has no side facing up, so its light is
    its phase function: half a white Lambert sphere's (2/3 of a white
    surface facing the light with the light behind the eye, none straight
    through), half ice's forward scattering (Henyey-Greenstein, g 0.6).
    Both average 1/4 over all ways, as a white diffuser does: looking
    towards the light a flake shows 1.25 of what a white surface facing it
    shows, across it 0.16, with the light behind the eye 0.35. So a flake
    between the eye and the sun or a lamp glows round it instead of
    showing dark against the sky.
  - *Plates of ice.* A flake is thin plates of ice, and a plate lets the
    light behind it through as a window pane does: part of each flake
    shows what is behind it (the sky's probe straight behind it, all its
    bands; the snow lying when the eye looks down through it), the rest
    scatters as above. Some 60 % in the small single crystals, 25 % in
    the big clumps of many. Seen on 2026-12-20, once the overcast's sky
    was brighter at the horizon than overhead: the flakes stood dark grey
    against the sky again, the user's "ash". Opaque, a flake lit half
    by that sky and half by the darker snow lying showed some 0.75 of the
    sky behind it; now it shows nearly that sky, and against dark trees
    still the light it scatters.
  - *The sky and the ground.* The sky's probe (SH9, the sky light of the
    surfaces) seen through the phase function's bands (1, 0.078, 0.21),
    looking back along the eye's ray; RTS's night light where that is
    more, as the surfaces take it; as open as the sky is round the eye
    (a tunnel). Without the probe the surfaces' old sky light. The snow
    lying below (`flake_snow_below`, by how much lies): the probe's ground
    reflects as "Ground bounce" sets (some 0.2), a snowfield 0.8, so
    the flake's lower half takes snow as bright as the sky and the sun
    above make it instead (half its light comes from below); without it
    the flakes stood grey against the trees, darker than the snow lying.
  - *The sun.* The surfaces' sun (its colour after the overcast), through
    the clouds' shadow and one look into the cab's or the cascade's shadow
    map (no filter: the flakes move), by the phase function; only with the
    sun up, in full from some 3 degrees (RTS's tables give a sun before
    sunrise too: a surface facing up takes none of it then, the flakes had
    taken it all and shone as yellow specks at dawn).
  - *The lamps.* The same lamps as above (the nearest eight spheres and
    cones that reach the box) by the surfaces' light shapes and fall-off:
    photometric inverse square or the physical fall-off ("Physical light
    falloff"), else RTS's shapes; linear, not clamped, weaker by day as
    theirs. A
    yellow lamp makes the snow under it yellow as it makes the ground; it
    is no longer clamped into saturated points. The snow lying under a
    flake, lit by the lamp as the flake is, lights the flake's lower half
    too, as the sky's light off the snow does: without it the near flakes
    stood as grey blobs over the lit snow under a floodlight.
  - *The air between* as on the surfaces: the aerial perspective with its
    land's end, else RTS's fog: far flakes fade into the haze.
  - *Far flakes.* A falling flake smaller than a pixel and a half is drawn
    that big (no pixel's middle missed, no sparkle) and fainter by the
    area it covers (before: by the square root of its width), so far snow
    is a faint haze, not points. Rain keeps its streaks as they were. A
    flake streaked by the wind or the run (a 1/60 s exposure) is as faint
    as the share of it each point of the streak is covered: the flake's
    length over the streak's, at least a quarter (the streaks flying at
    the windscreen stay seen); they were opaque rods in a wind.
  - *Each its own* (the falling flakes; from the flake's hash, shown only:
    the flakes kept in the eddies keep their places):
    - sizes: many small, few large, an exponential spread (as snowfalls
      measure), radius 0.35 cm up, some 1.1 cm on average as before, up
      to 2.35 cm; in a calm light snow (fully at a strength up to 0.8 and
      a wind up to 2 m/s, none from 1.8 or 5 m/s) up to 3.6 cm, big wet
      flakes;
    - shapes: an outline of two or three broad lobes and five to seven
      small ones, soft at the edge and thinner at the rim, turned and
      mirrored each its own way, turning slowly (up to 0.2 turns a second);
      shown from 1.5 pixels across, fully from 3.5;
    - tumbling: seen narrower and wider as a flat flake turning over
      (0.65–1 of its width), a little dimmer and brighter with it (8 %),
      once to three times a second;
    - flutter: a sway of 1.5–4 cm at 2–2.6 times a second on top of the
      air's, each with its own phase;
    - opacity 0.4–1 (most nearly 1) and brightness ±20 % round a white
      diffuser's (before: round 0.92 of it).
  - The drifting snow, the snow from the wheels and the rain keep their
    shapes; the lamps' beams in the air (below) are as before.
  - *Cost.* The falling drops and flakes are lit once each before the
    scene (`WeatherParticleRenderer::light`: a point a flake that may be
    seen, in the view with a tenth and a metre round it or within 2 m,
    into a texel of an rgba16float texture; "rain and snow lit" among the
    GPU passes), then drawn with that light; the drifting snow and the snow
    from the wheels are lit at their vertices. Both looks draw a quad's
    four corners once (an index buffer), not six. Lit at each vertex, the
    lit look had cost 0.5 ms more than the old one at noon and 1.3 ms more
    at night under a station's floodlights. Now, at "Blizzard" with a 30 m
    reach (some 1.08 million flakes, in the eddies), 1280×720, DLSS, TAA
    and TAAU off, an RTX 4070 Ti SUPER: the old look's particles some
    0.2 ms at noon and 0.5–0.7 ms at night; the lit look's 0.25–0.45 ms
    more at noon and 0.25 ms more at night (its light pass 0.14 and
    0.25 ms of that), the main pass at night no dearer than the old look's
    (whose lamps are taken at every vertex). At the usual 18 m reach a
    quarter of the flakes.
- **Strength.** "Rain and snow strength": as the weather, drizzle, rain, a
  downpour, the player's own (0.1–3) or a blizzard (3: snow's flakes
  40 000 × the strength, past 2 thickening by 1 + 1.5 × the excess, so
  300 000; some 0.1 ms of the GPU on an RTX 4070 Ti SUPER); it sets the particles, the drops on
  the glass and the fog. With the dynamic weather it is how hard its rain
  falls, not that it falls: the rain still comes and goes by the weather,
  grown to the strength from its first drops (a quarter of the
  precipitation). In a network game the server's strength stands
  (Network, above).
- **Wind** (2026-12-20, the user; the World tab under the strength,
  `ui/weather_controls.cpp`, `viewer/src/weather_cycle.cpp`
  `scene_wind`): "Ветер: как в окружении маршрута" (by default, as
  before: the environment file's layers; under it in words what the
  environment blows, e.g. "в окружении маршрута: западный (с запада),
  3 м/с") or "задан вручную": "Скорость ветра, м/с" (0–30) and "Откуда
  дует, градусы" (the compass bearing it blows from: 0 north, 90 east,
  180 south, 270 west), with what that is in words beside them
  ("северо-западный (с северо-запада), 7 м/с"; under 0.5 m/s "штиль").
  Remembered (`world_wind`, `world_wind_speed`, `world_wind_from`). Set by
  hand it is one layer up to the environment's lowest layer that blows
  (200 m, RTS's usual, without one), written as RTS's environments write
  theirs, (1 0 0) at 3 m/s: its direction speed / 3 long, its speed 3. So
  the rain and snow (direction × speed: the drops, the flakes, the eddies,
  the air round the eye, the drifting snow past 4 m/s) and the smoke and
  the snow from the wheels (rts1.exe 0x50D3B4 takes the direction alone)
  all follow the speed set; at 0 nothing drifts. A change takes effect at
  once, without loading the environment again (`ViewerScene::refresh_wind`:
  the wind is set again when the choice, the server's, `--wind` or the
  environment changes). The clouds keep the weather's drift: they are not
  changed. In a network game the server's wind stands (Network, above).
- **Fog.** "Fog in rain and snow" (on by default): while it falls the fog
  ends nearer, 3500 m (snow 2200 m) over 1 + 1.5 × the strength + 25 ×
  its excess over 2 squared: a blizzard's some 70 m, the land beyond white
  by day; at night its fog no darker than a dim grey (0.09).
- **The air in the lamps' beams** (2026-11-24; the experimental path with
  the HDR frame). While it snows or rains, the same four cones that light
  the flakes light the air between them: the light shafts' pass
  (`LightShaftFrame::beams`) marches each pixel's view ray from the eye to
  what the frame shows (24 steps, closer near the eye), the air as thick as
  the fog the precipitation makes (snow 3 / its fog's distance per metre,
  rain 1 /), dimmed by the air between. At night a blizzard shows as a
  bright haze in the headlights, the land past it gone; before, only the
  flakes shone and the air between them stayed black. The pass runs for it
  with the sun's shafts off too (the sun's part then left out). With «Свет
  фонарей в воздухе» on every lamp and signal has its own light in the air
  instead of these four
  ([experimental-effects.md](experimental-effects.md#the-lamps-light-in-the-air)).
- **The mist** (2026-12-31; the experimental path). By night, towards the
  morning, under an overcast sky, in the rain and for two hours after it the
  air is damp: a haze and a layer on the ground, on a clear morning low
  patches over the grass, and dew
  ([experimental-effects.md](experimental-effects.md#the-mist)). It goes by
  the server's weather, hour and season (`WeatherCycle::lately`: what the
  rain of the last two hours left), so it is the same for all players. It is
  no fog: the "fog" weather and "Fog in rain and snow" stay as they were.
- **Wet surfaces** (2026-12-31; the experimental path). The rain wets the
  ground, the track, the platforms and the trains and leaves puddles
  ([experimental-effects.md](experimental-effects.md#wet-surfaces)). How wet:
  `WeatherCycle::rain_left` goes through the rain of the last four hours of
  the server's weather, two minutes a step (wet through in three minutes of a
  heavy rain, dry two hours after it, the puddles in four), so a player who
  has just joined sees the same. Snow wets nothing.
