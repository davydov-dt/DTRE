# openRTS grass

openRTS grows its own grass near the eye. It is not RTS's grass: RTS reads a
route's `.rtst` but testers say its drawing there was never finished. openRTS
takes only *where* grass grows from the `.rtst` and draws the blades itself.

Only the experimental shading path draws it; the RTS-compatible path has none.

## Where it grows

- A route's `<route>/<route>.rtst`, `TerrainTextures`: a ground texture with
  `UseGrassTextures` (some `TextureSpread`) grows grass, `GrassHeight` sets how
  tall, the summed spread how dense. `NoGrassInSeason` turns it off in those
  seasons, `GrassDistanceFromTrack` keeps it off the tracks.
- Any other ground (no `.rtst`, or a texture it does not list): the vertex
  shader looks at the ground texture's colour under the blade. Green to olive
  ground grows grass; grey ballast and tarmac, brown soil, sand and snow do
  not. The blades get shorter as the ground turns less green, so there is no
  hard edge.
- Never under the objects standing on the ground around the camera
  (platforms, buildings, fences, yards: their boxes; not trees, bushes or a
  route's own grass and flowers by their file names).
- Never on tracks and roads (their axes, as the forests' clearance), lower at
  the ballast's edge; never in winter or while snowing.

## How it looks

Each tuft is three thin pointed blades fanning out of one root (45
vertices), swaying with the wind, coloured by the blurred ground texture
under it, a little greener, darker at the root, lighter and a little
yellower to the tip. A tuft is up to 0.6 m on ground the `.rtst` does not
name, `GrassHeight` x 0.4 (0.3–1.1 m) on its grounds (0.45 m and x 0.3
till 2026-12-20). In spring and summer some
are flowers: a thin stem with a flat star of five white, yellow, blue or red petals, more in
the lush clumps. Smooth noise
makes clumps and bare spots. Blades are grown on the CPU in 4×4 m cells
around the eye, cached, and drawn instanced per ground patch. The missing
cells grow the nearest first, on a thread of their own (below). When the objects round the eye change (a model
loaded, objects placed), only the cells under the changed boxes grow again:
each 16 m square of the blockers keeps a sum of its boxes, and a cell whose
square's sum is the same keeps its blades. Till 2026-12-20 the whole field
grew again for every model loaded, 5 ms frames in a row (up to 14 ms).

**Denser near, fewer far** (2026-12-20; `grass_share` in
`renderer/src/terrain_grass.hpp`, the same in `vs_grass`). Within a fifth of
the reach every tuft is drawn, from there a share falling as 1/distance;
the near grass is 2.78 times as dense as the setting's, the edge of the
reach about half, the tufts drawn about as many as with an even density.
The kept far blades are wider by 1/sqrt(share), so the ground stays as
covered: a blade 2–4 cm wide was thinner than a pixel past 25 m at 1440p
and the grass sank into the ground. A cell's tufts are tried in a fixed
order, more of them as the eye comes nearer (the ones tried stay); each
tuft carries its place in that order (the seed's whole part, 0..1023) and
shrinks away between 80 and 100 % of its share, so none pops. Cost on the
Uspensk flight (MSAA 4x, RTX 4070 Ti SUPER, density 0.5, reach 64 m): the
main pass +0.2–0.5 ms, +1.5 ms over grassy clearings; 100 → 95.6 FPS. The
«Густота травы» setting scales it all: about 0.35 costs what 0.5 did.

## Settings

Options → Graphics: «Трава openRTS вблизи» (on/off), «Густота травы»
(0.1–2), «Дальность травы» (20–200 m, default 120). Saved as `grass`,
`grass_density`, `grass_reach`. `OPENRTS_GRASS_TRACE=1` prints the blade
count.

The «Трава» levels and the presets (2026-12-20, sparser and farther, after
the developer's look: 0.25 to 120 m cost about 0.3 ms on an RTX 4070 Ti
SUPER, 142 → 148 FPS with DLSS, 100 → 104 without): 0.15 to 60 m (Low),
0.2 to 90 m, 0.25 to 120 m (High, the default), 0.3 to 160 m, 0.35 to
200 m (Watt-burning). The cost goes as density × reach². Till then they were
0.5–2 to 30–120 m, made before the near grass got 2.78 times as dense.

The field's update for the far reach (2026-12-20): the cells in a hash map
looked up once an update (a tree of them was looked up three times),
grouped by a sort, and the field built again after the eye moved a
fortieth of the reach past 80 m (2 m nearer). The Uspensk flight (MSAA 4x,
RTX 4070 Ti SUPER, 9800X3D): 0.25 to 120 m 98.9 FPS, the frames that build
the field 1.1 ms (were 1.7), 0.1 ms a frame on average; 0.35 to 200 m 88.4
FPS, the GPU 1.4 ms more than at 120 m, those frames 2.3 ms (were 4.3).

**At speed** (2026-12-28; testers: at the greatest settings and a high speed
the grass was drawn only 50–100 m ahead). Till then the frame grew the cells
itself, 1 ms a frame; a level flight over Kuban at 60 FPS, the cells in reach
not grown yet, on average:

| Density, reach, speed | Before | Now | The grass in a frame, before → now |
|---|---|---|---|
| 0.25, 120 m, 160 km/h | 0 | 0 | not measured → 0.05 ms |
| 1, 120 m, 160 km/h | 565 of 3005 | 0 | 2.5 → 0.2 ms |
| 2, 200 m, 160 km/h | 6503 of 8149 | 0 | 4.0 → 0.8 ms |
| 1, 200 m, 250 km/h | 5173 of 8156 | 0 | not measured → 0.6 ms |

(9800X3D, RTX 4070 Ti SUPER, other programs running; "before" is one frame's
reading.) Now a thread grows the cells and builds the field
(`GrassGrower`); the frame says where the eye is, takes the field that is
ready and uploads it. The field is grown for the way the eye covers in the
next 0.1 s (12 m at most) as well as for its place now. A cell with no way
nor object near asks for them once, not for each tuft. All the tufts in reach
being there now, the greatest settings cost the GPU at speed what they cost
standing: 2.5 million tufts at density 2 to 200 m (0.66 million were drawn
at 160 km/h before). `OPENRTS_GRASS_TRACE=1` prints the field's counts. The
test: `openrts.grass_growing`.
