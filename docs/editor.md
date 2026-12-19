# The map editor (plan)

Status: a plan (2026-12-05); built: stage 1, the shell (2026-12-05);
stage 2: 2.1, the `scene` module (2026-12-05, with the reflection, step 1
of the common order in `roadmap.md` §9), 2.2–2.5 (2026-12-08); 3.1,
objects (2026-12-08); 3.2, the terrain tile's format and the height
sampler (2026-12-09) and its CDLOD renderer (2026-12-11). Each has
"Built" under it. The order in which openRTS's
map editor is built, on the design in `scene.md` (objects and components,
scenes in JSON5) and `assets.md` (assets, importing, building). Each stage
is coded when the user says so. `scene.md`, `assets.md`, `roadmap.md`,
`track.md` and `world-objects.md` were brought in line with it the same
day.

## Settled (the user, 2026-12-04 and 2026-12-05)

1. Edited files are JSON5.
2. The editor lives in the game, with a hot reload of everything.
3. MSTS, Open Rails and RTS routes are never edited: for them, only what
   the F12 inspector does now. An RTS route is converted into an openRTS
   one, one way only.
4. The game is a docked ImGui window of its own. The layout:
   - the hierarchy on the left;
   - the inspector, of one object or several, on the right;
   - the log and the assets at the bottom;
   - the menu at the top;
   - Edit and Play tabs in the centre.
5. A representation of openRTS's own. Importers turn `.s`, glTF, ACE,
   PNG and the others into it. A project of sources is built into a
   route. Nothing converts a built route back into a project, or an
   openRTS route into an RTS one.
6. Track: sections from a library (straights, curves, turnouts,
   crossovers) and free drawing (straights, curves, transition curves). A
   magnet joins them and turns a section round to fit. Its settings can be
   changed. Also (2026-12-05): a section generator, where one writes the
   curvature and the cant as formulas of the distance and a length, and
   lines of 2-4 tracks with the spacing between them adjustable.
7. Map overlays: one's own images tied to coordinates, and OSM tiles
   under OSM's rules.
8. The order:
   1. the shell and the converter;
   2. terrain together with editing objects on the map;
   3. track;
   4. the objects on the track.
9. Signals keep RTS's logic (`sigcfg.dat`, `sigscr.dat`). Signals of
   openRTS's own come later, as an experiment.
10. MCP (Model Context Protocol): a server in the editor through which an
    AI client edits the map with the same commands a person uses.

## The plan in short

- **A. The representation.**
  - Each type of asset has one form in memory: `openrts::assets`, with
    no WebGPU in it.
  - Importers make that form from `.s`, glTF, ACE, PNG, JPG and the
    others.
  - Built assets are kept in one binary container, `.orc`.
  - The renderer builds its models only from `assets::Model`. MSTS routes
    take the same path: imported when loaded, cached in the user data.
- **B. The project.**
  - A folder of sources and JSON5, with an import cache in `Library/`.
  - Building writes `ROUTES_OPENRTS/<id>/` in the installation, mounted
    as `ROUTES/<id>`; packing makes a ZIP of it.
  - There is no tool for the way back.
- **C. Scenes.** The `scene` module as `scene.md` describes it, plus a
  binary `Fields` for built scenes.
- **D. The shell.**
  - ImGui docking.
  - The game drawn into a target of its own, as a VR eye is.
  - Input by the game window's rectangle.
  - A camera of the editor's own in Edit.
- **E. The converter.** `openrts-route-convert` makes a project.
  - `.trk`, `.w`, models and textures become openRTS's own at once.
  - Terrain, the TDB, signals, paths and activities are carried over as
    they are until their stages.
- **F. `assets::RouteContent`.** The route's description, world tiles and
  track, read from MSTS files, from a built route or live from the editor.
  The simulation and the server stay as they are.
- **G. Objects and terrain.**
  - Picking by a GPU id buffer.
  - Undo by `Fields` snapshots.
  - Terrain on a 2 m grid in 2048 m tiles, drawn by a CDLOD renderer.
- **H. Track.** Scene objects (`TrackPiece`, `TrackAlignment`) joined at
  their connectors. Built into:
  - the TDB's equivalent, with transition curves as chains of arcs;
  - the exact geometry for drawing.
- **I. Objects on the track.** A `TrackAttachment` component.
  - Built into TDB items and world placements.
  - Signals take their types from sigcfg/sigscr.

## Stage 1: the editor shell

**Goal:** `openrts_viewer --editor` opens any route with its windows
docked and the game in the centre. MSTS, OR and RTS routes can only be
looked at and given what the F12 inspector does.

**Built (2026-12-05).** As below, with these settled while testing:
- Start: `openrts_viewer --editor --route <name> [--root …]`, or the
  launcher's "Map editor" button beside Start. `--mcp-port` and
  `--mcp-token` turn MCP on for one run without changing its settings.
- Pace: the editor's windows at the screen's refresh rate
  (`--editor-fps` sets another), the game's picture in the Play tab at
  the game's FPS limit. Between the game's frames only the windows are
  drawn, over its last picture; the game's clicks and keys wait for its
  next frame, and its time counts from its last frame. The Edit tab's
  picture is drawn at the editor's rate. The status bar says the editor's
  rate, the picture's corner the game's.
- The editor always runs with the HDR frame. A material view chosen in
  the old renderer turns the new one on (said in the log; F10 turns it
  back); only on OpenGL it cannot, and the View menu says so.
- The chosen lamp's gizmo is the Edit bar's: Moving (W) for its arrows,
  Turning (E) for its rings, World/Local beside them; the F12 inspector's
  small "Tools" window is not shown in the editor. The Play tab has none of
  the editor's marks: no box round the chosen object, no lamps, no gizmo.
- Esc in the Edit tab (or Edit → "Choose nothing") drops the choice; an
  open menu or popup takes Esc first.
- The game's own marks (the frame rate, labels) are drawn on the panel,
  under the editor's menus and popups.
- The game's own windows (the track control, the speed recorder tape, its
  dialogs) stay inside its picture: never bigger than it, put back inside
  when dragged out; the editor's windows dock as before.
- A third tab beside Edit and Play, "Map": the route's track map as the
  game has it (the trains, junctions, signals), a view only, to jump about
  the route. A double click (or Ctrl+T) puts the Edit camera 30 m short of
  the point and 25 m up, looking down at it, and shows the Edit tab. Both
  cameras are on it, named: the Edit camera (blue) and the Play camera
  (the player's figure), with buttons to centre the map on either. View →
  "Map tab", or MCP's `switch_tab` with `map`.
- While the Map tab is in front the game's windows, lines and gizmos are
  not drawn and take no mouse; the editor's stay.
- The Log's text is chosen with the mouse: a drag over it, a double click
  for a line, Ctrl+A for all; Ctrl+C and the button copy the choice (the
  button says which: the chosen text, or all the lines shown).
- The Hierarchy shows the camera's tile in yellow.
- The Inspector fits a narrow dock: its text and long checkbox labels
  wrap, its button rows break, its wide materials table scrolls sideways.
- Moving, Turning and Scaling objects wait for stage 3 (the routes are
  read-only till then).

1. **Docking.**
   - `GIT_TAG v1.91.9b-docking` (the build pins `v1.91.9b` from master
     now). Docking is on only with `--editor`.
   - The layout is kept in `editor_layout.ini` in the user data. "Reset
     the layout" builds the default one with DockBuilder:
     - "Hierarchy" on the left, "Inspector" on the right;
     - "Log" and "Assets" tabs at the bottom;
     - Edit and Play tabs in the centre.
   - At the top: the menu (File, Edit, View, Tools, Route, Game, Help) and
     the main bar:
     - ▶ "Play", ⏸ "Pause", ⏹ "Stop";
     - the launch settings;
     - "Build".
   - At the bottom: the status line. It shows the build, how many objects
     are chosen, the tile, metres and latitude/longitude under the cursor,
     and the MCP state.
2. **The `editor/` module** (`openrts_editor`).
   - It links scene, assets, renderer, simulation, ui, imgui and trackmap.
   - The viewer takes it through one interface, `editor::Host`, so that
     `window_viewer.cpp` does not grow.
3. **The game in a window.**
   - `GameViewTarget`: a colour target in the window's format with
     TextureBinding, plus HDR, depth and MSAA. It is put into the frame's
     block of targets in `window_viewer.cpp` the way a VR eye is
     (`VrSession::Eye`).
   - Its size is the game window's rectangle in this frame. The targets
     are made again once the size has not changed for 2 frames or the
     mouse is let go; until then the old picture is stretched.
   - After the tone map, the UI pass clears the swapchain, and the window
     shows `ImGui::Image` 1:1, since the surface is not sRGB.
   - `DebugOverlay` runs with `own_pass = true`.
   - HDR output and VR are off in the editor.
   - Captures are taken from the game's target.
4. **Input.**
   - `InputRouting` comes from the game window: its rectangle, hover and
     focus. `scene_input()` turns the cursor into the window's NDC.
   - The mouse goes to the game only over its window. Keys go to it only
     when its window has focus and no text field is active. While the game
     owns them, `SetNextFrameWantCaptureMouse/Keyboard(false)`.
   - Every WantCapture check and every direct GLFW read goes through
     `InputRouting`. The mouse is captured inside the window.
   - In the editor, Esc cancels or clears the choice; it no longer hides
     the windows.
   - Global keys: Ctrl+S, Ctrl+Z/Y, Ctrl+P (play), Shift+Space (the game
     over the whole program's window).
5. **The game's own interface inside its window.**
   - `ui::game_view()`: the whole screen without the editor, the game
     window's rectangle with it.
   - It replaces `DisplaySize` and the shared draw lists in about 40
     places: the HUD, prompts, labels in the world, the gizmo.
   - HUD windows get `NoDocking`. The HUD shows in Play and hides in Edit.
6. **The editor's camera.**
   - Controls:
     - right button + WASDQE flies, the wheel sets the speed;
     - Alt + left button orbits;
     - the middle button pans;
     - F goes to the chosen objects.
   - Bookmarks are `debug_views/*.view`.
   - In Edit it leads tile loading, the moving of the origin, the sound
     listener and the water. In Play the player's camera leads them.
7. **Edit and Play.** There is one world, and edits are never undone by
   stopping.
   - ▶ starts a session from the launch settings and switches to Play.
     The settings: a consist and a path or "from here" (the track point
     under the editor's camera), time, weather, season.
   - ⏸ is the pause there is now.
   - ⏹ drops the session and switches to Edit.
   - Session v1 holds the trains (`TrainView` with its dispatcher), the
     clock and the activity. The track network and the signals stay in
     the world, since stages 1–3 do not change the track; at stage 4 they
     move into the session.
   - During a session, objects, materials, lights, the environment and
     the terrain can be edited, and the edits stay. The track and the
     objects on it are locked until ⏹.
   - Only the tab being looked at is drawn. With the two tabs side by
     side, the other shows its last frame; both live is "Later".
8. **The Edit tab's bar.** Every button has its caption: the meaning is in
   the label, not in a tooltip.
   - Tools: Select Q, Move W, Rotate E, Scale R, Terrain T, Track Y,
     Track objects U. The last three are greyed out until their stages.
   - Snapping:
     - Local/World;
     - Pivot/Centre;
     - snap steps;
     - to a surface: to the ground, to the ground along its normal, or to
       the track.
   - Menus on the bar:
     - "View ▾": the preview modes;
     - "Show ▾": the grid, tile borders, track lines, labels, light icons,
       object boxes, the overlays with their opacity;
     - "Camera ▾": speed, field of view, bookmarks, going to a tile or to
       a latitude/longitude.
   - Time of day, season, weather, sound.
   - The active tool's settings (the terrain brushes, the track magnet…)
     are in a floating box inside the view.
9. **Preview modes** (Edit only).
   - The final picture.
   - Through `material_view`:
     - base colour, roughness, metallic, normals, AO, emission (1–6);
     - the ray shadow masks (7–9).
   - AO only (`show_occlusion`) and the TAA views.
   - New: "Lighting only" (grey albedo) and wireframe (`PolygonModeLine`
     where the adapter has it).
   - In a debug mode the frame skips TAA and DLSS (their history left as
     it is), bloom, light shafts and auto exposure, and uses
     `ToneCurve::none`: the values shown are exact.
   - The terrain shader gains the base colour, normal and AO views.
10. **The editor's overlay**: a pass after the tone map into the game's
    target, one sample.
    - It reads the camera's depth as a texture, so it works under TAAU and
      DLSS too. Hidden parts are dimmed.
    - It draws the grid, the boxes of the chosen objects
      (`WideLineRenderer`) and tile borders; later the brush circle and
      the track handles.
    - ImGuizmo draws into the game window's draw list, in its rectangle,
      with its projection and MSTS's mirrored X handled as in
      `inspector_lamps.cpp`.
11. **Windows v1.**
    - "Hierarchy" and "Inspector": the F12 inspector's tree and properties
      (lights, `.openrts`, PBR, as now).
    - "Log": `log_console.cpp`.
    - "Assets": the VFS with each file's layer.
    - "Train", "World" and "Performance" can be docked.
    - DPI scaling by `glfwGetWindowContentScale`.
12. **Starting it.**
    - `--editor [--project <folder> | --route <name>]`.
    - With neither, a start page: recent projects, "New", "Open",
      "Convert an RTS route".
    - An "Editor" button in the launcher (`game/src/launcher.cpp`).
13. **MCP v1** (below, "MCP").

**Checks:**
- a unit test of "rectangle → NDC";
- a capture of the Play tab is pixel for pixel the plain capture of the
  same size;
- the layout is saved and restored;
- by hand: clicks in the cab, picking cars, the lamp gizmo in the window;
- MCP: `initialize`, `tools/list` and a capture through `curl`.

**Risks:**
- side effects of the docking branch (the server's window, ImGuizmo);
- HUD places missed;
- the TAA and DLSS targets made again on every resize.

## Stage 2: the representation, projects, building, the converter

Steps 2.1 and 2.2 do not depend on stage 1 and can go alongside it.

### 2.1 The `scene` module

- `scene/` → the `openrts_scene` library (core, glm): Object,
  Component, Scene, Registry, Fields, as in `scene.md`.
- Components:
  - `Transform`;
  - `Model`, any imported model;
  - `Light`;
  - `Unknown`, kept as it was read;
  - `MstsLink {tile_x, tile_z, uid}`, since the raw TDB, `.rtsdb` and
    the junctions' animation refer to the tile and UiD.
- The registry is filled by explicit `register_*_components(Registry&)`
  calls, no static initialisation.
- The `Fields`:
  - the JSON5 writer and reader (`core/json5`), the writer with a strict
    JSON mode for MCP;
  - the inspector (in `editor`);
  - a binary writer and reader: tags, a string table, enums by name.
  - JSON5 → binary → JSON5 loses nothing. Newer builds read older built
    scenes.
- Ids are random 64-bit numbers below 2^53.
- `Scenes/tiles/<x>_<z>.scene.json5` is in the tile's metres and MSTS
  axes. The rotation kept is the one applied: the conjugate of the `.w`
  QDirection, as `route_space.cpp` makes it.
- `route.scene.json5`, and later `track.scene.json5`, are in the route's
  metres (double) from the project's first tile.

**Tests:**
- save → load → save gives the same text;
- an unknown component survives;
- a bad file gives its line and column;
- the binary form goes there and back;
- the load time of 10^5 objects.

**Built 2026-12-05:** `reflect/` (`openrts_reflect`: the reflection, JSON5
and back, a JSON5 tree as bytes) and `scene/` (`openrts_scene`: Object,
Component, Scene, Registry, the four components, `Unknown`, the scene's
file JSON5 and built), test `openrts.scene` (the five tests above, and
more: `scene.md`). Instead of a `Fields` with five implementations, one
description by `describe()` and the tree between it and the files: the
writer and reader of JSON5 and of bytes are those of the tree, undo
keeps a component's bytes. The inspector's side comes with stage 1. 10^5
objects load in 0.45 s from JSON5, 0.28 s built. The tiles' and the
route's axes and metres are the converter's (2.5).

### 2.2 The container and the model of openRTS's own (`assets`)

**The `.orc` container**, one for everything built.
- A 64-byte header:
  - the magic, the container's version, the asset type and its version;
  - the importer and its version;
  - the source key, xxh3-128 of the source's bytes, the import settings
    and the keys of its dependencies;
  - the section table.
- Sections: a fourcc, compression (none or zstd), offset, sizes, xxh64.
  Aligned to 16 bytes, so vertices, indices and textures load without
  conversion.
- Types: model, texture, material, sound, scene, terrain_tile, track,
  route_manifest, blob.
- A built file lies at its source's path with `.orc` added:
  `SHAPES/lamp.s.orc`.
- Looking up MSTS files (the route's TEXTURES, the season and night
  folders) tries `.orc` first, in one function, `assets::locate(vfs,
  path)`.
- MSTS data the older code reads as files (the TDB, sigcfg, `.pat`) is
  kept as it is.
- Hashes: xxHash (FetchContent), `core/hash.hpp`. zstd is there
  already.

**Types in memory** (`include/openrts/assets/`): `Model`, `Texture`,
`CompiledMaterial`, `RouteManifest`; later `TerrainTile` and
`TrackAsset`.

**`assets::Model`** carries, losing nothing, everything the renderer takes
from a `.s`:
- nodes: name, parent, a 3×4 matrix;
- LODs: their distances and draws (an index range, a material, a node);
- vertex streams: position, normal, uv0, colours; optionally uv1, colour,
  tangent; u32 indices;
- materials, folding the prim state, vertex state and texture states:
  - the shader, light material −1…−12, alpha test, z-buffer mode, z bias;
  - texture slots with their filter and mip bias;
  - optionally a PBR `formats::Material`;
- image names as the file writes them;
- node animations;
- the `.sd`'s data: alternative textures, light sources, pickup,
  `ESD_Dyntrack`…;
- bounds and MikkTSpace tangents;
- where it came from (importer, key, dependencies), for the hot reload.

**Importers:**
- `msts_shape`: `formats::ShapeModel` + `.sd` → `Model`, one to one.
- The procedural `.dyntrack`, `.transfer` and `.forest` give a `Model`.
- ACE as it is: DXT → BC1–BC3, raw → RGBA8. The present compression
  settings then work as before, and nothing changes on screen.
- PNG, TGA, BMP, JPG (stb_image) → BC7, BC5 or BC4. The encoders move
  from `renderer/bc7` to `formats/block_compression`.
- glTF: in 3.1.

**The renderer:**
- `StreamedModelAsset::model` becomes an `assets::Model`.
- Moved over: `model_renderer`, `model_materials`, `rts_material`,
  `cargo_shape`, `dynamic_track_shape`, `transfer_shape`, `forest_shape`.
- `RenderModel::rig()` gives a `const assets::Model*`.
- The direct `.s` and `.sd` reads (cab_view, signal_view, train_view) go
  through the loader.
- The order of loading:
  1. `.orc`;
  2. the `cache/assets/` cache in the user data, for installed MSTS
     content (keyed by path, size, time or CRC, the importer's version);
  3. the importer.

**The parity gate**, passed before anything is built on it:
- all `tools/render-check` scenes on Kuban_RTS, the RTS path and `pbr`,
  paused, TAA and DLSS off: no pixel differs before and after;
- the `--capture-inspect` reports are equal;
- a test over every `.s` of Kuban_RTS and GLOBAL: the `Model` matches the
  former fields;
- the load time and memory of the starting place change by no more than
  5 %.

**Risks:**
- some 20 files of wide, mechanical change;
- the importer's version must be part of the cache key;
- discipline with the container's versions.

**Built 2026-12-08 (models):** `assets/container.*` (the `.orc` container,
xxHash in `core/hash.*`), `assets::Model` (`assets/model.*`), the
`msts_shape` importer (also for the models openRTS makes: transfers,
forests, cargo, the car box; dyntrack bends a `Model`), the load order in
`assets/model_loader.*` (`<file>.orc`, the user data's `cache/assets/`,
the importer). The renderer, the cab, signals, crossings, cargo and the
cars' rigs take `assets::Model`. The gate: `openrts.content.asset_model`
compares all 11 206 `.s` of Kuban_RTS and GLOBAL with their former fields
and round-trips them through `.orc` and the cache; render-check (rts, pbr)
gives the same images as before (the scenes that change from run to run
did so before too); the load time is 4 % lower, video memory the same.
Textures (2026-12-08): `assets::Texture` (`assets/texture.*`, the image as
the renderer takes it: RGBA8, an ACE's own levels, DXT1 and openRTS's
blocks), the `ace` and `image` (PNG, BMP, TGA) importers, its `.orc`
form; every texture read (models, material maps, terrain, sky, signals,
particles) goes through `assets::load_texture_image`, a built
`<file>.orc` first. The test compares all 1 694 ACE of Kuban_RTS's and
GLOBAL's TEXTURES with the former decoder and round-trips them. Imported
textures are not cached (decoding an ACE is quicker than reading its
RGBA8; the renderer keeps its BC7 cache). The `.sd`'s pickup is kept in
`.orc` too (section PICK, model container version 2), and its
`ESD_Dyntrack` (in DESC, version 3); the dynamic track takes its piece's
length and cut step from the model's description.

### 2.3 Projects, importing, building

```
<Documents>/openRTS/Projects/<Name>/   by default; any folder will do
  project.json5   name, route id, first tile, mounts (ORTSAddMountRoutePath), where to build, converted_from, folders for dropped files by type
  Scenes/         route.scene.json5, tiles/<x>_<z>.scene.json5, (stage 4) track.scene.json5
  Content/        what ROUTES/<id>/ holds: SHAPES, TEXTURES (+seasons/NIGHT), TERRTEX, ENVFILES, SOUND, MATERIALS,
                  own Models/, Textures/, raw MSTS data (TDB, tsection.dat, sigcfg/sigscr, PATHS, ACTIVITIES, TILES …)
  Terrain/        stage 3        Overlays/  the editor's only
  Library/        the import cache and build.db (can be deleted; in .gitignore)
```

**Import settings:** `<file>.import.json5` beside a source, only where they
differ from the default.
- Textures: colour or data, compression, mipmaps, largest size.
- Models: scale, axes, tangents, LOD distances.
- Sounds: loops, 3D.

**Building:** Ctrl+B in the editor, `openrts-build <project>`, or
`--build` on the converter.
- Each source goes to its importer by extension, or is carried over as
  it is.
- The key: xxh3 of the source, the settings, the importer and its
  version, the keys of the dependencies. A `.s` depends on its `.sd`,
  `.openrts` and `.material.json5`.
- What has not changed is skipped (by `Library/build.db`).
- The build runs in parallel and writes atomically: a temporary file,
  then a rename.
- Outputs whose source is gone are deleted.
- The manifest, `route.orc`, is written last: id, name, version, the
  build's hash, the start, the tiles, the route's description, the
  mounts.

**Hot reload:** the project's folder watched (`DirectoryWatcher` from
core) → a partial build → a new `Vfs::refresh(paths)` → the reload paths
there are now (`ModelLibrary::notify_changes`, the material maps).

**Output:**
- A build writes `<installation>/ROUTES_OPENRTS/<id>/`, which
  `core::mount_installation` mounts as `ROUTES/<id>`.
- "Pack" makes `<id>.zip` with `openrts-pack`; it is mounted as well.
- Mods override such a route as they do any other.
- The id must not be the name of a folder in `ROUTES/`.

**What building leaves out:**
- the sources, the import settings, `Library/`;
- objects and components for the editor only: notes, overlays,
  bookmarks, "hide" and "lock";
- comments and formatting.

Kept: ids, names, unknown components, `MstsLink`. GLOBAL, TRAINS and
mounted routes are not copied: they stay referred to by VFS path and are
imported when loaded. There is no tool from a built route to a project.

**The "Assets" window:**
- the project's sources with their import state: built, out of date, or
  failed with its message;
- "Import again" and "Show in Explorer";
- outside content (GLOBAL, TRAINS, packs) read-only;
- import settings edited in the inspector.

**Files dropped in from Explorer** (the user's wish, 2026-12-05;
`glfwSetDropCallback`):
- **Onto "Assets":** copied into the folder open there (or the one under
  the cursor), then imported as any new file. Folders are copied whole.
  The originals stay where they were.
- **Together with what they need:** a `.gltf` with its `.bin` and the
  textures its URIs name (their relative paths kept); a `.s` with its
  `.sd`, `.openrts` and `.material.json5` and, when asked, the textures
  it names from the folder's `../TEXTURES`. What is missing is listed in
  the log; the file is imported anyway.
- **A name taken:** a window with "Replace", "Keep both" (a number added)
  and "Skip", and "For all" when several are dropped.
- **Onto the game view (Edit):** copied into the folder by type
  (`Content/Models`, `Textures`, `Sounds`, `Scripts`, … as set in the
  project) and, for a model, placed as one dragged from "Assets": the
  ghost on the ground under the cursor once its import is done.
- **From inside the project:** not copied, only chosen in "Assets".
- **Unknown types:** copied as "Other" (bytes), with a line in the log.
- The copying and the import go in the background, their progress in
  the status bar. Placing the model is one undo step; the copied files
  stay (deleted in "Assets").

**Tests:**
- a `.gltf` dropped: its `.bin` and textures copied beside it, the model
  imported;
- a name taken: "Keep both" gives a numbered copy, "Skip" leaves the old;
- one file changed: one output built again;
- a new importer version builds its outputs again;
- the atomic write survives a killed process;
- the manifest goes there and back.

**Built 2026-12-08:** `project/` (`openrts_project`): `project.json5`
(`openrts-project/1`, unknown fields are errors), making a project with its
folders; the build (`project/build.hpp`): `.s` with its `.sd` and
`.ace`/`.png`/`.bmp`/`.tga` to `<file>.orc`, `<file>.import.json5`
(scale, lod_distances, mirror_z for glTF (3.1), max_size, mipmaps; kind
and compression kept for later), everything else carried; keys by xxh3 with the rule's, importer's
and container's versions; `Library/build.db` skips the unchanged; worker
threads, atomic writes, the outputs of removed sources deleted, `route.orc`
(the manifest) last; `pack_built_route` makes `<id>.zip`.
`core::mount_installation` mounts `ROUTES_OPENRTS/<id>` and `<id>.zip` as
`ROUTES/<id>`, never over an installed route. `assets::exists` sees a
file that only has its `.orc`. `openrts-build <project> [--root] [--output]
[--jobs] [--pack]`, `--new`. The editor: File > New / Open / Recent / Close
project, Route > Build (Ctrl+B), build everything again, pack; the status
bar's build state; the Assets window's "Project" tab (each source's state,
Import again, Show in Explorer); the watched project folder builds what
changed; files dropped from Explorer go to the drop folders by kind (a .s
with its .sd, a .gltf with its files; a taken name asks). A `.gltf` or
`.glb` is built into a model's `.orc` (3.1). A route built for the first
time while the launcher runs is in its list when the game or the editor
closes (`core::mount_new_built_routes`, 2026-12-09); the editor itself
starts again on it (2.4). Not yet: `.wav`, `.ogg` and `.sms` are carried
as they are, the sound engine reading them; the sounds' import settings
(loops, 3D) wait for a sound component of openRTS's own to take them.

### 2.4 `RouteContent`: the game and the server on built routes

**The interface** (`assets/route_content.hpp`): one object per route, read
from any thread.
- `open(vfs, route)`;
- `kind()`: `msts`, `openrts` (a `route.orc` is there) or `live` (the
  editor, stage 3);
- `definition()`: the `.trk` or the manifest;
- `world_tiles()` and `world_tile(id)`: the `.w`, or the tile's scene
  through the bridge;
- `track_database()`: the raw `.tdb` in v1, `track.orc` from stage 4;
- `track_sections()`;
- `content_hash()`, for network games.

**The bridge** turns scene objects into `formats::WorldObjectPlacement`.
- The kind of placement comes from the components.
- The uid and tile come from `MstsLink`. New objects get uids above the
  tile's highest.
- Through it, these keep working unchanged:
  - RouteStreamer;
  - SignalSystem;
  - level crossings, road traffic, speed posts, cargo, world sounds;
  - the server.
- `.dyntrack`, `.transfer` and `.forest` take their data from
  `RouteContent` by tile and UiD instead of reading the `.w` again.
- The bridge is removed one user at a time, as components of openRTS's
  own arrive.

**Reads moved to `RouteContent`:**
- the route's description: launcher, viewer, train_view, viewer_scene,
  server_route, game_server;
- `WORLD/*.w`: route_streamer, world_sounds, signal_view, crossing_view,
  road_traffic, speed_post_view, cargo_view, server_route;
- `TrackNetwork::load`.

Terrain, sigcfg/sigscr, `.pat`, `.act`, `.rtsdb` and electrification are
still read as files.

**The launcher** lists openRTS routes beside RTS ones, marked "openRTS".

**The server:**
- `ServerRoute::load` and `make_route_data` go through `RouteContent`;
- the server links `openrts_assets` (CPU only);
- an openRTS route is for openRTS clients only, checked by the manifest's
  hash.

**Tests:**
- `RouteContent` on an MSTS route gives what the former parsers did (on
  the test route, and on installed routes when there are any);
- `server_test` on a small built route.

**Built 2026-12-08:** `assets::RouteContent` (`assets/route_content.*`):
one object per VFS and route (`open`, `for_world_file`), thread safe; the
route's kind (msts, or openrts when it has `route.orc`), the manifest
and the build hash, the description, the world tiles and their files,
the track database. A world tile is read once and kept (the last 192
used, read again when its file changed; two threads asking for one wait
for the one read): the streamer holds the route's object, and the
dynamic track, forests, transfers, crossings, speed posts, cargo and
road traffic take their tiles from it instead of reading the `.w` again
(dynamic track, forests and transfers read the whole file for each
object before). Pictures the same (render-check). The launcher shows a
built route with " (openRTS)". The server reads the manifest of its route
and sends its build hash in the answer to `openrts_hello` (docs/net.md);
a player whose route is another build, or not a built one, is told so in
the chat. The editor's MCP: `build_route`, and `editor_state` tells the
project and its last build. The bridge from scenes, and the signals' and
the server's whole-route walks through `RouteContent`, came with 2.5; a
route built while the game runs: 2.3. The TDB is carried as it is until
stage 4.

### 2.5 The converter: RTS → an openRTS project

**Code:** `tools/route-convert/`, the `openrts_route_convert` library and
the `openrts-route-convert` program. The editor's "File → Convert" calls
the same library.

**Running it:** `--root --route Kuban_RTS --project <folder> [--id
Kuban_openrts] [--with-mods] [--build]`.
- It takes what the VFS sees, mods only with `--with-mods`.
- The original is not touched.
- Converting is for one's own copy: the result may be shared only if the
  original's licence allows it.

**openRTS's own at once:**
- `.trk` → a `Route` component.
- Each `.w` → its tile's scene. Each object gets a `Transform`, an
  `MstsLink` and components by its kind:
  - `Model` for Static, TrackObj, Gantry, CollideObject, Signal,
    Speedpost, LevelCr, Pickup;
  - `Forest`, `Transfer`;
  - `MstsDyntrack`, `MstsSignal`, `MstsSpeedPost`, `MstsLevelCrossing`,
    `MstsPickup`, `MstsCarSpawner`, `MstsTrackObj`;
  - unknown blocks → `Unknown`. For this the `.w` parser must keep
    unknown blocks as a tree of tokens; now it drops them.

Objects tied to the TDB are locked until stages 4–5: moving one would part
the picture from the raw TDB.

**Copied as sources:** SHAPES (with `.sd`, `.openrts`, `.material.json5`),
TEXTURES with the seasons and night, TERRTEX, ENVFILES, SOUND, MATERIALS.

**Carried over as they are** (into `Content/`):
- terrain `.t`, `_y.raw`, `_f.raw`, until stage 3;
- `.tdb`, `.rdb` and the route's `tsection.dat`, until stage 4;
- `sigcfg.dat` and `sigscr.dat`, which stay (settled, 9);
- PATHS, ACTIVITIES, `.rtsdb`, electrification, `ttype`, `speedpost`,
  `carspawn` and the other `.dat` files.

**Checks:** `route_convert_test` and a script for installed routes.
- Every `.w` object is accounted for by kind.
- A built tile seen through the bridge equals the original `WorldTile`
  field by field, positions and rotations bit for bit.
- `openrts-path-check`, `openrts-signal-check` and `openrts-track-check`
  print the same on the original and on the built route.
- `render-check` captures match pixel for pixel.
- The server starts on the built route.

**Risks:**
- unknown `.w` content;
- `..` references out of the route;
- build time (ACE carried as it is keeps it short);
- the UiD links kept right.
**Built 2026-12-08:** `assets/world_scene.*`: the MSTS components
(`MstsObject` kind and flags, `MstsSignal`, `MstsTransfer`, `Forest`,
`MstsLevelCrossing`, `MstsCarSpawner`, `MstsSpeedPost`, `MstsPickup`,
`MstsDyntrack`; with `Transform`, `MstsLink`, `Model`) and the bridge both
ways, `world_tile_to_scene` / `scene_to_world_tile`. The build compiles
`Scenes/**/*.scene.json5` into the route's `Scenes/…scene.json5.orc`
(container type `scene`, section `SCEN`); `RouteContent` reads a tile from
its built scene when there is one (`world_tile`, and `read_world_tile` for
walks over the whole route), under its WORLD name, so every reader stays as
it was. Moved onto `RouteContent` as well: the viewer's signals, the
server's route, `signal-check`, `track-check`, `path-check`, `net-dump`.
`ContentResolver` finds a built `<file>.orc`. JSON5 writes `-0` (a
rotation's conjugate keeps its bits).
`tools/route-convert/` (`openrts_route_convert`, `openrts-route-convert
--root --route --project [--id] [--build]`): each parsed `.w` becomes a
tile scene, every other file goes into `Content/` as it is (a `.w` that
does not parse is carried too). Checked on Kuban_RTS (195 tiles, 45,553
objects, 7105 files; 19 s to convert, 20 s to build): every tile through
`RouteContent` equal field by field and bit for bit; `signal-check --run`,
`track-check` and `path-check` print the same; `render-check` captures
differ from the original by 1-9 pixels, as much as two runs of the original
do; the server starts with the same 1953 heads. The bridge's test runs
every tile of the installed routes (3865 tiles, 842,609 objects).
Then, the same day: the `.trk` becomes the `Route` component of
`Scenes/route.scene.json5` (the build writes the `.trk` of it, the blocks
the game does not read kept as they were; all 12 installed `.trk` files
read back the same); `.w` blocks and fields openRTS does not read
(`VDbIdCount`, `ViewDbSphere`, `VDbId`, `StaticDetailLevel`, kinds it does
not place) are kept as text (`MstsWorldFile`, `MstsObject.other`), the
parser reading the same objects as before; `--with-mods` converts the route
as the VFS shows it; "File → Convert an RTS route..." in the editor
converts in the background, then opens and builds the project.

## Stage 3: objects and terrain together

### 3.1 Objects

**A live world.**
- In the editor, `RouteContent` works live over the scenes in memory.
- RouteStreamer takes changes object by object: added, changed or removed
  by id.
- The bridge's other users read a changed tile again.
- Ctrl+S writes only the changed scenes; building runs in the
  background.

**Picking by a GPU id buffer.**
- An R32Uint target the size of the game's view, drawn when needed: on a
  click, a box, and a hover (not every frame).
- ModelRenderer gets a picking pipeline with the instance's id. Alpha test
  discards as it does when drawing. The terrain writes an id of its own.
- Read back asynchronously, 1–2 frames late.
- Exact for big objects, the terrain and decals; choosing by a box comes
  free with it.
- In the game itself (and the F12 inspector on routes not edited), picking
  is a ray against the models' triangles (since 2026-12-08; before, their
  boxes): see inspector.md.

**The choice:** a set of (scene, id) and the active object.
- A click; Ctrl toggles; Shift adds; a box.
- "Choose all", "Choose those with the same model".

**The gizmo** (ImGuizmo).
- Move, rotate, scale; local or world.
- The pivot: the active object, the centre, or each object's own.
- Snap steps; Ctrl turns snapping the other way.
- Snapping to a surface: a ray to the ground, along its normal, or to the
  track through `TrackNetwork::locate`.
- Shift + drag makes a copy.

**Commands.**
- Ctrl+D duplicates, Delete deletes.
- Ctrl+C/V: objects with their children go to the clipboard as JSON5;
  pasted, they get new ids and stand on the ground under the cursor.
- Grouping, F2 renames, "hide" and "lock" (the editor's only), F goes to
  the chosen objects.
- A model is dragged from "Assets" into the view: a ghost on the ground,
  let go and it is placed, Esc cancels. One dragged in from Explorer
  is copied into the project first (2.3, "Files dropped in").
- An object moved into another tile goes into that tile's scene with the
  same id.

**Undo:** `editor::UndoStack` of commands.
- What it keeps:
  - a component's edit: the binary `Fields` before and after;
  - creating and deleting: the serialised objects;
  - terrain: rectangles of tiles before and after (zstd).
- Edits merge into one step while an ImGui item is active or a stroke
  lasts, as `LampSnapshot` does now.
- The limit is memory, 256 MB.
- The lamp editor moves onto this stack too.

**The inspector.**
- It shows the components the chosen objects share. Values that differ
  show as "—"; an edit sets the value on all of them.
- "Add a component", from the registry.
- Assets (import settings, materials) are edited through `Fields`.

**glTF import** (cgltf).
- Primitives → draws.
- Metallic-roughness → `formats::Material`: alpha modes, double sides.
- MikkTSpace tangents when it has none; uv1; vertex colour.
- Nodes' TRS → matrices. Right-handed → left-handed with the winding
  turned (an import setting).
- LODs by `_LOD<n>` names, with their distances.
- TRS animations → node tracks.
- MSTS node names (WHEELS, PANTOGRAPH…) are kept, so rolling stock in
  glTF runs by the same logic.

**Also:** a `Light` component of openRTS's own for the renderer's lamps;
thumbnails in "Assets".

**Lamps as objects of their own** (the user, 2026-12-05, as in Unity).
A model's lamp becomes a child object of it: its own `Transform` and a
`Light`. Chosen in the Hierarchy or by its mark, it has its own gizmo
(moving and turning it), the model's own staying the model's: the lamp
is moved without the object, the object carries its lamps. The converter
(2.5) makes such children of the shapes' lamps (`.sd`, `.openrts`), the
build writes them back as the shape's lamps where the model is MSTS's.
Built 2026-12-09 as shared lamps, a prefab's (the user's choice): see
`ModelLamp` under "Built".

**Tests:**
- undo and redo through `Fields`;
- editing several objects;
- pasting between scenes;
- picking ids at known pixels;
- Khronos samples: Box, BoxTextured, DamagedHelmet.

**Built 2026-12-08:**
- **The live world**, `editor::World` (`editor/world.*`): the open
  project's scenes in memory over its built route, when the game shows
  that route. A tile's scene is read when first asked for. An edit goes
  to the game at once: `RouteContent` takes the tile's placements (live
  tiles), the streamer the changes object by object (`PlacementChange`, by
  tile and UiD). An object moved into another tile goes into that tile's
  scene with its id; a new one gets a UiD above the tile's highest. Ctrl+S
  writes the changed scenes, the project builds them in the background.
  Objects tied to the TDB (track objects, signals ...) are fixed until
  stages 4–5.
- **Picking** (`viewer/editor_pick.*`): the models' depth pass drawn again
  into an R32Uint target the rectangle's size (its view-projection
  narrowed to it), each instance's index + 1, the ground an id of its own
  (`renderer::pick_terrain`); read back a frame or two later. A click,
  Ctrl toggles, Shift adds, a box; "Choose the same models", "Choose all in
  these scenes". Checked live: a model's centre gives it, the sky and the
  ground nothing.
- **The gizmo** (ImGuizmo): moving, turning, scaling; Local/World; the
  pivot the active object's, the centre or each one's own; snap steps,
  Ctrl the other way; onto the ground, along its normal or onto the track
  (`TrackNetwork::locate`); Shift + drag copies.
- **Commands:** Ctrl+D, Delete, Ctrl+C/V (JSON5 on the clipboard, new ids,
  onto the ground under the cursor), Ctrl+G groups, F2, hide, lock, F; a
  model dragged from "Assets" is a ghost on the ground until let go, Esc
  cancels.
- **Undo**, `editor::UndoStack` (`editor/undo.*`): a step is its two ways
  and its size; the limit is 256 MB, the oldest steps go first. The
  world's steps keep each object's JSON5 before and after (`touch`,
  `changed`, `commit`), so making, changing and deleting undo alike; edits
  merge while an ImGui item is active. In the editor the F12 inspector's
  lamp editor puts its steps on the same stack ("Change the lamps"; its
  Undo/Redo buttons name the shared stack's steps).
- **The inspector** (`editor/field_ui.*`): the components the chosen
  objects share, rows from the reflection, labels in Russian
  (`ui/src/text_fields.cpp`); a value that differs shows "—", an edit sets
  it on all; "Add a component" from the registry, "Remove the component".
- **glTF** (`assets/gltf_import.*`, cgltf; `.gltf` with its `.bin` and
  images, or `.glb`):
  - taken: the nodes with their names and matrices; triangles with
    positions, normals (made when missing), uv0, COLOR_0; `_LOD<n>` levels
    (100 m × 4ⁿ unless the import settings say, the last never cut off);
    metallic-roughness as the model's own PBR layer, the base colour
    texture drawn, a double-sided material's triangles drawn from behind
    too; translation and rotation animations at 30 frames a second.
    Tangents are made by MikkTSpace as for every model.
  - left out with a warning: uv1, skins, morph targets, scale animation;
    a file requiring an extension other than `KHR_materials_emissive_strength`,
    `KHR_texture_transform` and `KHR_materials_unlit` is refused.
  - Z is mirrored and the winding reversed (`mirror_z: false` in its
    `.import.json5` keeps the axes as they are).
  - Images the file carries (a `.glb`'s, data URIs) are written by the build
    beside the model as `<file>.imageN.<ext>`. A material without a
    texture gets `<file>.colourN.png`, its base colour: RTS's light draws a
    part without a texture black.
  - JPEG is read by `formats/jpeg_file` (stb_image). The game also reads an
    unbuilt `.gltf` or `.glb` straight from the VFS.
  - Checked on the Khronos samples Box, BoxTextured, BoxAnimated and
    DamagedHelmet (kept out of the repository).
- **`Light`**: a lamp of openRTS's own, a cone along its +Z or a sphere;
  colour × intensity, reach, half angle; always lit. An object with a
  `Light` (alone, or a child of a model, a lamp post's) is built into its
  placement's lamps (`WorldObjectPlacement::lights`) and lit as a shape's
  lamps are.
- **A model's lamps as children** (`scene::ModelLamp`, 2026-12-09): each
  placed MSTS model's lamps (its `.openrts`'s, else its `.sd`'s, as the
  game has them) are child objects of it: the lamp's place and aim as a
  `Transform` (at its Position, +Z towards its PointsTo, `aim` the
  distance), its other fields (colour, flags, cone radius, reach,
  attenuation in the file's order, ...) in `ModelLamp`. Shared as a
  prefab's (the user's choice): one changed, moved, deleted or duplicated
  changes the model's lamps at every placement of it, and the game shows
  them at once; one step of the undo. The editor makes them when it
  reads a scene, never writing them into it, so converted projects have
  them without converting again. Ctrl+S writes the changed models' lamps
  into their `Content/<path>.s.openrts` (what else it holds kept), the
  build taking them to the route. A lamp of a model outside the project
  (GLOBAL, another route) is shown, not edited: the window "Model: lamps
  and materials" edits those. A lamp cannot be copied, grouped or given another parent.
- **Thumbnails** (`assets/thumbnail.*`, on the processor): a model's
  nearest level seen from the front right and above, twice supersampled,
  its textures on, lit; an image fitted. Made one at a time on a worker
  thread (`viewer/editor_thumbnails.*`), the latest asked first, 256 px,
  at most 192 kept, made again when the files change. "Assets" shows the
  chosen file's picture at its right in both tabs ("Pictures" turns it
  off), its width set by dragging the bar between; a picture also shows
  over a model or an image the mouse is on. A built route's `x.glb.orc`
  is shown as its source `x.glb`.
- **Plain words** (testers found the first build confusing):
  - The project's tab in "Assets" goes by folders from "Content (the
    project's files)", with a way up; a summary line ("Files in the
    project: N. All are in the route." or how many failed or wait, with
    "Show only these"); the search goes through the whole project. Its
    column "In the route" says yes, waiting or the error, a folder its
    errors and waiting files.
  - The world is edited only on the open project's built route. When the
    game shows another one (an RTS route after converting it), a line
    over the Edit picture says why objects are not edited and a button
    "Open the project's route" starts the editor again on it, the same
    flags and the project open (`viewer/main.cpp` `start_editor_again`).
    The status bar only says "objects: not edited here".
  - After "Convert an RTS route" and its build a window says the project
    is made and offers the same restart.
  - **A new project's route** (testers 2026-12-09, v0.66.0: "Open the
    project's route" closed the editor and nothing came back). There
    were two faults:
    - The game's menu starts the editor as `--window --route <name> ...
      --editor`, and only `--editor ...` started it again. Now both do.
    - A new project had no `.trk`, so its built route did not open ("No
      .trk file"). Now "New project" writes `Scenes/route.scene.json5`
      with a `Route` made of the project's id, name and first tile, its
      centre the start (`project::write_route_scene`). The build makes
      `<id>.trk` of the same when no source gives one (a project made
      before this, or its route scene deleted), and drops it once a source
      does.

    The empty route opens, and its objects can be edited.
  - The Log sorts its lines into kinds by their first words: other
    messages, content loading, graphics, project and building, network,
    performance (`perf`). Each has a tick with its count; performance is
    off at first. A hidden kind's warnings and errors still show.
- A binary `.s` with an empty triangle list (an exporter's leftover in a
  far level) is read as nothing to draw, no longer as a broken shape.
- **MCP:** `objects_tree`, `object_read`, `object_create`, `object_set`
  (fields, name, place, `add_component`, `remove_component`),
  `objects_edit` (delete, duplicate, group, parent, hide, lock),
  `objects_choose`, `objects_history` (undo, redo, save); `select` picks
  by the GPU's ids; `asset_picture` gives a file's thumbnail as a PNG and
  chooses it in "Assets"; `show_window` brings the Log, "Assets", the
  hierarchy or the inspector to the front; `open_project_route` restarts
  the editor on the project's built route. Each changing call is one step
  of the undo, "MCP: <command>".
- **Tests:** `editor_world` (a project built and attached; making, moving
  with undo and redo, a duplicate's UiD, two objects scaled in one step,
  pasting into another tile, a `Light` under a model as its placement's
  lamp, an object moved into another tile, deleting and undoing, saving
  and reading back; the MCP tools as a client calls them) and
  `gltf_import` (a glTF made in the test, mirrored and not, scaled, the
  colour image, the thumbnail).

### 3.2 Terrain: the format and the renderer

**`assets::TerrainTile`:**
- A 2048 m tile on a 2 m grid: 1025² samples, edges shared with the
  neighbours. Four times as dense as MSTS's, so embankments and cuttings
  read.
- Heights are u16 with a floor and a step. The step is 1 cm while the
  tile's heights span no more than 655 m, coarser above that; chosen on
  saving.
- Holes: a bit per cell.
- Up to 8 layers from the project's palette. A layer is a
  `.material.json5`, its tiling and blending by height. The weights are
  two RGBA8 maps of 1024².
- Water: a mask and the heights of its corners.
- A converted tile keeps the MSTS patch layer under the painted ones:
  16×16 patches, each with its texture, microtexture and UV.

**Sources:**
- `Terrain/<x>_<z>.terrain.json5`: floor, step, layers, water;
- `.height.png`, 16-bit grey;
- `.splat0.png` and `.splat1.png`;
- `.holes.png`;
- `.water.png` (added 2026-12-09: the water's cells).

They can be edited in other programs too, and reload while the game runs.
`formats/png_file` reads and writes 16-bit grey (2026-12-09; it turned 16
bits into 8).

**A built `terrain_tile`:** heights in zstd, a min/max tree, holes,
weights, the layer table, the patch layer.

**Heights on the CPU:** one sampler, `assets::HeightField`, giving the
height, the normal and where a ray hits.
- For MSTS, the exact rule now kept inside the renderer
  (`renderer/src/terrain_heights.hpp`).
- For openRTS's own tiles, the same rule of triangles.
- It replaces the three samplers there are now: `TerrainHeights`,
  `TrainView::ground_height` and `start_ground_height`.

**The CDLOD renderer:**
- A quadtree per tile, one grid mesh of 64×64 cells, levels from 2 to
  32 m, morphing vertices.
- Heights read by `textureLoad` from R16Uint; normals worked out from the
  heights.
- No cracks.
- An edit writes a sub-rectangle of the texture and updates min/max.
- Carried over: both shading paths, depth and shadows, seasons and snow,
  water and its layers, grass masks, the microtexture.
- MSTS routes stay on `TerrainRenderer`, so nothing changes for them.
  Moving them to CDLOD is "Later".

**Tests:**
- an MSTS tile turned into openRTS's own: `HeightField` at 10^5 random
  points matches `TerrainHeights::at` within half a height step (5 mm;
  1 mm was asked, more than 1 cm steps can hold);
- neighbours' shared edges are equal;
- PNG16 goes there and back;
- a capture of the CDLOD morphing seams.

**Built 2026-12-09 (the format and the sampler; the CDLOD renderer
not yet):**
- `assets/terrain_tile.*`: `TerrainTile` as above; `set_terrain_heights`
  picks the floor and step from metres; the min/max tree (16 x 16 leaves
  of 64 cells, 5 levels), updated for an edit's rectangle alone; the
  container (`HEAD`, `HGHT`, `MNMX`, `HOLE`, `LAYR`, `WGT0`, `WGT1`,
  `WATR`, `PSHD`, `PTCH`); `import_terrain_tile` reads
  `<x>_<z>.terrain.json5` (`format: "openrts-terrain/1"`, `floor`,
  `step`, `layers` of `{ material, tiling, height_blend }`, `water: {
  heights }` south-west, south-east, north-east, north-west as MSTS keeps
  them, `patches: { per_side, shaders, list }`) with its images, a cell
  over 127 in `.holes.png` a hole, in `.water.png` water;
  `terrain_tile_sources` writes them back the same.
- `assets/height_field.*`: `HeightField` over MSTS's tiles, openRTS's own
  (`Terrain/<x>_<z>.terrain.json5.orc` of a built route first) or any
  loader: the height, the normal, a ray's hit, samples past a tile's edges
  into its neighbours' (a neighbour of another grid by its own
  triangles); safe from several threads. The renderer's
  `TerrainHeights` (transfers, forests), `TrainView::ground_height`
  (bilinear until now: people's feet a little off the drawn ground) and
  `start_ground_height` (the nearest sample) are it now.
- The 2 m checkerboard has MSTS's 8 m diagonals as its edges (along an
  8 m cell's diagonal the 2 m cells take the same diagonal), so an MSTS
  tile turned into openRTS's own is the same ground but for the step.
- The build: `Terrain/<x>_<z>.terrain.json5` →
  `Terrain/<x>_<z>.terrain.json5.orc`, its images part of its key; a
  changed image builds its tile (the partial build names it). The editor
  watches `Terrain/` beside `Content/`.
- Tests: `terrain_tile` (the floor and step, the min/max tree and an
  edit's, the container and the sources there and back, the rule against
  the renderer's old one at 10^5 points, an MSTS tile as openRTS's own to
  5 mm, shared edges, normals, rays, holes), `ace_png` (16-bit grey),
  `project_build` (the terrain rule).

**Built 2026-12-11 (the CDLOD renderer):**
- `renderer/src/terrain_cdlod.*` (`CdlodTerrain`, inside
  `TerrainRenderer`): a route's tile with
  `Terrain/<x>_<z>.terrain.json5.orc` is drawn by CDLOD instead of its
  MSTS tile (its `.t` not read); the other tiles stay MSTS's, as they
  were.
- The selection, per tile and per view: a quadtree of 16 x 16 leaves of
  64 cells (128 m) up to the whole tile, levels 2, 4, 8, 16 and 32 m,
  ranges 450, 900, 1800 and 3600 m. A node splits while its box is in
  the next finer level's range; a leaf's box diagonal is at most half the
  finest range, so neighbours differ by a level at most. A part of a node
  out of its children's range is drawn by the node at its quarter.
- The morph: over the last quarter of a level's range a vertex moves
  vertically onto the coarser level's surface (an edge's midpoint onto
  its ends' mean, a cell's centre onto its coarse cell's diagonal, the
  MSTS checkerboard a level up). No cracks where levels meet.
- Exact levels: for each leaf the coarsest level whose triangles hold all
  its samples, edges in, within 1.5 height steps (`cdlod_exact_levels`,
  worked out again for an edit's leaves). A node is not split where its
  level is exact already: an MSTS tile made openRTS's own is drawn at 8 m
  near the eye (its samples' own spacing), a flat one coarser, 2 m only
  where the ground has 2 m detail. Finer neighbours leave no crack, their
  edge samples lie on its edges. In the test 3.5 times fewer cells.
- One grid of 64 x 64 cells (vertex buffer and u16 indices) in Morton
  order: an aligned block of cells is a run of indices, so a node's
  quarter and an MSTS patch's block are one draw each.
- The GPU: heights of all loaded own tiles in one `R16Uint` texture array
  (a layer a tile, grown x2 when full); a table of tiles (floor, step,
  the neighbours' layers for normals across edges, patches, holes,
  weights, palette); the frame's nodes in a storage buffer (the depth
  passes' first, each colour pass's after them: VR's two eyes add
  theirs). The vertex shader reads heights with `textureLoad`,
  morphs, and works out the normal from the heights (over 8 m on a
  converted tile, the normals MSTS draws; over 2 m otherwise).
- `update_own_heights` writes an edit's rectangle of the texture and
  updates the min/max tree and the exact levels; the rest stays.
- Shading: the same terrain functions as MSTS's tiles, both paths (RTS's
  and experimental), fog, shadows, lamps, seasons and snow. A converted
  tile's patch layer: each patch's texture and microtexture with MSTS's
  UV. Painted layers over it by their weights: a palette of materials
  (base colour with its height map in alpha, normal map, ORM; 512², their
  season folders), blended by height where the layer asks. The blend
  keeps no arrays in the shader (they cost a millisecond in memory), and
  the hole `discard` is in a pipeline of its own for tiles with holes (a
  discard anywhere disables the early depth test).
- Depth: the shadow cascades, the camera's depth pre-pass, the surfaces
  and the pick, each with and without holes.
- Water, grass and rays from the tile's 8 m mesh (`build_own_tile_mesh`):
  water quads over the water cells, grass with its MSTS UV masks, the
  BLAS for the rays. These are rebuilt when a tile is set, not on each
  edit (3.3).
- Hot reload: a changed `Terrain/` file reloads its tile; a changed
  `TILES/` file reloads them all.
- The converter: `openrts-route-convert --native-terrain` makes each MSTS
  tile openRTS's own (`Terrain/<x>_<z>.terrain.json5` + `.height.png`,
  `.water.png` where there is water; the patches kept).
  `formats::terrain_tile_of_name` reads MSTS's tile names (the quadtree's
  hex digits). `terrain_tile_from_msts` no longer falls to the nearest
  samples on a tile's north edge (it was 21 m off there). Kuban: 466
  tiles, 23 MB of sources, 16 MB built.
- A fix found on the way: a world's sounds `w±XXXXXX±ZZZZZZ.ws` were taken
  for its tile `.w`, and the converter wrote the sounds over the tile's
  scene. `formats::parse_world_file_name` takes `.w` only; the converter,
  `RouteContent` and `RouteStreamer` use it.
- The levels' debug view: `openrts_viewer --terrain-lod`, a colour a level
  (2 m red, 4 m yellow, 8 m green, 16 m cyan, 32 m blue) blending into the
  next by the morph, the cells outlined. The viewer's panel shows "Own
  terrain (CDLOD): tiles, areas, triangles", and the capture report logs
  the same.
- Checked on converted Kuban (flat) and Malohitovka (hills, 120 m) against
  their MSTS originals, DLSS and TAA off: mean difference 0.12–0.18 of 255,
  0.04–0.06 % of pixels over 8 (grass and shadow edges), both shading
  paths. The main pass is cheaper than with MSTS's tiles (Malohitovka
  1.08 against 1.43 ms; the depth pre-pass 0.39 against 0.81 ms).
- Tests: `terrain_cdlod` (the selection from 10 eyes: each cell once,
  levels a level apart, no crack over 1 mm; exact levels: flat, 8 m and
  2 m leaves, no crack beside an exact node over 1.6 cm, an edit worked
  out again; the morph; the grid's Morton order and checkerboard; an MSTS
  tile made own within 6 mm at 10^5 points; the 8 m mesh; tile and world
  file names), `shader_compile` (the own tiles' pipelines, holes and the
  levels' view).
- Left as limits: where an own tile meets an MSTS one the own side can be
  drawn coarser than 8 m far off (a thin seam); water is per 64-cell
  block; grass only on tiles with patches; the palette is 512², and
  layer maps only in BC are not read.

### 3.3 Terrain tools

**Brushes**: radius, strength, falloff curve, spacing; across tile edges.
- Raise and lower.
- Smooth.
- Flatten to the height of the first point; set a height.
- Noise: fBm with a seed.
- Ramp: two points, a width, falloff to the sides, for embankments.
- Paint a layer.
- Holes.

The brush circle is drawn as a depth decal in the overlay. A tick box,
"Keep objects on the ground".

**Importing a heightmap:**
- PNG16 and RAW16 (size, byte order);
- placed by the route's coordinates or by its corners' latitude and
  longitude;
- a multiplier and an offset;
- blending: replace, add, max, min, or by a mask with a feather;
- bicubic resampling;
- a preview before "Apply"; it can be undone.

GeoTIFF and HGT are "Later".

### 3.4 Map overlays (the editor's only, never built into a route)

**Files:** `Overlays/*.overlay.json5`. An overlay is one of:
- one's own image (PNG or JPG), tied by its corners' latitude and
  longitude or by 2–3 control points: 2 points give a similarity, 3 an
  affine map;
- a source of XYZ tiles: a URL template and the largest zoom.

Each overlay has its own opacity and order.

**Drawing.**
- The terrain shader reads overlay textures per tile, worked out on the
  CPU pixel by pixel: a point of the route → latitude and longitude (the
  Goode projection) → a pixel of the image or Web Mercator.
- `tools/zds-convert/src/location.*` moves to `formats/msts_geo.hpp` and
  works out any point, not only tile centres.
- Pixel by pixel because, away from MSTS's central meridians, the grid is
  skewed against north: Novokuznetsk, for one, lies 57° from its
  meridian of 30°.

**OSM's tile rules** (checked against OSM's current page when built):
- Loading through `platform::http_get` (WinHTTP, taken out of
  `game/src/update.cpp`).
- The program's own User-Agent, `openRTS-editor/<version>`: no personal
  data, no one else's name.
- HTTPS only.
- The cache:
  - Cache-Control, Expires and ETag honoured;
  - without them a tile is kept at least 7 days, then asked for again
    conditionally;
  - no headers against caching.
- Only the tiles in view are loaded: no loading ahead, no downloading
  areas or zoom levels, no offline mode.
- OSM tiles never go into routes or packs.
- "© OpenStreetMap contributors" stays visible in a corner of the view.
- The tile URL can be changed.

### 3.5 The converter: terrain into openRTS's own

- Heights are resampled by MSTS's rule of triangles.
- Patches → the patch layer.
- Water patches (bits 0xC0) → the water's mask and heights.
- `_f.raw` → holes, once its hole bit is confirmed on the installed
  routes. `_f.raw` is not read now.
- **Accepted when** the captures are close to the original's and the
  ground under objects is within 1 cm.

**Risks of stage 3:**
- GPU memory (full detail only for the 3×3 tiles about the camera);
- how much the new terrain renderer has to carry over;
- undo memory on long strokes;
- how exact the overlays' projection is.

## Stage 4: track

**The model.** Track is objects of one scene for the whole route,
`Scenes/track.scene.json5`, in the route's metres. It is loaded whole,
since the simulation needs the whole network. The hierarchy, inspector,
undo and copying work at once.
- **`TrackPiece`**: ready geometry from the library (`.trackpiece.json5`):
  straights, curves, turnouts, crossovers, diamonds. It holds:
  - connectors (position, heading);
  - its paths inside, of straights, arcs and clothoids;
  - the main route and the clearance;
  - the model and the blades' animation.
- **`TrackAlignment`**: free drawing.
  - A chain of intersection points, each with a radius and the lengths of
    the transition curves in and out. Straights, arcs and clothoids come
    from it.
  - A vertical profile: heights by chainage, with the radii of the
    vertical curves.
  - Cant is set at the intersection points and run out along the
    transitions.
  - Two end connectors.
- **Joints.** A connector keeps its neighbour: an ObjectRef and the
  connector's number. There are no node objects. A free end is built into
  an end node.

**The section generator** (`TrackFormula`; the user's idea, 2026-12-05).
A stretch given by formulas of the distance `s` along it, from 0 to its
length `L`:
- **What is written:** the length; the curvature `k(s)` (1/m, left
  positive) or the radius `R(s)`, as chosen; the cant `h(s)` (mm); the
  grade `i(s)` (‰) if wanted, else the profile goes on from its
  neighbours.
- **The formulas** are one-line Luau expressions of `s` and `L` with
  `math`, run in the `script` module's sandbox with its time limit. An
  error shows its column under the field; the last good geometry stays.
- **Presets** fill the formulas in, and can be edited after: a straight;
  an arc; a clothoid (curvature linear in `s`); Bloss's and the sine
  transition; linear and S-shaped cant run-outs; a whole curve of
  transition, arc and transition.
- **The geometry:** the heading is ∫k ds, the plan position ∫(cos, sin) of
  it, integrated numerically to within 1 mm (adaptive Simpson, steps of at
  most 0.5 m). The stretch starts at a connector (the magnet) and ends in
  one.
- **The preview** follows the typing: the curve on the map, the plots of
  `k`, `h` and `i` along `s` in the tool's box, the joints' kink and
  curvature jump with their neighbours.
- **Checked** as any track: the limits of radius, grade and cant, the cant
  ramp's steepness, jumps of curvature or cant at its joints.
- **Kept** in the scene with its formulas, so it can be edited again;
  "To alignment" turns it into a `TrackAlignment` where its curve is
  arcs and clothoids. Built as alignments are: chains of arcs within
  1 mm, the exact curve for drawing.

**Lines of several tracks** (`TrackBundle`; the user's idea, 2026-12-05).
2-4 tracks laid along one axis, a `TrackAlignment` or a `TrackFormula`:
- **The axis** is one of the tracks or the middle of the line, as chosen;
  the others lie to its sides.
- **The spacing** of each gap (tracks 1-2, 2-3, 3-4) is given at chainage
  points: 4.1 m, say, widened to 5.3 m on a curve or before a station.
  Between two points it changes over a length given, by a reverse S of
  two arcs or a cosine.
- **The tracks** are exact offset curves of the axis. An offset clothoid
  is not a clothoid: they are kept as samples and built into chains of
  arcs within 1 mm, as the rest. The inner track's tighter radius is
  checked against the limit.
- **The cant** of each track is the axis's unless given its own.
- **Crossovers** from the library (Р65 1/9, 1/11) are put between
  neighbouring tracks by chainage, the spacing there held at the
  crossover's own.
- **Its ends:** each track has its own end connectors; the magnet takes
  any of them. "Split" turns the line into separate alignments (a
  station's throat, where the tracks part).
- **Built** into separate tracks of the TDB, their joints and crossovers
  as nodes.

**The magnet** (its settings in the tool's box).
- A radius of 1.5 m and 12 px; an angle tolerance of 15°.
- Targets: free connectors, intersection points, tracks' centre lines
  (cutting the track there), the grid.
- Turning round by itself; following height, grade and cant.
- Alt turns it off while held.
- What it does:
  - the connector nearest a target lands on it exactly: position,
    heading, grade, cant;
  - a section facing the wrong way turns 180° about the connector;
  - a turnout picks the connector (toe, straight or diverging heel) with
    the least error, and is mirrored where it can be.
- The joint's preview: green or red, with the gap and the kink.

**Checking the track:** an "Issues" list with "Go to".
- a gap over 1 mm, a kink over 0.01°;
- a jump in curvature without a transition curve, a jump in cant;
- past the limits of radius and grade;
- tracks crossing without a diamond;
- loose ends;
- paths and items that refer to removed track.

**Building → `track.orc`:**
- A TrackDatabase (nodes, sections, pins) and the route's section library:
  TrackNetwork, the traveller, signals and `.pat` work unchanged.
- Clothoids → chains of arcs within 1 mm. Arc fitting, `SectionTable` and
  the junctions' pins move from `tools/zds-convert/src/route_writer.cpp`
  into a `track/` module.
- Heights by RTS's rule of a grade per section.
- The exact geometry (clothoids, profile, cant) is kept for drawing, and
  later for physics.
- Numbers are stable: `track_ids.json5` keeps the numbers of nodes and
  items from build to build. A converted route keeps its original TDB's
  numbers, so the raw `.pat`, `.act` and `.rtsdb` stay right.

**The session.** The track network and the signals move into the session
and are built again on every ▶.

**Drawing:**
- `bend_dynamic_track` is widened to any track curve: clothoids, the roll
  on cant, vertical curves. Each stretch gets its own `assets::Model`,
  cached by the hash of its geometry.
- Turnouts are drawn by their models; the blades follow the junction's
  state, as now.

**The library:**
- GLOBAL `tsection.dat`'s TrackShapes become sections by themselves; the
  connectors come from `TrackShapePath` (its start and heading are read
  but not used now).
- Russian turnouts (Р65 1/9, 1/11, 1/18, 1/22, crossovers) as openRTS
  sections. Their geometry and models come from the user; no ZDS content
  goes into the repository.

**The converter:** the TDB, tsection and TrackObj/Dyntrack become sections
and alignments. The lock on objects tied to the TDB is lifted.

**A "Track map" window** (`trackmap`) for the overview.

**Tests:**
- a clothoid against numerical integration;
- the generator: its clothoid preset against the alignment's clothoid
  within 1 mm; a bad formula reported with its column, the geometry kept;
- a line of two tracks on a curve: the spacing within 1 mm all along, a
  change of spacing and a crossover where given;
- the magnet: turning round, choosing a turnout's connector, following
  height;
- the traveller runs every path with gaps under 1 mm;
- on the converted Kuban, path-check, signal-check and track-check print
  the same.

**Risks:**
- arcs in the simulation against the exact drawing (a budget of 1 mm);
- stable numbers;
- turnout data;
- formulas whose curvature jumps or runs wild (a 1/0, a huge value): the
  sampling has to catch them and the checks to report them.

## Stage 5: objects on the track

- **`TrackAttachment`**:
  - fields: the track (ObjectRef), the path inside a turnout, distance,
    direction, side, sideways and height offsets;
  - it drives the object's `Transform` and is worked out again when the
    track is edited;
  - dragged along the track, snapping to chainage; Tab changes the side,
    F the direction.
- **`Signal`**:
  - the sigcfg shape name, the model, the SignalSubObj mask;
  - heads: a sub-object, a sigcfg type, routes (references to branches →
    TrSignalDirs when built);
  - each head is built into a TDB signal item and a world signal
    placement. SignalSystem stays as it is; the logic is sigcfg/sigscr.
- **`SpeedPost`**: a limit, its end or a warning; passenger or freight; a
  number; the sign's model.
- **`ChainageGenerator`** on a chain of track:
  - start, direction, kilometre numbering;
  - pickets every 100 m and kilometre posts; side, offset, models;
  - kilometre posts are built as RTS's kilometre posts: speed posts
    without the limit flag (`simulation/milepost.hpp`);
  - pickets are only to be seen.
- **`Platform` and `Siding`**: name, station, two handles on the track,
  side, stop time, passengers → linked pairs of items.
- **`LevelCrossing`**: links to the tracks, the road's side, timings, the
  model → items and a LevelCr placement.
- **Building:**
  - items go into `track.orc` with stable ids;
  - signals are bound again on ▶; during a session the objects on the
    track are locked;
  - "Check the signals" in Edit builds a SignalSystem and lists the heads
    not placed and the types not known.
- **The converter:** TDB items and the world's Signal, Speedpost and
  LevelCr objects become these components.

**Tests:**
- attached objects follow an edited track;
- on the converted Kuban, SignalSystem's numbers (heads, placed, without
  a script) equal the original's;
- kilometre post readings along the track are the same.

## MCP: the editor's server for AI clients (grows with the stages)

**Transport:** Streamable HTTP from the MCP specification.
- JSON-RPC 2.0 by `POST /mcp`, answered with `application/json`; no SSE.
- It listens on `127.0.0.1` only, on a port set in the settings.
- A token in `Authorization: Bearer`.
- `Origin` is checked against DNS rebinding, as the specification asks.
- The specification's version is checked when it is built.

**Code:**
- `mcp/` (`openrts_mcp`): HTTP parsing, JSON-RPC, `initialize`,
  `tools/list`, `tools/call` and `resources/*`, on the `net` module's
  sockets, no ImGui.
- The tools are registered by the editor.
- A bridge, `openrts-mcp.exe` (stdio ↔ HTTP), for clients that only speak
  stdio. Claude Code connects directly: `claude mcp add --transport http
  openrts http://127.0.0.1:N/mcp`.

**Turning it on:**
- off by default;
- the status line says "MCP: waiting for a client (port N)" or "MCP:
  <client> connected";
- a read-only mode.

**Running calls.** The HTTP thread queues a call; the main thread runs it
between frames. A capture waits for the next frame drawn.

**Several clients at once** (the user, 2026-12-05: can several agents
connect, say ten building one line?). They can now: the server keeps no
sessions, each call is a request of its own, and the editor runs them one
by one between frames, so no call sees another's half done. But they
share one camera, one choice and one tab, and the status line names only
the last client that said who it is. For agents working side by side,
by stage 3 (when the tools edit):
- **A token per agent.** The MCP window adds agents: a name, a token, an
  area (a rectangle of tiles, or "everything") and read-only or not. A
  call is the token's agent's; edits outside its area are refused. The
  window lists them (the last call, the calls made), and one can be cut
  off by taking its token back.
- **A camera per agent.** `set_camera` moves the calling agent's own
  camera, never the person's Edit camera; `snapshot` (and a capture with a
  place, angle and size given in the call) draws from it into a target of
  its own, the Edit picture untouched. The Edit picture shows the agents'
  cameras as marks with their names.
- **A choice per agent.** The tools that edit name the objects by their ids
  (`select` gives them); an agent's choice is its own, the Inspector's
  stays the person's.
- **No lost edits.** Each object has a revision; an edit may say which
  one it read and is refused, naming who changed it, when it changed since.
  What the person holds (a gizmo being dragged, a brush stroke) is busy for
  the agents till let go.
- **Claimed areas.** An agent may claim tiles; the others see them as
  taken (`editor_state` lists the claims), and a claim lapses when its
  agent goes quiet. Splitting a line between agents is the orchestrating
  client's work; the editor keeps them from editing the same place.
- **Undo by author.** Each step remembers its author: Ctrl+Z undoes the
  person's last, an agent's `undo` its own last, refused (with who) when a
  later step of another touched the same objects.
- **Throughput.** The HTTP side takes several connections at once (a few
  threads; one waiting for a capture holds up no one), the main thread
  runs calls up to a time budget a frame (about 4 ms), long work (building,
  a heightmap, converting) as a job with its progress (`job_status`).

**The same commands a person uses:**
- one call is one undo step, "MCP: <command>";
- components' fields are checked by the same `Fields` that reads files;
- argument schemas are built from the `Fields` metadata.

**Tools by stage:**
- stage 1: the editor's state, the log (its tail, filtered), a capture of
  the Edit or Play tab (PNG), the camera and focus, the preview mode,
  Play/Pause/Stop. Built: `editor_state`, `log_tail`,
  `renderer_capabilities` (the graphics device, docs/renderer-capabilities.md), `snapshot`,
  `set_camera`, `set_preview`, `play_control`, `switch_tab` (Edit, Play
  or Map), `select` (a
  Select click at a point of the Edit picture, or nothing chosen),
  `set_tool`;
- stage 2: finding assets, "where used", importing and importing again,
  building the route, converting. Built (2026-12-09): `assets_find` (the
  project's sources with their build state, or the game's files under a
  folder), `asset_used_by` (a model: the objects placing it; a texture:
  the placed `.s` naming it, read in the background), `asset_reimport`,
  `build_route`, `route_convert`, `asset_picture`;
- stage 3:
  - objects: the tree (by pages), reading an object, creating one from an
    asset at a point, fields, components, deleting, duplicating, the
    parent, the choice, saving, undo and redo;
  - terrain: heights at points, a brush stroke, a heightmap, an overlay,
    painting a layer;
- stage 4: connectors near a point, a section to a connector, a free
  stretch, a stretch by formulas, a line of several tracks, checking the
  track;
- stage 5: an object onto the track, a signal's type, making pickets.

**Resources:** the editor's documents, a tile's scene, the log. Built
(2026-12-09): `openrts://editor/state`, `openrts://editor/log`,
`openrts://editor/docs/{editor,scene,assets}` (a release's
`sdk/editor/*_en.md`, a build's `docs/`), and the template
`openrts://editor/scene/{tile_x}/{tile_z}` (`resources/templates/list`;
`…/scene/route` the route's scene): a live scene as its file has it, the
unsaved edits in it.

**Texts:** interface and log strings through `tr()`/`trf()`, in Russian
first. The tools' descriptions for the model are in English.

**Checks:**
- a unit test: `initialize` → `tools/list` → a call that makes an object
  → undo;
- a test of HTTP parsing and of refusals without a token or with a
  foreign `Origin`;
- a live run with `curl` and Claude Code.

## Later

- **The editor:**
  - prefabs;
  - the Scene and Game views at once;
  - windows on other monitors;
  - HDR output and VR in the editor;
  - snapping to vertices, outlines of the chosen objects, overdraw and
    shadow cascade views;
  - renaming with "where used".
- **Signals and infrastructure:**
  - signals of openRTS's own, as an experiment;
  - catenary generated from the track's data;
  - procedural rails, sleepers and ballast;
  - roads as splines.
- **Terrain:**
  - painting forests and grass;
  - GeoTIFF and HGT import;
  - one's own overlays baked into layers (OSM tiles never);
  - MSTS routes on CDLOD once the captures match.
- **Content:**
  - path, activity and timetable editors;
  - train and cab editors;
  - Luau tools;
  - the ZDS converter writing openRTS projects.
- **Network games and saves** on openRTS routes, beyond the hash check.

## Main files

- `viewer/src/window_viewer.cpp`: the game's target in the frame's block
  of targets, input, the UI pass, the debug output, the overlay.
- `include/openrts/renderer/model_assets.hpp` and
  `renderer/src/model_renderer.cpp`: `StreamedModelAsset` →
  `assets::Model`.
- `renderer/src/route_streamer.cpp`: the world from `RouteContent`, the
  bridge, live changes.
- `viewer/src/viewer_scene.cpp` and `server/src/server_route.cpp`: the
  session apart from the world, loading through `RouteContent`.
- `formats/src/route_world.cpp`: unknown `.w` blocks kept.
- `tools/zds-convert/src/route_writer.cpp` and `location.cpp`: arc
  fitting, `SectionTable` and pins move into `track/`, the Goode
  projection into `formats/msts_geo.hpp`.
- New modules: `scene/`, `editor/`, `mcp/`, `track/`,
  `tools/route-convert/`, `tools/build/`. `assets/` grows: the container,
  the model, the importers, `RouteContent`.

## Checks (for the whole plan)

- Every stage: `cmake --build build --config Release -j 8` and
  `ctest -C Release -j 8` (120 tests now), plus the stage's new tests.
- `tools/render-check` captures before and after, with TAA, TAAU and DLSS
  off:
  - stage 1: the Play tab equals the plain capture;
  - 2.2: no pixel differs;
  - 2.5: the original equals the built route;
  - 3.5: close to the original.
- Track and signals: `openrts-path-check`, `openrts-signal-check` and
  `openrts-track-check` on the original and the converted Kuban_RTS.
- The server: `server_test` on a small built route, and a live start on
  the converted one.
- The editor: `openrts_viewer --editor … --no-sound --fps-limit 30
  --no-discord`. Edits are checked by a script through MCP: a stroke → a
  capture → a comparison.
- Interface and log strings through `tr()`/`trf()` with their Russian
  text; a test scans the sources.
