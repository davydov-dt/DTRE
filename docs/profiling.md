# Profiling with Tracy

openRTS can be built with the client of [Tracy](https://github.com/wolfpld/tracy)
(BSD-3), a frame profiler in the spirit of Source's VProf, Unity's Profiler
and Unreal Insights: every marked zone on every thread on one timeline,
frame by frame, with statistics, plots and the frames that stuttered. The
client is an optional dependency, off by default: without it the zones
compile to nothing and no Tracy code is built or linked. Released builds do
not have it.

## Building

```powershell
cmake -S . -B build-tracy -DOPENRTS_ENABLE_WGPU=ON -DOPENRTS_WGPU_ROOT=C:\sdk\wgpu-native -DOPENRTS_ENABLE_TRACY=ON
cmake --build build-tracy --config Release
```

A build directory of its own keeps the usual one as it is (the option can
be switched in an existing build too, which rebuilds everything). CMake
fetches the client, Tracy v0.14.1, by itself.

The client runs on demand: it keeps nothing until the profiler connects,
and it listens on localhost (port 8086) only. Not connected, a Tracy build
runs as fast as the usual one (the station with nine trains: every stage
within the run-to-run noise).

## The profiler

The profiler's version has to be the client's: Tracy 0.14.1,
`windows-0.14.1.zip` from the
[release page](https://github.com/wolfpld/tracy/releases/tag/v0.14.1).

- `tracy-profiler.exe`: the window. Start the game, then connect to
  `127.0.0.1` (it is also listed among the clients it finds). Statistics
  (the zones' totals, mean, max), Find zone (one zone's times as a
  histogram), the frame graph at the top (each bar a frame: click a slow one
  to see it on the timeline).
- `tracy-capture.exe -o run.tracy -s 30`: records 30 s without a window
  (it waits for the game to start), for the profiler to open later.
- `tracy-csvexport.exe run.tracy`: the zones' statistics as CSV; `-u` lists
  every zone with its start time, length and thread.

Connected, the frame is a little slower (a few tenths of a millisecond on
the station): compare where the time goes, not the hundredths.

## What is marked

| Zone | Where |
|---|---|
| `update`, `panel`, `wait`, `begin`, `backgr`, `cull`, `prepare`, `effects`, `models`, `foregr`, `end`, `post`, `encode`, `join`, `submit` | the frame's stages, the names of the panel's stage list; `FPS limit` between frames |
| `scene: update`, `scene: submit` | the route scene each frame |
| `trains: update`, `trains: physics step`, `trains: DLL host step`, `trains: sound`, `trains: submit` | trains: their update, the simulation step, the step of the locomotive DLLs in the 32-bit host (waiting for it included), sounds, models given to the renderer |
| `trains: DLL world feed`; `DLL: request`, `DLL: write the request`, `DLL: waiting for the host`, `DLL: read the reply` | the DLL step's parts: the world for the DLLs, the request built and written to the shared memory, the wait for the 32-bit host (its work and two thread switches), the reply |
| `signals`, `network`, `audio`, `route streaming` | those subsystems' updates |
| `models: prepare` with `models: primitives`, `models: batches`, `models: waiting for the depth draws`, `models: instances`, `models: uploads`; `models: depth draws` | the renderer's batching and uploads; the depth passes' batching runs on a worker |
| `models: main pass`, `models: depth pass`, `terrain: main pass`, `terrain: depth pass` | recording the passes |
| `effects: pass` (the text says which: `sun cascade 1`..`4`, `cab focus`, `lamp shadow`, `camera depth, GTAO, clusters`), `effects: begin frame`, `effects: focus and lamps` | the experimental renderer: its passes on the workers (in each, `effects: record` and `effects: finish`, wgpu's `wgpuCommandEncoderFinish`), its per-frame setup |

The workers are named `worker 1`, `worker 2`... Plots: `draw calls`,
`draw commands`, `model instances`. The frame ends after `submit`.

Each frame stage's zone opens under the stage that came next the frame
before (Tracy groups its statistics by the name a zone opened with) and is
renamed in the timeline when it ended as another: only the first frame
does.

## Adding zones

```cpp
#include <openrts/core/profile.hpp>

void TrainView::step_trains() {
    OPENRTS_ZONE("trains: physics step");
    ...
}
```

`OPENRTS_ZONE("area: what")` marks to the end of the scope;
`OPENRTS_ZONE_TEXT(text, size)` adds a detail to the zone (which pass, which
train); `OPENRTS_THREAD_NAME`, `OPENRTS_PLOT`, `OPENRTS_FRAME` are the rest
(`include/openrts/core/profile.hpp`). Names are string literals. Every
library linking `openrts_core` has them. A zone costs some 20 ns with a
profiler connected: per frame, per pass, per train is fine; per instance,
per triangle is not.

## The first look (2026-11-07)

The station from the multi-draw notes (nine trains, the experimental
renderer, 30 fps), the last 8 s of a run, ms per frame on the render thread:

| Zone | ms |
|---|---|
| `update` | 2.98 |
| of it `trains: DLL host step` | 1.52 (2.3 ms each step, two frames of three) |
| `prepare` | 1.82 |
| of it `models: batches` | 1.23 |
| `encode` | 1.36 |
| `cull` | 1.13 |
| of it `trains: submit` | 0.65 |
| `models` | 0.42 |

On the workers: the passes 3.7 ms per frame in all, `models: depth draws`
1.3. The step of the locomotive DLLs waits for the 32-bit host on the
render thread: the largest single part of the frame, not seen before (the
`update` stage had it all).

**`encode` waits for no one.** wgpu checks and encodes a pass's commands in
`wgpuCommandEncoderFinish`, not as they are recorded. With the parallel
recording off (every pass in the main command buffer) `encode` is 3.1 ms:
the main pass's 1.2 and some 1.9 of the shadows' and the camera's passes.
With it on, the workers' `effects: finish` (2.1 ms per frame, 1.5 of it
while `encode` runs) and `encode` (1.28) add up to the same within 0.2 ms:
they hardly slow each other. Finishing costs 1.4 times the recording for
the depth passes, 3.3 times for the main pass (its many bind group
changes): fewer commands is the way to a shorter `encode`. The camera's
passes, the longest (recorded in 0.73 ms, finished in 1.08), are queued
first since: the workers end 0.3 ms before `encode` does (median), `join`
0.10 -> 0.02 ms.

**Batching in flat arrays** (2026-11-08). `models: batches` built some 1800
groups each frame, each with a vector of its own, in an `unordered_map`, and
the depth draws' batching on the worker did the same. Now both take flat
arrays kept between frames: a group table (open addressing, emptied by a
new generation), per-item group ids, the groups' instances placed by
counting; a frame that sees no more groups than before allocates nothing.
The order is the same: groups by pipeline and model, else as they came;
instances in item order; blended primitives in their own order (a check
running the old code beside the new one found no difference in 600
frames). Two traces each, the last 8 s:

| ms per frame | before | after |
|---|---|---|
| all CPU work (without `wait`) | 7.53, 7.81 | 6.76, 6.37 |
| `prepare` | 1.59, 1.62 | 0.77, 0.64 |
| `models: batches` | 1.19 | 0.36, 0.35 |
| `models: depth draws` (worker) | 1.32 | 0.19, 0.19 |

The frames are the same (`--paused`, captured at 45 s once the station has
loaded): Vulkan and OpenGL on the RTS path byte for byte, the experimental
path on Vulkan and DirectX 12 and the RTS path on DirectX 12 within 2
pixels (as two runs of one build).

**The DLL step** (2026-11-08). 20 steps a second, one per physics step
(`train_step` 0.05 s): the 1.5 ms per frame above is 2.1 ms a step at 30
fps (two frames of three have one); at 145 fps it is 0.3 ms per frame on
average, 2.1 ms on every seventh frame. A step's 2.1 ms (the ED9M, 8
cars): our side 0.05 (the request, the world, the reply), the rest waiting
for the host. Inside the host (timed there for a test, not kept): 1.4 ms
handling the step, 1.3 of it in the cars' Run; of that `ED9M.dll` 0.03 ms
for its 8 calls, `Usavp.dll` and `RTSConnector.dll` 0.07, `Brakes.dll` 1.2,
and of `Brakes.dll`'s time 1.2 ms is in our `RTSGetObjectByName`: 676
calls a step (it looks its parameters up by name every Run), each a linear
scan with `lstrcmpiW`, some 1.8 us a call. The other 0.7 ms of the wait is
the host waking and the reply's thread switch.

**By-name answers kept** (2026-11-08, docs/train-dll.md "As built"). The
host keeps the object a name resolved to; the DLLs and the exchange are
as they were. With `OPENRTS_DLLHOST_NAME_CHECK` on the station's ED9M,
853 759 kept answers scanned again, none differed; 309 entries, 91 names
asked by several owners (up to 8, a car each), each car its own object.
Lookups: 0.78 ms the first step after emptying (317 misses, 564 hits),
then 0.06 ms a step (some 712 hits, no misses). Two traces each, the last
30 s (900 frames, 30 fps):

| ms | before | after |
|---|---|---|
| a DLL step, mean | 2.14, 2.18 | 1.01, 0.97 |
| a DLL step, P95 / P99 | 2.52-2.60 / 2.64-2.84 | 1.24-1.27 / 1.58-1.64 |
| CPU work a frame, mean | 6.38, 6.38 | 5.52, 5.45 |
| CPU work a frame, P95 / P99 | 8.1-8.2 / 9.1-11.2 | 6.69 / 8.1-8.4 |
| frames with a step / without | 7.20 / 4.72 | 5.92 / 4.62 |
| the frame (30 fps limit), P95 / P99 | 36.3-36.5 / 37.2-39.0 | 35.0-35.2 / 35.7-36.2 |

CPU work is the frame without `wait` and the FPS limit's sleep (with the
limit, the frame itself is 33.3 ms). Single frames of 27-42 ms (a load)
are in both. What is left of a step: the host's own 0.25 ms and 0.7 ms of
waking it and switching back.

## Without Tracy: the frame log and the GPU's clocks

`--frame-log <file.csv>` (the viewer): a line a frame, its time since the
start, the frame in ms, every stage's time in seconds (the names above), the GPU's frame
when it was read that frame (else blank), the lamps, the lamp shadows,
the model instances and the GPU ms of the shadows' rays, the sky's rays,
their denoiser, the reflections by rays and the light kept in the world
(blank: not read, or not drawn); since 2026-12-15 the update's parts in ms
(`upd_<part>_ms`, `upd_window_ms`, below), the grass's ms and rebuilds and
the lamps lit. For stutters: which frames are long and which stage took it.

**What a switch costs** (since 2026-12-11): `--effects-later <s> <list>`
puts that `--effects` list in place <s> s after the loop starts, the frame
log shows the seconds after it; `--capture-size <w>x<h>` gives a capture's
window (off the screen) the player's size instead of 1280 x 720.
`--experimental-later <s>` chooses the experimental path <s> s after the
loop starts, as F10 would (the models and tiles made again with its data,
docs/ray-tracing.md). In the
game (without them) the log writes the GPU's passes every second for 15 s
after the rays' textures are made again (a setting, the frame's size):
`perf gpu <n> s after the rays' textures were made`. The 10-second
`perf gpu` lines are the last half second's, not the ten's.

**The window in the background** (another window in front, a screenshot
tool, minimised) holds the frames to 30 a second (`frame_limiter.hpp`).
Since 2026-12-11 the FPS on screen and the `perf` lines say so: "(in the
background: at most 30)". A switch made and then a look at another window
read as "the effect halves the frame rate": the GPU's frame stayed 16 ms,
the rate went to exactly 30.

**GPU times need the GPU awake.** With `--fps-limit 30` the video card
idles between frames and drops its clocks: the same frame's GPU passes
measured 4 to 8 ms run to run (the night's main pass 6.6 ms "against" 2.6
by day, 2026-11-23, was that). For GPU times: `--fps-limit 0 --no-vsync
--fps-background` (the last: no 30 fps cap when the window is not in
front), several runs, the median. Shader variants without a build:
`--shader-dir` (docs/shaders.md).

**What changes from frame to frame** (flicker, a smear in motion):
`--capture-series <count>` takes that many frames in a row from
`--capture-at` on, kept in memory and written at the end as
`<name>-000.ppm` on (the log gives each one's time after the last); at
30 and 120 fps (`--fps-background`) the same second shows how the frame
rate changes it. `--capture-turn <degrees>` turns the view that far for
the 0.4 s before `--capture-at` and back at once: the series then shows
what a fast turn leaves (the light by rays' frames, docs/ray-tracing.md).

### The night (2026-11-23)

Testers' reports of 2026-11-16 (a night scenario on ultra with many
trains, 70 to 20 fps; the new renderer at about 20). RTX 4070 Ti SUPER,
1280 x 720, uncapped, medians of three:

| | ms |
|---|---|
| Krasnodar-1 from the ChS2's cab at night: the main pass | 1.47 |
| the same without the clustered lamps | 0.85 |
| the lamps' shape alone (no shadow, no PBR) | 1.33 |
| reading the lamps' records alone | 0.99 |
| the whole frame by day / at night (Krasnodar-1, outside) | 2.78 / 2.71 |
| lamp shadows 0 / 8 (5 lamps within reach), the frame | 2.63 / 2.65; their GPU pass 0.15 |
| "Кубанский выльник" at 23:00, 33 trains: the frame, median / P95 | 2.25 / 2.61 |

The night costs no more than the day here; video memory 1.6 GB either
way (night textures +24 MB). The frames over 8 ms (14 in 50 s) are outside
the measured stages (the frame's presentation), not the night's. The
clusters' cone test (2026-11-17, after the reports) took the headlights'
100 m out of the clusters near a train, which was the night's main pass
then. Next: the testers' numbers on the current version (the panel's
stages and GPU passes at the drop, or a frame log).

## Who holds the video memory

Every 10 s the viewer's log has `perf memory:` (the process's use and
budget from DXGI; what the renderer counts as its textures, model geometry
and terrain buffers) and, since 2026-12-15, `perf vram:` with three layers:

- **openRTS asked**: every buffer and texture made through wgpu-native,
  its size as asked (`renderer/gpu_ledger.hpp`). `gpu_ledger_hooks.hpp`,
  included before every C++ source of the renderer and of what is built on
  it, wraps `wgpuDeviceCreateBuffer` and `wgpuDeviceCreateTexture`, their
  add-ref, release and destroy. `OPENRTS_GPU_LEDGER=<n>` adds the n places
  in the code holding the most, with the last label made there:
  `perf vram      819.9 MB    830 texture renderer/src/wgpu_texture.cpp:39 "TAT148_A.ace"`.
- **wgpu blocks**: the memory blocks wgpu-native's allocator took from the
  API and what it placed in them (openRTS's wgpu-native only:
  `wgpuOpenrtsDeviceMemoryReport`, found with GetProcAddress, so a stock
  wgpu-native still runs the game). On Vulkan by kind (buffers, textures,
  acceleration structures, opacity micromaps) and by heap (video memory,
  the host's); on Direct3D 12 the totals only.
- **Usage beyond the blocks**: DXGI's usage less the blocks in video
  memory: the driver's own (the swap chain, pipelines, descriptor pools,
  the ray queries' reserve). Not counted on Direct3D 12, whose blocks
  include the upload heaps in the host's memory. OpenGL has no blocks: its
  driver places everything itself.

Uspensk from the 2ТЭ10У's cab (2026-12-15, RTX 4070 Ti SUPER; MB):

| | video memory | asked: buffers / textures | wgpu blocks (placed in them) | beyond the blocks |
|---|---|---|---|---|
| Vulkan, RTS path, buddy (before) | 1993 | 308 / 908 | 1920 (1733: textures 1324) | 209 |
| Vulkan, RTS path | 1597 | 308 / 917 | 1523 (1265: textures 927) | 209 |
| Vulkan, experimental, buddy (before) | 2621 | 317 / 1104 | 2544 (2384: textures 1532, acceleration structures 432) | 213 |
| Vulkan, experimental | 2103 | 317 / 1105 | 2025 (1702: textures 1118, acceleration structures 237) | 213 |
| Direct3D 12, RTS path | 1653 | 308 / 902 | 1664 (1346) | |
| Direct3D 12, experimental | 1914 | 317 / 1081 | 1920 (1786) | |
| Vulkan, RTS path, no ray queries | 1529 | 232 / 889 | 1523 (1140) | 141 |

What it found: wgpu-hal's Vulkan backend placed video memory with
gpu-alloc's buddy allocator, which rounds every request up to a power of
two. A mipmapped texture is 4/3 of one, so it took twice its size: half the
textures' memory was lost (1324 MB placed for 908 asked). openRTS's
wgpu-native takes buffers, textures and acceleration structures in video
memory from gpu-alloc's free-list allocator instead: chunks of 128 MB (at
most 1/32 of the heap, 64 MB on a 2 GB card), the freed room used again,
neighbouring holes merged. That is 396 MB less on the RTS path and 518 MB
less on the experimental one, with the frame's times the same (CPU 2.26
against 2.28 ms, GPU 0.95 against 0.98 ms). `OPENRTS_VK_BUDDY=1` brings the
buddy back for a comparison. Direct3D 12 never had it (wgpu uses
gpu-allocator there), which is why it took 300 to 740 MB less than Vulkan
in the 2026-12-15 matrix. The ray queries on the device cost about 70 MB
beyond the blocks (209 against 141 MB).

The blocks hold more than was asked even now: wgpu's own buffers (staging
for uploads, zeroing), the textures' alignment, and the free room of the
last chunks (on the RTS path 1523 MB of blocks hold 1265).

## Loading, the update's parts and the scene's lists (2026-12-15)

Testers' reports: FPS lower since the 0.5x versions on weak PCs (an
FX-8370 with a GTX 750 Ti, two-thread machines). Three changes of v0.74.0,
each with a switch to turn it back, so each one's share can be measured
alone (below); none of them is known to be the historical drop's cause.

**The models' extra data only for its users.** A model was made with three
kinds of data whatever was drawn: the meshes the inspector and the editor
choose by (`RenderModel::ray_hit`, kept in memory), the rays' data worked
out of the texels (how much of each draw is opaque, how much of a cut-out
its texture keeps) and the GPU data of the experimental path. Now the
meshes are made once the inspector or the editor has been opened in the
run (`ModelRenderer::want_editor_resources`), the texel data once the
experimental path has been chosen (`experimental_resources`); a train's
cut-outs keep the part the RTS path reads (`mip_cut`, its thin cuts open
in the far levels). The models made before are made again in batches
(`ModelLibrary`, as for the experimental path); meanwhile the inspector
chooses them by their boxes. `OPENRTS_MODEL_EXTRAS=always`: all of it for
every model, as before.

**One budget for the loading threads** (`core/load_budget.hpp`). Every
background load (world tiles and their models, the terrain and its
textures, trains, cabs, signals, crossings, speed posts, cargo, the road
traffic, the editor's thumbnails, the library's making of models) runs in a
slot of it, whatever pool or `std::async` asks: before, the streamer had 4
to 10 jobs, the library 2 to 4, the rest no limit, and each texture
compressed split its blocks over all the machine's threads. A texture's
blocks now take the free slots beside its own job (`core::LoadHelpers`).
The slots follow the logical processors this process may use (its
affinity: `std::thread::hardware_concurrency` counts the machine's):

| | slots |
|---|---|
| behind the loading screen, or the window in the background | all processors but one, at least 2 |
| in the game | a quarter of them, 1 to 4 |

In the game a job runs below normal priority when the process has four
processors or more, so a weak CPU's frame and simulation come first; the
making of models (wgpu's locks held) keeps its priority. With two or three
the frame and the driver take them all, and a lowered job ran only when
Windows lifted a starved thread for a moment every few seconds: on the
testers' FX-8370 held to two cores the loading was given up at its limit
(120 s) and pieces of the rails never came. There the jobs keep normal
priority. And while what the driver needs around the camera stays behind
(more than 4 tiles and models of the track, signals, posts, crossings and
trains waiting for 8 s running, or the loading given up with them left) the
loaders take the loading's slots till it is in; scenery alone never holds
them (with it counted the FX's 1% low fell from 26 to 15 fps); the log
says `loading: the world around the camera is behind…` and `…is in`. A
tile's edge crossed on a usual PC is in long before. The route's models
wait in rank order (`StreamedModelAsset::load_rank`, the streamer's and
the library's queues): the track, signal masts, speed posts and crossings
first, then the rest, the nearer first in each, a band per 256 m. On a
weak CPU every model waits for its textures' compression, one at a time;
in the tiles' order the rails and masts around the camera waited behind
the whole radius's trees and houses, and the signals' lenses shone in the
air (the FX bench, 2026-12-15). The frame's own task pool (`TaskPool`) is sized by the same
processors. The log says it at the start: `loading threads: 16 logical
processors; 15 jobs at once while loading, 4 in the game`.
`OPENRTS_LOAD_THREADS=<n>`: n slots always; `=legacy`: no budget, each
loader by its old limits.

**The scene's lists** (`viewer/src/scene_lists.hpp`). Every frame went
through every visible instance (a thousand at Uspensk station) for the
lamps, looking each model up by its path's text and each lamp's fade by
another string built for it; the signals, crossings, speed posts and road
spawners each went through all of them again, the signals lower-casing the
names of their textures and their shapes' matrices for every head; the
cargo every second looked every model up. Now the instances are sorted
once into lists (lamps, signals, crossings, posts, spawners, pickups) with
their models, built again when the streamer's instances change (tiles in or
out, the editor's changes: `RouteStreamer::visible_revision`) or a model
leaves the library (`ModelLibrary::changes().let_go`), at once, and at most
four times a second while models only come in. The signals keep what they
found by name per object and head type. `OPENRTS_SCENE_LISTS=off`: every
list holds every instance, looked up each frame as before.

**The update's parts.** Every 10 s the log has

```
perf update: controls 0.004 train 0.036 signals 0.020 terrain 0.688 sky 0.159 streaming 0.009 library 0.005 lights 0.150 world 0.015 effects 0.011 window 0 ms; grass 0.61 ms, 181 rebuilds in 2479 frames; 0 lamps
```

the update stage's ms a frame split by `ViewerScene::update`'s parts
(`viewer/src/update_parts.hpp`): the controls, the train's simulation and
view, the signals, the terrain (the grass's rebuild inside it, also apart),
the sky, the streaming, the model library, the lamps' collection, the world
(crossings, road traffic, cargo), the effects; `window` the rest of the
stage, outside the scene. The frame log has the same per frame. `perf
models:` gives the models made in those 10 s and their making's time on
its threads (on OpenGL the render thread), split: the geometry, the
textures, the draws, and of the draws the material maps, the labels
(mark_labels), the bind groups and the texels looked at, with the cab's
cut-outs' far levels (`mip_cut_factors`) apart. That split found the FX's
OpenGL frame spent on the far levels of all 600 of Kuban's cars, 7 to 9 s
of every 10 s; they are worked out for the cab alone now
(`StreamedModelAsset::cab_view`).

**The bench in motion.** The free camera flies 7 m over the line along
Uspensk station's straight at 25 m/s (`--fly-test 25`, a view at path point
49 looking along it), 150 s from the end of loading: 3.75 km, two tiles'
edges, the station's thousand instances. Each run: a variant (one change
turned back by its variable, or all three), all logical processors or two
(the process's affinity, set by the script), the texture cache empty (cold)
or left by the cold run (warm; the system's file cache is warm in both).
From the frame log: the mean FPS, the 1 % and 0.1 % lows (the mean of the
slowest 1 % and 0.1 % of frames), P95 and P99 of the frame, the update's
parts; from the log the load's time, the models made and their making's ms
each, the video memory's peak; the process's private and peak memory from
the script.

## Who holds the memory while loading (2026-12-15)

`OPENRTS_ALLOC_TRACE=<file>` (Windows; `viewer/src/alloc_trace.cpp`, the
viewer's own `operator new`): every allocation of 64 KB or more is kept
with the stack that made it. Twice a second a thread sums the kept ones by
stack; at each new peak (128 MB above the last) it writes to `<file>` the
30 stacks holding the most, their functions and lines named from the
`.pdb` beside the program, and every second a line to `<file>.series`
(seconds, the bytes kept, their count, the process's private bytes). The
total kept beside the private bytes says how much of the memory is in
large blocks at all. Without the variable `operator new` is `malloc`, as
the C++ runtime's own; with it each large allocation takes a stack walk
and a lock, so its loading times are not the game's.

```
alloc trace at 21.2 s: 9196 MB in 3515 allocations of 64 KB or more; private 11374 MB

1747 MB in 410:
    std::vector<unsigned char,std::allocator<unsigned char> >::vector<...>
    openrts::formats::decode_blocks
    openrts::formats::decode_ace_rgba
    ...
    openrts::renderer::load_model_materials
    openrts::renderer::load_model_asset
```

That was Uspensk's first load on two logical processors (the FX lab's
bench: 10-15 GB for half a minute, 2-3 GB in the game). The cap on the
waiting models' images (1 GB, `ModelLibraryStats::waiting_image_bytes`)
counted their textures, not their materials' maps: each track shape
decoded its own copy of the same rail and sleeper maps from the packs
(normal, ORM, relief, snow), about 7 GB of copies, and the RTS path draws
none of them but the base colour's. Now the loaders build the base
colours' maps alone until the experimental path is chosen
(`all_material_maps()`; a model loaded so is made again from its files
then, `StreamedModelAsset::all_material_maps`), and a decoded map is
shared by every model holding it (`load_model_materials`). The peak went
from 13.0 to 3.3 GB, the load from 80 to 55 s (cold texture cache) and
from 30 to 13 s (warm).

## Two shaders in one run (2026-12-25)

Two runs of the same scene differ by 3-5 % (the card's clock, its heat, what
else the PC does), so an edit worth 2 % cannot be seen between runs. For the
new renderer's edits of 2026-12-25 the old and the new shader were drawn in
turn in one run, a second each, 15-20 rounds, and each second was set against
its neighbours: the spread fell to about 0.5 %. (A stand-in for wgpu's library
changed the shaders; it is not in the repository.) The card's time comes from
the frame log (`--frame-log`), uncapped, with DLSS and TAA off. All below: RTX
4070 Ti SUPER, the card's milliseconds; other makers' cards were not measured.

### The lamps that miss a pixel

At night the main pass is most of the frame and the lamps are two thirds of it:
a pixel tries every lamp of its cluster, up to 24 at High. Most of them miss
the pixel: they are floodlights and headlights with narrow cones. The pixel now
tests the cone from two numbers kept with the lamp before it reads the rest of
it (`light_misses`, `common/light_shapes.wgsl`).

Vulkan:

| Scene | Main pass | Frame |
| --- | --- | --- |
| Novokuznetsk at night, High, 1440p | 3.61 -> 2.56 (-29 %) | 5.13 -> 4.10 (-20 %) |
| Moskva at night, High, 1440p | 4.09 -> 3.29 (-20 %) | -13 % |
| Novokuznetsk at night, Medium, 1080p | 2.39 -> 1.75 (-27 %) | 3.16 -> 2.42 (-23 %) |
| Novokuznetsk at night, Low, 1080p | 1.30 -> 1.13 (-13 %) | -6 % |
| Uspensk by day, High, 1440p | no change | no change |

### The loops' count

wgpu writes a count into every loop of a shader, so that none runs for ever.
The program's own shaders whose loops are all proven to end go without it
([shaders](shaders.md)). The card's frame, High, 1440p:

| Scene | With the count | Without it |
| --- | --- | --- |
| Uspensk by day, Vulkan | 3.01 | 2.73 (-9 %) |
| Uspensk by day, D3D12 | 3.46 | 3.16 (-9 %) |
| Novokuznetsk at night, D3D12 | 4.20 | 4.17 (-1 %, within the spread) |
| the RTS renderer, Uspensk by day, D3D12 | 2.66 | 2.41 (-9 %) |

The RTS renderer on Vulkan: -10 % by day, -7 % at night.

### The ground after the models

The main pass drew the ground first and the models over it, so all the ground
behind a train, a platform or a wood was lit and then covered. The new renderer
now draws it after them (`ModelRenderer::render`, `after_solids`):

1. the solid models that write depth;
2. the cut-outs' depth (`renderer::cutout_depth_first`);
3. the ground with its grass, where it is nearer than what is drawn
   (`depth_nearer`: at the same depth the model stays, as before);
4. the solid models that write no depth (MSTS's `z_buf_mode` 3: roads, marks);
5. the cut-outs' colours, then the sky, the water and the see-through models.

Where RTS's own see-through water lies in view (openRTS's water off, or
winter), the ground is still drawn first: the water is laid right after it.
The RTS renderer keeps its order. `OPENRTS_GROUND_AFTER_MODELS=off` draws the
ground first for a whole run; `openrts.ground_order` draws a small scene both
ways and compares the pixels.

| Scene | Main pass | Video card's frame |
| --- | --- | --- |
| Moskva at night, High, 1440p | 3.12 -> 2.05 (-34 %) | 4.59 -> 3.53 (-23 %) |
| Novokuznetsk at night, High, 1440p | 1.85 -> 1.34 (-28 %) | 3.20 -> 2.69 (-16 %) |
| Uspensk by day, High, 1440p | 1.39 -> 1.17 (-16 %) | 2.77 -> 2.47 (-11 %) |
| Carpathians by day, High, 1440p | 1.06 -> 1.01 (-5 %) | 2.31 -> 2.27 (-2 %) |
| Kuban, a wood by day, Low, 1080p | 0.87 -> 0.44 (-50 %) | 1.24 -> 1.00 (-19 %) |

In the frame's stages the ground's drawing on the CPU (0.06-0.10 ms) is now
counted in `models`, not in `background`.

### All of them together

RTX 4070 Ti SUPER, Vulkan, before the four edits and with them, in turn in one
run, the video card's ms:

| Scene | Main pass | Frame |
| --- | --- | --- |
| Uspensk by day, High, 1440p | 1.35 -> 1.11 (-18 %) | 2.73 -> 2.45 (-10 %) |
| Novokuznetsk at night, High, 1440p | 3.49 -> 1.55 (-56 %) | 4.84 -> 2.91 (-40 %) |
| Moskva at night, High, 1440p | 3.52 -> 1.77 (-50 %) | 5.02 -> 3.21 (-36 %) |
| Novokuznetsk at night, Medium, 1080p | 2.32 -> 1.22 (-48 %) | 2.93 -> 1.88 (-36 %) |
| Kuban, a wood by day, Low, 1080p | 0.90 -> 0.48 (-47 %) | 1.27 -> 1.04 (-18 %) |
| Uspensk by day, Low, 1080p | 0.99 -> 0.87 (-12 %) | 1.45 -> 1.32 (-9 %) |
| Novokuznetsk at night, Low, 1080p | 1.61 -> 1.12 (-31 %) | 2.23 -> 1.68 (-25 %) |

By stages, High, 1440p:

| Stage | Uspensk by day | Novokuznetsk at night | Moskva at night |
| --- | --- | --- | --- |
| the whole frame | 2.73 -> 2.45 | 4.84 -> 2.91 | 5.02 -> 3.21 |
| main pass | 1.35 -> 1.11 | 3.49 -> 1.55 | 3.52 -> 1.77 |
| GTAO | 0.31 -> 0.31 | 0.28 -> 0.28 | 0.42 -> 0.43 |
| GTAO's blur | 0.09 -> 0.09 | 0.09 -> 0.09 | 0.09 -> 0.09 |
| depth pre-pass | 0.16 -> 0.16 | 0.16 -> 0.16 | 0.10 -> 0.10 |
| clouds | 0.12 -> 0.12 | 0.10 -> 0.10 | 0.12 -> 0.12 |
| clouds' shadows | 0.05 -> 0.05 | - | - |
| bloom | 0.08 -> 0.08 | 0.08 -> 0.08 | 0.08 -> 0.08 |
| lamps' clusters | - | 0.06 -> 0.06 | 0.08 -> 0.08 |
| lamps' shadows | - | 0.04 -> 0.04 | 0.04 -> 0.04 |
| tone curve | 0.04 -> 0.04 | 0.06 -> 0.06 | 0.06 -> 0.06 |
| sky's probe | 0.04 -> 0.04 | 0.03 -> 0.03 | 0.03 -> 0.03 |

On the Radeon graphics of a Ryzen 7 9800X3D (RDNA2, `OPENRTS_GPU=amd`,
captures at 1280x720, Low, the PC not idle), the video card's frame: Kuban's
wood by day 30.0 -> 22.4 ms (-25 %), Uspensk by day 40.0 -> 35.2 ms (-12 %),
Novokuznetsk at night 61.2 -> 44.6 ms (-27 %), the same pictures. Older Radeon
cards (GCN: RX 580) were not tried.

### Tried and left out

At night, High, 1440p: a shorter GTAO search gave 0.026 ms of a 4 ms frame, two
ways to read less in the GTAO blur 0.006 ms and nothing. The clouds (0.11 ms)
and the bloom (0.08 ms) are too small to gain 0.1 ms on. A lamp's shadow map is
already drawn every other frame while nothing moves, its casters culled by the
lamp's view.

The solid models' depth drawn first too, as the cut-outs': on the Radeon
graphics above -3 % at night, -1.6 % in the wood, nothing by day at Uspensk
(-0.4 %, within the spread). On the RTX 4070 Ti SUPER, the four edits in: -5 % at
Moskva at night, High, and at Novokuznetsk at night, Low, but +2 % there at
Medium and nothing by day.

## The RTS path's frame on the processor (2026-12-25)

A flight over Novokuznetsk at night (`--benchmark novokuznetsk-night
--fly-test 75`, a window of 1280 x 720, the RTS path, no limit; a Ryzen 7
9800X3D and an RTX 4070 Ti SUPER): the video card drew the frame in 0.62 ms,
the processor needed 1.38 ms for it. So every change here is the
processor's, and none of them touches the picture.

- **The draw groups are kept between frames** (`renderer/src/draw_groups.hpp`).
  A group is a primitive with its pipeline, its binding and its place in the
  pass; all its instances are one draw. Every frame made the groups anew and
  sorted them. Now a model remembers what it draws at each distance level
  and in each pass, its groups keep their numbers and their order, and a
  frame only counts the instances.
- **The world's still objects are sent once** (`ModelRenderer::set_still`,
  `viewer/src/still_objects.cpp`). Their matrices, normals and spheres were
  worked out and uploaded every frame. Now they stand in the instances'
  buffer from the moment the tile comes in, and a frame names those in view.
  Whether an object is in view is asked of four spheres at a time
  (`renderer/sphere_cull.hpp`), with the same answer to the bit as before.
  When a tile comes or goes the other tiles' objects are moved to their new
  places as they are (`renderer/still_runs.hpp`) and only the new tile's are
  worked out; when the scene's origin moves they are moved with it.
- **The terrain's patches** keep their spheres and bindings, and neighbours
  in the index buffer with the same binding are one draw.
- **Small things asked for every frame**: the monitors' modes (four times a
  second now), the gamepad (one question instead of four), the light of the
  air (when the sun or the eye has moved), the glass in front of a signal's
  lamp and the digits on the speed posts (once an object).

What the frame's stages took on the processor, microseconds (the median of a
frame, then of four or five runs of ten seconds):

| Stage | before | draw groups | + still objects | all four |
|---|---|---|---|---|
| `prepare` | 328 | 136 | 83 | 82 |
| `cull` | 234 | 229 | 165 | 155 |
| `encode` | 291 | 295 | 291 | 264 |
| `backgr` | 80 | 79 | 77 | 40 |
| `update` | 121 | 120 | 118 | 91 |
| `submit` | 104 | 104 | 105 | 102 |
| the rest | 139 | 137 | 131 | 118 |
| together | 1297 | 1100 | 970 | 852 |

Whether they go in was decided by a series with its rule written down first
(2026-12-26: both builds in turn, A B B A; six runs of ten seconds a side with
no limit, eight at the limit of 240, four in a cab at 1920 x 1080; a run during
which another program took over 5 s of the processor was made again, before any
number was seen). The medians, before -> all four:

| | no limit | limit 240 | the cab, no limit |
|---|---|---|---|
| frames a second | 746 -> 1074 | 240 -> 240 | 646 -> 672 |
| 1 % low | 513 -> 628 | 220 -> 220 | 355 -> 384 |
| p99, ms | 1.61 -> 1.27 | 4.43 -> 4.44 | 2.68 -> 2.43 |
| the processor's work, ms | 1.32 -> 0.89 | 1.36 -> 0.98 | 1.20 -> 0.99 |
| the video card, ms | 0.62 -> 0.62 | 1.07 -> 1.07 | 1.30 -> 1.24 |

In the cab the video card's work is the longer of the two, so the frame rate
gains little. With a limit the frame rate is the same and the processor sleeps
longer. A frame shorter than about a millisecond meets the window itself: it has
three images, the desktop's compositor holds some of them until the next
refresh, and now and then a frame waits for one (`wait`).

Three tests hold the parts that must not change: `openrts.draw_groups` (the
kept groups against a plain sort), `openrts.sphere_cull` (four at a time
against one by one) and `openrts.still_objects` (tiles coming and going in
every order, the list brought over against one made from nothing).
