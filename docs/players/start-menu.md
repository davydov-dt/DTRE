# The start menu

The start menu is `openrts_game.exe`. It has seven tabs: "Single
player", "Network game", "Settings", "Graphics", "Mods", "Benchmark" and
"Information".
The menu remembers everything you choose until the next time.

## Single player

![The "Single player" tab: the lists of routes, consists and paths on the left, "Trip" on the right, the "Map editor" and "Start" buttons at the bottom](../images/players/start-menu-single-en.png)

Three lists on the left:

- **Route**: the routes in the `ROUTES` folder. Routes built in openRTS's
  editor are marked "(openRTS)", routes from mods "(mod)". When two routes
  have the same name, the folder of each is written after it.
- **Consist**: the installation's consists. The "search" line above the
  list finds a consist by a part of its name.
- **Train path**: where the train runs from and to. "(the route's first
  path)" takes the first one in the list. The path sets the switches and
  clears the signals ahead of the train by itself.

On the right, **"Trip"**:

| Field | What it sets |
|---|---|
| Saved game | start from a saved game. The route, scenario, trains, time and weather then come from the save; the other fields wait |
| Scenario | an RTS scenario of this route, with its trains and events. "none": a free run |
| Time | the time of day at the start |
| Season, Weather | spring, summer, autumn, winter; clear, snow, rain, thunderstorm |
| Train start | "Running" (all on, ready to go), "Switched on" (on and standing), "Cold" (all off, prepare it from scratch) |
| Chocks | chocks at the front and rear of the consist |
| САВПЭ | open the САВПЭ timetable window once the train stands on its path (multiple units with a САВПЭ: the ЭД4М, ЭД2Т and others) |
| Start at | "In the cab", "Beside the car" (on foot by the cab, as an RTS scenario starts), "Above the train", "No train (fly over the route)" |
| Situation | put the trains of a saved situation in place of the chosen consist |

"No train": you fly over the route, and the first consist you put on the
track in the track map (Ctrl+Alt+F7) becomes yours.

A **situation** is every train on the route, saved where it stands. It
is saved in the game: the "Train" window, "Situations". Handy to start
from the same busy station every time.

The line at the bottom repeats what is chosen. **"Start"** opens the
game. **"Map editor"** opens the chosen route in the editor (more in
[In plain words](../plain/editor.md)).

## Network game

![The "Network game" tab: joining a server on the left, "Own server" on the right](../images/players/start-menu-network-en.png)

On the left, joining someone's server: the address, the nick, the role.
On the right, "Own server": the "Open the server's start window" button.
Details: [network play](network.md) and [your own server](own-server.md).

## Settings

- **Game:** "RTS folder" (with "Browse...", "From the registry" and
  "Read"), the language ("Язык / Language": Russian or English), the key
  layout, key hints at the bottom of the screen, mouse sensitivity and
  smoothing, the mouse lock, head motion in the cab.
- **Sound:** on or off, the overall volume, sound in the background,
  openRTS's own sounds (with the САВПЭ's speaker: clean, a car's, worn out), rail joints ("as RTS" or real: 25 m rails and
  welded strings), body motion.
- **Brakes:** the set of brake settings (more in
  [In plain words: brakes](../plain/brakes.md)) and "Derailment": off, no
  train comes off the rails, for routes whose speed limits do not match
  their curves (single player; in a network game the server decides).
- **Settings and log:** the "Open the settings and log folder" button.
- **Updates:** the version, checking for a new version at the start,
  "Check now".
- **Discord:** whether to show the game in the Discord profile ("Playing
  openRTS").

There are two key layouts: **RTS**, with the numeric keypad (Num0, Num1,
Num3), and **openRTS**, for laptops without one ("-", "=", "`"). Details
in [controls](controls.md).

## Graphics

![The "Graphics" tab: presets from "Low" to "Watt-burning", your own presets, the screen settings](../images/players/start-menu-graphics-en.png)

At the top, the **presets**: "Low", "Medium", "High" (how openRTS starts
the first time), "Ultra" and "Watt-burning" (everything at the maximum,
with ray tracing). Change anything by hand and it becomes "Custom". A
preset can be saved under your own name and given to a friend: "Copy the
code of the current settings" gives a line for Discord, and "Paste a
preset from the clipboard" applies one.

Below are all the settings by group: screen, renderer, shadows, ambient
occlusion, lamps, sky and water, world. Each shows how it loads the
processor (CPU) and the video card (GPU), from "no effect" to "very high". That
is an estimate from experience, not a measurement on your computer.

The "Screen" group has the graphics API ("Automatic", Vulkan, DirectX 12,
OpenGL), the window mode, vertical sync and the FPS limit. What to choose
on a weak computer is in [problems and questions](problems.md); what DLSS,
ray tracing and the other words mean is in
[In plain words: graphics](../plain/graphics.md).

## Mods

Every mod in the `MODS_OPENRTS` folder: its name, its version, whether it
is on. Tick a mod to switch it on, untick it to switch it off. "Up" and
"Down" change the order: when two mods have the same file, the lower one's
is used. A mod that is on but is no longer in the folder is marked "not in
MODS_OPENRTS".

Changes take effect at the game's next start. "Open the MODS_OPENRTS
folder" opens the place where a new mod goes. What mods are is in
[In plain words: mods](../plain/mods.md).

## Benchmark

![The "Benchmark" tab: the scene "Uspensk: a flight over the station" and the "Run the benchmark" button](../images/players/start-menu-benchmark-en.png)

The benchmark shows how openRTS runs on your computer. The game opens the
same scene (a 90-second flight over an Uspensk station; the `Uspensk_RTS`
route is needed) with the "Graphics" tab's settings and closes by itself.
Then you see the average FPS, the drops, and a hint whether the processor
or the video card holds you back. "Copy for Discord" copies the result as
one message; the game itself sends nothing anywhere.

## Information

The version, "What's new: the list of changes", links to Discord and
GitHub, and the list of keys. After an update the menu shows once by
itself what changed since your last version.

Next: [in the game](in-game.md).
