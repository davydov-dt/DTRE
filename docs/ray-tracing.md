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
  (`RayScene::set_adder`), placed by the route's origin. A tile of
  openRTS's own (docs/editor.md) is drawn by 2 m cells and has an 8 m mesh
  for the rays, up to a centimetre apart by the heights' step: its rays'
  mesh lies 3 cm lower, else the ground near the eye would shade itself.
- Only once the experimental path was chosen in the run (2026-12-15): on
  the RTS path alone the tiles get no BLAS, normals or materials and the
  models no cut-out masks, UVs or triangle normals
  (`ModelRenderer::experimental_resources()`). Choosing it (F10, the
  settings) makes them: the models again in batches
  (`RenderModel::made_for_experimental()`, `ModelLibrary::update`), the
  tiles read again (`rays_left_out`, `reload_tiles`); the old ones are drawn
  meanwhile, without their surfaces in the rays (opaque, nothing known).
  Uspensk from a 2ТЭ10У's cab, Vulkan, RTX 4070 Ti SUPER: the RTS path
  1989 MB of video memory, 2372 before; the experimental path from the
  start 2617 either way; F10 after 20 s 2715 (651 models made again). Those
  were with wgpu's buddy allocator on Vulkan, which rounded every request
  up to a power of two; with openRTS's wgpu-native's free list
  (docs/profiling.md, "Who holds the video memory") the RTS path takes
  1597 MB and the experimental one 2103. The ray queries on the device
  then cost about 70 MB beyond wgpu's blocks (209 MB against 141 with
  `OPENRTS_NO_RAY_QUERY=1`, 1529 MB in all), not the 256 MB thought before:
  most of those were the buddy's rounding of the rays' tables and masks.
- The TLAS is bound in the scene effects' group (binding 14) and built
  every frame, even empty (a bound TLAS must be built).

## The shadow

`effects/ray_shadow`, a compute pass after the camera's depth pre-pass (the
pre-pass runs whenever shadows by rays are on): from each pixel's depth the
world point and the surface's normal (on each axis the neighbour on the
pixel's own face, "Up to the edges" below),
one ray towards a point of the sun's disc (0.27 degrees, widened by the
shadow softness); the first hit ends it. The disc is 25 points of a
golden-angle spiral, pixel (x, y) takes point 5 s + t, s = (x + 2 y) mod 5,
t = y mod 5: any 5 x 5 block (the blur's box) holds all 25, any five of a
row or a column every radius band; with the temporal AA the pattern turns
by the golden ratio each frame, without it it stands still. The blur (5 x
5) takes the neighbours on the pixel's plane: within 1% and 2 cm of the
depth its slope (the nearer neighbour's step on each axis) gives there,
less near the eye (from 8 m in, down to a tenth at 0.8 m).
Until 2026-11-29 a random point a pixel (its radius and angle from one
noise) and neighbours within 2% of the pixel's own depth: a surface seen
edge on kept its row only, and without the TAA a cab's window frame by its
curtain had its penumbra in dashes (testers). The same cost: the forest
view's ray pass 1.01 ms without the TAA, 1.08 with it (1280 x 720, RTX 4070
Ti SUPER), the random point's 1.41. The point is pushed off its surface
by a millimetre and half a pixel near the eye, by 2 cm and a pixel from
20 m on (`shadow_start`, below). It writes the mask (R32F, the
frame's size); the lit shaders read it (`common/ray_shadow`, binding 14 of
the effects' group; `common/ray_shadow_off`'s 1 without ray queries). A
point before the pre-pass's surface (glass, a blended body) takes what is
behind it. The sun's shadow, times the clouds': on a surface the rays saw
facing the sun, the mask's with the untraced cascades' only (below); facing
away from the sun, or before the pre-pass's surface, the least of the
cascades' and the mask's.

**Up to the edges (2026-12-25, testers).** Along the edges and joints of
parts a strip stayed lit where shadow should be. Four causes:
- **The ray began too far off:** 2 cm and a pixel off the surface and as
  much again along the ray, at any distance. In a cab a knob, a button or a
  nut lower than that threw no shadow on its panel, a higher one's began
  away from its foot. `shadow_start` (`effects/ray_common.wgsl`): near the
  eye the surface drawn is the rays' own, so a millimetre and half a pixel
  off it, nothing along the ray. The old distances come back between 10 and
  20 m: there the body drawn may be a farther distance level's, a few
  centimetres off the rays' (always the nearest level). A lamp's ray from a
  face turned away from it (a rounded body's, lit by its smooth normals)
  keeps the old ones at any distance.
- **The blur counted the pixels facing away from the sun**, which have no
  ray and are written as lit: grey lines two pixels wide on both sides of an
  edge, in full shadow too. Now only the pixels the sun's ray was traced
  from are averaged.
- **The normal by an edge** came from the nearer neighbour, as often the
  other face's. Now, of the two sides, the one whose two pixels carry on to
  the pixel in a straight line (a flat face's depth is linear on the
  screen); when neither or both do, the nearer. The sky's rays and the
  reflections take the same normal.
- **An edge's fragment** (the MSAA) took the pixel nearest its depth, as
  often the face behind the edge: see "Reading the mask".

`openrts.ray_hit` checks the ray's start on the GPU: a knob's top 12 mm over
a panel shades it, the panel does not shade itself.

**Reading the mask (2026-11-30, testers).** The mask is a value a pixel of
the pre-pass; a fragment of another surface there (a polygon's edge drawn
by the MSAA, a cut-out's edge or a grating's wire the pre-pass's alpha test
left out) took the background's, often lit: edges and wires shone in the
lamps' light at night. `common/ray_shadow` reads the pre-pass's depth
(binding 15) and takes the fragment's own pixel when the pre-pass drew it
there (its depth within 2e-5), else of the nine round it the one on the
fragment's own face (its depth where the fragment's slope puts the face
there, within 5e-5; since 2026-12-25), else the one nearest its depth, one
the sun's ray was traced from first; a fragment on none of them (within 1% and 1 cm: before the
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

With shadows by rays the sun's cascades (`DepthPassKind::sun_shadow`) hold
everything again (the volumetric rays and glass read them); the untraced
cascades leave out the primitives in the ray scene (above). The lamps' maps
and the cab's are as they were.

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
1, on by default with the sky's light by rays). "Sky rays at half
resolution (faster)" (`sky_half`, 0 or 1, on by default; below). "Light thrown back by rays"
(`sky_bounce`, 0 or 1, with the sky's light by rays only;
`sky_bounce_strength` 0..2, 1 by default), off by default. "Light from
what is off the screen or hidden (kept in the world)" (`sky_bounce_world`,
0 or 1, with the light thrown back only), on by default. "Reflections by
rays: on the screen, then through the scene (PBR)" (`sky_reflect`, 0 or 1,
with the light thrown back only; `--effects ...,gi,reflect`), off by
default, on in the Watt-burning preset.
`OPENRTS_RAY_SHADOWS=0`: off for one run (a check beside the maps).
`OPENRTS_NO_RAY_QUERY=1`: the device made without ray queries (what they
cost, a driver's trouble with them ruled out); no ray effects then.
Without a video card or its driver the CPU draws, by Windows' software
Direct3D 12: no ray queries there either (since 2026-12-26). They are far
too slow for it, and its older versions fall on the first frame's empty
scene, rays on or off.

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
  shadows' blur: a block's 25 ways in each box). A workgroup's 8 x 8
  pixels and 2 round them are read once into its memory and the boxes
  summed from there (2026-12-23: the blur 0.78 ms -> 0.45 at 1440p on an
  RTX 4070 Ti SUPER, the same picture; the denoiser's passes done the same
  way came out slower, 1.6 -> 1.9 ms, and were left as they were). Since
  2026-12-25 a neighbour's normal has to be the pixel's too, and the pixel's
  own rays go on beside the box ("Each pixel's own rays" below). Then
  the denoiser (below);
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
  walls and the ground throw back, the next step's. Not glass and not
  foliage: a tree's crossed planes hid the sky from each other (and past
  the masks' 60 m they are solid), its crown near black. Until 2026-12-09
  no cut-out (`alpha_test`) took it; now a mostly opaque one does
  ("Cut-outs lit as opaque").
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

### Each pixel's own rays (2026-12-25)

Until then the frames averaged took each frame's 5 x 5 box: smooth, but
ten of the frame's pixels wide at half the size, and the more frames, the
better they averaged the same blur. Against a reference (16 rays a pixel at
the full size, 128 frames, none of the box and the filter, the light as the
last frame drew it) a station by night kept 14 % of the sky seen's detail:
the shade between the sleepers, under a platform's edge and at a post's foot
was gone, and the lit platform's light ran over its edge onto the track.

Now two averages are kept (`sky_kept_frames`, a third layer):

- the box's, as before: it judges the lag (step 2) and is a pixel's light in
  its first frames;
- what the pixel's own rays have over their box's. That is the things' shape,
  not the light's changes, so it is averaged over four times the frames
  (`own_longer`), or the few rays' grain came through. The light held to
  less by step 2 (a lamp gone out) takes it down with it.

For a pixel's own frames to have rays every way, the 25 places of a 5 x 5
block turn from frame to frame (`effects/ray_sky`: 7 on each frame), and the
filter's first pass takes the variance of the frames' average, not of one
frame's rays. A thin thing (a rail's side, a wire: under 9 pixels in its box)
has a box as grainy as its rays; held to it nothing there ever settled, so
its spread over the frames counts whole.

Measured on 2026-12-25 against that reference, with the light of the face a
ray meets ("The light thrown back by rays"), 1280 x 720, 2 rays a pixel at
half the size; "detail" is the part of the reference's difference from its 9 x 9 mean
that is there:

| View | Sky seen, detail | Light, detail | Light, error |
| --- | --- | --- | --- |
| Station by night | 14 % -> 47 % | 46 % -> 68 % | 32 % -> 24 % |
| Uspensk by day | 21 % -> 45 % | 35 % -> 61 % | 21 % -> 16 % |
| Trees by day | 27 % -> 52 % | 40 % -> 67 % | 18 % -> 14 % |
| Tunnel | 28 % -> 37 % | 19 % -> 45 % | 4.0 % -> 3.6 % |
| Cab by night | 47 % -> 74 % | 23 % -> 32 % | 15 % -> 14 % |
| Cab by day | 50 % -> 76 % | 49 % -> 83 % | 5.3 % -> 4.8 % |

What it costs in quality: a still picture's light changes from frame to
frame by 0.7 to 1.4 % where it changed by 0.4 to 1.1 %, mostly on rails and
wires. In motion the finished frame is as steady as it was: 30 frames of a
flight at 20 m/s, 2560 x 1440, no TAA, less the same frames with the
reference's light, jump from one to the next by 0.084 of 255 on the station
by night (it was 0.081; the difference is on far posts and wires) and by
0.272 in Uspensk by day (it was 0.273). Taking the far points' light from the
box alone, all of them or the thin ones sooner, gave 0.078 and 0.081 there,
but left the still station 38 and 44 % of the sky seen's detail instead of
54 %; so the far points keep their own rays.
At 2560 x 1440 (RTX 4070 Ti SUPER) the two cost 0.06 ms at the station by
night (the rays 0.48 -> 0.53, the denoiser 0.42 -> 0.44) and 0.08 in Uspensk
by day (0.57 -> 0.62, 0.47 -> 0.49).

At the full size (`skyfull`, "Sky rays at half resolution" off) they bring
more still: the station 90 % and 89 % of the detail, the light's error 17 %;
Uspensk 81 %, 95 % and 7 % (without them the station 35 %, 70 % and 25 %).

### At half the resolution (2026-12-23)

"Sky rays at half resolution (faster)" (`sky_half`, 0 or 1, on by
default; `--effects ...,skyfull` or `OPENRTS_SKY_HALF=off` for a whole
run: every pixel, as before): the rays, their blur, the frames kept and
the denoiser's first four passes run on every second pixel of each axis
(`effects.light.y`, the grid's step, 2), a quarter of the pixels. A pixel
of that grid stands for the frame's pixel at its 2 x 2 block's top left:
its depth, its normal, where it was in the last frame. Its four passes, 1,
2, 4 and 8 of its pixels apart, reach as far as the five at the full size.
Then `effects/ray_sky_upsample` brings it to the frame's pixels, in place
of the fifth pass: each takes the grid's pixels round it (a tent 1.5 of
them wide), each as much as it lies on that pixel's plane (the guide's
normal) against the way between them, so a step's or a post's edge takes
nothing from the other side; a pixel on none of their planes (a wire, a
post narrower than two pixels) takes the one whose plane it lies nearest.
`effects/radiance_keep` reads the grid's normals at its own half size.

Checked: the full benchmark's Watt-burning part (8 s, 2560 x 1440, RTX
4070 Ti SUPER): the sky's rays 1.83 ms -> 0.54, the denoiser 1.62 -> 0.55
(with the upsample), 82 fps -> 101. Uspensk by day (1280 x 720, 2 rays a
pixel), against every pixel: 0.49 % of the pixels more than 2 of 255 off,
a handful more than 8 (the edge of a signal's lens).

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
  light as the last frame drew it where the eye saw the very face it met
  (`kept_face`: the face towards the eye by its triangle's normal, the
  frame's distance the point's within two of the kept frame's pixels along
  it); else the light its cell of the world keeps (the next section). The
  cells came first for all until 2026-12-25: a cell is 1.5 to 3 % of the
  distance wide, a metre at 40 m, and the ballast beside a lit platform's
  edge took the brightest thing in the cell. None there either (or that
  off), the point's light as the last frame drew it near there: the point projected by the last frame's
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
  occlusion map; not foliage and glass, as the sky seen). It takes
  the place of the ground's bounce (`ground_bounce`); the cab's daylight
  (`indoor_light`) stays: a cab's walls lit by its windows alone are darker
  than liked.
- `--effects ...,sky2,gi`; `...,sky2,giscreen` the last frame's screen
  alone, without the light kept in the world. A view of it alone is not
  given: such a frame would be kept as the scene's light (and into the
  world's cells), and the light thrown back faded out in a few frames;
  `--material-view lighting` (the editor's "lighting only", a mid grey for
  every base colour) shows the light with it.

Cost (2026-12-02, RTX 4070 Ti SUPER, 1280 x 720, 2 rays a pixel, with the
sky): the rays and the blur 0.8 to 1.8 ms (the rays down and the nearest
hit; about four times that at 2560 x 1440), the light kept 0.01 to 0.04
ms. Off by default; on in the "Watt-burning" preset.

## The light kept in the world (2026-12-08)

The kept frame alone is the screen's: a lamp, a lit platform, the sunlit
ballast lit what was near them only while they were on the screen; as the
eye turned away, or something came between, their light went out. Now
the light is kept in the world too, in cells, and a ray takes its cell's
light where the last frame did not see what it met: what is off the screen
or hidden throws its light as well.

- A hash of cells (after Binder et al. 2019, "Fast path space filtering
  by jittered spatial hashing", and Gautron 2020, "Real-time ray-traced
  ambient occlusion of complex scenes using spatial hashing"; written from
  the papers): `effects/radiance_cache_common.wgsl` (the cells, finding
  and making them) and `effects/radiance_cache.wgsl` (keeping them up).
  - A cell's size by its distance from the eye, 1.5 to 3 % of it (12.5 cm
    to 64 m, in steps of two); one a face (the surface's normal along an
    axis, either way: a car's wall seen from inside and from outside, two
    cells).
  - The world's cells by the route's metres (the space's origin in 1024 m
    steps and the rest, `SceneEffectView::origin`): the same cell however
    far the eye has gone. A car's by its own metres (its box,
    `MovingBox`, the box's id in `low.w`): the cab's and a train's running
    by are carried with the car.
  - 262 144 cells (29 MB, the keys and the sums 9 MB more); 8 places a key
    may be in. None free: the one unused longest, if not for 30 frames.
    A cell neither seen nor looked up for 1800 frames, or a world cell
    1.5 km off, let go.
- The frame's light goes in (`effects/radiance_keep.wgsl`, after the main
  pass): each kept texel within the light's reach (400 m) adds its light
  and its normal (the denoiser's guide) to its cell's sums.
- As each frame begins (`GpuPass::light_cache`, "light kept in the
  world"), before the rays:
  - `cache_resolve`: a cell seen last frame takes its pixels' light and
    normal, and learns what it gives back of the light reaching it (its
    albedo, at most 1.5) and what it gives of its own (a lamp's glass, a
    lit window: its emission);
  - `cache_update`: a cell seen or looked up lately (`cache_resolve` lists
    them, 2026-12-25: dispatched over the whole table, most lanes of a
    workgroup stood idle; 0.30 ms -> 0.14 on a station by night) finds the
    light reaching it by its own rays, every 4 frames in turn (a new cell at
    once): the sun (a shadow ray), the sky or what a cosine ray meets
    (that cell's light: the bounces add up frame by frame), the lamps (all
    of them by the physical falloff, one picked by its share for a shadow
    ray), averaged over 8 turns. A cell not seen this frame takes its
    emission plus its albedo times that light: into a tunnel, under a lamp
    turned off, it goes dark. Never seen: its material's albedo and light
    where a ray met it ("The surface a ray meets" below), else a grey's
    share (0.25).
- A ray's lookup (`cache_light_at`): the face of the surface it met (its
  triangle's normal, below), the one the frame's pixels on it go to; where
  that is not known, the cells of up to three faces its way back can see.
  Jittered across the face (the cells' edges blurred over the frames); a
  cell facing the ray, seen lately first. None found: one made, facing
  the surface's normal (else the way back), worked out from the next frame
  on. The cells' own rays only read (the cells kept would grow from cell
  to cell).
- Emptied as it comes on again (what it kept may be long out of date) and
  when the eye jumps a kilometre (another place, another route: their
  cells by the same metres).
- The cache's pass takes 10 storage buffers, 2 more than WebGPU's least.
  The device asks for 16 where the adapter has them
  (`docs/renderer-capabilities.md`); with fewer than 10 the light kept in
  the world is off and the log says why. Its own bind group beside the
  sky's.
- `--effects ...,sky2,gi` (on with the light thrown back); `giscreen` the
  screen alone, as before. `OPENRTS_CACHE_CHECK=1`: what the rays find
  shown as colour (green a cell with its light, brighter as it is; blue
  found with nothing yet, yellow facing away, magenta made now, red none
  and no room).
- `OPENRTS_TEST_CAMERA_LATER="<s> ex ey ez tx ty tz"` (automated runs with
  `--capture-camera`): from that many seconds after loading, the camera at
  another pose in the car's space (the light seen first, then turned from).

Checked on 2026-12-08 (RTX 4070 Ti SUPER, Direct3D 12, 1280 x 720, 2 rays
a pixel): on Kuban beside a ВЛ80с at 23:00, the camera looking at the
platform under its lamps for 12 s, then up at the locomotive's side (the
platform off the screen). A one-off debug view of the light thrown back
alone (not kept: such a frame feeds itself into the kept light) showed the
side lit with the light kept in the world and black with the screen alone;
in the whole frame the difference is small there (the station's lamps are
dim). By day it is small too: the rays down that met what the screen did
not see took the sky probe's ground before, near enough to the sunlit
ballast's. At first the
table was too small for cells of 1.5 % (red in the check nearly
everywhere, the rays fell back to the screen): cells of 1.5 to 3 %, twice
the cells and the stale ones taken over. The pass 0.42 to 0.86 ms (a
moving cab at night the most), the rays' lookups within the noise of
"sky by rays" after reading only the fields they use (a cell is 112
bytes); 140 tests passed, no WebGPU error.

## The surface a ray meets (2026-12-08)

Before, a ray that met something knew only how far it went. Two things
were then guessed:

- the face of the cell it made (the way back's largest axis), so a wall
  met slantwise could get another face than its pixels gave theirs;
- a cell never seen had a grey's albedo and no light of its own, so a
  never-seen surface threw back light without its colour, and a lit
  window off the screen lit nothing.

Now the ray reads the surface it met, by its entry in the cut-outs' table
(`effects/ray_hit.wgsl`, `ray_scene.hpp`).

**The table.** An entry is 8 words: the cut-out's 4 as before, then the
surface's 4.

| Word | Holds |
|---|---|
| 1 | its normals' first |
| 2 | its material's first |
| 3 | the triangles a material has (0: one for all) |
| 4 | 0 |

Every traced geometry has an entry now, opaque ones too. A moving part's
own BLAS took the shared opaque entry 0 before.

**The normals.** One a triangle, packed octahedral in two 16-bit snorms (4
bytes), in its BLAS's own space:

- a still model's level BLAS: the rest pose, the mesh's turned by the
  draw's inverse transpose;
- a moving or animated part's own BLAS: the mesh's own;
- a terrain tile: the tile's.

The ray turns its triangle's normal into the world by the instance's
world-to-object transpose (the inverse transpose of the instance's
transform). So a car moving, a part turning, a scaled or mirrored model
give the right normal. It faces the way the ray came from: either side of
a triangle.

**The materials.** One a draw, 16 bytes: f16 albedo and f16 light of its
own (linear, as the main pass draws them, before the exposure). A model
draw's is made on load (`create_draws`):

- the drawn texture's mean in linear light. That is the material's base
  colour map where it has one. Up to 256 x 256 texels are read; a cut-out's
  texels under its cut-off are left out (`linear_mean`). Means are kept by
  texture and cut-off;
- times its base colour;
- its glow: the material's emission, times its map's mean;
- an unlit draw as the main pass has it (shaders 1, 3, 6, light material
  -8, a night texture's model): albedo 0, its colour its own light.

A night texture comes with the model's reload at dusk, so its material
does too.

A terrain tile has a material a patch, the patch's triangles in a row
(word 3). Its albedo is `to_linear(base * micro * 2)` as `terrain.wgsl`
draws it, taken as the means' product times 2^2.2. A patch's material is
made once its textures are in.

**Not copied.** The vertices stay in the BLAS. The shared pages and the
models' own buffers cannot be read by a ray on both APIs alike: that would
take a binding array of storage buffers, and wgpu 27 has none on
Direct3D 12 (`docs/renderer-capabilities.md`). The two tables come to:

- 4 bytes a triangle;
- 16 bytes a draw (a terrain patch).

They are made once, with the ray scene: room for 8M normals (32 MB) and
256k materials (4 MB). On Kuban at the station 2.9M normals and 6 000
materials are in use. A capture's report says how much («лучи: занято в
таблицах …» / "rays: tables in use …"). A full table says so in the log
once, and what comes after goes without its normals or materials.

**Given back.** A model's and a tile's ranges of the tables (the cut-outs'
UVs, the entries, the normals, the materials) are returned when it goes:
a retired model once its frames are done, a tile as it is unloaded.
Before, the UVs and entries were never returned, so day and night reloads
used them up.

**In the light kept in the world:**

- **The lookup.** The face of the met surface's normal alone.
- **A cell made by a ray.** It faces that normal and starts with the
  material's albedo and own light (`albedo.w` 0.5: the material's, not
  learned). A cell not learned yet takes them too. Once seen, it learns
  its own from its pixels as before (from the material's, a fifth a
  frame).
- **Energy.** A cell not seen gives `emission + albedo * irradiance`. Its
  irradiance comes from its rays in the main pass's units (the sun's
  colour times the cosine, the sky's SH, the lamps' physical falloff). The
  material's albedo is the main pass's `to_linear(texel) * base_color`, at
  most 0.95, so nothing is counted twice.
- **An unlit surface met with no cell light** (a lit window off the screen,
  a FullBright sign): its own light is its light, known without seeing it
  (`ray_surface_own_light`). This holds for the sky's rays and the cells'
  own rays.

A season's or the weather's other ground textures make the tiles'
materials again.

**Not covered.** Per-instance unlit nodes (`NodeAdjustment::unlit`, a
car's lights switched on) keep the draw's own material. Texture detail
within a draw is its mean.

**The views.** Material views 11 to 13 (`--material-view hit-albedo`,
`hit-emission`, `hit-normal`; the editor's «Попадание луча: …»;
`SceneEffects::show_hits`, `effects/ray_hit_view.wgsl`) trace a ray from
the eye through each pixel and draw what it met over the frame:

- its albedo, its own light, or its normal (as `0.5 + n / 2`);
- magenta where it is not known; black where nothing is met.

They are drawn after `keep_frame`, which skips such a frame. The kept
light and the cells take nothing of them. They are shown without the tone
curve, the bloom or the light shafts: the values as they are (encoded for
the screen). The map editor's preview shows them too.

**The switch.** `nohit` in `--effects` does not read the surfaces: the
cells' old guesses, a check (`effects.cache.w` bit 1).

**The test.** `openrts_ray_hit_test vulkan|dx12` (ctest `openrts.ray_hit.*`)
traces rays at a scene of known surfaces on the GPU, with the renderer's
own WGSL:

- a wall, moved;
- a floor, turned and scaled;
- a glowing card, turned and stretched: its normal by the inverse
  transpose, 53 degrees off by the plain transform;
- a mirrored card, a material a triangle;
- the sky.

It checks each normal, albedo and own light read back.

Checked on 2026-12-08 (RTX 4070 Ti SUPER, Direct3D 12 and Vulkan, 1280 x
720, 2 rays a pixel, no frame limit; six views: a station by day and by
night, a tunnel, a train running, a cab, a works at night; two runs each,
medians):

- The views 11 to 13 alike on both APIs: the ВЛ80с green, the ballast
  grey, the ground's normals up; one pixel in 14 400 not known. At night
  the buildings with night textures give the light of their textures'
  mean, as the main pass draws them unlit (with `night_over_day`, since
  2026-12-26, the mean of what shines alone).
- The frame: the light kept in the world 0.39 ms more than the screen
  alone; the surfaces read, 0.08 ms less than not read (within the
  noise). The cache's own pass 15 to 20 % less with them (0.22 to 0.19
  ms at the station at night): one face looked up, not three.
- A pole beside a ВЛ80с whose side the camera never saw: 1 % brighter and
  a little greener with the side's material than with a grey's. By day
  the light thrown back is a small part of the sun's and the sky's.
- Cut-outs took no light thrown back (`blended || alpha_test` in the main
  pass), so ballast drawn with an alpha test showed none of it; since
  2026-12-09 the mostly opaque ones do ("Cut-outs lit as opaque").
- 142 tests passed; no WebGPU error.

## Cut-outs lit as opaque (2026-12-09)

No cut-out (alpha test) took the sky seen by rays or the light thrown
back: the main pass left both out for every `alpha_test` pipeline. The
rays were traced for those pixels all the same (the pre-pass writes a
cut-out's depth); only the main pass threw them away. So ballast,
sleepers, platforms and a locomotive's cut-out parts stayed lit as in the
open under a train or a canopy, and at night took none of the lamps' light
thrown back.

Now a cut-out takes them when its texture keeps most of its own surface:

- At load, `formats::kept_inside` reads the texture's alpha inside each
  triangle (points of the R2 sequence folded into it: 10 on a small one,
  up to 528 on one stretched over the texture repeated, a point every 4
  texels or so; a grid's points fell on the same texel of every repeat)
  and takes the triangles' mean.
- At `formats::cut_out_lit_as_solid` (0.78) or more the draw's
  `cut_out.x` is 1 (`MaterialUniform`, 256 bytes a draw, was 240) and the
  main pass (`lit_as_opaque()`, `model/interface.wgsl`) treats it as an
  opaque surface. A branch for the draw, not a `select`: under it the
  reads are left out.
- Kuban: trees, bushes, grass and lattice masts keep 0.05 to 0.68, rails
  0.48 to 0.74, a ВЛ80с's bogie 0.81 to 0.90, sleepers 0.96 to 0.99, the
  ВЛ80с's other cut-out parts, buses and houses mostly 0.85 to 1.
- Foliage stays out: a tree's crossed cards hide the sky from each other,
  its crown went near black. So do rails: with 0.75 some rail pieces
  passed and their heads went white in dashes under the station's lamps
  at night, being one or two pixels wide, too thin for the rays' normals
  worked out from depth.
- `--effects ...,show-ao` shows the same. `OPENRTS_RAY_CUTOUT_LOG=1`
  prints each cut-out's share ("kept inside") and whether it is lit as
  solid.
- Measured (Kuban, 1280×720, RTX 4070 Ti SUPER, uncapped, DLSS and TAA
  off, three rounds each, the median; ms, before → after):

  | scene | frame | main pass | sky by rays | denoiser |
  |---|---|---|---|---|
  | under a ВЛ80с, day, DX12 | 3.97 → 4.07 | 1.34 → 1.47 | 1.01 → 1.00 | 0.56 → 0.56 |
  | beside it, day, DX12 | 3.86 → 4.00 | 1.50 → 1.58 | 0.78 → 0.86 | 0.58 → 0.56 |
  | beside it, night, DX12 | 3.85 → 3.93 | 1.60 → 1.56 | 0.77 → 0.89 | 0.50 → 0.56 |
  | forest, DX12 | 3.44 → 3.55 | 1.04 → 1.11 | 0.86 → 0.86 | 0.54 → 0.54 |
  | forest, Vulkan | 3.26 → 3.36 | 1.10 → 1.15 | 0.75 → 0.75 | 0.43 → 0.43 |
  | station at night, DX12 | 3.35 → 3.65 | 1.08 → 1.28 | 0.70 → 0.76 | 0.58 → 0.73 |
  | station at night, Vulkan | 2.90 → 3.55 | 1.03 → 1.46 | 0.66 → 0.66 | 0.45 → 0.46 |

  The main pass pays for the reads on the cut-outs now lit: at the station
  365 of 853 cut-out draws, sleepers most of them, so +0.2 ms (DX12) and
  +0.44 (Vulkan) there; the forest's foliage stays out (+0.05). The
  pictures: under the train 0.330 → 0.320 of mean luma (the sleepers and
  the bogies under it darker), at night 0.092 → 0.100 and the station
  0.089 → 0.100 (the lamps' light thrown back on sleepers and
  platforms), the forest the same.

## Reflections by rays (2026-12-10)

Until now a glossy surface reflected the sky's probe alone (PBR stage 2):
a car's paint, a polished desk, a shiny floor reflected the sky even under
a roof, beside a wall or in a cab. Now, with "Reflections by rays", each of
its pixels traces what it reflects: on the screen first (screen-space
reflections), then through the scene where the screen has it not. The
experimental shading path's PBR with the sky's light only, and the light
thrown back (its kept frame and cells light what the reflections meet).

- **The surfaces.** The camera's depth pre-pass writes each pixel's
  surface too (`DepthPassKind::camera_surfaces`, a colour target
  `surfaces_format`, RGBA16F; `fs_surfaces*` in `model/depth.wgsl`): the
  vertex normal packed octahedrally, the roughness and how much it
  reflects (its specular factor, all of it for a metal; both times the
  ORM map's where the material has one). Unlit draws, foliage (cut-outs
  not lit as solid) and the ground (`terrain/depth.wgsl`: specular 0)
  write 0: none traced. The pre-pass's other uses (the moving models'
  depth, the shadows, the pick) keep their pipelines.
- **The ray** (`effects/ray_reflect`): one a pixel a frame, from surfaces
  up to 0.65 rough (RTS's LoShine 0.5 and HiShine 0.35; the default 1.0
  none) within 250 m of the eye. Its way: the mirror's on a near-mirror,
  else a visible normal of GGX at the surface's roughness (Heitz 2018,
  "Sampling the GGX Distribution of Visible Normals", written from the
  paper; the lobe's furthest fifth left out), white noise anew each frame.
- **On the screen first.** Along its line on the screen through this
  frame's pre-pass depth (perspective-correct: 1/w along the line), up to
  48 steps of about 3 pixels from a jittered start; where it passes behind
  a surface by less than that surface is thick (1.5 % of its distance, at
  least 10 cm, and the step's own depth) five steps of a binary search
  find the pixel. Further behind (hidden, not on the screen), off the
  screen or too short: not met. A surface met takes the light the last
  frame had at its point (`reflect_source`: keep_frame's frame at its own
  size, with each pixel's distance, a train's negative), else its cell's.
- **Then through the scene.** Not met on the screen or no light known
  there, the ray goes through the scene (`ray_meets`, the nearest thing,
  up to 250 m): what it meets takes the last frame's light where that
  frame saw it, else its cell's (made with the surface met:
  `ray_surface`), else its own light (a lit window), else its albedo in
  the horizon's light (a frame or two, till its cell has some). Nothing
  met: the sky, the probe's the way the surface reflects most, less what
  glass on the way takes.
- **Over the frames** (`effects/ray_reflect_keep`): a pixel takes what it
  had where the last frame saw its point (a train's where its car took
  it), held within this frame's spread round it (the anti-lag, as the
  sky's), up to 24 frames on a rough surface and 4 on a mirror: a mirror's
  reflection moves over it as the eye moves, its point keeps it only so
  long.
- **The filter** (`effects/ray_reflect_denoise`): three passes of SVGF's
  edge-aware à-trous wavelet, 1, 2 and 4 pixels apart, by the plane, the
  normal, the roughness and the light; none on a mirror (sharp), all on a
  surface from 0.3 rough. The last pass writes ao_texture's third layer.
- **The main pass** (`model/experimental.wgsl`, `pbr_traced_reflection`):
  the reflection met times the split sum's scale and bias and the
  specular factor, the sky's probe for the share the rays did not meet,
  the material's own occlusion map; neither the tunnel's openness nor the
  room's share (the rays met the walls and the windows themselves). It
  replaces the probe's reflection on surfaces up to 0.5 rough, fading out
  to 0.65. Glass and water (blended: not in the pre-pass) keep the
  probe's.
- **A view of it**: material view 14 "reflections by rays (dark purple:
  none traced)" (`--material-view reflections`): what a surface reflects,
  as light, the tone curve on it.
- Measured (Kuban beside a ВЛ80с, noon, 1280×720, RTX 4070 Ti SUPER,
  Direct3D 12, DLSS and TAA off): 0.09–0.10 ms (few of Kuban's surfaces
  are glossy: most models have RTS's default material, roughness 1.0); as
  a check with every surface at 0.45 rough, 0.65 ms; every surface a
  mirror, 0.31 ms (most rays met on the screen). The forced check showed
  the locomotive's reflection on the ballast beside it, the catenary's on
  its roof, its side reflecting the ground instead of the sky's horizon;
  no WebGPU error.

## Next

- Reflections on glass and water (blended, not in the pre-pass: their
  own surfaces' pass) and normal maps in the reflections' surfaces.
- NVIDIA's DLSS Ray Reconstruction where there is one, in place of the
  denoiser.
