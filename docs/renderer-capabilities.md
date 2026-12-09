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
