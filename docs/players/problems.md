# Problems and questions

## Common problems

| What you see | What to do |
|---|---|
| `VCRUNTIME140.dll`, `VCRUNTIME140_1.dll` or `MSVCP140.dll` is not found | Install the [Visual C++ Redistributable x64](https://aka.ms/vs/17/release/vc_redist.x64.exe) |
| "openrts_viewer.exe is not found next to the menu." | Unpack the whole archive; do not move the programs one by one |
| "There is no ROUTES folder here: give the RTS folder." | Give the folder with `ROUTES` and `TRAINS`, one level above the `RTS` folder with `rts1.exe` ([getting RTS](get-rts.md)) |
| The window does not open, or the screen is black | Update the video card's driver. In the start menu: "Graphics" → "Graphics API" → DirectX 12 |
| About one frame a second | The video card is not used: the processor draws. Install the video card's driver from its maker's site; if that does not help, "Graphics API" → OpenGL |
| A locomotive with a DLL does not respond, the cab window is empty | `openrts-dllhost32.exe` must lie beside `openrts_viewer.exe`. An antivirus may stop it: add the openRTS folder to its exceptions |
| In the cab the brake valve, the lights and the switches do nothing; an orange line says "This cab does not drive the train: car N's cab does" | The train is still worked from the other cab (for example its reverser key was put in there). Go to that cab, give it up as the locomotive wants it (usually the reverser key or handle to 0 and taken out), then come back |
| A note says "Windows's registry has no MVer = 1 in RTS's key", and some trains lose traction or keep the main breaker off | That is the trains' own check. Start the game once from the launcher of the build those trains came with: it writes the key |
| The settings are "broken" | Delete `viewer_state.ini` in `%LOCALAPPDATA%\openRTS`: everything goes back to the start |
| Trains come off the rails on curves at the posted speed limit (often on routes converted from ZDSim, whose limits do not match their curves) | Esc → "Settings" → "Brakes" → "Derailment": Off (or the start menu's "Settings" → "Brakes"). In a network game the server decides: its host unticks "Сход с рельсов" in the server's start form or starts it with `--no-derail` |

## Low FPS

Try these in turn:

1. **The "Low" preset** (start menu → "Graphics", or Esc → "Settings" →
   "Graphics"). It is meant for video cards like a GTX 1050 / 1650.
2. **The "As in RTS" renderer** (F10 in the game): the lightest picture,
   without openRTS's shadows and lamps.
3. **Less anti-aliasing (MSAA)**: 2x or off. Without it RTS's glass and
   wires lose their transparency; that is expected.
4. **Ray tracing "Off"**: it is the heaviest.
5. **A weak processor**: a shorter "Draw distance" (1200 m) and less
   grass.
6. **Little video memory** (stutters while loading; a browser or a screen
   recorder open beside): a lower "Texture quality".
7. **An NVIDIA RTX card**: DLSS with a render resolution of 67 % or 58 %:
   nearly the same picture, more frames. On other cards TAA with a lower
   render resolution does something similar.

To see the FPS all the time, switch on "FPS on screen" in openRTS's panel
(Shift+Esc). To compare your computer with others, run
[the benchmark](start-menu.md) and send the result to Discord with "Copy
for Discord".

While the game's window is minimised or behind another window, the game
draws at most 30 frames a second: that is on purpose.

## The log

The game writes a log: what loaded, what was not found, errors. It is in
`%LOCALAPPDATA%\openRTS`:

- `openrts.log`: the last run;
- `openrts.1.log`, `openrts.2.log`: the two runs before it (if the game
  crashed and you started it again, the log you need is often
  `openrts.1.log`);
- the server's logs are in `server_logs` there.

To open the folder: start menu → "Settings" → "Open the settings and log
folder". In the game the same messages are in the console: Ctrl+F2.

If the game crashes, the crash report goes into the log too.

## Reporting a bug

Write in Discord: <https://discord.openrts.dev>. It helps to send:

1. **What you did** and what you saw, step by step: the route, the
   train, what you pressed.
2. **The log** `openrts.log` (or `openrts.1.log` if the game was started
   again).
3. **The place where it happened:**
   - **Ctrl+F6**, "save the view for a bug report". It keeps the camera
     and, with a train, a saved game too: the train, its place and state,
     the switches, where you stand in the cab. The files are in
     `%LOCALAPPDATA%\openRTS\debug_views`. Send them, and a developer
     opens the same scene;
   - **a saved game** (F2): a file from `%LOCALAPPDATA%\openRTS\saves`;
   - **the speed recorder's tape**, if it is about driving or brakes:
     Ctrl+Num5 (Ctrl+"`" in the openRTS layout) starts and stops it; the
     files are in `%LOCALAPPDATA%\openRTS\RTS_TAPES`. Beside them lies
     openRTS's brake log `…_openrts.csv`: valves and pressures car by car;
   - **an АРМ trainer recording**: "Сохранить запись" in the "Тренажёр"
     window ([for dispatchers](dispatchers.md)).
4. **A picture or a video**, if the bug can be seen.

## Questions

**Do I need RTS if I have openRTS?** Yes: the routes and trains come from
an RTS installation ([getting RTS](get-rts.md)).

**Will openRTS break my RTS?** No: openRTS does not change RTS's files.

**Can I play on a laptop without a numeric keypad?** Yes: the openRTS key
layout ([controls](controls.md)).

**What does it cost?** Nothing. openRTS is free and open source.

**Russian or English?** Start menu → "Settings" → "Язык / Language".

**Where is the new version?** The menu offers it by itself at the start;
by hand, at <https://github.openrts.dev>, Releases.
