# The graphics device's capabilities (2026-12-08)

What the device can do. Each item is recorded three ways:

- what the adapter offers;
- what the device was made with;
- what openRTS has seen work (a pipeline or resource using it made with no
  error).

The device's limits are recorded as the adapter has them and as the device
got them. Code is in `include/openrts/renderer/renderer_capabilities.hpp`
and `renderer/src/renderer_capabilities.cpp`. The numbers are filled in at
device creation (`create_wgpu_device`, `renderer/src/wgpu_context.cpp`).

## Where to see it

- **The log**, at start, lines beginning «графика:» / "graphics:":
  - every video card the API offers, discrete, integrated or software
    («видеокарты (dx12): …»): a laptop whose discrete card goes unused
    shows there;
  - the adapter, the API and the driver;
  - what is on the device;
  - what the adapter offers that is not taken;
  - what is not there (`*`: wgpu-native's C API has no feature for it);
  - the limits, as adapter/device.
- **A line «… работает (…)» / "… works (…)"** the first time a capability is
  seen to work:
  - `ray_query` — the rays' shadow pipeline made;
  - `timestamp_query` — the passes' timer made;
  - `opacity_micromaps` — a micromap made.
- **MCP** (the editor, `--editor` with MCP on): the tool
  `renderer_capabilities` returns all of it as JSON.

**Choosing the card.** openRTS asks for the fastest card. The environment
variable `OPENRTS_GPU` takes the first card whose name holds its value, in
any case (`OPENRTS_GPU=amd`, `OPENRTS_GPU=intel`): to measure on built-in
graphics on a PC with a discrete card too. A value no card matches is said
in the log and the fastest is taken.

**When the driver stops** (since 2026-12-15; testers: a Radeon HD 7520G on
OpenGL stayed on «Подготовка сцены», its log ending with the first frame
begun):

- **wgpu's own log.** wgpu-native's errors and warnings (its checks, the
  shader compilers and linkers of the OpenGL driver, a driver's limits it
  does not believe) go into the game's log as `wgpu error: …` and
  `wgpu warning: …`, at most 200 lines. `OPENRTS_WGPU_LOG=error`, `warn`,
  `info`, `debug` or `trace` that much, with no limit; `=off` nothing.
- **The hang watch** (`viewer/src/hang_watch.hpp`). A thread of its own
  watches the main thread's steps: the start's (2 min each) and a frame's
  (the update, waiting for the window's image, handing the commands to the
  video card, showing the image: a minute in the first three frames, then
  30 s). The start's steps and the first three frames' are written in the
  log (`step: …`); a step past its time is said with where it stopped
  (`hang watch: no answer for … s at: …`), and when it ends after all. Before
  the first three frames are shown it opens a window, in Russian, with what
  to try (another graphics API, the driver). The main thread is left as it
  is. `OPENRTS_HANG_WATCH=log`: no window; `=off`: no watch.
- **The GPU's timers on OpenGL.** wgpu reads each timestamp back waiting for
  the video card there, so on OpenGL the device is made without them (the
  overlay's GPU times stay empty): one cause of that hang suspected, not
  proven. `OPENRTS_GPU_TIMERS=on` asks for them on OpenGL too, `=off` on no
  API.
- **What failed to link there.** 35 pipelines, all of the experimental
  path, which OpenGL cannot have. 32 were its model shaders: the driver
  allows 8 storage buffers to the vertex and fragment shaders together
  (`error(#473) Too many combined amount of shader storage buffers and
  shader Images`), and they take 9 (draws, instances, their ids and the
  locals in the vertex shader; the lights, the clusters' counts and lists,
  the sky's light and the draws in the fragment shader). The RTS path's
  take at most 5 (its model shader 4 and 1, the shadows' 4 and 0-1, the
  snow's particles 2). 3 read depth with `textureLoad`, which wgpu's GLSL
  cannot (`prefilter`, the sun's shadow cache's `fs_unwrap` and
  `compare`). Without the experimental path on the device
  (`renderer::experimental_path_possible()`, false on OpenGL) none of them
  is made, nor the sky's light (its cube written as a 2D array). Six more
  were left till 2026-12-31: the rain's and the snow's look in that path
  (`world/weather_particles_lit`, since v0.76.0), an error each at the start
  (`First` sampling is unsupported) and nothing seen: OpenGL never draws them. The
  counts come from the GLSL wgpu makes on OpenGL
  (`OPENRTS_WGPU_LOG=debug`: `Naga generated shader`), its storage blocks
  counted per linked program.
- **Texture kinds on OpenGL.** wgpu makes each texture there 2D, a 2D
  array or a cube by its layers alone (one: 2D; six of a square: a cube),
  and a binding of another kind reads nothing (`wgpu error: wgpu-hal
  heuristics assumed that the view dimension will be equal to D2 rather
  than D2Array`). The scene effects' stand-ins of one layer (the
  occlusion, the untraced and lamp shadows) were bound as arrays every
  frame. With `renderer::texture_kinds_by_layers()` (OpenGL) a texture
  viewed as an array is made with a layer more where it would be taken
  for another (`SceneEffects`' `make_texture`, the CDLOD terrain's arrays),
  and the occlusion's stand-in is made an array.

## The limits asked for

Before this change the device asked for no limits, so it got WebGPU's
least:

| Limit | WebGPU's least |
|---|---|
| storage buffers a stage | 8 |
| storage textures a stage | 4 |
| sampled textures a stage | 16 |
| bind groups | 4 |
| storage binding | 128 MB |
| buffer | 256 MB |

The light kept in the world already took all 8 storage buffers in one pass.

Now the device asks for the following, each as far as the adapter goes; a
weaker adapter keeps its own:

| Limit | Asked for |
|---|---|
| storage buffers a stage | 16 |
| storage textures a stage | 8 |
| sampled textures a stage | 32 |
| bind groups | 8 |
| texture array layers | 2048 |
| workgroup storage | 32 KB |
| invocations a workgroup | 1024 |
| storage binding | 1 GB |
| buffer | 4 GB |

The storage binding is capped at 1 GB because wgpu-native takes a binding's
size as 32 bits; it is also never above the buffer size.

wgpu-native's fork (`src/utils.rs`) starts from the ray queries' limits as
the adapter has them. A `requiredLimits` overrides only the fields it sets
(`src/conv.rs`, `map_required_limits`), so the ray queries keep theirs.

A device with fewer than 10 storage buffers a stage has no light kept in
the world. That pass takes 10 now: 8 before, plus the surfaces the rays
meet. The log says why. The rest of the effects work with 8.

The Intel HD 620 path does not change. It has no ray queries, and every
limit it does not reach stays at its own.

## What wgpu 27 has and does not have

The openRTS fork of wgpu-native:

- branch `openrts`, packages `v27.0.4.0-openrts.N`;
- wgpu-core 27.0.3, wgpu-hal 27.0.4 with its patches;
- naga 27.0.3 with its patches.

Upstream wgpu is at v30 and later; it is not taken here.

| Capability | Vulkan | Direct3D 12 | Used |
|---|---|---|---|
| ray queries (`RayQuery`) | yes | yes (DXR 1.1) | shadows, sky, light thrown back |
| opacity micromaps (the fork) | where the driver has them | where the driver has them | cut-outs |
| texture binding arrays | yes | yes (resource binding tier 3) | not yet |
| buffer binding arrays (`BufferBindingArray`) | yes | **no** (wgpu 27) | not used, see below |
| storage resource binding arrays | yes | yes | not yet |
| non-uniform indexing (sampled textures, storage buffers) | yes | yes | not yet |
| partially bound arrays | yes | yes | not yet |
| subgroups | yes | yes (SM 6.0+) | not yet |
| `f16` in shaders | where the GPU has it | where the GPU has it | not yet |
| `i64` in shaders | where the GPU has it | where the GPU has it | not yet |
| `f32` atomics | in wgpu, not in the C API | no (wgpu 27) | no |
| a ray hit's vertices | in wgpu (experimental), not in the C API | no | no |

The rows mean what wgpu 27 lets each API offer; the log says what this
adapter offers.

Without buffer binding arrays on Direct3D 12, a ray hit cannot read the
models' own vertex buffers on both APIs alike. It would need a binding
array of storage buffers: the shared pages, and the models that keep their
own. So the surface a ray meets
(`docs/ray-tracing.md`, "The surface a ray meets") reads two compact tables
instead:

- a normal a triangle, 4 bytes;
- a material a draw, 16 bytes.

The vertices stay in the BLAS and are not copied.

## Out of scope for now

- moving to wgpu v30 or later;
- ray tracing pipelines;
- native interop;
- async compute.
