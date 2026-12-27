# Grass, bushes and trees: a plan

Status: **a plan only** (2026-12-20, the developer's request: "a grass editor
in the editor, and bushes and trees need to come alive somehow: modelled or
procedural, but procedural done with sense"). No code yet. It builds on the
grass (`grass.md`), the forests (`world-objects.md`), the weather
(`weather.md`), the editor (`editor.md`) and the skeletal animation plan
(`animation.md`) for the few trees that need bones.

## What there is today

- **Grass:** blades grown on the CPU in 4 × 4 m cells, instanced per ground
  patch, only in the new renderer (`grass.md`). Where it grows comes from
  the route's `.rtst` or a test of the ground's colour. Objects' boxes
  keep it out (`grass_blockers`). Native painted tiles get no grass of
  their own (`editor.md`).
- **Grass wind is a fake:** two sines in a fixed direction, a fixed
  strength (`terrain.wgsl`, `terrain_renderer.cpp`), not the weather's
  wind.
- **Forests:** each MSTS `Forest` object baked into one mesh of crossed
  quads (`forest_shape.cpp`); trees and bushes placed as `.s` objects are
  ordinary instanced models. **Nothing sways.**
- **The weather's wind** (direction, speed) moves rain, snow, smoke and
  snow dust (`weather.md`); dynamic weather does not change it yet.

## The parts

### 1. One wind for the whole world

- The wind's direction and speed from the weather (and changed by the
  dynamic weather), with **gusts**: a slow noise moving across the world
  with the wind, so a gust runs over a field and through a tree line as a
  wave, neighbours in step, not each plant on its own sine.
- **Trains make wind too:** a few moving boxes (the trains near the eye)
  push the air beside the track: grass and bushes lean away as a train
  passes and swing back after it.
- One place on the GPU (a small buffer and a noise texture) read by grass,
  bushes, trees, flags, and the weather's particles as today.

### 2. Trees and bushes that sway, done with sense

Not every vertex on its own sine: a plant moves as a whole and in parts.

1. **The trunk bends** with the wind and the gust at the plant's place:
   the higher above its base, the more (as height squared), stiffer for
   tall trees.
2. **Branches sway** around that, each with its own phase (from where it
   sits relative to the trunk).
3. **Leaves flutter** fast and small.

Where the weights come from:

- **MSTS trees and bushes** (crossed cards, `.s` models) carry nothing,
  so the weights are worked out when the model loads: the base is its
  lowest point, the height its bounds, the trunk the vertical line
  through its middle; parts with cut-out (alpha) materials are leaves,
  opaque bark only bends. Each instance gets its phase from its place.
- **Native trees (glTF)** may carry painted weights in a vertex colour by
  a written convention (for example: red the branch's sway, green the
  leaves' flutter, blue the phase); without them the same guess as
  above.

What must go with it:

- The depth pre-pass and the shadows move the same way, or shadows would
  stand still under a moving tree.
- The TAA and DLSS need to know these pixels move: first through the
  reactive mask (swaying leaves take more of the new frame), later
  through real motion vectors (the last frame's sway is cheap to compute:
  the same formula a frame earlier).
- The rays' BLAS stays in the rest pose: a small mismatch of the rays'
  shadows under a swaying crown is accepted.

### 3. The grass editor

- **A grass mask per tile**, as the holes and water masks (`editor.md`):
  2 m cells, four kinds in its four channels. Where a tile has a mask,
  it decides; where none, the `.rtst` and the colour test as today, so
  RTS routes keep their grass and native tiles finally get some.
- **Kinds of grass** in `GRASS/*.grass.json5`: height range, blade width,
  base and tip colours, density, a share of flowers, stiffness in the
  wind, the seasons it shows in. The first four: meadow grass, tall weeds
  (the railway's verges), flowers, reeds for wet places.
- **Tools:** a brush (paint, erase, a kind, a strength), "fill by the
  ground's texture", "clear along the track" (the bed and its shoulders),
  the live picture in the editor's view. Undo per tile like the terrain's
  strokes; an MCP tool (`grass_stroke`).

### 4. Forests and bushes placed by brush

- **A scatter brush:** species and their mix, density, clumping (noise, so
  a forest has glades and thickets), rules by slope and height, and the
  railway's clearance (the right of way kept clear at a set distance from
  the track, as `forest_clearance` already does for MSTS forests).
- Stored per tile as lists of instances (species, place, turn, size,
  seed). Drawn with GPU instancing and culling, levels of detail ending
  in impostors far away; the grass keeps out of trunks.
- MSTS `Forest` objects stay as they are; the brush is for native routes
  and for the openRTS layer over an RTS route.
- **Built 2026-12-25** (the editor's stage 8, part 1, `editor.md`): the
  brush (a mix of models with their shares, the density, clearings by
  noise, the rules by slope and height, the track's clearance, an
  eraser, a seed) and the lists of instances per tile
  (`Scatter/<x>_<z>.scatter.json5`, built into `.orc`). For now the
  instances are drawn as their tile's static placements: instancing of
  their own with culling, the levels of detail, the impostors and the
  grass kept out of trunks wait.

### 5. Trees: modelled or procedural

Both feed the same pipeline (glTF, PBR materials, LODs, impostors, wind
weights); the question is who makes the shapes.

- **Procedural, done with sense:** a generator in the editor that grows
  a tree once and bakes it, never at run time: species presets for this
  part of the world (birch, pine, spruce, oak, aspen, poplar, willow;
  bushes such as lilac, acacia, sea buckthorn along the tracks), a
  branching that follows light and space (branches avoid each other and
  reach for the open side), leaves as cards from an atlas, bark as PBR
  materials. It knows its own branches, so its wind weights are exact,
  and it bakes the LODs and the far impostor itself. Seasons from the
  same tree: autumn colours, bare in winter, snow on the branches. A seed
  gives a variant; a species keeps a handful of baked variants, not a
  unique tree each.
- **Modelled:** artists' trees in Blender, with the vertex-colour wind
  convention; the editor still makes the LODs and impostors.

## Stages

1. **The world's wind.** The weather's wind and gusts in one place; the
   grass uses it instead of its fixed sines; the dynamic weather changes
   it. Check: a gust seen running over a field.
2. **Sway for what exists.** MSTS trees and bushes sway with weights
   worked out at load; shadows and the pre-pass move with them; the
   reactive mask for the TAA. Check: the cost on the Uspensk flight
   within the frame budget; no swimming shadows.
3. **The grass editor.** The mask, the kinds, the brush and the fills,
   MCP; grass on native tiles.
4. **Trains' wind.** Grass and bushes beside the track lean as a train
   passes.
5. **Forests by brush.** The scatter tool, instance lists per tile,
   GPU instancing with impostors. Built 2026-12-25: the tool and the
   lists (`editor.md`, stage 8); the instancing and the impostors wait.
6. **The tree generator** (or the modelled trees' pipeline, as decided):
   species, LODs, impostors, seasons, exact wind weights.

## Open questions

1. **Procedural or modelled trees first?** Suggested: stages 1–3 first
   (they make the existing content come alive and need no new models),
   then the generator, since one generator serves every route and keeps
   the wind weights exact.
2. **The kinds of grass:** are meadow, tall weeds, flowers and reeds the
   right first four?
3. **Textures for leaves, bark and grass:** made by the project, or free
   libraries under licences that allow redistribution (each one's licence
   checked).
