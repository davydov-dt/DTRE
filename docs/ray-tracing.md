# Ray tracing: the sun's shadows, the sky's light and the light thrown back by rays

Status: in the game from v0.50.0 (2026-11-27), the experimental (PBR) path,
Direct3D 12 and Vulkan.

## What it takes

- openRTS's wgpu-native fork from `v27.0.4.0-openrts.6` (SmileDoge/wgpu-native,
  branch `openrts`): ray queries over wgpu 27's `EXPERIMENTAL_RAY_QUERY`.
  The C API (`ffi/wgpu.h`): `wgpuDeviceCreateBlas` / `wgpuDeviceCreateTlas`,
  `wgpuBlasRelease` / `wgpuTlasRelease`,
  `wgpuCommandEncoderBuildAccelerationStructures`, a TLAS bound through
  `WGPUBindGroupLayoutEntryAccelerationStructure` /
  `WGPUBindGroupEntryAccelerationStructure` chained on the entries, the
  buffer usage `WGPUBufferUsage_BlasInput`. The fork allows the device's
  experimental features, takes the ray queries' limits from the adapter
  and carries wgpu-hal 27.0.4 with D3D12's ray tracing tier taken as at
  least 1.1 (NVIDIA's drivers report 1.2; upstream's equality refused them).
- CMake finds the API in the fork's `wgpu.h` and defines
  `OPENRTS_HAS_RAY_QUERY`; the device asks for `WGPUNativeFeature_RayQuery`
  where the adapter has it (`renderer::ray_queries()`).
- Direct3D 12: Shader Model 6.5, so DXC (`dxcompiler.dll` beside the
  program, as the game ships it).
- A GPU with ray tracing: GeForce RTX, Radeon RX 6000 and later, Intel Arc.

`tools/rt-probe` (`openrts-rt-probe.exe [vulkan]`): one triangle in a BLAS,
a TLAS of it, a compute shader shooting a ray at it and one past it;
"ray queries work" when the first hits and the second misses.

## The scene

`renderer::detail::RayScene` (`include/openrts/renderer/ray_scene.hpp`): one
TLAS (65536 instances at most), built every frame on its own command buffer
at the end of `ModelRenderer::prepare` (`build_ray_scene`), before the frame's
passes.

- Models: a still instance (rest pose, nothing hidden) one TLAS instance
  of its distance level's BLAS: the level's opaque primitives as its
  geometries, their rest-pose matrices in a transform buffer. An animated
  or partly hidden instance: each primitive its own BLAS (vertices in the shared pages or the
  model's own buffers, `first_vertex` / `first_index` into them), made the
  first frame it is queued, 384 new ones a frame at most. Out: blended
  primitives, alpha-tested ones and blend shaders' (trees, fences, glass):
  the rays would need their textures; the shadow maps keep them. An
  instance's transform: the model's times the primitive's local matrix,
  the animated one when it has one (as `placement()` in `model/interface`),
  so trains, pantographs and doors move their shadows. Every queued
  instance is in it, the shadow casters out of view too.
- The ground: each terrain tile one BLAS of its whole mesh, built as the
  tile is uploaded; the tiles added at each build as they are then
  (`RayScene::set_adder`), placed by the route's origin.
- The TLAS is bound in the scene effects' group (binding 14) and built
  every frame, even empty (a bound TLAS must be built).

## The shadow

`effects/ray_shadow`, a compute pass after the camera's depth pre-pass (the
pre-pass runs whenever shadows by rays are on): from each pixel's depth the
world point and the surface's normal (the nearer neighbours on each axis),
one ray towards a point of the sun's disc (0.27 degrees, widened by the
shadow softness); the first hit ends it. The disc is 25 points of a
golden-angle spiral, pixel (x, y) takes point 5 s + t, s = (x + 2 y) mod 5,
t = y mod 5: any 5 x 5 block (the blur's box) holds all 25, any five of a
row or a column every radius band; with the temporal AA the pattern turns
by the golden ratio each frame, without it it stands still. The blur (5 x
5) takes the neighbours on the pixel's plane: within 1% and 2 cm of the
depth its slope (the nearer neighbour's step on each axis) gives there.
Until 2026-11-29 a random point a pixel (its radius and angle from one
noise) and neighbours within 2% of the pixel's own depth: a surface seen
edge on kept its row only, and without the TAA a cab's window frame by its
curtain had its penumbra in dashes (testers). The same cost: the forest
view's ray pass 1.01 ms without the TAA, 1.08 with it (1280 x 720, RTX 4070
Ti SUPER), the random point's 1.41. The point is pushed off its surface
by 2 cm plus 1 mm a metre from the eye. It writes the mask (R32F, the
frame's size); the lit shaders read it (`common/ray_shadow`, binding 14 of
the effects' group; `common/ray_shadow_off`'s 1 without ray queries). A
point before the pre-pass's surface (glass, a blended body) takes what is
behind it. The sun's shadow is the least of the cascades' and the mask's,
times the clouds'.

**Reading the mask (2026-11-30, testers).** The mask is a value a pixel of
the pre-pass; a fragment of another surface there (a polygon's edge drawn
by the MSAA, a cut-out's edge or a grating's wire the pre-pass's alpha test
left out) took the background's, often lit: edges and wires shone in the
lamps' light at night. `common/ray_shadow` reads the pre-pass's depth
(binding 15) and takes the fragment's own pixel when the pre-pass drew it
there (its depth within 2e-5), else of the eight round it the one nearest
its depth; a fragment on none of them (within 1% and 1 cm: before the
surface, glass, or a sliver the pre-pass has not) takes the darkest of the
nine, a lamp's among those that traced it. A lamp not among a pixel's three
takes the darkest of the nine round it that traced it (taken as unshadowed,
a lamp one pixel dropped shone through a grating in speckles). Once a
fragment (`var<private>`).
- **The sun on a surface the rays saw** (on it, the sun's ray traced there:
  the mask's alpha bit 24) takes the rays' shadow with the **untraced
  cascades'** alone, not the cascades': their texels showed as steps along
  thin casters (wires, a mast's head) under the rays' smooth shadow. The
  untraced cascades (`SceneEffects`, binding 16, half the cascades' size,
  drawn every frame with their matrices, depth slots 51-54) hold only the
  primitives the rays do not see (`ModelRenderer::in_rays` false: a cut-out
  without its mask layer, the 256 layers full, a blended body). The
  cascades take everything again (the light shafts and the glass read
  them). A surface facing away from the sun (no ray traced) keeps the
  cascades' least: foliage lit on both sides keeps its volume's shade.
- **The lamps picked on either side of the surface** (2026-11-30): the
  strength a pixel ranks its lamps by is the front side's, else a tenth of
  the back side's (a lamp behind fills a free place only: ranked alike,
  lamps behind a cab's wall could take the places of one lighting it
  through a window). The
  normal from the depth is not the model's the lighting takes; by its sign
  alone a lamp near the edge of facing a car's side was picked by some
  pixels and not their neighbours (a speckled band, found in Nsight: the
  keys flipped), and where it was not the lighting lit the side
  unshadowed, through the car. Behind the surface its ray meets it.
- **The lamps kept for a frame** (viewer_scene, 2026-11-30): on the
  experimental path a scenery lamp stays while its own reach
  (`renderer::light_bounding_sphere`: a cone's by its spread, as it lights)
  meets the view, not RTS's shorter reach: a station lamp behind the cab
  lighting its pillar through the window was dropped as the head turned,
  its light and its rays with it. RTS's path keeps RTS's test.
- **The debug views** (the graphics panel's "Show the material (a check)",
  7 .. 9; `--material-view rays-sun|rays-lamps|rays-pick`): the mask as each
  fragment reads it. The sun: grey its light (through glass its tint),
  purple over where its ray was not traced (facing away: the maps' shadow);
  the lamps: each traced one its colour, bright lit, dim in shadow, black
  none; whose pixel: green the fragment's own, yellow a neighbour's (an
  edge), red none (glass, a sliver). At night the sun's view stripes the
  ground: the hidden sun lies on the horizon, `n · sun` about 0.
- **The frame's edges:** the normal of the first and last rows and columns
  came from the pixel itself as its own neighbour (the nearest of all): no
  normal, their light wrong; the neighbour inside the frame now, in the
  blur's slope too.
- **Close surfaces (2026-12-02):** the normal is the cross product of the
  steps to the neighbours, and under a fixed least (its square 1e-12) it was
  taken as up and turned to face the eye. A surface a metre or so away
  (the cab's walls, a car's side close by) has steps of a millimetre, the
  product's square about 1e-12: such a surface faced down above the eye's
  height (no ray to the sun: the maps' shadow, without what the rays cast)
  and up below it. A line along the eye's height split the shadows and
  the sky's light by rays, lower as the driver sat down, further as the
  view zoomed in (testers 2026-12-02). The steps are made unit before the
  product now; with no normal at all the eye's way (`surface_normal`,
  `effects/ray_common.wgsl`, shared by the shadows and the sky's rays).

Until the mask (the first version) each lit fragment traced four rays
itself: every overdrawn fragment paid, and the heavier shader ran slower;
on Kuban's yard with 600 cars (the testers' 80 fps against 165 with the
maps) the main pass grew by 4.9 ms at 1280 x 720. The mask: 0.58 ms.

With shadows by rays the sun's cascades (`DepthPassKind::sun_shadow`) leave
out the primitives in the ray scene: the maps hold the cut-outs and the
ground. The lamps' maps and the cab's are as they were.

## The lamps' shadows by rays (2026-11-27)

The same pass traces three more rays: to the three lamps lighting the
pixel most of its cluster's lamps (`physical_light` times their colour's
luminance) that have no shadow map of their own
(SceneEffects::choose_lamp_shadows), picked in order, not at random (no
noise, no denoiser needed). The mask is RGBA32Uint, packed: r the light
(0..255) of the sun (bits 0-7) and the three lamps (8-15, 16-23, 24-31), g
the first two lamps' indices + 1 (16 bits each), b the third's; the blur
averages each lamp's light only among the pixels that traced the same lamp.
In the lit shaders `effects_lamp_shadow` takes a lamp's map when it has
one, else the mask's light when the pixel traced that lamp, else 1. So the
mapped lamps (near the camera or the cab) keep their maps, and up to three
others of each pixel, however far, throw their shadows; a lamp marked
ORTSNoShadow takes no map but still a ray. Checked on the yard with 600
cars at 01:10: the rays' pass (the sun's and the lamps') 0.74 ms.

## Cut-outs: the texture's alpha in the rays (2026-11-27)

A cut-out primitive (alpha test or a blend shader, writing depth) whose
texture is not solid on every triangle goes into the ray scene as a
non-opaque geometry: its texture's alpha a layer of one R8 array
(RayScene::mask_layer, 512 x 512, 256 layers at most; a layer a texture and
cut-off), its corners' UVs in
one buffer, and a table of (UVs' first, layer) by geometry, an instance's
first entry its TLAS custom data (entry 0: opaque, the terrain's). In
`effects/ray_shadow` the candidate loop interpolates the UV by the hit's
barycentrics and confirms the hit where the mask's alpha is over the
drawing's own cut-off (its table entry's bits 16-23: RTS's 0.3 for an
alpha-tested surface, 0.9 for a blended one, a material's `alpha_cutoff`;
`docs/pbr-materials.md`, "Cut-outs and the shadows by rays"), so a car's
ribs and gaps, ladders, fences and leaves cast what they are drawn. Glass, a
lamp's shade or a shadow drawn under a car (a texture never 0.9 opaque) is
not in the ray scene at all (`shadow_mode` auto), nor a surface a material
gives `shadow_mode: "none"`. The nearest distance level is traced always.
A cut-out whose texture is over its cut-off all over its triangles (at the
middle of each and towards its corners and its edges' middles) goes in as
solid. The middles alone took a tree's crossed cards for solid (their
middles in the leaves), and its shadow by rays was the cards' squares
(testers 2026-12-02). With the array or buffers full a cut-out falls back
to: solid when nine tenths of its triangles are over its cut-off at their
middles.

Past 60 m from the eye the rays read no texture: a mask solid, a
transmission all of its colour (a shadow's holes there a pixel or so).

Transmission (`shadow_mode: "transmission"`, glass): its candidates are not
confirmed; the ray takes `mix(1, colour, alpha)` of each (the table entry's
z its colour, kind 1, its layer the texture's alpha as it is, alpha_layer),
an instance's geometry once, 4 at most (a fifth, or under 2 % left: blocked).
The mask's a holds the sun's colour through glass (each channel over the
strongest, 8 bits; white 0xFFFFFF), r the strongest; common/ray_shadow's
effects_ray_sun_tint gives it to the experimental renderer's, the ground's
and the water's sun light; a lamp takes the brightness. Tried and dropped
(2026-11-27, the share of the ray pass against the main pass): the opaque
first in a ray of their own and the cut-outs in another (1.70 against 1.30:
most rays meet nothing and went through the scene twice); far cut-outs
letting light by (1.82: a ray let by went on through every tree). Every
cut-out solid: 1.08.

A layer is solid or open (255 or 0) against its cut-off (coverage_mask):
each mask texel's share of its source texels over the cut-off, then as many
texels solid as the source has, the highest shares first. A larger texture
keeps its share of solid, a bar half a mask texel wide stays a line (a
little wider), a hole a mask texel wide stays open; finer than that (a
2048 texture's one-texel bar or hole at 512) cannot be told apart, only its
share kept (the crossings of a fine grating). The nearest texel before
dropped or filled such detail by where it fell. A texture of 512 or less is
as it was (tests/ray_mask_test.cpp).

Measured 2026-11-27 (RTX 4070 Ti SUPER, D3D12, 1280 x 720, no DLSS/TAA,
no frame limit, 70 s a run, two runs; the ray pass, ms): the station view
`Kuban_RTS_20261127_144827` 3.07 with the textures read, 2.60 with every
cut-out solid; the forest view `Kuban_RTS_20261127_forest` (rows of poplars,
firs) 1.05 against 0.98. Reading the alpha costs 0.5 ms at most, 0.07 in
the forest: opacity micromaps would win no more than that.

`OPENRTS_RAY_CUTOUT_LOG=1` prints each cut-out given a mask: its texture,
shader, alpha test, blend, cut-off (0..255), the share of its triangles over
it and its texture's alpha (over 0.3, at least 0.9, any, partial).

## Opacity micromaps (2026-11-27)

The fork from `v27.0.4.0-openrts.6` makes opacity micromaps on Vulkan
(`VK_EXT_opacity_micromap`) and D3D12 (DXR 1.2's opacity micromap arrays,
ray tracing tier 1.2; inline ray queries on shader model 6.9 with
`RAYQUERY_FLAG_ALLOW_OPACITY_MICROMAPS`, naga patched): `ffi/wgpu.h`'s
`wgpuDeviceSupportsOpacityMicromaps`, `wgpuDeviceCreateOpacityMicromap`,
`wgpuOpacityMicromapRelease` and `wgpuDeviceSetNextBlasOpacityMicromaps`
(the next BLAS created on the thread takes them, one a geometry).

A cut-out with a mask (renderer/opacity_micromap.hpp): each triangle cut
into 256 micro-triangles (level 4), each opaque or transparent where every
mask texel the rays read there is (half a texel round it: the shader takes
the mask between the four nearest texels, solid at half or more, as the
drawing filters it; the nearest texel alone cut a curtain's edge into
texel squares in its shadow, 2026-11-29), else unknown (the texture's
edge). The hardware
takes the opaque and skips the transparent itself; only the unknown reach
the shader's candidate loop and its mask. Equal micromaps shared, a
triangle all one state a special index. Baked on a worker thread of its
own: the model's BLAS is made the frame its micromaps are done. Not for a
transmission (glass) or a solid geometry. `OPENRTS_OMM=0`: none, for a
comparison. Near the eye the shadows are as without; past 60 m the
transparent micro-triangles still let light by where the rays took every
cut-out as solid (tests/opacity_micromap_test.cpp: the micro-triangles of
the bird curve tile the triangle once each; an opaque or transparent one is
so all over).

Measured 2026-11-27 (no frame limit, `--fps-background`, 70 s a run; the
ray pass with / without micromaps, ms): station D3D12 3.05 / 3.16, Vulkan
2.95 / 3.10; forest D3D12 1.04 / 0.93, Vulkan 0.97 / 1.04. Within a run's
spread: on these views the alpha read is a small share of the pass (the
measurements before them were partly at 30 fps, an unfocused window's).

## Settings

"Shadows by rays" (Graphics, the launcher's graphics settings;
`shadow_rays`, off by default), greyed where the GPU has none. "The sky's
light by rays" (`sky_rays`: 0 off, 1, 2 or 4 rays a pixel; `sky_rays_reach`
in metres), off by default. "Denoise the rays (SVGF)" (`sky_denoise`, 0 or
1, on by default with the sky's light by rays). "Light thrown back by rays"
(`sky_bounce`, 0 or 1, with the sky's light by rays only;
`sky_bounce_strength` 0..2, 1 by default), off by default.
`OPENRTS_RAY_SHADOWS=0`: off for one run (a check beside the maps).

Checked on 2026-11-27 (RTX 4070 Ti SUPER, Direct3D 12, 1280 x 720): on
Kuban beside a ВЛ80с at 15:00 and 19:00 the catenary's wires, the posts and
the markers cast their shadows on the sleepers and the grass, which the
maps lost or blurred; on the yard with 600 cars (a debug view and the
`600wags` situation) the ray shadows' pass 0.58 ms and the whole frame
10.2 ms against 10.9 with the maps alone (the cascades lighter); no WebGPU
error.

## The sky's light by rays (2026-12-02)

The first step of the light by rays (RTGI): how much of the sky a surface
sees. `effects/ray_sky.wgsl`, after GTAO and the shadows' rays, from the
same pre-pass depth, the same TLAS and cut-outs (the shared part:
`effects/ray_common.wgsl`: the bindings, `world_at`, `surface_normal`,
`light_through`).

- Rays a pixel: 1, 2 or 4 (`sky_rays`), cosine-weighted over the
  hemisphere around the surface's normal (from the depth). Each pixel of a
  5 x 5 block takes other directions of a golden-angle spiral (25 a block
  per ray), turned each frame and moved along its radius, and turned and
  moved again by the pixel itself (white noise, the PCG hash of Jarzynski
  and Olano 2020): turned alike over the frame, the rays missed alike, a
  small bright thing's light thrown back came in spokes, a thin thing's
  shade in stripes; now what one frame's rays miss is noise from pixel to
  pixel, which the denoiser (below) takes away. Until 2026-12-06 the
  pixel's turn was interleaved gradient noise (Jimenez 2014): its pattern,
  through the blur's 5 x 5 box, left diagonal stripes that ran over a
  surface from frame to frame, and a surface just come into view (a fast
  turn of the head) showed them for a third of a second, till the frames
  had averaged them (testers: the light "in waves"). White noise has no
  pattern to run; the frames averaged come out the same.
- Over the frames (`effects/ray_sky_keep.wgsl`, after the blur): the first
  part of the denoiser, below. The turn counts every frame begun
  (`frames_begun`): it counted the frames with the sun's shadow maps, at
  night it stood still, the rays went the same ways each frame and the
  frames averaged one picture (testers 2026-12-02: a cab screen's light
  thrown back in sharp spokes, a post's in dots).
- Only the rays going up count: the sky is above. A ray down meets the
  ground, whose light the sky's lower half and the ground's bounce have
  already; counting them, a wall or a post in the open saw half the sky and
  was dark.
- What a ray meets within `sky_rays_reach` (100 m; 10..400) hides it;
  glass lets its colour by (`light_through`, as the shadows). Past 300 m
  from the eye the result fades to 1, past 400 m no rays.
- A thin thing (both neighbours on an axis well behind it: a wire, a
  post far off) takes the eye's direction as its normal; its rays went
  along its own tube and the wires were dark.
- `effects/ray_sky_blur.wgsl`: a 5 x 5 box over the same surface (as the
  shadows' blur: a block's 25 ways in each box). Then the denoiser (below);
  its last pass writes, beside GTAO's occlusion, a two-layer RGBA16Float
  array (layer 0: r the occlusion, g the sky seen; layer 1: the light
  thrown back, below) that the main pass reads in place of the occlusion.
- With the rays the sky's openness round the eye (`sky_light.z`: a
  tunnel's, a cab's by its windows) is not taken: the rays see the tunnel's
  walls and the cab's roof themselves (taken twice, the cab went dark).
- The models (`model/experimental.wgsl`) and the ground
  (`terrain/terrain.wgsl`): the sky's light times the darker of the
  occlusion and the sky seen as it faces the surface
  (`effects_sky_seen_facing`): the sky seen hides the sky's part of the
  probe's light alone (the sky's from above on a white surface facing up,
  (1 + n.y) / 2 of it, over all of it), the ground's below stays (2026-12-02;
  it hid all of it: a ceiling's few rays going up decided its light, none
  all of it, one none, and a cab's curved ceiling went in steps). The
  reflection: times the sky seen itself (a cab's walls reflect the cab,
  neither the sky nor the ground). Not the light indoors
  (`indoor_light`) and the ground's bounce: they stand for the light the
  walls and the ground throw back, the next step's. Not the cut-outs
  (`alpha_test`) and glass: a tree's crossed planes hid the sky from each
  other (and past the masks' 60 m they are solid), its crown near black.
- `--effects ...,sky2` (sky1, sky2, sky4); `--effects ...,show-ao` shows
  the occlusion with the sky seen.

Cost (2026-12-02, RTX 4070 Ti SUPER, 1280 x 720, 2 rays a pixel): 0.5 to
0.8 ms with the blur ("sky by rays" in the GPU timings and the frame log's
`ray_sky_ms`), about four times that at 2560 x 1440. Off by default; on in
the "Watt-burning" preset.

What it shows: the ground under the cars and between the bogies, the
foot of a wall or a fence, the ground under a grass strip and by a tree
line, a platform under its roof go darker; a wall or a post in the open
keeps its light.

## The denoiser (2026-12-02)

1 or 2 rays a pixel are noise; the blur's box and the frames averaged
alone left grain, blotches that shimmered from frame to frame and a
staircase on a cab's curved ceiling (testers 2026-12-02: "everything is
somehow pixelated"). The denoiser follows SVGF (Schied et al. 2017,
"Spatiotemporal Variance-Guided Filtering"), the published method later
real-time denoisers (NVIDIA's ReLAX among them) build on, written here from
the paper (no engine's code); its anti-lag after ReBLUR's idea.

1. The frames averaged (`effects/ray_sky_keep.wgsl`). A pixel takes what
   the last frame had where it saw the same point (the last frame's clip,
   four pixels between; a train's point where its car had it, by the cars'
   boxes as the motion vectors take them, `renderer/moving_cars.hpp`,
   2026-12-05: before, another train running by was looked for where the
   car the eye rides in took it, found nowhere, and its whole body was the
   rays' grain; in no box, where the car the eye rides in was; the point's
   distance from the eye kept to tell the same surface),
   up to 32 frames with 1 ray a pixel, 24 with 2, 16 with 4: so long a time
   as they take at 64 fps (half a second with 1 ray), more frames at a
   higher rate, up to 128 (2026-12-02; counted in frames, at 240 fps the
   noise's blotches came and went four times as fast as at 60 and stood out
   more: testers saw less shimmer the lower the fps). Beside the
   sky seen and the light thrown back it keeps their squares averaged
   alike (the moments): how much the value still wavers. Two textures take
   turns (`sky_kept_frames`: the last frame's read, this one's written),
   no copy.
2. Anti-lag: what the last frame had is held within this frame's spread
   round the pixel (the mean of 3 x 3 boxes 5 pixels apart, give or take
   1.5 times their deviation), and the further it had to be moved, the
   fewer frames it counts for. A lamp turned on, a tunnel's mouth, a shade
   come in show in a few frames; a still scene keeps all its frames.
3. The filter (`effects/ray_sky_denoise.wgsl`): five passes of SVGF's
   edge-aware à-trous wavelet (Dammertz et al. 2010), a 3 x 3 kernel
   (1/4, 1/2, 1/4 a side) 1, 2, 4, 8 and 16 pixels apart, some 60 pixels
   across in all, by turns between two textures (`sky_filtered`,
   `sky_fresh`), the last into the main pass's. A neighbour counts as much
   as
   - it lies on the pixel's plane (its distance from it against the way
     between them on the screen): a step, a post before a wall, the edge
     of a desk none;
   - its normal is the pixel's (`pow(n·n', 32)`; the normals from the
     depth, written by `effects/ray_sky` into an RGBA8 snorm guide);
   - its value is the pixel's within 4 deviations: where the frames have
     settled, a shade's edge stays sharp; where they have not, it is
     blurred wide. The variance from the moments, a 3 x 3 Gaussian of it,
     filtered on with the squares of the weights each pass; a pixel with
     fewer than 4 frames (just come into view) takes it from its
     neighbours on its surface instead, and its value's weight is three
     times as wide on its first frame, down to once by the 4th (a fast
     turn: the few frames' grain gone at once; the plane's and the
     normal's weights keep the edges).
   The sky seen and the light thrown back's brightness each weigh their
   own value.
4. The kept frame (`effects/radiance_keep`) and the next frame's rays see
   the filtered light, so the bounces settle too.

A fast turn, checked (2026-12-06): `--capture-turn <degrees>` turns the
view that far for the 0.4 s before `--capture-at` and back at once, and
`--effects ...,history<N>` holds the frames averaged to N (a still view
as N frames after it came into view). In the ЭД9М's night cab (1280 x
720, 4 rays), against the view's 64 frames: the first frame after a
120-degree turn 0.071 off with the gradient noise, 0.041 with white noise
and the wider first frames, the second 0.040 and 0.017; the still view's
own 16 frames the same (0.008 both).

`sky_denoise` 0 (or `--effects ...,nodenoise`): the frames averaged alone
(the five passes copy). Checked 2026-12-02 (1280 x 720): on the ЭП2К's
night cab and a cab's ceiling by day 1 ray a pixel denoised looks as 4
did without (high-frequency detail 0.85 against 1.09 without, 0.83 with 4
rays), the curved ceiling without steps, the night pole without spokes or
dots; frame to frame the still picture changes three times less (0.27
against 0.78). Cost: "rays' denoiser" in the GPU timings, the frame log's
`ray_sky_denoise_ms`: at 1280 x 720 from 0.27 ms (the GPU at full clocks)
to 1.3 ms (at 30 fps, its clocks down), as much as the rays at 1 or 2 a
pixel or less; about four times that at 2560 x 1440.

## The light thrown back by rays (2026-12-02)

The second step: the same rays bring back the light of what they meet.
At night a platform under its lamps lights the posts, the kiosks and the
cars' sides beside it; by day the sunlit ballast lights a car's side, a
lit floor a cab's desk; the light takes the colour of what it came from.

- `effects/radiance_keep.wgsl` (`SceneEffects::keep_frame`, after the
  scene is drawn, before the tone curve and the temporal AA, not in VR):
  the frame's HDR light kept at half the size, each texel the average of
  its 2 x 2 pixels on the same surface and the distance from the eye
  (a pixel's light capped at 32: a bulb or the sun on chrome flickered);
  0.01 to 0.04 ms.
- The kept light is made with the sky's textures as the frame begins:
  made by `keep_frame` after the main pass, it took the groups away from
  the camera's passes still being recorded on another thread
  (`record_parallel`), and the first frame with the light thrown back
  could stop with a WebGPU validation error (a dispatch without its group).
- In `effects/ray_sky.wgsl` a ray that meets something takes that point's
  light as the last frame drew it: the point projected by the last frame's
  world -> clip, taken only where the kept distance is the point's (3% and
  8 cm), so what was hidden or off the screen is not taken. A point of
  the car the eye rides in: where it was by the car's own move
  (`SceneEffectView::riding`, `previous_riding`). The rays look for the
  nearest thing (not the first found, as the shadows): its light is
  the one seen.
- Rays up: the light of those that met something, in place of the sky's
  there (the sky seen has them hidden already); those that met what the
  last frame did not see are as bright as those it saw.
- Rays down (traced only with this on): their light less the ground's the
  sky's light has for them (the probe straight down, times the sky seen,
  as the main pass takes it), so a platform under its lamps lights a car's
  side, the ground in a car's shade lights it less than the probe's
  ground; never below none in the main pass.
- The light of the kept frame has the last frame's light thrown back in
  it: the bounces add up frame by frame (many bounces, one ray each).
- The main pass adds it to the sky's light (times the material's
  occlusion map; not the cut-outs and glass, as the sky seen). It takes
  the place of the ground's bounce (`ground_bounce`); the cab's daylight
  (`indoor_light`) stays: a cab's walls lit by its windows alone are darker
  than liked.
- `--effects ...,sky2,gi`. A view of it alone is not given: such a frame
  would be kept as the scene's light, and the light thrown back faded out
  in a few frames.

Cost (2026-12-02, RTX 4070 Ti SUPER, 1280 x 720, 2 rays a pixel, with the
sky): the rays and the blur 0.8 to 1.8 ms (the rays down and the nearest
hit; about four times that at 2560 x 1440), the light kept 0.01 to 0.04
ms. Off by default; on in the "Watt-burning" preset.

## Next

- Reflections by rays (on water, glass, wet and metal surfaces) or
  screen-space reflections first.
- NVIDIA's DLSS Ray Reconstruction where there is one, in place of the
  denoiser.
- A world-space cache of the light (what is off the screen or hidden
  throws no light now: the kept frame is the screen's).
