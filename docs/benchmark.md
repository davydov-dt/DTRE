# The benchmark

The launcher's **Benchmark** tab measures how openRTS runs on the player's
computer and gives the result as a message to paste in Discord, or sends
it to the results' site, [bench.openrts.dev](#the-site), when the player
presses its button. Nothing is sent without that button.

There are three: the **benchmark** (the big button at the bottom: one flight
with the player's own settings), the **full benchmark** (its button under
the scene: the RTS renderer, then the new renderer at every preset, the same
settings on every computer, about 6 minutes) and the **A/B run** (its button
under that one: "High" with one thing changed each part, for finding where
a frame's time goes, about 8 minutes; [below](#the-ab-run)).

## What it does

1. **Run the benchmark** writes the scene's view (`benchmarks/scene.view` in
   the user data folder) and starts the game:

   ```
   openrts_viewer --window --view <scene.view> --root <RTS folder>
                  --benchmark <scene> <benchmarks/bench-YYYYMMDD-HHMMSS.txt>
                  --no-sound --no-vsync --fps-limit 0 [the Graphics tab's --msaa, --experimental, --hdr ...]
   ```

   The rest of the settings (the graphics API, the preset, the effects, the
   draw distance) are the player's own, as the game reads them anyway.
2. The game loads the scene. Once the loading is over, a 3 s warm-up lets
   the first frames' streaming and the video card's clocks settle; then the
   frames are measured for the scene's seconds, the result is written and
   the game closes itself. The screen's top says where it is (loading,
   warm-up, the seconds measured).
3. The launcher reads the result, adds it to the table of results (the
   newest first) and shows its message and its graph (each on its tab; on a
   wide window the description and the results are on the left, the chosen
   result on the right). **Copy for Discord**
   puts the message on the clipboard; **Discord: join the server** opens
   the invite; **Open the results folder** shows the files; **Open the
   graph's picture** opens the PNG to post beside the message; **Send to
   the site** puts the result on [bench.openrts.dev](#the-site).

A run can be left before its end: the game menu's Exit page (Esc) offers
only **Stop the benchmark** (back to the start menu) during a benchmark,
and closing the window does the same. The start menu stays open and says
"the run was stopped". A full or A/B run keeps the parts measured so far
(the part being measured is dropped): its files are written, marked
stopped (`interrupted = 1`, `planned = <parts>` in the text file,
`"interrupted": true, "planned": <parts>` in the JSON), the list shows
"(stopped, of 10)", the message says how many parts of how many; it is not
sent to the site. A run stopped in the A/B run's second start (the part
without MSAA) keeps the first start's parts, marked the same. An ordinary
benchmark, or a run stopped before its first part's end, writes nothing.
A game ended by force (its process killed) writes nothing either. The
frames are not held to 30 FPS behind another window
during a benchmark; the measure pauses while the window is out of focus
(below).

`--benchmark-seconds <s>` measures that many seconds instead of the scene's
(each part's in the full benchmark): short runs for checks. The launcher
passes it on when it was started with it.

### Other programs on the video card

A game, a video or a neural network on the same video card takes its time
from the measure. Before any benchmark starts (the buttons, `--benchmark`,
`--run-benchmark`) the other programs' load on the video card is read for
2 s (`viewer/src/gpu_busy.*`): on Windows the "GPU Engine" counters
(PDH), which every vendor's driver fills, per process and per engine; the
3D, compute and graphics engines count (not the copy and video ones), and
the others' load is the busiest engine's sum over the other processes.
The game itself, its launcher and their parents (three up: the launcher,
a terminal) and the desktop's compositor (`dwm.exe`) are not counted.
Above **10 %** on average (`OPENRTS_GPU_BUSY_THRESHOLD=<0-100>` for
checks) the launcher asks in plain words which programs load the video card
and how much («Видеокарта занята»: "Other programs are using the video card now:
game.exe 45 % (46 % of it in all over 2 s) …"), with
**Start anyway** and **Do not start**; a command-line run prints it and
refuses (exit code 13) unless `--benchmark-ignore-busy` is given (the
launcher passes it after its own check or the player's "start anyway").

Through the measure the load is read every second (each part on its own):
its mean, its most and the seconds above the threshold are kept in the
result (`foreign_gpu` in the JSON, `foreign_gpu_*` in the text file) with
the busiest programs' names. With 2 s or more above the threshold, or a
mean above it, the part is marked «Замер мог быть искажён посторонней
нагрузкой на видеокарту.» (a note, and " !" in the full and the A/B
messages' lines), the numbers said after it. **The programs' names stay on
this computer**: the upload drops `foreign_gpu` and sends only the numbers,
as an English note ("Other programs on the video card: 25 % on average,
60 % at most, 12 s of 40 above 10 %.") that the site shows in Russian
(`services/bench-site/src/i18n.js`; the site is to be deployed again for
it, the validator takes the note as it is).

### Vertical sync from the video card's settings (2026-12-23)

The benchmark asks for no vertical sync and no FPS limit (`--no-vsync
--fps-limit 0`), but the video card's settings win over the game: NVIDIA's
"Vertical sync: On", AMD's "Wait for vertical refresh: Always on", a
driver's frame cap. The FPS then stays at the monitor's refresh rate (or
half, a third of it). A part is marked when its mean FPS and its median
frame both sit at the refresh rate of the monitor the window was on, or a
whole part of it (0.9 to 1.02 of it: a variable refresh's cap is a little
below), while neither the processor nor the video card was busy for more
than 0.8 of the frame (`vsync_capped`, `benchmark_vsync_busy_share`); not
without the video card's timers. The mark: the note «FPS упёрся в частоту
монитора: в настройках видеокарты (NVIDIA, AMD) включена вертикальная
синхронизация или ограничение кадров. Для бенчмарка выключите их там.»
with «Монитор: 240 Гц.», « · упёрся в 240 Гц» on the part's line in the
full and the A/B messages, a warning under the result in the launcher
naming the parts. The refresh rate is kept as `refresh_hz` (the text
file, the JSON's computer) and sent with the note; the site shows the
note in Russian and the rate in the computer's card.

### The window out of focus

Windows may slow a program whose window is in the background (behind
another window, or minimised): 2026-12-20, about 160 FPS with the game's
window in front and 145 behind another, the game itself changing nothing
but reading the keys (with `--fps-background`). Every frame of the measure
keeps whether the window had the focus: `focused` (1 or 0) in the frames'
CSV, `behind_frames` (the frames' numbers) in the JSON's frames,
`behind_frames` (their count) beside `background_s` (their seconds) in the
text file. With 1 s or more out of focus the part is marked as with other
programs' load: the note «Часть замера окно было без фокуса: Windows может
замедлять фоновые окна.» with its numbers («Без фокуса 12 с из 40
(кадров: 1500).»), " !" on its line in the full and the A/B messages with
the footnote (one footnote naming both reasons when both are in the run),
and a warning under the result in the launcher. The upload has no field
of its own for it: its numbers go as an English note ("The window was out
of focus for 12 s of 40 (1500 frames).") that the site shows in Russian;
the part's seconds line on the site («Окно было за другим окном ...»,
from `background_s`) is left out when the note is there.

**The pause (2026-12-21).** A tester's result came with 81 s of the 90
behind another window and still gave its line for the channel. Now the
measure pauses while the window is out of focus (behind another window,
minimised): those frames are not measured, the camera holds where it is
and flies on when the window is back in front, the measure ends later by
as much. The screen's top says «Бенчмарк: пауза, пока окно без фокуса.
Вернитесь в окно игры — замер продолжится.» A pause takes at most a tenth
of the measure (9 s of 90, 4 s of a full run's 40 s part); its seconds are
kept as `paused_s` (the text file, the JSON's summary) and ` paused=<s>`
in the line for a program. Past that tenth the frames are measured out of
focus as before, and the result is **not for the channel**: its message is
only its heading, «Не для канала: окно было без фокуса 12 с из 90 с
замера, больше десятой части; такие числа не годятся для сравнения.» and
«Перезапустите замер и не переключайтесь на другие окна, пока он не
закончится.», with no numbers and no line for a program; the launcher
shows it as a warning, its **Copy for Discord** is off, it is not sent to
the site (the upload refuses it), the game's log and the screen's top say
so. In a full or A/B run one such part makes the whole run so. A result of
before the pause (no `paused_s`) keeps its mark as above.
(`BenchmarkRecorder::frame`, `focus_unfit`, `benchmark_pause_share`.)

openRTS's programs also ask Windows at their start never to throttle them
(below, "Windows' power throttling").

### Windows' power throttling

Every openRTS program (the start menu, the game, `openrts-server`,
`openrts-arm`, the DLL hosts) asks Windows at its start never to throttle
it (`platform/src/power_throttling.cpp`: `SetProcessInformation`,
`ProcessPowerThrottling`, the speed and the timers' resolution under the
program's control, neither throttled), and the log says so in one line:
«Энергосбережение Windows для этой программы отключено: и с окном в фоне
она работает на полной скорости.» Windows 10 takes the speed only (a line
says so), before Windows 10 1709 there is nothing to turn off (a line says
so too); the DLL hosts write no line (a host a train). Whether this closes
the gap above is for a run on the player's computer to show: the window's
focus marks say how long a part was out of focus.

### The graphics API on Intel's integrated graphics

A tester's laptop (Intel Core i5-10210U, Intel UHD Graphics, 8 GB of
memory) measured the same scene with the same settings on both APIs
(2026-12-21):

| API | FPS | video card a frame | processor a frame |
|---|---|---|---|
| Vulkan | 6.2 | 159 ms | 14.8 ms |
| DirectX 12 | 46.2 | 20.3 ms | 6.0 ms |

So the automatic graphics API (the settings' «Графический API» →
«Автоматически», the start menu's own) takes DirectX 12 before Vulkan on
Intel's integrated graphics: an adapter of vendor 0x8086 that the API
calls integrated (UHD, Iris Xe, the Arc graphics inside Core Ultra
processors). The game asks Vulkan for its adapter, and when it is such
one, makes no Vulkan device and tries DirectX 12 first; should that fail
(or give only Windows's software adapter), Vulkan after it, then OpenGL.
The log says «графика: встроенная графика Intel: DirectX 12 пробуется
раньше Vulkan (на ней он в разы быстрее)». Intel's discrete Arc cards keep
Vulkan first: nothing measured says otherwise. A graphics API chosen by
hand in the settings is left as it is
(`renderer::automatic_prefers_d3d12`, `create_wgpu_device`).

## The full benchmark

**Full benchmark: the old and the new renderer, every preset (about 6 min)**
starts the game once, with `--benchmark-full`, and measures six parts over
the same flight:

| part | renderer | preset |
|---|---|---|
| `rts` | RTS | the game's defaults |
| `new-low` | new | Low |
| `new-medium` | new | Medium |
| `new-high` | new | High |
| `new-ultra` | new | Ultra |
| `new-watt_burning` | new | Watt-burning |

- **One start, one loading.** The flight starts 45 s further on than the
  ordinary one's (375 m before the station, over a tile's edge after 15 s,
  then over the station), the game starts with the RTS renderer. The new
  renderer's resources (its models with every material map) are loaded at
  the start too, so the first switch to it does not load the scene again
  in the middle of the run; the RTS part's video memory then includes them
  (its result says so).
- **Each part** puts its settings in place, takes the camera and the clock
  back to the flight's start and holds them there while the switch's
  loading settles: at least 3 s, until nothing was uploaded, compiled or
  loaded for 2 s, at most 20 s (the result says when a part was cut there,
  "still loading after 20 s"). Then it measures **40 s** of the flight
  from the start. With the loading (about a minute on a fast computer) the
  whole run takes about 6 minutes: 6 × (40 s + the wait) + the loading.
- **The same on every computer**: the game's default settings with the
  part's preset, MSAA 4x, HDR (the new renderer's tone curve, not to an HDR
  display), no temporal AA, no TAAU, no DLSS, the screen supersampling as
  the defaults have it (off). The resolution is the player's window (or
  full screen) as it is: native, nothing upscaled; it is in the result. The
  textures load as the player's game loads them (their size limit and
  compression apply as they load, switching them would load everything
  again).
- **What a part could not use** is said in its result: no ray tracing on
  the video card (the Watt-burning preset's rays not drawn); OpenGL (the
  new renderer does not draw there: the RTS part alone).
- **The player's settings are not changed.** From the start
  (`--benchmark-full`) the game writes nothing to `viewer_state.ini`: what
  it remembers stays in memory for this run (viewer_state.hpp,
  `freeze_remembered`). The parts' switches, the window's place, anything
  the run touches: gone when it ends.
- The screen's top says the part, of how many, and what it measures
  ("Full benchmark, part 3 of 6: The new renderer, preset "Medium".
  Measuring, 12 of 40 s.").

The launcher shows a full result as a table (a row a part: FPS, 1% low, the
processor's and the video card's ms, the video memory, the costliest pass);
under it, on two tabs, the message and the graph of the part chosen in the
table.

## The A/B run

**A/B run on "High": one change a part (about 8 min)** is for finding where
a frame's time goes on this computer, not for comparing computers (the
label under the button says so; it is not sent to the site). It starts the
game with `--benchmark-ab` and measures the full benchmark's flight, the
same way (a wait until the loading settles, then the measure from the
flight's start; the player's settings never written), ten times:

| part | what changes from "High" | how |
|---|---|---|
| `high` | nothing: the baseline | the full benchmark's "High" part (MSAA 4x, HDR, no TAA or DLSS) |
| `no-grass` | no grass | the setting |
| `flat-pixels` | a simple pixel shader | the models', the ground's and the grass's pixels are their base colour (the texture times the material's colour) after the alpha test: no light, no normal or ORM maps, no shadow maps or occlusion read (the material view "base colour"; the ground and the grass got the same early return for it). The pixels' work without the shading |
| `no-textures` | no texturing | every texture of the models and the ground read at its smallest mip (a LOD bias of 15: 1 x 1 for most): the same shaders and draws, almost no texture memory read. The cut-outs' (trees', fences') alpha comes from that mip as well, so their edges change; the result says so |
| `no-shadows` | no shadows | the sun's, the cab's, the lamps' and the clouds' shadows off |
| `no-prepass` | no depth pre-pass | the camera's depth pass not drawn, and with it the ambient occlusion made from it (the bloom's lamps are not drawn into its sources either) |
| `720p`, `1080p`, `1440p` | a fixed render size | the scene drawn at that many lines (the window's shape: 1280x720, 1920x1080, 2560x1440 for a 16:9 window) whatever the window's size, the tone pass stretching it to the window (each pixel the nearest one's); no texture LOD bias for it. The result's size is the one drawn |
| `no-msaa` | no MSAA | MSAA is fixed when the pipelines are made: this part is measured in a second start (`--benchmark-ab-msaa`), which the game starts itself after the first nine and waits for; it adds its part to the same files |

Each part's measure is **30 s** (`--benchmark-seconds` for checks); with the
two loadings and a **warm-up lap** in each start (the flight once, its
result not kept: through the first lap the flight's far models are still
being made, about 100 draws fewer, and that part came out up to 20 %
faster than the same settings later) the run takes about 9 minutes on a
fast computer (the button says the time). `--benchmark-ab-height <lines>`
(the launcher passes it on) draws every part at that height (the size
parts at their own): the A/B run at 1440p is `--run-benchmark ab
--benchmark-ab-height 1440`. Its file is `bench-YYYYMMDD-HHMMSS-ab.txt`, `kind = ab`.
In the window the parts and the frozen state work as in the full one; the
three changes the settings do not hold (the texture bias, the pre-pass, the
render size) are set for their part alone
(`include/openrts/renderer/benchmark_overrides.hpp`) and off for the next.

The launcher shows an A/B result as a table: a row a part with its FPS,
frame ms and its difference from the baseline (ms and %), the processor's
ms, the video card's ms and its difference, the main pass, a column for
each of the main pass's groups (the baseline's costliest first) and the
draws; wider than the column, it scrolls sideways. Under it the message and
the chosen part's graph as for the full one. The site's part says why the
A/B run is not sent ("An A/B run is not sent to the site: ..."); the upload
refuses one (`benchmark_upload_json`), and `--upload-benchmark` does not
send the newest result when it is one. The same for a run stopped before
its end.

**An example** (the developer's PC: Ryzen 7 9800X3D, RTX 4070 Ti SUPER,
Vulkan, a 1280x720 window, 10 s parts, 2026-12-20, before the warm-up lap:
its baseline is a few per cent too fast; the main pass and its
groups in ms a frame, "the rest" the sky, the start and end, the
transparent ones and the lines together):

| part | FPS | frame ms (vs High) | video card ms (vs High) | main pass | cut-out models | terrain | grass | opaque models | the rest |
|---|---|---|---|---|---|---|---|---|---|
| High, the baseline | 318 | 3.15 | 2.95 | 1.77 | 1.07 | 0.25 | 0.22 | 0.17 | 0.07 |
| no grass | 340 | 2.94 (-7 %) | 2.72 (-8 %) | 1.54 | 1.05 | 0.27 | - | 0.17 | 0.05 |
| simple pixel shader | 427 | 2.34 (-26 %) | 1.55 (-47 %) | 0.66 | 0.39 | 0.08 | 0.10 | 0.05 | 0.03 |
| no texturing | 348 | 2.87 (-9 %) | 2.65 (-10 %) | 1.46 | 0.79 | 0.23 | 0.21 | 0.15 | 0.07 |
| no shadows | 437 | 2.29 (-27 %) | 2.06 (-30 %) | 1.27 | 0.75 | 0.15 | 0.18 | 0.12 | 0.05 |
| no depth pre-pass | 366 | 2.73 (-13 %) | 2.54 (-14 %) | 1.75 | 0.97 | 0.25 | 0.27 | 0.15 | 0.10 |
| 720p (1280x720) | 326 | 3.07 (-2 %) | 2.85 (-3 %) | 1.72 | 1.03 | 0.24 | 0.21 | 0.16 | 0.07 |
| 1080p (1920x1080) | 226 | 4.42 (+41 %) | 4.22 (+43 %) | 2.78 | 1.69 | 0.43 | 0.28 | 0.28 | 0.11 |
| 1440p (2560x1440) | 163 | 6.14 (+95 %) | 5.92 (+101 %) | 4.09 | 2.49 | 0.64 | 0.38 | 0.38 | 0.19 |
| no MSAA | 369 | 2.71 (-14 %) | 2.46 (-16 %) | 1.31 | 0.81 | 0.19 | 0.13 | 0.15 | 0.03 |

The main pass at 720p is mostly the cut-out models' (the alpha-tested
ones: on Uspensk most of the scenery) pixels: about 60 % of it, and of
that most is the lighting, the shadows' reads and the maps (the simple
pixel shader takes it from 1.07 to 0.39 ms). Its time grows less than its
pixels: about 0.9 ms of it does not depend on the size (the vertices, the
draws), about 0.85 ms more a million pixels. The same split on "Low"
(the full benchmark, the same window): 1.29 ms, of it the cut-out models
0.87, the terrain 0.20, the opaque models 0.13, the grass 0.04.

The split itself costs nothing seen: the full benchmark with
`OPENRTS_GPU_SPLIT=off` measured each preset's main pass within 3 % of the
split one's, the split's a little lower (its order puts the opaque models
before the cut-outs).

## The cut-outs' study

A research run, no default changed: `openrts_game --run-benchmark ab-study
[--benchmark-ab-height 1440]` (the viewer's `--benchmark-ab-study`; no
button, no second start, not sent to the site) measures the A/B run's
flight as the A/B run does, with the warm-up lap, seven parts:

| part | what changes from "High" |
|---|---|
| `high` | nothing |
| `cutouts-opaque` | the cut-outs that never cut drawn as opaque: no alpha test, no discard, no alpha-to-coverage |
| `early-alpha` | the alpha test right after the texture's first read, before the relief (height maps), the snow and the mask layers (the test after them then keeps all it sees) |
| `cutout-prepass` | the scenery's cut-outs' depth drawn first in the main pass by a depth-only shader with the same alpha test (its alpha-to-coverage under MSAA, the stochastic one under TAA), then the same cut-outs shaded with the depth test EQUAL, no depth write, no alpha test |
| `no-gtao` | the ambient occlusion off (the depth pre-pass still drawn for the bloom's sources and the light shafts) |
| `no-gtao-no-prepass` | the ambient occlusion and the depth pre-pass off |
| `high-again` | nothing: the baseline again at the end, the drift over the run |

The study's pipelines are made only for it (`model_renderer.cpp`:
`StudyPipeline`; `renderer/shaders/model/experimental.wgsl`:
`early_alpha_test`, `fs_prepass`), its switches in
`include/openrts/renderer/benchmark_overrides.hpp`. It also counts the
fragments the main pass shades, by group (Vulkan's pipeline statistics,
`WGPUNativeFeature_PipelineStatisticsQuery`, asked for only in this run;
a begin and an end at each of the split's marks), divided by the pixels
drawn: `fragments` in the JSON (local, not in the upload) and a
`benchmark: <part>: fragments shaded per pixel` line. Under MSAA a fragment
is a pixel's shading (not a sample's). A texture "never cuts" when every
texel's alpha is at least 1.25 times the cut-off (the alpha-to-coverage's
edge whole too; a mip's texels are means, no lower), the draw has no
material of its own and its far levels are not lowered (`mip_cut`); the
run prints how many cut-outs were drawn in a frame and how many never cut.
`OPENRTS_CUTOUT_STUDY=opaque|early|prepass` turns one experiment on for a
whole viewer run (for captures; `count` only counts, a `perf cut-outs`
line every 10 s).

**Measured** (the developer's PC as above, MSAA 4x, HDR, High, no TAA or
DLSS, 20 s parts, 2026-12-20; the differences against `high-again`; "cut-
outs" is the main pass's cut-out group, with the depth-first part its
depth and its shading):

1280x720:

| part | FPS | frame ms | video card ms | main pass | cut-outs ms | cut-outs' fragments / pixel |
|---|---|---|---|---|---|---|
| High (end) | 325 | 3.08 | 2.87 | 1.76 | 1.03 | 3.01 |
| never-cut as opaque | 316 | 3.16 (+3 %) | 2.95 (+3 %) | 1.83 | 1.05 | 3.02 |
| alpha test first | 321 | 3.12 (+1 %) | 2.91 (+1 %) | 1.78 | 1.05 | 3.01 |
| cut-outs' depth first | 405 | 2.47 (-20 %) | 2.20 (-23 %) | 1.09 | 0.10 + 0.31 | 3.05 + 0.45 |
| no GTAO | 345 | 2.90 (-6 %) | 2.70 (-6 %) | 1.75 | 1.03 | 3.01 |
| no GTAO, no pre-pass | 368 | 2.72 (-12 %) | 2.52 (-12 %) | 1.76 | 1.01 | 3.00 |

2560x1440:

| part | FPS | frame ms | video card ms | main pass | cut-outs ms | cut-outs' fragments / pixel |
|---|---|---|---|---|---|---|
| High (end) | 159 | 6.29 | 6.07 | 4.27 | 2.54 | 2.69 |
| never-cut as opaque | 159 | 6.29 (0 %) | 6.08 (0 %) | 4.26 | 2.54 | 2.69 |
| alpha test first | 160 | 6.24 (-1 %) | 5.97 (-2 %) | 4.21 | 2.55 | 2.69 |
| cut-outs' depth first | 213 | 4.70 (-25 %) | 4.46 (-27 %) | 2.68 | 0.22 + 0.81 | 2.71 + 0.41 |
| no GTAO | 178 | 5.62 (-11 %) | 5.33 (-12 %) | 4.22 | 2.56 | 2.69 |
| no GTAO, no pre-pass | 186 | 5.39 (-14 %) | 5.20 (-14 %) | 4.27 | 2.61 | 2.69 |

(These two runs had no warm-up lap yet; their first part, not shown, was
up to 20 % faster with the same fragments, as above. A third run at 720p
with it: `high` and `high-again` 3.38 and 3.51 ms of the video card, the
depth-first part again -23 %, the others within ±3 %; a browser drew
lightly then, all its numbers about 15 % higher.)

What it shows:

- **Overdraw.** The main pass shades 4.6 fragments a pixel at 720p (4.2 at
  1440p): the cut-outs 3.0 (2.7), the terrain 0.71, the sky 0.39, the
  opaque models 0.39, the grass 0.15. Of the cut-outs' 3.0 only 0.45 are
  seen (what the EQUAL pass shades): about 85 % of their full shading is
  thrown away, by their alpha test or by a cut-out drawn over them later.
- **Early-Z with discard.** The depth test still rejects early what lies
  behind written depth, but a cut-out's own depth is written only after its
  shader (discard, alpha-to-coverage), and the cut-outs are drawn in the
  pipelines' and models' order, not by distance: most of their fragments
  pass. Drawing their depth first with a depth-only shader (3.05 fragments
  a pixel, 0.10 ms at 720p, 0.22 at 1440p) and then shading only what is
  seen saves 0.63 ms (720p) and 1.52 ms (1440p) of the cut-outs' 1.03 and
  2.54: the video card's frame -23 % and -27 %, 405 instead of 325 FPS and
  213 instead of 159. The picture is the same: a capture of the scene with
  it differs from one without as much as two captures without it differ
  from each other (2.6 % and 2.5 % of the pixels by more than 8 of 255,
  the grass swaying), no holes where the two depths could round apart.
- **Discard where it is not needed.** On Uspensk 295 of 3894 cut-out draws
  made (8 %) never cut, 85 of the 922 drawn in a frame (157 of 1781
  instances, 9 %); on Kuban 101 of 871 made (12 %), 24 of the 70 drawn
  in the start's view (100 of 234 instances); on Novokuznetsk 831 of 4157
  made (20 %), 170 of 645 drawn (248 of 1676 instances). Drawing them as
  opaque gave nothing measurable on Uspensk (0 to +3 %, within the runs'
  noise): too few, and still drawn in the cut-outs' order.
- **The alpha test's place.** The fragment shader already does it before
  the lighting (the shadows' reads, the lamps, PBR); only the first read's
  derivatives, the relief, the snow and the mask layers come before it.
  Moving it right after the first read gave nothing measurable (-2 to
  +1 %).
- **The depth pre-pass with GTAO off.** It still feeds the bloom's sources
  and the light shafts; without it the video card's frame is 0.18 ms
  (720p, -6.5 %) and 0.13 ms (1440p, -2.5 %) shorter. GTAO itself (its
  pass and its blur) costs 0.16 ms at 720p and 0.63 ms at 1440p.

**Recommendation.** Make the cut-outs' depth first a renderer option for
the scenery's cut-outs (and later the trains' and the forests'), on by
default after a check on more routes, the three graphics APIs and
TAA/DLSS (its depth and its shading must round alike: `@invariant` on the
clip position in both pipelines would make that certain). It is the one
change here that saves much: a quarter of the video card's frame on this
scene, more at higher resolutions. Leave the never-cut detection and the
early alpha test out (nothing measurable). With GTAO off the depth
pre-pass costs 2.5-6.5 % for the bloom's sources and the light shafts;
whether they could do without it was not measured. Not tried either:
drawing the cut-outs front to back (they go by pipeline and buffers now).

**Done** (2026-12-23). The cut-outs' depth first is the new renderer's
way, on (`renderer::cutout_depth_first`): every opaque alpha-tested model
the models' renderer draws (the scenery's, the trains'; not the cab's, not
the blended ones; the grass apart) has its depth drawn first in the main
pass (`fs_prepass`, its own group in the split: "the cut-outs' depth
first"), then its shading with the depth EQUAL. Its pipelines are made
with the others at the start. The clip position is `@invariant` in the
models' vertex stage. The shading after the depth is a cut-out's for the
light (`cut_before`: `alpha_test` kept, nothing discarded): as a plain
opaque one, as the study's EQUAL pass had it, foliage was lit as a wall
(`lit_as_opaque`: its crown darker; 3 % of a capture's pixels by more than
8 of 255). Now a capture with it and one without differ by at most 10 of
255 on Vulkan and 7 on Direct3D 12, in the clouds alone.
`OPENRTS_CUTOUT_DEPTH_FIRST=off` draws them as before for a whole run; the
study's parts measure without it but in its own part. The full benchmark,
10 s parts, 2560x1440, the developer's PC (RTX 4070 Ti SUPER), before and
after:

| part | FPS before | FPS after | cut-outs ms before | after (shading + depth) |
|---|---|---|---|---|
| Low | 204 | 285 (+40 %) | 2.44 | 0.81 + 0.25 |
| Medium | 169 | 224 (+32 %) | 2.62 | 0.82 + 0.24 |
| High | 154 | 201 (+30 %) | 2.63 | 0.86 + 0.22 |
| Ultra | 130 | 167 (+28 %) | 2.89 | 0.90 + 0.24 |
| Watt-burning | 65 | 76 (+17 %) | 3.47 | 1.09 + 0.23 |

## The cab (2026-12-24)

Players: on a Radeon RX 580 (Vulkan, MSAA 4x, HDR) the main pass took
53-65 ms in the ЧС4з's cab against 8.5-10.7 ms outside (15-20 FPS against
50-70); the RTS renderer has nothing of the kind there. Measured on the
developer's PC (RTX 4070 Ti SUPER, and the Radeon graphics of its Ryzen 7
9800X3D by `OPENRTS_GPU=amd`) with the players' settings (their preset
code), noon, Test_Route, the ЧС4з's cab against `--spawn car`: the video
card's frame, the median of `--frame-log` over a capture's last 11 s, the
shaders changed through `--shader-dir`. On the RTX the same run gives
5.5-7.3 ms from one start to the next (two levels): a difference smaller
than that is not shown by one start.

| | RTX 4070 Ti SUPER, 5120x1400 | Radeon graphics (RDNA2), 1280x720 |
|---|---|---|
| outside | 5.2 ms (main pass 2.7) | 69-78 ms |
| the cab | 5.9-7.3 ms (main pass 3.4-4.8) | 93-98 ms |
| the cab unlit (its texture alone) | 5.5 ms (main pass 2.9) | 65 ms |
| the cab, MSAA 1x | 5.2 ms (main pass 2.7) | 82 ms |
| the cab without ray queries (`OPENRTS_NO_RAY_QUERY=1`) | - | 72.5-76 ms |
| the cab, the rays' nine pixels read where wanted (below) | 5.5-6.3 ms (main pass 3.0-3.7) | 73.5-75.4 ms |
| the cab, hidden fragments not lit (its depth first imitated), rays on | 9.0 ms against 9.5 | 130.5 ms against 154 |

- The cab's lighting is the difference: with the cab unlit its frame is
  about the outside's.
- The rays' nine pixels: where the video card has ray queries, the models'
  shader read the ray mask's nine pixels round the fragment once and kept
  them for the sun and every lamp (a private array), through all the
  lighting and with the rays off too. The clustered lamps' loop alone
  taken out (no lamp in it) gave the same as no ray queries (74.7-75.7
  ms); the cab's own lamps' loop taken out, nothing.
- The cab is drawn last, over the world already lit, with nothing of its
  own in the depth: the world behind it and its own hidden layers were lit
  in full. Imitated by a fragment behind the camera pre-pass's depth
  returning at once (the cab's, or before a surface nearer than 6 m),
  which still draws it: -0.43 ms of the RTX's main pass, -15 % of the
  Radeon graphics' frame.

Done:

- **The cab's depth first** (`renderer::cab_depth_first`, on):
  `ModelRenderer::render_cab_depth` draws the depth of the cab's opaque
  primitives (`fs_prepass` without the alpha test) and of its alpha-tested
  ones (with it, as the cut-outs' depth first) at the main pass's start,
  before the sky and the ground. The cab's alpha-tested primitives are then
  shaded with the depth EQUAL (no alpha test), its opaque ones with their
  own pipelines (the depth test leaves the hidden ones out), its blended
  ones (glass) after them as before. The final depth is the same, so is
  the picture. In the split it is the cab's group.
  `OPENRTS_CAB_DEPTH_FIRST=off` draws the cab as before for a whole run.
- **The rays' nine pixels read where wanted** (`common/ray_shadow.wgsl`,
  `effects_ray_around_at`): the same texels, the same picture; the Radeon
  graphics' cab frame -22 ms (-23 %), as without ray queries; on the RTX
  within its spread.

Not reproduced: the RX 580's five times. It has no ray queries (its log),
so the nine pixels were not its trouble, and the Radeon graphics without
them drew the cab 5-10 % slower than outside. Left open: GCN's register
file (wave64, 256 registers a lane, the heaviest shader over most of the
screen in a cab), its alpha-to-coverage with MSAA (the cab's 56
alpha-tested materials, now shaded with the depth EQUAL), the resolution.

### The RX 580 again: v0.75.1 and v0.78.0 (2026-12-25)

A tester ran the same cab on an RX 580 (1920x1080, Vulkan, MSAA 4x, the
settings low) by two versions: the main pass 11.0-12.1 ms and 72 FPS in
v0.75.1, 26.3-29.0 ms and 32 FPS in v0.78.0, with the cab's depth already
drawn first. The developer's cards do not show it (below). So each version's
models' shader was compiled for that card by its own driver (26.12.1, the
tester's), and a group of 64 pixels of the cab followed through its machine
code with a real frame's data (how: [what a pixel pays
for](shaders.md#what-a-pixel-pays-for-2026-12-25)):

| the cab's opaque primitives | registers of a pixel | of a vertex | together, of 256 | instructions in the code | run by the group |
|---|---|---|---|---|---|
| v0.75.1 | 140 | 88 | 228 | 5587 | 2044 |
| v0.76.0, v0.76.1 | 168 | 88 | 256 | 6191 | 2128 |
| v0.77.0, v0.78.0 | 168 | 92 | 260 | 6191 | 2128 |
| now, the whole shader | 128 | 92 | 220 | 6154 | 2101 |
| now, the short shader | 128 | 92 | 220 | 4532 | 1825 |

- By itself the table does not explain 2.4 times. The group runs 4 % more
  instructions, and by the pixels' registers alone a unit of the card takes
  one group of them at a time in both versions.
- What grew is what a pixel holds while it runs: 25 registers more, 28 as
  the card gives them, by fours. All of them are v0.76.0's, for the
  materials' mask layers and the second UV set. No primitive of the cab has
  either; without both the shader takes 140 again. v0.77.0 added 4 to the
  vertices (`@invariant` on their position).
- One limit was crossed: the pixels' and the vertices' registers together. A
  unit has 256 a lane for both, and the vertices run ahead and wait for the
  pixels before them, their registers held: AMD's open driver lets 28 groups
  of them (or 32) wait on the 36 units of each quarter of the card. Beside
  one waiting group v0.75.1's pixels still fitted, v0.77.0's do not. If the
  vertices wait one group to a unit, the pixels are left 8 units where they
  had all 36; if two to a unit, 22 in both versions.
- So with 28 waiting the calculation gives any loss from none to 4.5 times.
  The tester's 2.4 times lie within it, and so do the 4 or so that a drawn
  pixel lost: the cab's depth drawn first had already made the cab 1.8 times
  faster (14 FPS in v0.77.0, 24-26 in v0.78.0 at the tester's usual
  settings). That is no proof: how the groups lie on that card is not seen
  from here.
- The code's size is not it: the ground's shader has 35 KB of code, the
  models' 30, takes 120 registers beside 24 of its vertices, and is quick on
  the same card.

Done:

- **The short shader** (`renderer::plain_shaders`, on): a primitive without
  openRTS's material maps, a portal or a script mod's colours is drawn by
  pipelines whose shader has none of their code. The same picture (the test
  `openrts.plain_shader`).
- **The whole shader** takes less too (128 registers, the glass 143): the
  emission map read before the light, the mask's layers read from the
  buffer.

Either way a group of pixels fits beside a waiting one of vertices again, as
in v0.75.1, and where none waits a unit runs two of them instead of one (the
whole shader's glass still one). On the RX 580 itself it is not measured
yet. v0.76.1 there would show whether the calculation holds: its opaque
pixels and their vertices take 256 exactly, so it should be nearly as quick
as v0.75.1. If it is as slow as v0.78.0, the cause is another one.

The developer's cards show no such loss. The same cab with the same
settings, the whole frame on the card, ms (the versions in turn, two to four
runs of each; a run's median over its last 5 s, the lowest and the highest):

| | v0.75.1 | v0.78.0 | now, the whole shader | now, the short shader |
|---|---|---|---|---|
| integrated Radeon (RDNA 2), 1280x720 | 30.2-36.5 | 21.1-22.4 | - | 17.3-17.7 |
| RTX 4070 Ti SUPER, 5120x1421 | 4.6 | 2.6-2.8 | 2.2-2.6 | 2.0-2.4 |

On both v0.78.0 is quicker than v0.75.1, with the cab's depth drawn first.
On the Radeon the short shader takes another fifth off. On the RTX the
spread is larger than the difference between v0.78.0 and the new shaders:
inside one run the frame goes from 2.1 to 2.9 ms, and the fastest tenth of
the frames is at 2.1 ms by all three. No gain is claimed there.

## The scene

| key | route | what |
|---|---|---|
| `uspensk-flight` | `Uspensk_RTS` | the free camera 7 m over the line at 25 m/s (90 km/h) along the station's straight from 1.5 km before it, 90 s: over a tile's edge after about a minute; noon, summer, clear |
| `novokuznetsk-night` | `Novokuznetsk` | a big station at night (2026-12-21): the free camera 15 m over the platforms of Novokuznetsk-Passazhirsky at 10 m/s (36 km/h) along the station, from 100 m before its platforms over nearly all of their 950 m and a tile's corner, 90 s; 22:00, winter, clear: its lamps lit, many tracks and buildings. The full benchmark's parts start 30 s further on, over its busiest, best lit 400 m |

Uspensk is the optimisation bench's run (docs/profiling.md, "the bench in
motion"), cut to 90 s. A scene is a row of the table in
`viewer/src/benchmark.cpp`: the route, the camera's tile, eye and target,
the time, season and weather, the speed, the seconds, the full
benchmark's start (seconds of flight further on) and the launcher's line
on it. The launcher's Benchmark tab chooses the scene (for every kind of
run); `openrts_game --run-benchmark normal --benchmark-scene
novokuznetsk-night` runs it from the command line. A scene whose route is
not in the RTS folder is shown "(no route ...)" and cannot be run.

**The route's version.** Routes are updated (a station rebuilt changes the
numbers), so a result says which version of the route it measured:
`route_version`, 12 hex digits of a hash of the route's `.trk` and `.tdb`
files as the game reads them (a mod's over the folder's) and its `WORLD`
files' names and sizes (`route_version_of`; reading them takes a moment at
the measure's end, not in it). It is in the text file, the JSON's root, the
game's log («бенчмарк: маршрут Novokuznetsk, версия a96655dfb4fe») and the
line for a program (` route=<version>`); not on the site (it compares by
the scene). Two results of one scene compare only with the same version.

## The files

In `benchmarks/` in the user data folder, beside each other:

| file | what |
|---|---|
| `bench-YYYYMMDD-HHMMSS.txt` | the summary, `key = value` (below); the launcher's table reads these |
| `bench-YYYYMMDD-HHMMSS.json` | everything: the computer, the settings, the summary, the passes, the draws, the loading and every frame (`openrts-bench/2`) |
| `bench-YYYYMMDD-HHMMSS-frames.csv` | every frame: `segment,frame,t_s,frame_ms,cpu_ms,gpu_ms,draws,dispatches,loading,focused` (`gpu_ms` blank: not read that frame; `loading` 1: an upload or a compile in it; `focused` 0: the window out of focus) |
| `bench-YYYYMMDD-HHMMSS-graph.png` | the frame times as a graph, 1200 px wide, a graph a part, for posting |

The full benchmark's are `bench-YYYYMMDD-HHMMSS-full.*`. Its text file has
`kind = full`, `measure_s`, the computer's keys once, `segments = 6`, then
each part's keys after `s1.`, `s2.` ... (`s3.fps = 143.20`). A result sent
to the site has `site`, `site_id` and `site_url` at the end of its text
file; the key that deletes it is kept apart ([the site](#the-site)).

The JSON:

```
{"format": "openrts-bench/2", "kind": "normal" | "full", "scene", "version", "date", "route_version", "measure_s",
 "computer": {"cpu", "processors", "ram_mb", "os", "gpu", "api", "driver", "vram_mb", "vram_budget_mb",
              "integrated", "shared_mb", "power", "refresh_hz",
              "cpu_vendor", "cpu_family", "cpu_model", "cpu_stepping", "gpu_vendor_id", "gpu_device_id"},
 "segments": [{"segment",
   "settings": {"width", "height", "window", "renderer", "preset", "aa", "hdr", "grass", "draw_distance"},
   "settle": {"seconds", "timed_out"}, "notes": [...],
   "summary": {"frames", "seconds", "fps", "low1", "low01", "p50_ms", "p95_ms", "p99_ms", "worst_ms",
               "cpu_ms", "update_ms", "wait_ms", "gpu_ms", "load_s", "background_s", "paused_s",
               "peak_commit_mb", "peak_working_set_mb", "vram_peak_mb"},
   "gpu_timers", "passes": [{"name", "key", "mean_ms", "p95_ms"}],
   "draws": {"draws", "draws_max", "dispatches", "dispatches_max"},
   "loading": {"textures", "texture_bytes", "models", "model_bytes", "pipelines", "shaders",
               "compile_ms", "compile_longest_ms", "frames"},
   "frames": {"frame_ms": [...], "cpu_ms": [...], "gpu_ms": [... null: not read],
              "draws": [...], "dispatches": [...], "loading_frames": [frame numbers],
              "behind_frames": [frame numbers: the window out of focus]}}]}
```

The ordinary benchmark's has one segment (`"segment": ""`). A later format
changes the number; a reader takes the formats it knows. `route_version`,
`integrated` with `shared_mb`, `power` and `paused_s` (2026-12-21) are
there only when known (`integrated` on an integrated card, `power` on a
laptop, `paused_s` after a pause); a reader takes them as absent before.
So are `refresh_hz` and the processor's and the card's ids (2026-12-23).

## What is measured

| key in the file | what |
|---|---|
| `fps` | the frames over their time |
| `low1`, `low01` | "1% low", "0.1% low": the FPS of the slowest 1% and 0.1% of the frames (their mean time) |
| `p50_ms`, `p95_ms`, `p99_ms`, `worst_ms` | the frame time's median, 95th and 99th percentiles (nearest rank), the longest frame |
| `cpu_ms` | the CPU's frame, mean: the frame's stages but the wait for the window's image |
| `update_ms` | of it the scene's update |
| `wait_ms` | the wait for the window's image (the video card behind) |
| `gpu_ms` | the GPU's frame from its timers, 0 where they are off (OpenGL by default) |
| `load_s` | from the game's start to the loading's end |
| `background_s` | of the measure, the window not in front (measured: past the pause's tenth) |
| `paused_s` | the measure paused with the window out of focus, not measured (2026-12-21) |
| `behind_frames` | the measured frames with the window out of focus (behind another, minimised) |
| `peak_commit_mb`, `peak_working_set_mb` | the process's peak commit (its private memory) and working set, since its start |
| `vram_peak_mb`, `vram_mb`, `vram_budget_mb` | the video memory in use at most (during the measure), the card's own, Windows's budget for the game (DXGI; 0 where not known) |
| `gpu_timers` | 1: the video card's timers ran (the passes below); 0: none (OpenGL, a card without timestamp queries) |
| `passes` | each pass's video card time: `name:mean_ms:p95_ms; ...`, the costliest first (renderer::GpuPassTimer; the mean over the frames its timers were read in, 0 in a frame the pass was not drawn in; P95 by the nearest rank) |
| `draws`, `draws_max` | draw calls a frame: the mean, the most |
| `dispatches`, `dispatches_max` | compute dispatches a frame |
| `loaded_textures`, `loaded_texture_mb`, `loaded_models`, `loaded_model_mb` | the textures and models uploaded to the video card during the measure |
| `compiled_pipelines`, `compiled_shaders`, `compile_ms`, `compile_longest_ms` | the pipelines and shader modules made during the measure, their time and the longest |
| `loading_frames` | the measured frames with an upload or a compile in them |
| `settle_s`, `settle_timed_out` | (full) the part's wait before its measure, and whether it was cut at 20 s |
| `notes` | (full) what the part could not use, `; ` between |

And the computer and the settings: `cpu` (the processor's own name, its
CPUID brand string; Windows's name for it where it has none),
`cpu_vendor`, `cpu_family`, `cpu_model`, `cpu_stepping` (CPUID's, the
family and model with their extended fields added as Intel's and AMD's
manuals reckon them: "AuthenticAMD", 25, 33, 2), `gpu_vendor_id` and
`gpu_device_id` (the card's PCI ids: 0x10DE NVIDIA, 0x1002 AMD, 0x8086
Intel), `refresh_hz` (the monitor's: [above](#vertical-sync-from-the-video-cards-settings-2026-12-23)),
`processors` (the logical ones the
game may use), `ram_mb`, `os`, `gpu`, `api`, `driver` (as the graphics API
gives it where that holds a number, as NVIDIA's Vulkan "616.56"; else
Windows's version of the driver, DXGI's user-mode driver version as
"31.0.101.5186": Intel's Vulkan says only "Intel driver", Direct3D 12
nothing), `gpu_integrated` and `shared_mb` (an integrated card, and the
computer's memory it may use: DXGI's `SharedSystemMemory`; its own memory,
`vram_mb`, is a mere 128 MB or so), `power` (a laptop's: `ac` plugged in,
`battery`; none on a desktop: Windows's `GetSystemPowerStatus`), `width`, `height`, `window`, `renderer` (`rts`, `new`), `preset`
(`low` ... `watt_burning`, `custom`), `aa` (`msaa-4`, `taa`, `taau-67`,
`dlaa`, `dlss-quality` ...), `hdr`, `grass`, `draw_distance`; `format` (2;
the results of 0.74 are 1, read as before), `kind` (`normal`, `full`),
`segment` (the full benchmark's part).

**The main pass by its groups.** In a benchmark (every kind) the main pass
is also timed by what it draws, as passes of their own named
`main pass - <group>`:

| group | what |
|---|---|
| `sky` | the sky (RTS's sky dome and satellites, the native sky, the lightning) |
| `terrain` | the ground's tiles |
| `grass` | the grass |
| `opaque models` | the models without an alpha test (buildings, track, platforms ...) |
| `cut-out models (trees, fences)` | the models with an alpha test (the trees, fences, wires' supports) |
| `forests` | the forest objects' trees |
| `trains` | the trains' cars (the player's train and the others) |
| `water` | the water layers |
| `signals' lamps, track lines` | the signals' lamps, the track's and the wires' lines, the occlusion probe |
| `transparent (glass, smoke, rain)` | the blended models (glass), the smoke, snow dust, precipitation, glows |
| `the cab and its screens` | the cab, drawn last (its depth first at the pass's start, [the cab](#the-cab-2026-12-24)), its screens and digits |
| `the cut-outs' depth first` | the cut-out models' depth, drawn before the first of them is shaded ([the cut-outs' study](#the-cut-outs-study)) |
| `start and end (clear, MSAA resolve)` | the pass's start to its first group and its last group to its end (the clears, the MSAA resolve, the menu's panels without HDR) |

It works by timestamps written inside the pass where a group starts
(renderer::GpuPassTimer `begin_groups`/`mark`/`end_groups`; the models'
batches are sorted by their group first while the split is on, so each
group's draws are together and a group starts once or a few times). A
group's time is from its first mark to the next group's: the video card
runs draws overlapping, so a group's time is what was finished between the
two marks, near but not exactly its own cost; the groups sum to the main
pass. The split needs wgpu's `TimestampQueryInsidePasses`: **Vulkan and
Direct3D 12** have it; **OpenGL** has no timers by default and Metal on
Apple's GPUs has no timestamps inside a pass: there the main pass is not
split and the result says "The video card cannot time inside a pass here:
the main pass is not split into its groups." Outside a benchmark nothing
is written inside the pass (the panel's GPU passes as before).

The groups are in the `passes` of the files with the rest (the text, the
JSON; the site's upload keeps them as passes: at most 45 a part, its limit
is 64). They are left out of the costliest passes (the messages, the full
table); the ordinary message has a line with the main pass's five
costliest groups ("Of the main pass, ms: terrain 0.62 · opaque models
0.41 ...") and its last line `main=terrain:0.62,...`.

How they are counted (renderer/gpu_work.hpp): the draws and dispatches where
the renderer encodes them (`include/openrts/renderer/gpu_work_hooks.hpp`,
force-included with the GPU ledger's hooks: every `wgpuRenderPassEncoderDraw*`
and `wgpuComputePassEncoderDispatchWorkgroups*` adds one to its thread's
counter; a multi-draw counts once; the menu's and panels' ImGui draws are
not counted); the textures as their texture is made with its contents
(renderer::WgpuTexture), the models as their geometry is uploaded; the
pipelines and shader modules timed as `wgpuDeviceCreate*` makes them. The
counters are a relaxed atomic add on the thread's own counter: no lock, no
effect on the timings. The passes come from the same timers as the panel's
"GPU passes" (docs/profiling.md).

The message says what the frame most likely waited on: with the GPU's
timers, the longer of `cpu_ms` and `gpu_ms`; without them, the video card
when the wait for the window's image took more than a quarter of the frame.
It is a hint, not a profile.

## The messages

The benchmark's:

```
**openRTS 0.75.0 · benchmark "Uspensk: a flight over the station"**
FPS **62** · 1% low **41** · 0.1% low **28** (90 s, 5612 frames)
Frame: median 15.8 ms · P95 19.6 · P99 23.0 · worst 35.4
Frame time: processor 12.5 ms (the scene's update 3.2) · video card 10.1 ms → most likely held back by the processor
The video card's costliest passes: main pass 4.1 ms · sun shadows 2.2 ms · TAA 0.6 ms · draw calls 3841 a frame (at most 5210)
During the measure: 12 textures (9 MB) and 3 models (2 MB) uploaded, 0 pipelines and shaders compiled (0 ms, the longest 0 ms), in 4 frames
Loading 41.5 s · memory at most 5.2 GB · video memory 1.8 of 2.0 GB
Processor: AMD FX(tm)-8370 Eight-Core Processor (8 threads) · RAM 16 GB · Windows 10 22H2 (19045)
Video card: NVIDIA GeForce GTX 750 Ti · Vulkan · driver 474.44
Settings: 1920x1080 full screen · RTS renderer · preset "Medium" · MSAA 4x · draw distance 1800 m
`openrts-bench 2 uspensk-flight 0.75.0 vulkan rts 1920x1080 preset=medium aa=msaa-4 fps=62.4 low1=41.0 low01=28.0 p50=15.80 p95=19.60 p99=23.00 cpu=12.50 gpu=10.10 load=41.5 ram=5300 vram=1800 threads=8 draws=3841 dispatches=0 top=main_pass:4.10,sun_shadows:2.20,taa:0.60 uploads=15 compiles=0 compile_ms=0 loading_frames=4`
```

An integrated card's lines (2026-12-21; a tester's said "video memory 1.0
of 0.1 GB" and "driver Intel driver"): the memory in use and the
computer's memory it may use, the card marked integrated, the driver's
version from Windows, a laptop's power:

```
Loading 52.0 s · memory at most 3.1 GB · video memory 1.0 GB in use (integrated card: the computer's memory, up to 3.9 GB of it)
Processor: Intel(R) Core(TM) i5-10210U CPU @ 1.60GHz (8 threads) · RAM 8 GB · Windows 10 22H2 (19045) · on battery
Video card: Intel(R) UHD Graphics (integrated card) · D3D12 · driver 31.0.101.2111
```

and their line for a program ends ` threads=8 igpu=1 shared=3968
power=battery route=<version>` (`igpu`, `shared` on an integrated card,
`power` on a laptop, `route` where known, ` paused=<s>` after a pause).

Without the video card's timers the passes' line says so ("The video card's
passes not timed (no timers with this graphics API) · draw calls ...");
the loading's line is there only when something was uploaded or compiled
during the measure.

The full benchmark's:

```
**openRTS 0.75.1 · full benchmark "Uspensk: a flight over the station"**
6 parts of 40 s · 2560x1440 borderless window · MSAA 4x, HDR, no TAA or DLSS, the same settings on every computer
RTS renderer: FPS **584** · 1% low **401** · processor 1.7 ms · video card 0.6 ms · video memory 1.6 GB
new renderer, Low: FPS **328** · 1% low **208** · processor 1.9 ms · video card 2.7 ms · video memory 1.6 GB
new renderer, Medium: FPS **280** · 1% low **154** · processor 2.2 ms · video card 3.3 ms · video memory 2.1 GB
new renderer, High: FPS **260** · 1% low **198** · processor 2.3 ms · video card 3.5 ms · video memory 2.1 GB
new renderer, Ultra: FPS **195** · 1% low **147** · processor 2.5 ms · video card 4.8 ms · video memory 2.7 GB
new renderer, Watt-burning: FPS **115** · 1% low **84** · processor 3.9 ms · video card 8.0 ms · video memory 2.8 GB
Processor: AMD Ryzen 7 9800X3D 8-Core Processor (8 threads) · RAM 31 GB · Windows 11 25H2 (26200)
Video card: NVIDIA GeForce RTX 4070 Ti SUPER · Vulkan · driver 616.56
The RTS renderer's video memory includes the new renderer's textures, loaded for the parts after it.
`openrts-bench-full 2 uspensk-flight 0.75.1 vulkan 2560x1440 aa=msaa-4 s=40 rts=584.4/400.7/1.68/0.57/1597 new-low=328.4/207.7/1.93/2.71/1603 ... new-watt_burning=115.1/83.7/3.92/7.97/2859 threads=8 ram=31859`
```

A part's values in the last line: FPS / 1% low / processor ms / video card
ms / video memory MB.

The A/B run's: a line a part with its FPS, frame ms and its difference from
the baseline, the video card's ms, the main pass; the baseline's main pass
by its groups; the computer; its last line
`openrts-bench-ab 2 <scene> <version> <api> <size> s=30 high=<FPS>/<frame ms>/<video card ms>/<main pass ms> no-grass=... no-msaa=... threads=<n>`. A part cut at the longest wait says "(still loading
after 20 s)"; the parts' notes follow the computer's lines (left out, where
very long names would take the message over 2000 characters: they are in
the files all the same).

(The numbers above are examples.) The messages are in the menu's language,
under Discord's 2000 characters (the computer's names clipped where a
computer gives very long ones; a test checks it with every part). The last
line, in English and the same in every language, is for a program that
gathers the results from the channel: the format's number, the scene, the
version, the graphics API, the renderer (the ordinary one's), the
resolution, then `key=value` pairs.

## The graph

The frame times in milliseconds over the measure's seconds, a column every
2 pixels: the frame's time as a pale blue band from the column's shortest
frame to its longest (so a hitch stays seen) with the column's mean as a
blue line, the processor's mean (orange) and the video card's (green); the
frames that uploaded or compiled something marked under the axis (grey),
60 FPS dashed where it is in the scale. The launcher draws it on the
result's graph tab; the PNG beside the result has the computer and each
part's numbers over its graph (viewer/src/benchmark_graph.cpp).

## The site

[bench.openrts.dev](https://bench.openrts.dev) keeps the results players
send from the launcher, each on a page of its own (Russian, `?lang=en` in
English): the numbers, the computer, the settings, the full run's parts,
each part's graph with its times under the pointer and as a table, the
passes on the video card, the draws and the loading. Its first page
lists the latest results, filtered by video card and by version. The
site's code is `services/bench-site` (a Cloudflare Worker with a D1
database; its README says how to run it locally and how it is deployed).

**Sending.** Under the chosen result the tab says what is sent, has a
field for a nick (not required) and the button **Send to the site
bench.openrts.dev**. Nothing is sent before the button is pressed. Sent:
the upload made of the result's JSON (below), gzip-packed, and the nick
when one was typed. It holds the numbers, the computer's parts (processor,
video card, memory, Windows and the driver's version), the settings and the
frame times' graph in bins of a fraction of a second; every frame's time
stays in the result's files on the player's computer. The game writes no
name, no computer name, no paths into it. Then
the tab shows the page's link with **Copy the link**, **Open the page** and
**Delete from the site**, and the message for Discord gets the line
`На сайте: <link>` before its last one. What went wrong is said in plain
words under the buttons (no connection, too large, too many in a row ...).

**The upload** (`openrts-bench-upload/1`) is the result's JSON with
`"format": "openrts-bench-upload/1"` and each part's `frames` replaced, in
its place, by `series`:

```
"series": {"bin_s": 0.25, "frames": [...], "min_ms": [...], "max_ms": [...], "mean_ms": [...],
           "cpu_ms": [...], "gpu_ms": [... null: none read], "gpu_frames": [...], "loading": [...]}
```

A bin each: its frames' count, the fastest, the slowest and the mean frame,
the processor's mean, the video card's mean over the frames it was read in
and their count, the frames with an upload or a compile. A frame is in the
bin of its end; a bin without frames has nulls. `bin_s` is the shortest of
0.1, 0.25, 0.5, 1, 2, 5, 10 s that gives the part at most 300 bins (a full
run's 40 s parts 0.25 s, the ordinary 90 s run 0.5 s); times are rounded to
0.01 ms. Its size does not grow with the FPS: an ordinary run about 8 KB, a
full run of 6 × 40 s about 45 KB (its result file 1-6 MB). The site's
graph is these bins; the summary's numbers (FPS, the lows, P50-P99, the
worst frame, the means) are the game's, counted over every frame
(viewer/src/benchmark_site.cpp).

**More since 2026-12-23** (each optional: results of before lack them).
The computer's `refresh_hz`, the processor's CPUID fields (`cpu_vendor`,
`cpu_family`, `cpu_model`, `cpu_stepping`, the four together) and the
card's PCI ids (`gpu_vendor_id`, `gpu_device_id`, the two together): the
site shows them in the computer's card («Процессор по CPUID: AuthenticAMD,
семейство 25, модель 33, степпинг 2», «PCI ID видеокарты: 10DE:2882»,
«Монитор: 240 Гц»). A part's `cpu_stages`: the processor's frame by its
stages, each one's mean in ms by the viewer's names (`update`, `panel`,
`wait`, `begin`, `backgr`, `cull`, `prepare`, `effects`, `models`,
`foregr`, `end`, `post`, `encode`, `join`, `submit`); the site lists those
of 0.05 ms and more, the longest first, under the processor's time.

**The processor and the video card by turns** (the site, 2026-12-23). A
part whose mean frame is about their two times added up (within 15 %) and
half as long again as the longer of them: they did not overlap, the
processor waited for the video card each frame (a result with an RTX 4060
in a window, every part so: 24.6 ms frames of 13.0 + 12.7). The part's
line says «Процессор и видеокарта работают по очереди: кадр 24,6 мс ≈
процессор 13,0 + видеокарта 12,7 мс, обычно они перекрываются.» in place
of the bound's; with most of the timed parts so the page's top says what
to check (NVIDIA's low latency mode, its Vulkan present method, full
screen and DirectX 12). Counted from the summary's numbers when the page
is drawn, so it marks the results sent before too
(`services/bench-site/src/render.js`: `byTurns`).

**The nick.** Letters, digits, spaces, `-` and `_`, at most 32 characters;
the rest is dropped (no markdown, no mentions, no links). The tab shows the
nick as the page will.

**What the site keeps.** The upload as sent (packed; `GET /r/<id>.json`
gives it back, the page says its graph is in bins), the numbers the list
and comparisons use, the nick, the time it came. It keeps no IP address: the limit of uploads from one place
counts by a hash of the address with the day, which is not written in the
database or in the logs. No cookies, no counters, nothing from other sites
(no CDNs, no fonts). A text field that looks like a path (`C:\...`,
`/home/...`) is cut out before the result is kept, and the answer says
which. A result with keys the format does not have, or numbers out of their
range, or bins that do not add up to the summary's frames, is refused;
so is the result file itself (`openrts-bench/2`, every frame).

**Deleting.** The site answers an upload with a delete key and keeps only
its hash. The game keeps the link in the result's text file (`site`,
`site_id`, `site_url`) and the key apart, in `benchmark_site_keys` beside
`benchmarks` in the game's data folder (`%LOCALAPPDATA%\openRTS`), one
`<host>_<id>.key` file a result: result files get sent to others, and
whoever has the key can delete the result. Never send that folder to
anyone. **Delete from the site** sends the key, and the page, the JSON and
the result's message in the Discord channel (when one was posted) are
gone. A result file from another computer shows its link but no delete
button: its key is not here. Results sent by an older game had the key in
the text file (`site_delete_token`); opened in the launcher, it moves to
the keys folder. Without the key's file the key is lost: ask in Discord.

**Discord.** When the site has the channel's webhook (a secret of the
site, never in the game), it posts a short message with the link for each
result: no pings (mentions are off), at most a few a minute for the whole
site. A post that fails does not fail the upload.

**Limits.** At most 256 KB of JSON, 8 parts, 400 bins a part (the most
the game makes is about 150 KB: 6 parts of 300 bins with 7-digit times);
5 uploads and 20 deletes a minute from one place; 120 uploads an hour for
the whole site. Checking the largest upload the cap lets in takes about
1 ms (Node, the developer's PC), well inside a free Worker's 10 ms.

**The address.** `https://bench.openrts.dev`; another with
`--bench-site <address>` or the `OPENRTS_BENCH_SITE` environment variable
(https, or http to this computer for tests: `http://127.0.0.1:8787`).

**For programs.**

| request | answer |
|---|---|
| `POST /api/results?nick=<nick>` with the upload (`Content-Type: application/json`, gzip as `Content-Encoding` or as is) | 201 `{"id", "url", "delete_token"}`; errors `{"error", "message"}`: 400 `bad_json`/`bad_gzip`, 413 `too_large`, 415, 422 `invalid` (with `field`)/`unsupported_format`, 429 `rate_limited`/`busy` |
| `DELETE /api/results/<id>` with `Authorization: Bearer <delete_token>` | 200; 401 without a key, 403 a wrong one, 404 none such |
| `GET /r/<id>`, `GET /r/<id>.json` | the page; the upload as sent |
| `GET /api/results?gpu=&version=&page=` | the list (25 a page), as on the first page |

An id is the day and five letters or digits: `2026-12-20-k7x2q`.

## For checks

- `openrts_game --run-benchmark normal|full|ab|ab-study [--benchmark-seconds <s>]
  [--benchmark-ab-height <lines>] [--benchmark-ignore-busy]`
  presses the button at the start (the same command line as the button's)
  and closes the menu when the game has ended (exit code 13 when other
  programs kept it from starting, as the viewer's);
  `openrts_game --tab benchmark [--benchmark-view message|graph] --capture <file>`
  then draws the tab with the newest result (its message's or its graph's
  tab) into a file.
- `OPENRTS_GPU_BUSY_THRESHOLD=<0-100>`: the other programs' load that
  stops a benchmark and marks a part (10 % without it); 0 makes any load
  "busy", for checking the question and the refusal.
- `OPENRTS_CUTOUT_STUDY=opaque|early|prepass|count`: the cut-outs' study's
  experiment for a whole viewer run, or only its count
  ([the cut-outs' study](#the-cut-outs-study)); any but `prepass` draws
  the cut-outs without their depth first.
- `OPENRTS_CUTOUT_DEPTH_FIRST=off`: the cut-outs drawn as before 2026-12-23
  for a whole viewer run, their depth not drawn first (a check of what it
  saves, or of a picture it might spoil).
- `OPENRTS_CAB_DEPTH_FIRST=off`: the cab drawn as before 2026-12-24 for a
  whole viewer run, its depth not drawn first ([the cab](#the-cab-2026-12-24)).
- `OPENRTS_PLAIN_SHADERS=off`: every model drawn by the whole shader, none
  by the short one, for a whole viewer run
  ([the RX 580 again](#the-rx-580-again-v0751-and-v0780-2026-12-25)).
- `OPENRTS_GPU_SPLIT=off` keeps the main pass whole in a benchmark (no
  timestamps inside it, the models in their usual order): a check of what
  the split costs.
- `openrts_game --upload-benchmark [--bench-site <address>] [--bench-nick <nick>]`
  sends the newest result at the start (as its button), prints
  `benchmark site: sent <id> <url>` and closes the menu;
  `openrts_game --delete-benchmark-upload` deletes it from the site kept in
  its file (`benchmark site: deleted <id>`). A failure is printed to stderr.
- `services/bench-site`: `npm test` runs the site under `wrangler dev`
  with a local database and a stand-in for Discord (uploads, pages, the
  refusals, the size cap, the rate limit, the delete, no address kept,
  the CPU time of the largest upload); its uploads are made of real result
  files by `test/to-upload.mjs`, the game's binning in JavaScript (the same
  numbers as the game's: checked end to end).
- `tests/benchmark_test.cpp` (`openrts.benchmark`): the summaries, the
  ordinary and the full course, the passes', draws' and loading's sums,
  the main pass's split (its groups summing to the pass's time, kept apart
  from the costliest passes), the A/B run's parts, settings (one change
  each, the player's untouched), course, files and message,
  the text file, the JSON round trip, the CSV, the graph's picture, the
  messages' lengths with every part, the counters on many threads, the
  player's state file left byte for byte as it was by a frozen run, the
  other programs' load (the counters' names read, the engines counted, the
  game and the compositor left out, the busy or not decision, its Russian
  text, a part marked, the names kept out of the upload and the messages),
  and for
  the site the upload (a full run of 6 × 40 s at up to 600 FPS: its bins,
  their sums, its size), the gzip sent, the nick cleaned, the link and key
  kept and cleared, the link in the message.

## Not done

- Comparing results on the site side by side (the data is kept for it:
  each part's numbers in a table of their own).
- More scenes (a cab with a long train). The big station at night is
  `novokuznetsk-night` (2026-12-21).
- The site knows no field for the route's version, an integrated card's
  shared memory or a laptop's power: the upload leaves them out (the
  shared memory and the battery go as notes, «Встроенная видеокарта:
  рисует в общей памяти компьютера, до 3,9 ГБ.», «Замер от батареи:
  Windows может замедлять ноутбук.»; the site translates them once it is
  deployed again with `services/bench-site/src/i18n.js`).
- A fixed resolution for the full benchmark (it measures the player's
  window as it is; the A/B run's three sizes are fixed).
- The site: the main pass's groups are shown as passes with English names
  (its `PASSES_RU` has no Russian for them yet) and not under the main
  pass; an A/B run is refused (`kind` is `normal` or `full` there).
