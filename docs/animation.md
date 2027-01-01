# Skeletal animation and the animation controller

Status: **stages 1–4 and the first users are built** (2026-12-31, "What is
built" below): bones, clips, skinning in both renderers, blending, the
controller, the mods' module `anim`, the people. **The rest is a plan**
(2026-12-20, the developer's request: "some features come only with bones:
write the stage with bones, their animation and an animation controller,
properly"): the procedural nodes, the editor's window, ray-traced skinned
meshes, crowds from textures. It builds on the models'
rigid node animation (below), glTF import (`assets.md`), the editor
(`editor.md`), the graphs (`graphs.md`), the mods' API (`mods-api.md`) and
the passengers' plan (`passengers.md`).

## What is built (2026-12-31)

### A model with bones

- `assets::Model` has a `rig` (`anim::Rig`: joints, bones, clips) and four
  `influences` a vertex (a bone in a byte, a share in a byte). At most 256
  bones and 1024 joints. In a built model (`.orc`) they are the sections
  `SKEL` and `SKIN`; a model without bones has neither, and its triangles go
  to the video card as before.
- **glTF**: skins, any number of clips by name; translation, rotation and
  scale; step, linear and cubic keys; more than four influences brought to
  the four largest. What glTF has no place for is written in an animation's
  `extras`:

  ```json
  { "loop": true, "stride": 1.3, "events": [{ "name": "step", "time": 0.1 }], "curves": { "open": { "times": [0, 1], "values": [0, 1] } } }
  ```

  `loop`: over and over (when nothing is said, by whether its end is its
  beginning); `stride`: the metres the feet go over in one turn of a walk on
  the spot.
- Clips are kept compressed: rotations in 16 bits a number, keys a straight
  line already gives left out, with the error counted in millimetres at the
  bone's end.
- **An FBX's skeleton is still left out** (`assets.md`): through Blender to
  glTF.

### The graph: `<model>.animgraph.json5`

A graph as `graphs.md` has it, `kind: "animation"`. It lies beside the model
under its name (`crane.glb`, `crane.animgraph.json5`); a model with clips and
no graph plays its first one. The nodes at the top are **layers**, the lowest
first.

| Node | What | Its properties |
|---|---|---|
| `clip` | a clip of the model | `clip`; `speed` (a number or a parameter), `loop`, `start` 0–1, `scatter` (each starts at a place of its own), `spread` (0.1: speeds differ by a tenth), `ground_speed` (a parameter in m/s: the clip goes as fast as its `stride` needs), `travel` (a bone whose way over the ground is taken out and becomes the stride) |
| `blend1d` | between its nodes by one parameter | `x`, `smooth` (s), `sync` (they step together, on by default), `ground_speed`; each node inside has `value` |
| `blend2d` | by two | `x`, `y`, the same; `value: [x, y]` |
| `machine` | one of its nodes, a state | `start`; each inside may have `enter`, `exit`: events; the links are transitions |
| `random` | one after another, by chance | `time` (the crossfade); each inside has `chance`, `turns`, `enter`, `exit` |

| Transition | |
|---|---|
| `from`, `to` | states; `from: "*"`: from any |
| `when` | conditions, all of them |
| `after` | not before this much of the state was played (1: its end) |
| `time`, `curve` | the crossfade, s; `smooth` or `linear` |
| `sync` | the new state goes on from the same phase |
| `interrupt` | `any`: another transition may break it off; `forced`: only one from `"*"`; `never` |

| Layer (a node at the top) | |
|---|---|
| `layer` | `over` those below or `add` to them |
| `weight`, `fade` | a number or a parameter, and how fast it follows |
| `mask` | one of the document's `masks`: `{ name, bones, without, soft }`, bones with all that hangs on them |
| `base` | an added clip is counted from its beginning (`start`) or from the pose at rest (`rest`) |

- The file is read again as it changes; everybody goes on by the new one from
  the state of the same name. A wrong file: the reason in the log with the
  line, the old graph goes on; a model whose first graph is wrong stands at
  rest.
- What is by chance is by the figure's own seed: the same for the same one.

### Playing it (C++)

```cpp
auto figure = figures.make_beside(path, model.skeleton(), seed); // viewer/src/animated_figures.hpp
figure->body.animator.set("speed", 1.4f);
figure->body.animator.fire("jolt");
figure->body.distance = metres;                   // farther ones rest longer
figures.work_out(all, frame.pool);                // the poses, on the frame's workers
figures.submit(renderer, model, *figure, place, steady);
for (auto& e : figure->body.animator.take_events()) ...
```

- `anim::Animator` is one that plays, `anim::Figure` with its bones,
  `anim::update` many at once. A turn may be laid over the graph's pose
  (`Figure::turns`: another player's head).
- The bones of those far away are worked out less often: from 20 m at most 60
  times a second, from 100 m 15; nobody's bones while nobody sees them. Time and events
  go on.
- **Mods**: `require("@openrts/anim")` (`mods-api.md`, §1.21), the example
  `sdk/mods/examples/water_crane`: a glTF model with bones, its graph, its
  events.

### On the video card

- The bones' matrices go to the frame's storage buffer the models' nodes
  already use; the four bones and their shares are in the vertices' colour
  attributes, which such a model has no use for. No new binding, no other
  layout: a model without bones costs what it did.
- The same function (`bones_matrix` in `model/interface.wgsl` and
  `model/depth.wgsl`) in the picture, the depth pass and the shadows, in both
  renderers, on Vulkan, DX12 and OpenGL. `openrts.bones_gpu.*` draws a figure
  by its bones and the same one put there by the processor, once an API: the
  pictures must be the same.
- **Motion** for TAA and DLSS: with the matrices of the frame before.
- **Rays** (the new renderer's reflections and thrown-back light) see such a
  model at rest where it stands; its sun shadow comes from the shadow maps,
  and in the shadows of lamps by rays it is not there.

### Who has them

- The people of the platforms and the other players (`passengers.md`,
  `tools/people`): 18 bones; clips made by `tools/people/moves.py`:
  standing, a change of leg, looks about, a phone call, sitting at the desk,
  three gaits.
- A mod's world object whose model has bones.

### Otherwise than planned

- **Rigid models did not become skeletons.** The cars' doors, pantographs
  and wheels keep their own keys as they were: nothing in the RTS part
  changed. One controller for both is still possible: a joint is a node.
- **Its own runtime**, no library; four influences; the clips are openRTS's
  own, made by a script.
- **No reference skeleton with a map of names yet**: openRTS's people share
  their bones' names, each has its clips in its file.

## The models without bones

- **Rigid node animation.** An MSTS `.s` has a hierarchy of nodes
  (matrices) and keys per node (`formats/shape_binary.hpp`,
  `formats/shape_animation.hpp`: rotation by slerp, position linearly,
  animation 0 only). Each vertex follows one node. Doors, pantographs,
  wipers, wheels, bogies, switch blades and looped statics are driven
  this way (`train_view.cpp`, `cab_view.hpp`, `viewer_scene.cpp`).
- **A car's state objects** (2026-12-21; the .sd's `ESD_Exterior_Details`
  `WagonObjects`, `formats::WagonObject`, `TrainView::Car::state_parts`).
  Besides the wheel chocks (`DragA` / `DragB`, shown by the chock flags):
  `BrakePipeA/B`, `ChargingPipeA/B`, `EndValveA/B`, `EPBrakeA/B`,
  `SMECableA/B`, `HVCableA/B`, `CouplingLockA/B` and `Handbrake`. Their
  `ChildNodes`, with every node under them, take the frame of the car's
  state, moving there over `AnimTime` (none or 0.001: at once); an object
  with a `Shape` of its own (a tail disc, `DISK.s`; the ВЛ82м's `ryk.s`
  with its `ChildNodes` in it) is drawn at its `Position` / `Direction`
  while the state shows it. What was found on the test install's 3,500
  cars:
  - **The state is the flag as the car keeps it** (ts.h `Wagon` flags):
    a hose (`BrakePipe`, `ChargingPipe`) and the EP line 1 while
    disconnected, an end cock 1 while closed; the cables (`SMECable`,
    `HVCable`) 1 while connected; the handbrake 1 while on; the coupler
    lock 1 while the coupler is held open (one car has it: PROBABLE).
    Checked by the shapes' key frames: with `StateKeyFrames ( 1 0 )`
    state 1 gives frame 0, where the 2ВЛ60К's `CLOS_TMA`, the 750 mm cars'
    and the ЭД9М's `TM_CLOSE` hang at the end and the joined `OPEN_TMA` /
    `TM_OPEN` hose (out past the end, reaching for the next car) is put
    away inside the body; at frame 1 the other way round. And the 400
    cars with a tail disc on `BrakePipeA` (`Shape ( DISK.s )`,
    `FirstStateInvisible ( 1 )`) show it at a train's free end only.
    Before, nothing moved and every car stood in its shape's rest pose,
    which for these is frame 1: a lone 2ВЛ60К had its hoses joined.
  - **A tail disc for the cars without one** (2026-12-28, testers: "the
    disc always at the train's tail"; `assets/tail_disc.hpp`). Of the test
    install's 6,161 freight cars 1,846 name a disc of their own (on
    `BrakePipeA/B` or, where those are the hoses, on `ChargingPipeA/B`);
    on the others RTS shows nothing. A freight car without a disc, without
    `Lights` and not of a locomotive's folder gets the shared
    `GLOBAL\SHAPES\DISK.s` at both ends, by the same rule of the hose. Its
    place comes from the car's model: the outermost flat patch of the end
    right of the coupler (0.75 to 1.2 m off the middle, 1.05 to 1.45 m
    high), the disc 1 cm off it. The authors' own stand 0 to 2 cm off the
    same face. No such patch (narrow gauge flats and tanks, 43 cars): no
    disc. `openrts-train-check <root> --tail-discs [all]` lists it all.
  - **`StateKeyFrames ( f0 f1 .. )` has a frame per state, no count**
    (RTSFileReference: "as many values as the object has states", -1 not
    drawn); every car of the install gives `NumStates` values. openRTS
    read the first as a count and dropped it until 2026-12-21.
  - **`StateKeyFrames` rule over `FirstStateInvisible`** (INFERRED: many
    cars have both, `TM_CLOSE TM_OPEN`, `( 1 0 )`, `FirstStateInvisible
    ( 1 )`; were state 0 hidden, their joined hose, moved into place only
    at frame 1, could never show). Without `StateKeyFrames`,
    `FirstStateInvisible` hides state 0 and the states spread over the
    nodes' key frames (state 1 of 2: the last frame; a passenger car's end
    cock handle turning over its frames 0..6).
  - **A is the car's own front** (its shape's +z end), B its rear, by the
    name: every car checked has its `DragA`, `EndValveA`, `BrakePipeA` at
    +z; the ВЛ82м's `ryk.s` parts sit near z 0 and only the name tells.
    The flags go by the train's front, so a turned car's A is its end
    towards the train's rear.
  - **A keyed node nothing moves stands at frame 0** (2026-12-22): not
    wheels, bogies, pantographs, doors, chocks or a state object's, and
    no cargo opening it. Its rest matrix is the pose it was exported in,
    which can be any frame. The 2ВЛ60К's `EPTA` / `EPTOA` (the cables
    between its sections and their caps, under `RYKA`) are keyed out and
    in at frames 0 and 1 and named by no `WagonObject`: RTS shows the caps
    at every end, the rest pose showed the cables hanging at the outer cabs.
  - **An end's cables without a `WagonObject`** (2026-12-22): the keyed
    nodes nothing else moves under the parent node of an end's hoses and
    cocks (the 2ВЛ60К's `RYKA`, holding `BrakePipeA`, `ChargingPipeA`,
    `EndValveA`), on a car with `SMECable` at that end, show its SME cables
    as an `SMECableA` / `B` would: frame 0 apart, the last joined. Between
    the 2ВЛ60К's sections the cables hang joined, the outer cabs keep their
    caps (RTS shows the caps there too).
  - **Not done:** a transition between frames of a node the state hides
    (it goes at once), and `NumKeyFrames` (the nodes' own last key frame
    is used).
- **The GPU side.** A posed instance writes every node's world and normal
  matrix into one storage buffer a frame (`GpuLocal`, 128 B a node,
  `model_renderer.cpp`); a draw range reads `locals[instance.locals +
  draw.matrix_index]` (`model/interface.wgsl`, `depth.wgsl`).
- **glTF** (cgltf, `assets/src/gltf_import.cpp`): nodes, meshes, PBR
  materials, LODs; for a model without a skin the translation and rotation
  channels resampled to 30 fps rigid keys. Morph targets are dropped with a
  warning.

## What bones bring

- **People:** other players' avatars (standing, walking, sitting, in the
  cab; placed relative to their car, so people standing in a moving train
  no longer jump), passengers (`passengers.md`), station staff, the
  assistant who walks the train (an idea).
- **Cabs:** the driver's hands on the controls (IK to the handle the
  player moves), a head turning to the mirror.
- **Rolling stock:** a pantograph as a chain that reaches the real contact
  wire height; hoses and cables as sagging chains, coupled or hanging
  (the `.sd`'s `BrakePipeA/B`, `HVCableA/B` items not drawn yet); coupler
  heads; brake rigging following the cylinder's stroke.
- **The world:** semaphore arms and barriers with their linkage, cranes,
  a few "hero" trees (forests sway by vertex wind instead,
  `vegetation.md`).

## The design (2026-12-20)

### Data

- **Skeleton:** joints (name, parent, rest pose as translation, rotation,
  scale; the inverse bind matrix), at most 256 a skin. Stored in the
  model's cache next to its meshes.
- **Skin:** per vertex up to 4 joints (u8 or u16) and weights (unorm8,
  summing to 1) in a vertex stream of their own, so unskinned models pay
  nothing.
- **Clip:** tracks per joint (translation, rotation, scale; step, linear
  or cubic), plus float curves (a door's openness, a sound's volume) and
  events at times (a footstep, "the hand is on the handle"). Keys are
  kept compressed: rotations as quantised quaternions (3 × 16 bit), keys
  that a straight line already gives dropped within a tolerance per joint
  (a finger may err more than a hip).
- **Rigid models are skeletons too:** an `.s` node is a joint with all its
  vertices at weight 1. Today's door and pantograph keys become clips, so
  one controller drives both kinds and nothing of the MSTS tier changes.

### Import

- glTF 2.0 skins and animations: all channels (scale too), cubic spline,
  more than 4 influences reduced to the 4 largest and renormalised,
  several animations per file as named clips.
- Other formats (FBX, BVH motion capture) through Blender to glTF; no FBX
  reader of our own.
- A **reference humanoid skeleton** of openRTS's own (joint names and
  rest pose), with a name map at import, so every person shares clips:
  a walk made once plays on every passenger model.

### Runtime

- **Pose evaluation:** sample the clips into local poses, blend, then
  local → model → world matrices × inverse bind into the palette. Data
  laid out by joint arrays (structure of arrays), so a job does many
  joints at once; poses evaluated in parallel on the workers, written
  into the frame's storage buffer like today's node matrices.
- **Blending:** linear and spherical (shortest-way quaternions), additive
  layers (breathing, a nod over a walk), masks per joint (the upper body
  waves while the legs walk), crossfades.
- **Root motion:** a walk clip's own motion taken out of the hips and
  given to the character, so feet do not slide; or in-place clips with
  their speed matched to the path (the crowd).
- **Level of detail:** near characters every frame; farther every 2nd or
  4th frame with the pose interpolated; fewer joints far (fingers, face
  off); far crowds as vertex-animation textures baked from the same clips
  (`passengers.md`), cards past that.

### The animation controller

An asset of its own, `*.animgraph.json5` beside the model (hot reloaded as
the other assets, `assets.md`):

- **Parameters:** float, int, bool, trigger. Set by the game (a car's
  door state, a pantograph's raise, a player's walking speed), by mods
  (Luau) and by replicated components; never by the frame rate.
- **Layers:** a base layer and override or additive layers with a joint
  mask and a weight.
- **State machines:** states holding a clip, a blend space or another
  machine; transitions with conditions on parameters, a crossfade time,
  an exit time, rules for interrupting a running transition; "from any
  state" transitions; states synchronised by normalised time (the feet
  stay in step when walk turns into run).
- **Blend spaces:** 1D (idle → walk → run by speed) and 2D (speed and
  direction).
- **Procedural nodes:** two-bone IK (feet on a platform's edge or a step,
  hands on a handrail or a handle), look-at and aim (a head following the
  camera or a signal), spring chains (hoses, cables, a bag), ground
  alignment.
- **Events** out of clips: to the sound (footsteps, a door's clunk), to
  mods (`anim` events), to the game (the hand reached the handle).

### The renderer

- **Skinning in the vertex shader:** the four joints' palette matrices
  weighted; the normal matrices the same way. The depth pre-pass, the
  shadows and the reactive mask use the same code, or shadows and the
  pre-pass would not match the picture.
- **Motion vectors:** the last frame's palette kept, so a waving arm has
  its own motion for the TAA and DLSS (today's motion vectors know only
  the camera and the trains' boxes).
- **Ray tracing:** near skinned meshes skinned by a compute pass into a
  buffer and their BLAS refit each frame (a distance and a count limit);
  far ones keep their bind pose in the BLAS or are left out of the rays'
  shadows.

### Network

Animation stays on each computer. Only the inputs travel: a player's
posture and speed (with the place relative to the car), a passenger's state from the shared seed and the server's
counts, a car's components as today. No pose is ever sent.

### Tools

- **The editor's Graph window** (built 2026-12-31, `graph-editor.md`): the
  controller's graph (states as nodes, transitions as arrows), a model beside
  it that plays it, its skeleton, the parameters live; saving the
  `.animgraph.json5`; MCP tools for the same (`graph_open`, `graph_read`,
  `graph_edit`, `graph_preview` and others). Not there: scrubbing one clip,
  watching a graph of the running game.
- **The inspector (F5)** shows a character's current states, weights and
  parameters live.

## Stages

Each stage ends with its tests and checks, as the editor's stages. Built
2026-12-31: 1 to 4; of 6 the motion vectors; of 7 the editor's window and its
MCP tools; of 8 the players and the platforms' people.

1. **Data and import.** Skeleton, skin and clip types; glTF skins and
   animations kept (all channels); the cache. Tests: a glTF made in the
   test (a bending tube of 3 joints) read back with its weights and keys;
   an `.s` read as a rigid skeleton gives the same matrices as today.
2. **GPU skinning.** The joints and weights stream; the palette in the
   frame's buffer; skinning in the model, depth and shadow shaders. Tests:
   the GPU's skinned vertices match a CPU reference; 100 characters × 60
   joints within a frame budget set first (a stable 60 FPS the floor,
   120 the aim, as for the other heavy effects).
3. **Playback and blending.** Sampling, blending, additive layers, masks,
   root motion, parallel evaluation, LOD rates. Tests: known poses at
   known times; blending weights summing; a crossfade's middle frame.
4. **The controller.** The graph asset, parameters, layers, machines,
   blend spaces, transitions, events, hot reload; the C++ API and the
   mods' `anim` module (`mods-api.md`). Tests: transitions by condition
   and exit time, synchronised states, events once per pass.
5. **Procedural.** Two-bone IK, look-at, aim, spring chains, ground and
   foot alignment, hands to cab handles.
6. **The renderer done properly.** Motion vectors from the last palette,
   ray-traced shadows of near characters (compute skinning, BLAS refit),
   the vertex-animation-texture baker for crowds (`passengers.md`).
7. **Tools.** The editor's Graph window, MCP tools, the inspector's
   live view.
8. **First users.** Other players' avatars in the network game (walking,
   standing, sitting, relative to the car); then passengers; then the
   driver's hands in the cab; then rolling stock (pantograph chains,
   hoses).

## Questions of the plan

Answered 2026-12-31: our own runtime; our own people and clips, made by a
script; four influences.

1. **Our own runtime or a library?** ozz-animation (MIT) does sampling,
   blending, compression and IK jobs well, but brings its own offline
   format beside our cache and glTF import. Suggested: our own, with the
   same ideas (joint arrays, compressed keys); the controller is ours
   either way.
2. **Where the people and their clips come from:** modelled by the
   project's people, bought, or free libraries under licences that allow
   redistribution (each one's licence checked).
3. **4 or 8 influences a vertex.** 4 is enough for bodies and machinery;
   8 only for faces, which are not planned.
