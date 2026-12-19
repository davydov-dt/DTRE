# The benchmark

The launcher's **Benchmark** tab measures how openRTS runs on the player's
computer and gives the result as a message to paste in Discord. The game
sends nothing anywhere by itself: the player copies the message and posts it.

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
   newest first) and shows its message. **Copy for Discord** puts the
   message on the clipboard; **Discord: join the server** opens the invite;
   **Open the results folder** shows the files.

A game closed before the measure's end writes nothing ("the benchmark did
not finish"). The frames are not held to 30 FPS behind another window
during a benchmark; the seconds the window spent behind one are counted and
said in the message, the numbers then lower than they could be.

## The scene

| key | route | what |
|---|---|---|
| `uspensk-flight` | `Uspensk_RTS` | the free camera 7 m over the line at 25 m/s (90 km/h) along the station's straight from 1.5 km before it, 90 s: over a tile's edge after about a minute; noon, summer, clear |

It is the optimisation bench's run (docs/profiling.md, "the bench in
motion"), cut to 90 s. A scene is a row of the table in
`viewer/src/benchmark.cpp`: the route, the camera's tile, eye and target,
the time, season and weather, the speed and the seconds. A scene whose route
is not in the RTS folder is shown "(no route ...)" and cannot be run.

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
| `background_s` | of the measure, the window not in front |
| `peak_commit_mb`, `peak_working_set_mb` | the process's peak commit (its private memory) and working set |
| `vram_peak_mb`, `vram_mb`, `vram_budget_mb` | the video memory in use at most, the card's own, Windows's budget for the game (DXGI; 0 where not known) |

And the computer and the settings: `cpu`, `processors` (the logical ones the
game may use), `ram_mb`, `os`, `gpu`, `api`, `driver` (as the graphics API
gives it), `width`, `height`, `window`, `renderer` (`rts`, `new`), `preset`
(`low` ... `watt_burning`, `custom`), `aa` (`msaa-4`, `taa`, `taau-67`,
`dlaa`, `dlss-quality` ...), `hdr`, `grass`, `draw_distance`.

The message says what the frame most likely waited on: with the GPU's
timers, the longer of `cpu_ms` and `gpu_ms`; without them, the video card
when the wait for the window's image took more than a quarter of the frame.
It is a hint, not a profile.

## The message

```
**openRTS 0.74.0 · benchmark "Uspensk: a flight over the station"**
FPS **62** · 1% low **41** · 0.1% low **28** (90 s, 5612 frames)
Frame: median 15.8 ms · P95 19.6 · P99 23.0 · worst 35.4
Frame time: processor 12.5 ms (the scene's update 3.2) · waiting for the video card 2.0 ms → most likely held back by the processor
Loading 41.5 s · memory at most 5.2 GB · video memory 1.8 of 2.0 GB
Processor: AMD FX(tm)-8370 Eight-Core Processor (8 threads) · RAM 16 GB · Windows 10 22H2 (19045)
Video card: NVIDIA GeForce GTX 750 Ti · Vulkan · driver 474.44
Settings: 1920x1080 full screen · RTS renderer · preset "Medium" · MSAA 4x · draw distance 1800 m
`openrts-bench 1 uspensk-flight 0.74.0 vulkan rts 1920x1080 preset=medium aa=msaa-4 fps=62.4 low1=41.0 low01=28.0 p50=15.80 p95=19.60 p99=23.00 cpu=12.50 gpu=0.00 load=41.5 ram=5300 vram=1800 threads=8`
```

(The numbers above are an example.) It is in the menu's language, well under
Discord's 2000 characters. Its last line, in English and the same in every
language, is for a program that gathers the results from the channel: the
format's number, the scene, the version, the graphics API, the renderer, the
resolution, then `key=value` pairs.

## Not done

- **Posting to Discord from the game.** A Discord webhook in the client
  would be readable by anyone who has the game, and could be used to flood
  the channel. Posting directly would go through a service of the project's
  (the result sent there, checked and rate-limited, then posted by a bot);
  until then the player pastes the message.
- More scenes (a cab with a long train, a big station at night).
