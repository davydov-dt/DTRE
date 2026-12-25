# In the game: the menu, saves, windows

## The menu on Esc

![The Esc menu: the tiles "Continue", "Saves", "Track map", "Environment", "Settings", "Controls", "Train", "Exit"](../images/players/esc-menu-en.png)

Esc opens the game's menu. In single player the world stands while it is
open (that can be switched off in "Settings" → "Game"); a network game
never stops. The tiles:

| Tile | What is inside |
|---|---|
| Continue | back to the game (or Esc again) |
| Saves | save the game under a name or load another. F2 in the game is a quick save without the menu |
| Track map | the map of the line: switches, signals, trains (also Ctrl+Alt+F7) |
| Environment | the time of day and how fast it goes, the season, the weather, the dynamic weather |
| Settings | the tabs "Graphics", "Screen", "Sound", "Game", "Brakes" |
| Controls | every key: "Driving", "On foot", "Camera", "Windows and maps", "Game"; with a search by action or key |
| Train | the train's window: the САВПЭ timetable, the tail test, the brakes |
| Exit | to the main menu or out of the game |

At the bottom, **"The full panel (Shift+Esc)"**: openRTS's panel with every
setting and the DLL cab window. It is rarely needed: all the usual things
are in the menu.

Each setting in the menu says at the bottom what it does. For example:

![Settings → Graphics: the presets and the rows "Renderer", "Texture quality", "Shadow quality" and others, with the chosen row explained below](../images/players/esc-graphics-en.png)

## Saves

- **Save:** Esc → "Saves" → a name → "Save now". F2 saves at once, as a
  "quick save".
- **Leave with a save:** Esc → "Exit" → "Save and exit to the main menu".
  The menu reminds you if you have not saved yet.
- **Load:** Esc → "Saves" → "Load" (the same route), or the "Saved game"
  field in the start menu.
- Everything is saved: where the trains stand, the air in the brakes, the
  switches, the state of the locomotives' DLLs, where you stood in the
  cab, the scenario's progress.
- **In a network game** only your own train is saved: on the server and on
  your computer. When you join again, you are offered it back.

The files are in `%LOCALAPPDATA%\openRTS\saves`, a folder per route.

## Situations

A situation is the trains on the route and nothing else: which consists
stand where. It is saved in the "Train" window → "Situations". Choose it
in the start menu later, and the trains stand in the same places. The
server also saves its trains as a situation, by itself, every few
minutes.

## The track map (Track control)

Ctrl+Alt+F7 or the "Track map" tile. It is the route's track map from
above: trains, switches, signals, platforms, station names and you (a
figure with an arrow where you look). The wheel zooms. Names do not
cover each other: one with no room is moved aside (with a thin line to
its train or station), or left out until you zoom in; the picked train's
name is always shown. A right click
opens what can be done at that place:

- put a consist on the track (first you see where it will stand and where
  its first car faces; it can be shifted and turned round);
- give a train a route, throw a switch;
- move there ("Teleport here").

In a network game the dispatcher is in charge of the trains and switches.

## Windows with information

| Keys | What it shows |
|---|---|
| F4 | a card: the time, the speed, the limit, the signal ahead, the pressures |
| F5 | the train's cars: brake pressures, forces, couplers; a right click on a car opens its menu |
| Shift+F5 | the train as a whole and its brake force |
| Ctrl+F5 | speed limits and the kilometre |
| Ctrl+F4 | the track's profile: grades, kilometres, limits, signals, stations |
| F6 | the stations ahead and the sidings; in a scenario with a timetable, the timetable |
| F7 / Ctrl+F7 | names of platforms and tracks / of signals |
| F11, F8 | the scenario's window (messages), the scenario's menu (reports) |
| Ctrl+F9 | the speed recorder's tape, drawn as on paper |
| Ctrl+F2 | the console: every message of the game, warnings and errors |

All the keys are in [controls](controls.md).

## RTS scenarios

A scenario is chosen in the start menu, in "Scenario". Its traffic trains
run as in RTS and its events fire as in RTS: messages, reports on F8,
signals, sounds.

Next: [controls](controls.md).
