# RTS sky and time of day

Status: static analysis of `rts1.exe` (2021-08) plus `GLOBAL/SHADERS/sky.*` and
`satellite.*`. Implemented in `formats/src/environment.cpp`,
`renderer/src/rts_sky.cpp` (CPU) and `renderer/src/sky_renderer.cpp` (GPU).

## Environment loading (`0x55859C`)

### CONFIRMED

- Layer fade times: fade window kept only when `world_sky_layer_fadeout`
  exists. Normalised: fade-in start/end `-= 86400` when after fade-out start;
  fade-out end `+= 86400` when before fade-out start.
- Layer geometry: cap centre `(0, H, 0)`, ring of `nfaces` vertices at angle
  `-k·2π/n`: `(-R sin a, H, -R cos a)`, uv `tiles/2 · (sin a, cos a) + tiles/2`.
  Edge step `m` scales the previous ring by `r_m / r_{m-1}` at height `h_m`;
  its uv grows from the centre by `|h_{m-1} − h_m| / H + r_m / r_{m-1}`.
  Packed (`0x565CCC`) as a triangle fan (`n + 2`) plus one triangle strip per
  step (`2n + 2`, first pair repeated).
- `terrain_texslot ( name a b )`: `a == 2` clamps, else repeats.
- Satellites: rise time `-= 86400` when after set time. If satellite 0 has
  `world_sky_satellite_light ( 0 )`, every later satellite with light 1 is
  swapped into slot 0 (the last one wins). Slot 0 is the sun everywhere else.
- `world_environment_ambient_light` (hex), default `DefaultAmbientLight` from
  config, is the lower bound of `Light[0].Ambient`.

## Per frame (`0x417D74`)

### CONFIRMED

For each satellite, with `t` the time of day:

- twilight margin `m = |set − rise| / 10`, scaled by `(180 − rise_position)/90`
  when the camera tile Z ≥ 12384, else by `(rise_position − 180)/90`;
- visible when `rise − m ≤ t ≤ set + m`; the first satellite decides night
  (`t < rise || t > set`);
- `w = 1 − |culmination − t| / half_day`; azimuth from `rise_position` and `w`
  (two branches by tile Z); elevation `sin(w·π/2) · E`, where
  `E = (16384 − tile_z)·0.0225°` folded at 90°, `+22.5°` in summer,
  `−22.5°` in winter;
- scale `(low·(1−w) + high·w)/100`;
- ambient and direct colours mix the rise/high/set colours by weights from the
  twilight margin; channels ≥ 256 saturate, smaller ones are truncated to a byte.
  Between the rise and the set: within `3·m` of the culmination the high
  colour alone, farther the high colour weighted `(t − rise)/m` (after the
  culmination `(set − t)/m`), the rise (set) colour one less.

Those weights leave 0..1 for most of the day when `m` is short (a sun rising
near the south: Pavlovsk's spring, `rise_position` 166, `m` 789 s): at 9:00
the high colour 11.6 times, the rise colour −10.6 times, the direct colour
(89, 99, 255), at 10:30 (250, 10, 255), after 15:00 cyan. RTS hides most of
it: the ambient saturates white by the same weights and its shaders light by
the larger of the two. openRTS's physically based path lights by the direct
colour, and showed it (testers 2026-12-09): there the colours are mixed by
weights kept in 0..1 (`SatelliteState::steady_*`): the rise colour giving
way to the high one over `|m|` after the rise, the high one to the set one
over `|m|` before the set. RTS's path keeps RTS's; how lit the world is
(NIGHT_AUTO lamps) is RTS's on both.

openRTS differs in `E` (2026-11-29, testers: Uspensk had no winter day):
`E = 90° − |latitude|` of the tile row by MSTS's projection (Goode's
homolosine, `renderer::rts::route_latitude`: Novokuznetsk's start 53.73°,
the town 53.75°), `±22.5°` by the season as RTS, and at least 10°. RTS's
crude latitude is some 5.5° too far north everywhere, and a route placed
high up the map (Uspensk, row 15540) got a winter sun under the horizon
all day: RTS still lights its day by the colours above, openRTS's light
and sky are the sun's.

Satellite 0's azimuth, elevation, ambient and direct colours become `Light[0]`
and its direction `(sin az·cos el, −sin el, −cos az·cos el)`.

Clear colour = sun direct colour. Sky fog: colour = sun direct colour (dimmed
when the sun is below −0.04°), start 300 m, end = max(500, last edge radius
of visible layers − 100).

Layers draw in order without depth test; satellites are drawn when the layer
index reaches `nlayers_behind_satellites + 1`. Layer alpha: fade-in
`1 − (end − t)/(end − start)`, fade-out `1 − (t − start)/(end − start)`, 0
when outside. Opaque shaders (`tex`, `texdiff`) blend only while fading;
`blendatex*`/`addatex*` always blend (`SRC_ALPHA, ONE_MINUS_SRC_ALPHA`). UV
scroll accumulates `scroll · dt` and wraps with `fmod 2`.

Satellites are quads at 2000 m, half size `100 · scale` (`· 1.5` for the
sun), coloured with their direct colour; the sun gets `DrawFlags 1` (edge
growth and fog in `satellite.vert`).

## Not ported

The cab sky background (`0x5656B0`), weather blending of a second
environment (`dword_61D644`), precipitation, water layers. Night texture
switching (`is_night` reloads route textures) is done: shape-rendering.md,
"Night and seasonal textures".
