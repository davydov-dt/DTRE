# Editor scenes: objects and components (design)

Status: the model, the reflection and the file are built (2026-12-05,
step 1 of the common order, `roadmap.md` §9): the `reflect` and `scene`
modules, the test `openrts.scene`; nothing uses them in the game yet. The
editor on them and the rest: `editor.md` (2026-12-05). The base the openRTS editors
(the map editor first, then train and cab: `roadmap.md`, `inspector.md`)
keep their data in, and the way that data goes to a file and back. The
files they use are assets (`assets.md`). Modelled on Unity's GameObjects and
components, kept simple. **Proposed** marks what is suggested; what is
settled is at the end.

## The model (built 2026-12-05)

- **Scene:** what one file holds: a list of objects. A route's openRTS layer,
  a car, a cab, a station are each a scene.
- **Object** (Unity's GameObject):
  - `id`: a 64-bit number, stable, written in the file (Unity's fileID);
    new objects get a random one, so two people adding objects to copies of
    one scene do not clash;
  - `name`, `active`;
  - `parent`: an object of the same scene or none; children in order;
  - its components, in order. Every object has one `Transform`.
- **Component:** a C++ type with its fields: `Transform` (position,
  rotation, scale under the parent), `Model` (any imported model, a `.s`
  or a glTF: the importers turn both into one representation,
  `assets.md`), `Light`, `MstsLink` (a converted object's tile and UiD),
  later `Collider`, `Signal`, `Track`, `Script` (Luau), a car's parts
  (`visual-parts`). One kind of component per type name.
- **Registry:** type name → how to make it. The editor's "Add component"
  lists it; the loader makes components by it. A plugin or a pack adds its
  own types to it.

```cpp
namespace openrts::scene {           // include/openrts/scene/scene.hpp
class Object {
public:
    ObjectId id() const;
    std::string name;
    bool active = true;
    Object* parent() const;
    std::span<Object* const> children() const;
    Transform& transform();
    std::span<const std::unique_ptr<Component>> components() const; // the Transform first
    Component* find(std::string_view type_name) const;  // an unknown type's too
    template <typename T> T* get();  // nullptr when it has none
    template <typename T> T& add();  // one of each type: the one it has
    bool remove(const Component&);   // not the Transform
};
class Scene {
public:
    Object& create(std::string name, Object* parent = nullptr, ObjectId id = 0); // 0: a new random id
    void destroy(Object&);            // with its children
    bool set_parent(Object&, Object* parent); // under its own subtree: refused
    Object* find(ObjectId);
    std::span<Object* const> roots() const;
    std::vector<Object*> ordered() const;     // each before its children, as the file has them
};
}
```

- **Components** (`scene/components.hpp`): `Transform` (position
  `dvec3`, rotation `quat`, scale `vec3`), `Model` (`file`, an asset's
  path), `Light` (colour, intensity, reach, half angle, cone or sphere),
  `MstsLink` (`tile_x`, `tile_z`, `uid`), and `Unknown` for a type not
  known. `register_scene_components(Registry&)` adds the first four.
- A component type: `struct Light final : scene::ComponentOf<Light>`
  with `describe(reflect::Type<Light>&)` beside it.

Not a runtime ECS: the scene is what the editor edits and what is loaded.
The game builds its own structures from it (the renderer's objects from
`Model` / `Light`, the simulation's cars from a car's components),
as now from `.w` and `.eng`. The simulation keeps its typed components
(`car-architecture.md`: "not a general ECS").

## The reflection: one description for everything (built 2026-12-05)

A type is described once, in a function beside it (the type knows nothing
of it), and that one description writes the file, reads it back, keeps
undo and compares; later it draws the inspector, makes the Luau handles,
the network's replicated fields and MCP's schemas: what Unity gets from
its reflection. It grew out of the `fields()` this design first had, as
the plan of the mods' API asked (`scripting.md`, "The reflection").

```cpp
struct Light final : scene::ComponentOf<Light> {
    glm::vec3 colour{1.0f};
    float intensity = 1.0f;
    float range = 25.0f;
    float half_angle = 30.0f;
    LightKind kind = LightKind::cone;
};

void describe(reflect::Type<Light>& type) {
    type.name("Light");
    type.field("colour", &Light::colour, {.label = "Colour", .min = 0.0, .colour = true});
    type.field("intensity", &Light::intensity, {.label = "Intensity", .min = 0.0});
    type.field("range", &Light::range, {.label = "Reach", .unit = "m", .min = 0.0});
    type.field("half_angle", &Light::half_angle, {.label = "Half angle", .unit = "°", .min = 0.0, .max = 90.0});
    type.choice("kind", &Light::kind, {{LightKind::cone, "cone"}, {LightKind::sphere, "sphere"}}, {.label = "Kind"});
}
```

- **`reflect/reflect.hpp`:** `Type<T>` has `name`, `field` (`bool`,
  whole numbers of any width, `float`, `double`, `std::string`, `glm`
  vectors and `quat`, `ObjectRef`, `AssetPath`, `std::optional` of one
  value, `std::vector` and `std::array` of any of them or of described
  structs, a described struct), `choice` (an enum by names), `property`
  (a getter: read only, not in the file; a getter and a setter: in the
  file) and `renamed` (an old field name still read). `type_of<T>()` makes
  the description once.
- **Methods and events** (built 2026-12-19): `method` (a member function,
  or a function with the object first, called by `reflect::Value`s: single
  values in, one out, a trailing `std::optional` parameter may be left
  out; or only its name, side, phase and signature when the caller binds
  the body itself) and `event` (its name, side and signature). Each has a
  side (`both`, `server`, `client`); a method a phase (`read`, `command`).
  The Luau handles call and connect them by the description
  (`mods-api.md` §6.4).
- **Versions** (built 2026-12-19): `version(n)` and `migrate(from, step)`.
  The members of a type above version 1 are written with `version: n`
  first; a type of version 1 writes none, so the files there are stay as
  they are. Reading an older version runs the steps from it up, in order,
  on a copy of the members as the file has them (`rename_member`,
  `take_member`, `set_member`, or the JSON5 by hand), then reads them; a
  newer version's members are read as far as known, with an issue. A
  versioned type has no member named `version`, and a step from a version
  the type never left is a `std::logic_error` at the first `type_of<T>()`.
  `Reading::live` reads the values of a running game (the network's) with
  no migration.
- **Values:** a member's `get` and `set` by `reflect::Value` (none, bool,
  whole, real, text, vector): a whole number out of its width, a name not
  among the choices, a read-only property refused. The inspector, the
  Luau handles and the network will use them.
- **The file's side:** `to_json5` and `from_json5` (a float's numbers with
  as few digits as read back the same float; a wrong value an issue with
  its place, the default kept; a member not known kept for the caller).
  `reflect/binary.hpp`: a JSON5 tree as bytes (built scenes, undo's
  snapshots).
- **The metadata** (label, unit, range, colour, the kind of asset) is only
  for the inspector and the tools; the file holds names and values.
  `replicated` and `initial` say what the network sends
  (`replicated_to_json5`: every replicated field of a new object, then the
  changed ones; an `initial` one only the first time); `internal` keeps a
  field (an index, a database node) out of Luau while it is saved and
  edited as any other. The labels and units are English, shown through `tr()`; their
  Russian is in `ui/src/text_fields.cpp`, and `openrts.scene` checks every
  described type's.
- **Described so far:** the scene's components; the cars' doors, lights,
  pantographs and cargo (`car-architecture.md`); the track's components
  and items. With methods and events: what Luau sees of an object, of a
  component and of a `Visual` (`mods/src/object_modules.cpp`).

## The file

JSON5 (settled), like the materials (`pbr-materials.md`, `core/json5`): comments, a
comma after the last item, diffs that read, an error with its line and
column. `<name>.scene.json5`.

```json5
// openRTS scene
{
  format: "openrts.scene",
  version: 1,
  objects: [
    { id: 4503599627370517, name: "Станция", components: [
        { type: "Transform", position: [1024.5, 12, -340.25], rotation: [0, 0, 0, 1], scale: [1, 1, 1] },
    ]},
    { id: 1125899906842701, name: "Фонарь", parent: 4503599627370517, components: [
        { type: "Transform", position: [3, 0, 5], rotation: [0, 0, 0, 1], scale: [1, 1, 1] },
        { type: "Model", file: "ROUTES/Kuban_openrts/SHAPES/lamp.s" },
        { type: "Light", colour: [1, 0.9, 0.7], intensity: 1, range: 25, half_angle: 30, kind: "cone" },
    ]},
  ],
}
```

- **Flat:** the objects in one list, the tree by `parent`, in order (Unity
  does the same): each object before its children, in the hierarchy's
  order. A change to one object is one place in a diff, and merges stay
  easy. A parent written after its child (a file edited by hand) is still
  found.
- **One line per component;** one longer than 160 characters a member per
  line. `parent` only under a parent, `active` only when `false`.
- **Every field is written,** defaults too: the file says what it means even
  after a default changes.
- **Ids** are whole numbers below 2^53, so a JSON5 number holds them
  exactly.
- **Position** in double (`glm::dvec3`): a route's scene in the route's
  metres, its tiles included, without losing millimetres. Rotation as a
  quaternion; the inspector shows degrees, as Unity does.
- **Asset references** by VFS path (`vfs.md`), not GUIDs: MSTS content is
  found by path, and a mod's file wins over the route's as everywhere.
- **What it does not know it keeps:** a component of an unknown type (a
  plugin missing, a newer build's) and an unknown field are kept as they
  were read and written back as they were (Unity's "missing script").
  The inspector shows them as text that cannot be edited.
- **Errors:** a bad file does not load, with the line and column (not
  JSON5, another format, a newer version, an id missing, past 2^53 or
  twice). Warnings, with the object and the place: a field of a wrong type
  or out of range (the default kept), a parent not found or under its
  child (made a root), a component twice or with no type (left out).
- **Version:** `version` for the whole file; a newer one is refused. A
  renamed field: `renamed()` in its `describe`; a renamed type:
  `Registry::renamed()`. A component type's own version (built
  2026-12-19): `version: n` among the component's members when its type is
  above version 1, `{ type: "barrier/Barrier", version: 2, open: false }`;
  an older one is migrated as it is read (the type's steps; a mod's class:
  its `Migrate`), a newer one is kept whole with a warning, as a type not
  known is, and written back as it was.
- **Plain JSON** for MCP (`save_scene(scene, {.strict = true})`): keys
  quoted, no comment, no comma after the last item; it reads back the same.
- **Source and built:** the JSON5 file is the source, kept in the project
  (`editor.md`, 2.3). Building turns it into a binary scene
  (`<name>.scene.json5.orc`), and that is what the game reads. Built
  (`build_scene`, `load_built_scene`): the same tree in bytes (`ORTB`, a
  string table, tags; whole numbers as varints, a float's as 4 bytes),
  members by name, so a newer build reads an older one's; JSON5 → built →
  JSON5 gives the same text. 10^5 objects (29 MB of JSON5, 11 MB built)
  load in about 0.45 s from JSON5 and 0.28 s built (Release, one thread).

## Prefabs (built 2026-12-25)

A scene used as an object of another one: a platform with its lamps and
benches, a mast with its insulators. The prefab is a scene file of the
project, `<name>.prefab.json5` in any folder of `Content`. Where it stands
there is an object with a `Prefab` component, a copy of it:

```json5
    { id: 500, name: "Platform 2", components: [
        { type: "Transform", position: [120, 12.4, -33], rotation: [0, 0, 0, 1], scale: [1, 1, 1] },
        {
          type: "Prefab",
          prefab: "Prefabs/platform.prefab.json5",
          overrides: [
            { object: 11, component: "Light", field: "range", value: 60 },
            { object: 12, field: "active", value: false },
            { object: [22, 11], component: "Model", value: null },
          ],
        },
    ]},
```

- **Its parts** are made when the scene is read (`expand_prefabs`,
  `scene/prefab.hpp`): the prefab's objects under the copy, each with a
  `PrefabPart`, never written into the scene. The prefab changed, every
  copy follows. A part's id is made of the copy's id and its own in the
  prefab, so it is the same at every reading.
- **Overrides:** what this copy has otherwise. `object` is the object's id
  in the prefab; in a prefab inside it, a list: the ids of the copies on
  the way, then the object's. With `component` and `field`, one value;
  without `component`, the object's `name` or `active`; without `field`, a
  whole component: its fields put it on, `null` takes it off. An entry
  this build does not know, or with nothing to act on now, is kept as it
  is.
- **An override stays** when the prefab comes to have the same value: it
  goes when the value is set back by hand, or "Revert"ed.
- **One file, one prefab:** `Prefabs//a.prefab.json5`,
  `./prefabs/A.prefab.json5` and `Prefabs\a.prefab.json5` are one
  (`prefab_key`); the editor writes the name as the file has it, with `/`.
  A name that leaves `Content` or is no UTF-8 is no prefab's.
- **Nested:** a prefab may hold copies of others. The outer copy's
  override goes over the inner one's. A prefab inside itself is refused,
  the way round told: "a > b > a". So are more than 32 prefabs one inside
  another and more than 100,000 objects in one, those inside counted
  (`prefab_depth_limit`, `prefab_parts_limit`): no part of such a prefab
  is made.
- **Missing or broken:** the copies stay in the file with their
  overrides; the editor says what is wrong with the prefab, and the build
  fails for the scenes using it, their last output kept.
- **The build** puts plain objects in place of the copies
  (`bake_prefabs`): the game and the server know no prefabs. The bytes of
  the prefabs a scene uses are part of its key in `Library/build.db`, so a
  prefab changed builds again the scenes with it and no others.
- **The parts' UiDs** go from `0x20000000` up, made of their ids
  (`assets::link_prefab_parts`): the same in the editor and in the built
  route, never one of the tile's own objects'.
- A scene without prefabs is read, written and built as before, byte for
  byte.
- Not yet: objects on the track (signals, posts, crossings) in a prefab;
  an override written for an older version of a component is not migrated.

## Blocks (built 2026-12-31)

A figure of the map editor (`editor.md`, "Figures" and "Blocks") is an
object with a `Block` (`include/openrts/scene/block.hpp`): a convex body,
what is inside all of its faces. A cube, a wedge, a cylinder and a block
drawn by hand differ in their faces only.

```json5
{
  type: "Block",
  faces: [
    { normal: [0, 1, 0], distance: 3, material: "Materials/brick.material.json5", step: [1, 1], shift: [0, 0], turn: 0 },
    { normal: [0, -1, 0], distance: 0, material: "", step: [1, 1], shift: [0, 0], turn: 0 },
  ],
  rounds: [
    { centre: [0, 0, 0], radius: [1, 0, 1], sides: 24, smooth: true, material: "", step: [1, 1], shift: [0, 0], turn: 0 },
  ],
  anchor: [-1, 0, -1],
}
```

- **`faces`:** the flat ones: `normal` out of the block, `distance` from
  the object's origin along it (metres). At most 128.
- **`rounds`:** the round ones, one line a side: a zero in `radius` is the
  way a cylinder goes (its ends are flat faces), none is a ball. `sides`
  chords make it; `smooth` lights it as the curve.
- **The look** of either: `material`, a shared material's file ("" none);
  `step`, how many metres one picture covers across and up; `shift`,
  metres; `turn`, degrees.
- **`anchor`:** the place the pictures are measured from, so they stay where
  they are when the block's size or its origin changes.
- The origin is the middle of the bottom; the object's scale is not the
  figure's size. Fields a newer build wrote, in a face too, are kept.

## The map editor (the first one; the user, 2026-12-04)

- **In the game:** an edit mode of the game itself, the world already
  loaded; it needs the hot reload of everything it changes (`assets.md`,
  "Hot reload").
- **openRTS maps only.** MSTS, Open Rails and RTS routes are not edited:
  for them only what the inspector does now (`inspector.md`: the lamps and
  their `.openrts` files). Editing over an RTS route (its `.w` objects
  changed by UiD) would be patch upon patch; an RTS route is converted
  into an openRTS one instead (below), and that one is edited.
- **A map is scenes by tile:** one scene for each world tile (2048 m, as
  the `.w` files), `Scenes/tiles/<x>_<z>.scene.json5` in the project, and
  `Scenes/route.scene.json5` for the route itself and what spans tiles;
  building puts them into the route (`editor.md`, 2.3). They are loaded
  around the camera as the `.w` files are now. Positions in a tile's scene
  are in that tile's metres.
- **Tools:** a model dragged from the Assets window onto the ground or the
  track; a gizmo to move, turn and scale (the lamp gizmo's handles,
  `inspector.md`); snapping to the ground and to the track; copy, delete,
  undo.
- **What is edited is what is played:** in the editor the game runs the
  project's scenes live, so a placed object is in the game as it was put,
  at once; a built route holds them in binary.
- Terrain, track and the objects on the track: `editor.md`, stages 3–5.

### The layout: the game in a window of its own (proposed; the user, 2026-12-04)

As in Unity or Unreal: with the editor on, the game is not under the
windows but one of them, in Edit and Play tabs docked among Hierarchy,
Inspector, Log and Assets (`editor.md`, stage 1).
- **Docking:** ImGui's docking branch (`v1.91.9b-docking`, the same
  version, a superset of the present one, so the windows there now keep
  working; the build pins `v1.91.9b` from master now, the switch is stage
  1). A dock space over the whole program's window; every window
  (the editor's and the present ones: Train, World, Performance, the
  inspector) docked, tabbed, floated or closed; the layout kept in the
  user data folder, with a "Reset the layout" for the default one.
- **The game's window:** the scene drawn into a texture the size of that
  window, as captures are drawn now (the window's offscreen frame), and
  shown in it (`ImGui::Image`). Its render targets (depth, HDR, MSAA, the
  inputs of DLSS, TAA, TAAU) follow its size; while a splitter is
  dragged, sized again once it stops.
- **Input:** the game takes the mouse while it is over its window and the
  keys while its window has focus; the other windows take theirs.
  Positions relative to the game's window, through one function used
  everywhere the cursor is read now (some twenty places: clicks in the
  world and in the cab, the camera, the gizmo, picking cars).
- **The game's own interface** (messages, the cab's hints, the HUD
  panels) inside the game's window, not across the whole program's.
- **Play, Pause, Stop** at the top: ▶ starts a session (the trains, the
  clock, the activity) and shows the Play tab, ⏹ drops it and goes back to
  Edit. What is changed stays, unlike Unity's Play mode; the track and the
  objects on it are locked while a session runs. A key shows the game over
  the whole program's window and back.
- **Without the editor** the game draws straight to the screen as now: no
  copy, no cost.
- Later: a Scene view and a Game view at once (the editor's camera with
  its gizmos beside the player's; two renders a frame, the fps paid for
  it); windows taken out onto another monitor (ImGui's multi-viewports:
  its WebGPU backend does not do them yet).
## The RTS → openRTS converter (proposed; the user, 2026-12-04)

A tool that makes an openRTS project (its sources, `editor.md` 2.3) of an
MSTS / RTS route, in a folder of its own; building makes the openRTS route
of it. The original stays as it is. One way only: nothing converts an
openRTS route back into an RTS one, or a built route back into a project.
- **The route:** `.trk` (name, start, environments) → `route.scene.json5`
  and data assets.
- **The objects:** each tile's `.w` → its scene; every object an object
  with `Transform` (its position and quaternion in the tile's metres),
  `MstsLink` (its tile and UiD) and the components of its kind: `Model`
  (the `.s`, its flags), `Light` (its
  shape's lamps, the `.openrts` overrides applied), `Forest`, `Transfer`,
  and the MSTS kinds tied to the TDB as components of their own until
  stages 4–5 replace them: `MstsSignal`, `MstsSpeedPost`,
  `MstsLevelCrossing`, `MstsPickup`, `MstsCarSpawner`, `MstsTrackObj`,
  `MstsDyntrack` (`editor.md`, 2.5). A kind openRTS does not know yet is
  kept as a component of unknown type with the `.w` block's values, so
  nothing is lost.
- **Kept as they are in the first version, as assets:** the terrain (`.t`,
  `_y.raw`, `_f.raw`), the track database (`.tdb`, `.rdb`, `tsection.dat`),
  signals (`sigcfg.dat`, `sigscr.dat`), paths and activities. The
  simulation, signals and paths then work unchanged on a converted route.
  Terrain becomes openRTS's own at stage 3, the track at stage 4, its
  items at stage 5 (`editor.md`); signals keep RTS's logic, and signals of
  openRTS's own come later, as an experiment.
- **Files:** the route's own folders (shapes, textures, terrain textures,
  sounds, environments) copied with it, `GLOBAL` referred to as it is.
  Converting is for the user's own copy: whether a converted route may be
  shared is up to the original's licence.
- **The game runs an openRTS route:** the world from the tiles' scenes
  instead of `.w`, the rest as for an RTS route, all through
  `RouteContent` (`editor.md`, 2.4); the server too.
- **Check:** a converted route looks as the original from the same
  places (captures compared) and its paths are laid the same
  (`openrts_path_check`); a test on an installed route.

## Later (proposed)

- **Network:** a scene sent as its file; edits by several people at once are
  not planned.

## Steps

The order of work is `editor.md` (2026-12-05): the editor's shell first
(stage 1), then the `scene` module, the representation of openRTS's own,
projects, building and the converter (stage 2), objects and terrain
(stage 3), track (stage 4), the objects on the track (stage 5), prefabs
and the rest of the assets (stage 6).

## Settled (the user, 2026-12-04 and 2026-12-05)

- The format: JSON5.
- The editor: in the game, with a hot reload of everything; the game in a
  docked window of its own, as in Unity or Unreal, in Edit and Play tabs.
- MSTS / Open Rails / RTS routes: not edited, only the inspector's present
  functions; an RTS route is converted into an openRTS one, one way only.
- Every imported format (`.s`, glTF, ACE, PNG…) becomes one representation
  of openRTS's own; a project of sources is built into a route, and
  nothing turns a built route back into a project (`assets.md`,
  `editor.md`).
- Signals keep RTS's logic (`sigcfg.dat`, `sigscr.dat`); signals of
  openRTS's own come later, as an experiment.
- MCP: AI clients edit the map through the editor's own commands
  (`editor.md`).
