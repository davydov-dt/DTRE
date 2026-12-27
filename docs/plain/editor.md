# The map editor

openRTS is building its own route editor. It lives inside the game: edit
the world and drive in it right away, without restarting.

## Opening it

In the start menu, on the "Single player" tab, the **"Map editor"**
button at the bottom. The editor's window opens:

- on the left, the **hierarchy**: the world's objects;
- on the right, the **inspector**: the chosen object's properties;
- at the bottom, the log and the assets (models, textures, sounds);
- in the middle, two tabs: **"Edit (the world)"**, where the world is
  edited, and **"Play (the game)"**, where it is played.

The windows' layout can be saved.

## RTS routes are not edited directly

The editor does not change RTS's route files (nor MSTS's or Open
Rails's). To edit an RTS route, it is **converted** into an openRTS
project: "Convert an RTS route...". The original is only read. The
project is built into an openRTS route; it does not turn back into an
RTS route.

## What it does now

- **Objects:** choose with a click, move, turn, delete; undo.
- **Terrain:** openRTS's own terrain format. Brushes (raise, lower,
  smooth, set the height, noise, slope, paint a layer, holes and more);
  importing a height map; map underlays: your own image tied to
  coordinates, or an OpenStreetMap map.
- **Track:** the "Track" tool: sections from the library (straights,
  curves, switches, crossovers) and free drawing. The **magnet** joins
  sections and turns a new one round so that it fits. Stretches by
  formulas, lines of 2–4 tracks with a set spacing, a "Problems" window
  with the track's errors. The track is built into a route that trains
  run on.
- **Prefabs:** several objects made one (a platform with its lamps and
  benches), placed anywhere by dragging it from "Assets". Change it once,
  and every copy changes; one copy can have changes of its own.
- **Track objects** (the "Track objects" tool): signals, speed limit
  signs, kilometre signs. The signals keep RTS's logic.

Objects and terrain came in the releases up to v0.74.2. The terrain
tools, the track and the track objects come in the release after
v0.74.2.

## What is coming

- The other objects on the track: platforms, sidings, level crossings.
- openRTS's own signals: later, as an experiment.
- What comes after: in the editor's plan (the link below).

For now the editor is for those ready to try new things: some of it
changes from release to release.

## More

- [The map editor (plan)](../editor.md): the stages and what each has
  done.
- [Scenes](../scene.md) and [assets](../assets.md): how projects are
  made.
- [Track](../track.md).
- [World objects](../world-objects.md).
