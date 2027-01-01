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
  smooth, set the height, noise, slope, paint, holes and more);
  importing a height map; map underlays: your own image tied to
  coordinates, or an OpenStreetMap map.
- **The ground's cover:** the "Paint a layer" brush shows the covers as
  tiles. Drop your own picture into the window (or into the project's
  `Content/Ground` folder): it is a cover at once. "Fill tile" covers a
  whole tile. A new project starts on flat ground under a grid of metres.
- **Track:** the "Track" tool: sections from the library (straights,
  curves, switches, crossovers) and free drawing. The **magnet** joins
  sections and turns a new one round so that it fits. Stretches by
  formulas, lines of 2–4 tracks with a set spacing, a "Problems" window
  with the track's errors. The track is built into a route that trains
  run on.
- **A curve between straights:** click two straights, set the radius, the
  transitions and the outer rail's cant; a second track is laid beside at
  once if you want it. The Inspector shows a curve in parts: straight,
  transition, arc. Each can be edited apart, and the curve taken apart and
  put together again.
- **Move and Rotate** take track too: a joint with a neighbour parts (an
  orange ring), and by another free end the magnet joins them again (a
  green one).
- **Contact line:** "Track objects", "a contact line". "A stretch" lays it
  whole from click to click, "A mast" puts one mast, "Hang the wires" runs
  them from mast to mast as you click. A mast can be moved alone, taken out
  of a finished stretch or put into it. On a mast model of your own, drag
  the two dots to where its wires are fixed.
- **Prefabs:** several objects made one (a platform with its lamps and
  benches), placed anywhere by dragging it from "Assets". Change it once,
  and every copy changes; one copy can have changes of its own.
- **Figures and blocks:** "Create → Figure" puts a cube, a plane, a wedge,
  a cylinder, a sphere or stairs: the size in metres, a material on each
  face by dragging it there. The **"Block"** tool (the O key) draws blocks
  over a grid: drag the base, move up for the height, click. Then its faces,
  edges and corners are moved, the block is cut in two, made hollow, or saved
  as a model. A platform, a wall or a small building is made without a 3D editor.
- **Track objects** (the "Track objects" tool): signals, speed limit
  signs, kilometre signs. The signals keep RTS's logic.
- **Signalling:** "Build the signalling" finds the stations and the routes,
  asks what is not clear and shows the real lights:
  [Your map's signalling](map-signalling.md).
- **Models' movement:** the "Graph" window. A model's clips (stands, walks,
  sits down) are cards, the arrows between them say when one follows
  another. A model beside it plays it at once. To open one: a double click
  on a `*.animgraph.json5` in "Assets", or "Create > Animation graph" there.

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
- [The graph editor](../graph-editor.md): keys, preview, files.
- [Track](../track.md).
- [World objects](../world-objects.md).
