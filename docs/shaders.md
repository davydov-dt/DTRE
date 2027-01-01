# The renderer's shaders

Since 2026-11-23 the renderer's WGSL lives in files of its own under
`renderer/shaders`, not in C++ strings.

## Where they are

| Folder | What |
|---|---|
| `common/` | pieces several shaders take: `light_shapes` (RTS's light shapes), `effects_struct` and `effects_main` (the new renderer's frame data and its functions: shadows, clusters, aerial perspective), `pbr`, `fog_ring` |
| `model/` | models: `interface` (bindings, the frame, the raindrops on the cab's glass), `rts` (the RTS path), `experimental` (the new renderer), `depth` |
| `terrain/` | the ground, the water, their depth |
| `sky/` | RTS's sky, openRTS's sky, the sky's light, lightning |
| `effects/` | GTAO, the light clusters, the sun shadows' cache, the sky's prefilter, light shafts |
| `post/` | tone map, bloom, auto exposure, depth export |
| `screens/` | the cab's screens |
| `world/`, `overlay/` | glow sprites, rain and snow, the occlusion probe; debug and wide lines |

A shader's name is its path there without `.wgsl`: `model/experimental`.
In the code: `detail::shader_code("model/experimental")`
(`renderer/src/shader_code.hpp`), the text with a zero at its end.

**Pieces, not whole modules.** A pipeline's module is still put together
in C++ from several pieces, as before: a model's is `common/light_shapes` +
`model/interface` + `common/fog_ring` (+ with the new renderer
`common/effects_struct` + `common/effects_main` + `common/pbr`) + `model/rts`
or `model/experimental`. So a piece alone is not a valid module, and an
editor's WGSL checker shows the names it takes from the others as unknown.

## How they get into the program

`cmake/embed_shaders.cmake` writes every `.wgsl` file into
`shader_sources.inc` (the renderer's build folder, `generated/`) as a byte
array, carriage returns left out; `renderer/src/shader_code.cpp` takes it
in. A changed, added or removed file remakes it at the next build (the
files are globbed with `CONFIGURE_DEPENDS`). The released program carries
them all: nothing to ship beside it.

`.wgsl` files are kept with LF endings (`.gitattributes`).

## Editing without a build

`--shader-dir <folder>` (the viewer), or the environment's
`OPENRTS_SHADER_DIR` (any program, the game's too): the renderer reads a
shader from that folder where it finds its file there, and takes the
built-in copy for the rest. Point it at the source tree's
`renderer/shaders` and an edited shader takes effect at the next start,
without building. The log says once that it reads from there.

Checked 2026-11-23: with the folder set to `renderer/shaders` the frame is
the built-in copy's; a folder holding only an edited `sky/rts_sky` changes
the sky and nothing else.

Not yet: picking an edit up while the program runs (the pipelines made
again).

## Every loop has an end (2026-12-25)

wgpu puts a count of 2^64 turns into every loop of a shader, so that the
driver's compiler never meets a loop without an end: that is undefined
behaviour, and the compiler may drop other checks on the strength of it. The
count does not save the card from a hang (2^64 turns are one), and it costs
time in every turn.

The program's own modules go without it (`create_own_shader_module`,
`renderer/src/shader_loops.hpp`), one by one, each only where the text shows
that every loop in it ends. `shader_loops` reads the WGSL: a loop is proven
when it is a `for` that counts its own variable up by a constant, to a limit
with a constant over it (a number, a `const`, `min(…, 8u)`, `clamp(…, 24.0)`),
and its body leaves the variable alone. So a limit that comes from a buffer is
written `min(u32(effects.shadow.x), 4u)`, with the number the program itself
keeps to. A limit that may go round past the ends of its type is none:
`min(count, 8u) - 1u` is 4294967295 for a count of nought
(`max(min(count, 8u), 1u) - 1u` is proven).

The count stays in:

- a module with a loop not proven: `while`, `loop`, a limit from a buffer or an
  `override` as it is. Every module that asks the card for a ray is such
  (`while (rayQueryProceed(…))`); a ray effect's blur may well not be;
- every shader read from a folder (`--shader-dir`);
- the mods' shaders, which never go this way;
- everything, with `OPENRTS_LOOP_GUARD=1` in the environment (to compare, or
  when a card's driver is in doubt), and with a wgpu-native that cannot leave it
  out (`WGPU_OPENRTS_SHADER_MODULE_CHECKS` in its `wgpu.h`).

The checks of buffer and array bounds stay everywhere.

`openrts.shader_loops` fails on a loop not proven anywhere but in the ray
effects' files (`effects/ray_*`, `effects/radiance_*`), whose modules then keep
the count; `openrts_shader_loops_test --table` prints every loop with its limit.

## The move (2026-11-23)

The 39 strings were moved out word for word (a script), each with the
comment that stood above it in C++ now at the top of its file. Four
frames (the new renderer by day in rain from the cab, at night, in a
thunderstorm; the RTS path by day), `--paused`, Kuban, Krasnodar-1, are
the same before and after within a run's own noise (1-2 of 255; one pixel
of the thunderstorm's, its lightning).

## Direct3D 12: DXC, not FXC (2026-11-23)

wgpu turns the WGSL into HLSL on Direct3D 12 and compiles it with FXC unless
it is given Microsoft's DXC. FXC took 20 s for the models' pipelines on a
Ryzen 9800X3D and minutes on a Radeon RX 570's machine (the start menu
"not responding" at "starting the graphics"; it got there in the end).
Vulkan: 2.5 s, 0.1 s once its driver has them cached.

`dxcompiler.dll` and `dxil.dll` beside the program (`wgpu_context.cpp`,
`dxc_beside_program`) make Direct3D 12 use DXC: 1.0-2.2 s, the frames the
same within a few pixels' rounding. The release carries them (CI downloads
DirectXShaderCompiler v1.9.2609; CMake's `OPENRTS_DXC_ROOT` copies them
beside the programs), their terms in `licenses/dxc`, the GPL's additional
permission in `LICENSE-EXCEPTIONS.md`. The log says which:
`graphics: Direct3D 12's shaders by DXC` (or FXC), then
`graphics: the models' shaders ready in N s`.

wgpu keeps no pipeline cache on Direct3D 12; with DXC it is not needed.

## Models' vertices from the eye (2026-12-05)

`placement()` (`model/interface`) takes the instance's place from the eye
(`Frame.eye`) before the primitive's matrix, and the clip is
`Frame.view_projection_eye` (the view-projection with the eye's
translation folded in, made in double, `from_reference` in
`model_renderer.cpp`) times that; `world` is it plus the eye. In float32 a
kilometre off the route's origin (it moves only every 1000 m) a vertex
rounds by 0.06 mm, and a cab's lit gauge faces 0.05 mm over their dials
(a 2ТЭ116's oil and water gauges) swapped places with them in patches
(testers 2026-12-05: the backlight "torn"); from the eye the rounding is a
hundredth of that. `model/depth`'s `vs_depth` does the same with
`DepthFrame.reference` (the camera's pass: the eye, to the bit as the main
pass; the shadows': 0, as before). A cab by day differs from before in 2 %
of its pixels by a unit or two.

## What a pixel pays for (2026-12-25)

A graphics card gives a pixel the registers of the whole shader: a branch
not taken runs nothing, but what it would need is held all the same, and its
code lies between the parts that run. The models' shader serves every
primitive, so a cab without one map of openRTS's paid for all of them.

On the old Radeons (GCN: the RX 400 and 500, the R9, the Vega) that goes by
steps. A unit of the card has 256 registers for each of its 64 lanes, given
by fours, for the pixels' groups of 64 and the vertices' alike:

- A pixel shader of at most 128 runs two groups on a unit at a time, a
  bigger one a single group, with nothing to do while that waits for a
  texture.
- The vertices' groups run ahead and wait for the pixels before them, their
  registers held: AMD's driver lets at least 28 of them wait on the 36 units
  of each quarter of an RX 580 (`lateAllocVsLimit` in PAL, its open driver
  library). A pixel shader that does not fit beside a vertex shader has only
  the units where no vertices wait.

So a pixel shader and its vertex shader stay within 256 together, better
with at most 128 for the pixels. The models' took 168 and 92 from v0.77.0
on, 260 together, though a pixel ran only 4 % more instructions. That is the
likely cause of the cab being 2.4 times slower on an RX 580 than in v0.75.1
(testers): worked out, not seen on the card ([the RX 580
again](benchmark.md#the-rx-580-again-v0751-and-v0780-2026-12-25)).

So the models' shader has a short variant (`override plain` in
`model/interface`; `PipelineKey::plain` and `Impl::plain_for` in
`model_renderer.cpp`), for a primitive with none of openRTS's material maps,
no portal and no script mod's colours, in a frame without a debug view, its
glass without rain or snow on it: nearly all of RTS's content. It leaves out
the relief, the snow, the packed (ORM), normal, emission and mask maps, the
second UV set, the portals, the mods' colours, the drops and the debug
views; the picture is the same. The log's line of a second's times counts
them (`N primitives (M plain)`); `OPENRTS_PLAIN_SHADERS=off` draws
everything by the whole shader.

Adding to `shade_model`:

- What an ordinary primitive does not have goes under `!plain`, and into
  `plain_for` (or `SceneEffects::ordinary`) when a primitive (or a frame)
  can have it.
- A value read early and used after the lamps lives through them. Two UV
  sets with their gradients, kept for the emission map that was read last,
  took 7 to 9 registers of every pixel: it is read before the light now.
- An array of `draw` (the pixel's own copy) indexed by a variable takes all
  its registers for the whole shader: the mask's layers took 16. Such an
  array is read from the buffer, `draws[slot]`.

What the RX 580's driver (26.12.1) makes of it, opaque / cut-out / glass:

| | registers, a pixel | registers, a vertex | code, KB | texture reads in it |
|---|---|---|---|---|
| v0.75.1 | 140 / 143 / 148 | 86 | 27.3 / 28.1 / 49.3 | 17 (opaque) |
| v0.76.1 | 165 / 166 / 170 | 86 | 30.1 / 30.8 / 51.1 | 20 |
| v0.77.0, v0.78.0 | 165 / 166 / 170 | 90 | 30.1 / 30.8 / 51.1 | 20 |
| now, the whole shader | 128 / 128 / 143 | 90 | 29.9 / 30.7 / 50.9 | 20 |
| now, the short one | 128 / 128 / 128 | 89 | 22.0 / 22.7 / 20.0 | 9 |
| the ground's (`terrain/terrain`) | 120 | 23 | 35.1 | 16 |

The vertices' four more in v0.77.0 are the position's `@invariant`.

Seen without the card: AMD's Vulkan driver for Windows (`amdvlk64.dll`)
compiles for a chip that is not in the PC with `AMDVLK_NULL_GPU` in the
environment (`POLARIS10:gfx803` for the RX 580), and `VK_AMD_shader_info`
gives a pipeline's registers, the size of its code and its disassembly. The
SPIR-V is naga's from the module put together as above, the pipeline's
constants filled in.

The slits in the sun's shadows (2026-12-30, `effects_shadow_chink`: every lit
pixel looks nine times more, by one read in a loop) by the same way, for an
RX 6800 (`NAVI21:gfx1030`, the PC's own driver; 26.12.1's file for the RX 580
was not at hand): the short shader takes 128 / 126 / 128 registers with it and
without, the whole one 128 / 147 / 168, the ground's 128; the code is 3 %
longer. For that chip v0.75.1's took 150 / 147 / 162 and v0.78.0's 168 each,
so the step the RX 580 met is seen there too.

The mist (2026-12-31, `common/mist`: 240 words more in `openrts.pixel_cost`,
whose limits were raised for it): after every light, so the registers are as
before, 128 / 126 / 128 the short shader and 128 / 147 / 168 the whole one;
the code is 2 to 4 % longer. The morning's dew was tried in the same shader
and taken out: with it the short one took 145 to 150, whichever part of it
was left. It is a pass of its own now (`effects/ground_mist.wgsl`, `fs_dew`),
drawn on such a morning only.

The wet surfaces (2026-12-31, `common/wet`: two reads and some 450 words more
in `openrts.pixel_cost`, whose limits were raised for it): what costs
registers, the search for where it is wet (the shelters' map, the puddles'
picture, the rings), is a compute pass before the scene; the scene's shader
reads one pixel of it and changes the surface's numbers before any light. The
short shader takes 128 / 128 / 128 registers with it, the whole one 128 / 148 /
168, the ground's 128 (121 before); the code is 3 to 4 % longer. While nothing is wet one branch skips it. One more
number kept from there to the sky's reflection (how much of it a bed's stones
leave) took the whole one to 146 to 150, so it keeps none: there the stones'
gloss is less for the lamps too.

Two tests keep it so:

- `openrts.pixel_cost` reads the WGSL as a compiler would (the constants
  filled in, the branches that never run left out, the calls followed),
  without a graphics card, and counts the texture reads and the code of the
  short and the whole shader. Over its limits it fails: raise them only
  after a look at what a driver makes of the change.
- `openrts.plain_shader` draws one scene (every light material, a cab,
  glass, a cut-out, a wire, lamps, openRTS's maps) by both shaders, compares
  the pixels and counts who takes the short one.
