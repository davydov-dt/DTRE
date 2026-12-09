# The inspector

Status: a first version (2026-11-08). The base for editing content inside
the game: later a train and a cab editor.

F12 turns "settings for developers" on and off (since 2026-11-22; also a
checkbox in the launcher's Settings and the panel's General tab). While it
is on, the inspector is open, along with the debug settings and readouts
in the Train and World tabs and the Performance tab. The inspector has two
windows:

- **The map's objects:** a tree of what is loaded around the camera.
  - *World:* the world tiles (3 x 3 round the camera), each with its
    objects (static objects, track, catenary masts, signals, speed posts,
    ground textures, forests, level crossings, pickups, road traffic), by
    kind and shape name.
  - *Trains:* every train, its cars in order.
  - A filter by name; "Choose with a click in the world": a click in the
    scene then chooses the object under the cursor instead of working a
    control: the nearest one whose triangles the ray meets (the nearest
    distance level at rest, either face), not its box, so a catenary's
    wires no longer cover what is behind them. The boxes only sort out the
    ones worth testing; the triangles are kept in memory for it ("meshes
    kept to choose by" in the `perf memory` line, some 10 MB for a route's
    loaded models). Alpha-tested holes still count as the surface. Double-click in the tree: go to it.
- **Properties** of the chosen object, its box drawn in the scene:
  - a world object: kind, UiD, world tile, position, collide and static
    flags; a car: its train and place, `.eng` / `.wag`, mass, size, DLL;
  - its shape, where the shape comes from (the VFS source: a content
    folder, a pack or a mod) and where its override comes from, the shape's
    box and distance levels;
  - "Go to": the free camera beside it, looking at it;
  - **Materials:** the shape's primitive states, those with the same
    texture, shader and light material one row with their count and first
    and last number (a hundred animated pieces of four textures read as 301
    rows before); above them the textures and the parts counted.

## Lamps (openRTS)

The chosen car's lights or the chosen object's lamps, changed live
(paused too), the first step of a car editor (`viewer/src/inspector_lamps.cpp`).
- **A car:** the lights of its type (every car of that file changes at
  once): type (glow, spotlight, sphere, box, cone), the conditions
  (headlight, place in the train, control, service, time of day, weather),
  fades, and each State's position, azimuth, elevation, reach, half angle,
  source radius, colour (alpha: brightness), duration; the fall-off and the
  focus (SpotExponent). A light removed keeps its place (no states: off),
  since DLLs switch lights by their index.
- **A world object:** its shape's lamps (ESD_LightSources; every object of
  that shape): kind (cone, sphere, box), POSITIONAL, RUNNING, NIGHT_AUTO,
  NIGHT_ONLY, position, points-to, radius, colour, fall-off, focus, source
  radius, distance, AutoWhenWorldLit, fade, a row (LightArray).
- **Held on:** the chosen lamp burns full while chosen, by day and paused
  too, to set it.
- **The gizmo:** every lamp of the chosen car or object is a diamond in the
  world; a click on one chooses it. The chosen one: its cone or sphere (to
  25 m) and handles, dragged with the left button:
  - the arrows (x red, y green, z blue: the car's or shape's axes) move it
    along them; its own diamond moves it in the view's plane;
  - the diamond at the beam's end aims it (a car's Azimuth and Elevation, a
    shape's PointsTo at the same distance);
  - the green one by the lamp: its source's radius (SourceRadius), the cone
    starting as a disc of it, not a point (a cone's too, since 2026-11-24);
  - the one on the cone's rim opens or closes it (a car's half angle, a
    shape's radii in proportion); on a sphere or a glow, its size.
  The handle under the mouse turns white.
- **Save to the route** (a route's own shape, from `ROUTES/`): the same
  file beside the shape in the route's folder, `<shape>.s.openrts`, to go
  with the route to everyone who has it. A mod's copy is above the route's
  and wins; the status says so.
- **A label** (openRTS's only, `ORTSName ( "..." )` in the Light or
  LightSource block; RTS skips it): shown in the list, to tell the lamps
  apart.
- **Undo and redo:** the buttons, Ctrl+Z and Ctrl+Y (Ctrl+Shift+Z) while
  the inspector has the keyboard: a field dragged, a lamp added or taken
  out, a handle dragged, back to the files, each one step (200 kept; the
  selection changed, they go).
- **Photometric (PBR / HDR):** ORTSCandela (cd on its axis), ORTSLumens
  (its flux, spread over its cone or every way when there is no candela),
  ORTSKelvin (its colour; 0: its own colour). The experimental path then
  lights by them: 1 / d², the scene's light being lux over "Lux a unit of
  the scene's light" (20 by default, `renderer/photometric.hpp`). The RTS
  path keeps the lamp's colour and fall-off. Written in the same blocks
  (Light, LightSource); RTS skips them.
- **Shadow priority:** ORTSShadowPriority ( 0..5 ), which lamps get the
  few lamp shadow maps (Graphics, up to 8). 0 never (it lights but throws
  no shadow: a gantry's small side lamps), 1 ordinary (not written), 2 a
  station lamp whose shadow falls into the cab, 5 a floodlight over most of
  the station. The maps go to the lamps lighting most around the player,
  each step doubling a lamp's claim: a floodlight a quarter as bright there
  as an ordinary lamp still wins. The older ORTSNoShadow ( 1 ) reads as 0.
  A lamp outside the cab or salon the eye is in (by more than 0.3 m) and
  without a shadow there (no map, no ray) does not light the room inside:
  it would through the walls. So a station lamp meant to light the cab
  through its windows wants priority 2 or more.
- **Kept in the mod** (the inspector's mod field): a car's lights in its
  companion `<file>.eng.openrts` / `.wag.openrts` (a `Lights` block with
  every light by LightID and an empty `RTSLights`, its other entries kept);
  a shape's lamps in its override `<shape>.openrts` (a `LightSources`
  block in the .sd's syntax). "As in the files" / "As in the .sd" goes
  back.

## FullBright made ordinary, per shape

MSTS's FullBright surfaces (light material -8) take neither the sun nor the
lamps. A platform drawn FullBright is better lit as an ordinary surface, a
sign, a lamp's glass or a gauge's backlight is not, so this is chosen per
shape (the panel's "Light FullBright as ordinary surfaces" for all of them,
which put out the cabs' backlights at night, is gone since v0.45.1). In the
inspector a FullBright material has a
"Lit as ordinary" tick: the change shows at once (the shape is reloaded),
"Save to the mod" keeps it.

- It is saved as `MODS_OPENRTS/<mod>/<shape path>.openrts`, e.g.
  `MODS_OPENRTS/openrts_edits/ROUTES/Kuban_RTS/SHAPES/Platform.s.openrts`
  (the mod's name in the window, remembered; `openrts_edits` at first). The
  shape and the content folders are not touched; RTS does not see it.
- A mod not yet in `openrts.ini` is added to its `[Mods]` (after the
  others): the VFS mounts it from the next start; for this run the change
  is held in memory.
- "Undo the changes" drops what is not saved (the file's override, if any,
  applies again). With every tick taken off, saving removes the file.

### The file

```text
OpenRTSShapeOverride ( 1
	PrimState ( 12 Image ( "platform.ace" ) LightMaterial ( -5 ) )
)
```

- `PrimState ( index ...)`: the primitive state's index in the shape.
- `Image`: the file name of its texture's image, lower case: a check; a
  shape replaced since, whose state no longer draws that image, is left as
  it is.
- `LightMaterial`: MSTS's light material (-5 normal, -6 / -7 shiny, -8
  FullBright, -9 circumference, -11 half bright, -12 dark shade).
- The model loader (`renderer::load_model_asset`) applies it after parsing
  the shape: the state gets a vertex state of its own, a copy of the one it
  shared with that light material, so the others keep theirs
  (`formats::apply_shape_override`). The override file is one of the
  model's dependencies: changed in a mounted mod, the model reloads.

## PBR material (openRTS)

Under the materials, "PBR material (openRTS)" (2026-11-17, PBR stage 4):
a part of the shape (its index, texture, name and node), its material as
drawn with each field's source (RTS, the texture's file, its variant's, the
shape's, the inspector), what was wrong with the material files, and
sliders for roughness, metallic and the reflection's share. A change shows
at once; "Save the material to the mod" writes the shape's material file
(`<shape path>.material.json5`) into the same mod, machine-written, by the
part's steadiest `match` (its name, else its texture and node, else its
index and texture). The format and the rest: [pbr-materials.md](pbr-materials.md).
`--capture-inspect` lists the parts with an openRTS material.

## Code

`viewer/src/inspector.*` (the windows, choosing, the box, saving),
`formats/shape_override.*` (the file), `renderer::find_shape_override` /
`hold_shape_override` (the file or the one held for the run),
`RenderModel::primitives()` / `ModelBounds::min` / `max` (what the
inspector shows and picks by), `TrainView::inspected_cars`. The capture
option `--capture-inspect` opens it and clicks the picture's middle; the
capture prints the choice.
