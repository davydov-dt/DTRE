# The map editor (plan)

Status: a plan (2026-12-05); built: stage 1, the shell (2026-12-05);
stage 2: 2.1, the `scene` module (2026-12-05, with the reflection, step 1
of the common order in `roadmap.md` §9), 2.2–2.5 (2026-12-08); 3.1,
objects (2026-12-08); 3.2, the terrain tile's format and the height
sampler (2026-12-09) and its CDLOD renderer (2026-12-11); 3.3, the
terrain tools, 3.4, the map overlays, and 3.5, the terrain converter
(2026-12-18); stage 4, parts 1–7, and stage 5, parts 1–5 (2026-12-18); stage 6's
prefabs (2026-12-25); the signalling's author level (2026-12-31); the rest of stages 6–8 and
the acceptance test planned (2026-12-20). Each has "Built" under it. The order in which openRTS's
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
  back); only on OpenGL it cannot, and the View menu says so. On OpenGL
  the editor draws without MSAA: the marks on the ground read the depth,
  and a multisampled one cannot be read there.
- The chosen lamp's gizmo is the toolbar's: Moving (W) for its arrows,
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
8. **The Edit tab's bar** (since 2026-12-25 its buttons stand in the one
   toolbar under the menu: "The editor's look"). Every button has its
   caption: the meaning is in the label, not in a tooltip.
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
      "Convert an RTS route" (built 2026-12-25 as the start screen over
      the Edit picture while no project is open: "The editor's look").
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

## The editor's look (built 2026-12-25)

**Goal:** the editor reads as one tool: one palette, one way a button
looks, icons and pictures where there were rows of names. Nothing that
took one click takes two; the keys, the commands and MCP's names stay.

- **The theme** (`include/openrts/ui/look.hpp`, `ui/src/look.cpp`, in
  `openrts_ui`): the colours, spacing, rounding, fonts and icons in one
  place, kin to the start menu's (`viewer/src/menu_style.hpp`): a calm
  dark ground and one accent. Text is in a proportional font (Segoe UI;
  without it Tahoma, Arial, Verdana, DejaVu Sans or Noto Sans); the
  monospaced one (Consolas, Lucida Console, Courier New, DejaVu Sans
  Mono) stays for the Log. A table's numbers are in the text's font
  (its digits are one width) at their column's right edge, digit under
  digit. A field, a tick box, a round switch and a button have a thin
  rim: an empty box is seen on the panel.
  - It is not the program's ImGui style. `ui::look::Scope` puts it on
    round the editor's own windows and takes it off again, so the game's
    windows (the F12 inspector, the panel, the HUD and the track control
    in the Play tab) look as they did: ImGui's style and font after the
    editor's frame are those before it (`tests/editor_look_test.cpp`).
    The game's windows the editor keeps docked (Settings, the Log, the
    viewer's Hierarchy and Inspector, the Map tab) do get it.
  - The icons are the editor's own: strokes on a 16 unit grid, drawn by
    code (`ui/src/look_icons.cpp`) into the font atlas as glyphs from
    U+E000, so any label takes one (`look::label(icon, text)`). No icon
    font is shipped.
  - The interface's scale: View → "Interface scale", 100 to 200 %, the
    system's by default (`ui_scale` in `editor.json5`; 0 is the
    system's). The fonts are made again at the scale; a size in the
    code goes through `look::px()`.
  - The tabs round the picture are "Edit", "Play" and "Map" («Мир»,
    «Игра», «Карта»), without the English word after them. The windows
    of the right column have short names on their tabs ("Model",
    "Ground", "Track laying", "Track objects"); a tab's cross shows
    under the mouse, and only on a tab with room for it beside the
    name (tabs that do not fit their row are squeezed, ImGui's way).
- **The toolbar**: one bar under the menu, across the window, in place of
  the main bar and the Edit tab's bar: Play, Pause, Stop | Build | the
  tools (an icon, the name, the key; the chosen one filled with the
  accent) | at the right Local/World, Pivot/Centre, Snapping and the
  menus "Steps", "View", "Show", "Camera". It is one row in a window
  1920 wide; a narrower window wraps it by groups and nothing is cut
  off. The tools' keys beside their names go first when they would cost
  a row (the Tools menu and the tool's line over the picture have
  them). The commands and the keys are the same.
- **The Inspector and the Hierarchy** of the live world
  (`editor/src/objects.cpp`, `field_ui.cpp`): a component is a card with
  its icon and a header that folds; a field's label and its value stand
  in two columns, the unit in the label; a position's numbers are X, Y,
  Z in the gizmo's colours (in a narrow window the three stand in a row
  under their label, in a still narrower one under one another: a
  number is never cut off); a list's name longer than the label column
  runs on over the value's; the Inspector does not scroll sideways: its
  lines wrap. A row of the tree has its kind's icon, then the name, then
  dim what else it is ("(tied to the track)", "(hidden)", "(off)" for
  one that is not active, its name dim too: the kind is
  the icon's to say); a row longer than the window ends in "..." there,
  and the tree scrolls sideways; "Save" is lit while something is not
  saved; with nothing chosen the Inspector says what to click. The
  converted RTS objects' fields and kinds have their Russian
  (`ui/src/text_fields.cpp`).
- **The windows' first places** (and after View → "Reset the windows'
  layout"): the Hierarchy, the Inspector and the strip below are as
  large as their words need (200 to 340 and 280 to 420 px wide, the
  strip 170 to 340 px high, at 100 %), not a share of the editor's
  window, so in a window of 1280 × 720 the picture keeps most of the
  room. A layout already kept stays as it is.
- **The start screen** (`editor/src/start_screen.cpp`): while no project
  is open it lies over the Edit picture. Three large cards, "New
  project", "Open project" and "Convert an RTS route", open the File
  menu's dialogs; under them the recent projects are cards with a
  picture, the name and when it was opened (four at most; the File menu
  has them all). "Look at the route", Esc or a click beside it puts it
  away; the line over the picture then says why the route is only
  looked at and has the button "Getting started" that brings it back.
  Closing the project brings it back as well. In a low picture the
  cards get smaller, then their names take one line; with no room even
  for those the screen is the three large cards alone.
  - A project's picture is the Edit picture made small (480 × 270),
    taken three seconds after the project's own route is shown, when it
    has none, and again after a save. It is kept in the user's folder
    (`editor_thumbs/`), never in the project; the times are in
    `editor.json5` (`recent_times`).
  - MCP: `start_screen` with `show` puts it away or brings it back (a
    snapshot of the whole window then shows the picture);
    `editor_state` has `start_screen`.
- **The dialogs** of the project (New project, Open project, Convert an
  RTS route, "The route is converted") and the question at closing with
  something not saved are in one style (`look::begin_dialog`,
  `look::dialog_buttons`): a label at the left and its field at the
  right, the main button in the accent at the bottom right; Enter
  presses it, Esc goes back. A folder's field has "Browse..." beside it:
  the system's folder dialog (`Bridge::pick_folder`, Windows).
- **What is not saved is asked about** before it would be lost
  (`Host::Impl::let_go`), not only when the window closes: File > New,
  Open, Recent projects and Close the project, a converted route's
  project opening by itself, and the editor starting again on the
  project's route ("Update the track" too, when
  something was changed during the build). "Save the changes?" lists the
  files; Save, Do not save or Cancel, and what was asked for goes on
  after the first two. The consist and a model's material (the Model
  window) are no project's: another project leaves them as they are, only
  the editor's end asks about them. A material changed and not saved is
  kept while another model is chosen. A recent project that is not there
  any more: the Open dialog says so. An editor that did not end by itself
  asks when its project is opened again (2.6).
- **A tool and its window go together:** choosing Terrain, Track
  objects or Fill opens its window, another tool closes it (Terrain's
  stays while a height map is set up there; the Track window stays). The
  chosen tool pressed again brings its window to the front.
- **Over the Edit picture**: a compass in the top right corner (its top
  is where the camera looks, the red mark on its rim is north, the
  number is the course from north); the
  chosen tool's line at the bottom left: its icon, name and key and
  what the mouse does with it (the track tools' own line while they
  have one); above it short messages that fade: "Saved", a build's end,
  why a save failed, a play session's start, the camera's speed as the
  wheel sets it.
- **The status bar** is shorter: the route, what is chosen and not
  saved, where the camera is; at the right the project's build with a
  mark in its state's colour, MCP ("MCP: port N", "MCP: <client>") and
  the editor's rate. A narrow window drops the camera's place, then the
  rate, then MCP: nothing is cut off.
- **The Assets and the Consist windows** are in it too, what they do
  and say as before: buttons with icons (Build, the consist's New,
  Open, Save, Show on the track, lit while the consist stands there),
  the path over the list as quiet buttons, a lens in the search
  fields, a folder's or a file's kind as an icon before its name in
  the tables, sections' titles, the palette's colours for errors and
  warnings, the numbers of the cars' table at their column's right
  edge, the consist's small dialogs as the project's; tiles grow with
  the interface's scale. Rows of ticks and buttons go a row lower
  instead of past the window's edge.
- **For the other windows** (the tools' windows move to it one by one):
  `look::button` (an icon and a caption; chosen,
  main, quiet), `look::Flow` (a row of buttons that wraps),
  `look::section`, `look::begin_card`/`end_card`,
  `look::begin_form`/`form_row`/`form_wide`, `look::drag_axes`,
  `look::search_field`, `look::tile_button`, `look::picture_card`,
  `look::chip`, `look::note`, `look::hint`, `look::empty_state`,
  `look::toast`, `look::begin_dialog`/`dialog_buttons`,
  `look::checkbox`. A window drawn outside `Host`'s frame puts
  `const ui::look::Scope look;` before its `Begin`.
- **The Ground window** says when the ground under the camera has no
  cover (a new project's ground is grey) and which brush lays one.

**Checks:** `openrts.editor_look` (the style and the font round the
editor's frame, the icons, the scale, the toolbar's rows at 1920, 1280
and 1000, the start screen without a project), `openrts.editor_unsaved`
(the question about what is not saved, by its menus and buttons, and what
is in the files after each answer) and `openrts.ui_text`;
snapshots of the whole window at 1280 × 720, 1920 × 1080 and
2560 × 1440, at 100 and 150 %, in Russian and in English.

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
cars' rigs take `assets::Model`. The gate: `openrts.content.asset_model_0` … `_3`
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
  project.json5   name, route id, first tile, mounts (ORTSAddMountRoutePath), where to build, converted_from, folders for dropped files by type, new_ground
  Scenes/         route.scene.json5, tiles/<x>_<z>.scene.json5, (stage 4) track.scene.json5
  Content/        what ROUTES/<id>/ holds: SHAPES, TEXTURES (+seasons/NIGHT), TERRTEX, ENVFILES, SOUND, MATERIALS,
                  own Models/, Textures/, Ground/ (the ground's covers, 3.3), raw MSTS data (TDB, tsection.dat, sigcfg/sigscr, PATHS, ACTIVITIES, TILES …)
  Trains/         the project's consists and its cars' data, in folders as the game's TRAINS ("The project's consists and cars", below)
  Terrain/        stage 3        Overlays/  the editor's only
  Trash/          removed tiles' files (3.3), not built
  Library/        the import cache, build.db and the autosave (2.6) (can be deleted; in .gitignore)
```

**Import settings:** `<file>.import.json5` beside a source, only where they
differ from the default.
- Textures: colour or data, compression, mipmaps, largest size.
- Models: scale, axes, tangents, LOD distances; an OBJ's or an FBX's
  unit and which way is up (3.1); a contact line's mast's points (`mast:
  { messenger: [m, m], contact: [m, m] }`, part 9 of the track).
- Sounds: loops, 3D.

**Building:** Ctrl+B in the editor, `openrts-build <project>`, or
`--build` on the converter.
- Each source goes to its importer by extension, or is carried over as
  it is.
- The key: xxh3 of the source, the settings, the importer and its
  version, the keys of the dependencies. A `.s` depends on its `.sd`,
  `.openrts` and `.material.json5`; a `.gltf`, an `.obj` or an `.fbx` on
  every file its importer looked for (`.bin`, `.mtl`, images): where it
  is, and the bytes of those it read, as it read them. One that was
  missing builds the model again when it comes, one saved while the model
  was being built does too. Names are compared as the game does, letters
  large and small alike.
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
  In the editor it runs beside the work; a message over the picture
  tells the archive, or why there is none.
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

**The project's consists and cars (2026-12-25).** The project's `Trains/`
goes with its route: build the project, and a consist with a changed car is
chosen in the start menu and runs without the editor.
- **Where to.** Every file of `Trains/` is carried over as it is into
  `ROUTES_OPENRTS/<id>/Trains/`; the consists of `Trains/CONSISTS/` go into
  `Trains/CONSISTS_RTS/`, where the game looks for a consist first, so the
  project's consist wins over the game's of the same name. What is deleted
  in the project leaves the route too, what has not changed is not written
  again. The installation's files do not change.
- **Where it acts.** On this route alone. Opening it, the game and the
  server show the route's `Trains/` under `TRAINS/`, over the game's files
  and the mods' (`assets::mount_route_trains`, `vfs.md`); on another route
  the car is as it was. In the editor nothing is laid over: there the open
  project's data act.
- **The start menu.** The chosen route's consists come first, under "Of this
  route", the others after them. Another route does not list them.
- **A car is missing.** A consist with a car that is neither in the game nor
  in the project is built all the same; the build's log, the "Problems"
  window (the kind "Consists and cars"; a click opens the consist),
  `openrts-build` and `editor_state` (MCP: `last_build.trains`) name the
  consist and the cars. So do a consist that does not read and the data of a
  car the game does not have. The cars are looked for in the project and in
  the game's files with its packs and mods; with no installation nothing is
  said of them.
- **Packing.** "Pack" and `openrts-pack` carry `Trains/` along.
- **The server.** It reads the same consists and cars' data as the game. The
  route build's hash counts the files of `Trains/` too, and the server gives
  it at the login: a player with another build is told in the chat to update
  the route. That does not keep anyone out. Each works with the files there: a
  train is worked out by whoever runs it (its player or the server), so with
  two builds one car's mass can differ. A consist a player does not have is
  not in that player's list.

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
  the log; the file is imported anyway. A path of another disk or machine
  is never opened: it is listed too.
- **A name taken:** a window with "Replace", "Keep both" (a number added)
  and "Skip", and "For all" when several are dropped.
- **Onto the game view (Edit):** copied into the folder by type
  (`Content/Models`, `Textures`, `Sounds`, `Scripts`, … as set in the
  project) and, for a model, placed as one dragged from "Assets": the
  ghost on the ground under the cursor once its import is done (a glTF,
  an OBJ or an FBX: "Models from the disk" below).
- **From inside the project:** not copied, only chosen in "Assets".
- **Unknown types:** copied as "Other" (bytes), with a line in the log.
- The copying and the import go in the background, their progress in
  the status bar. Placing the model is one undo step; the copied files
  stay (deleted in "Assets"; a model's import below is taken back whole).

**Models from the disk** (2026-12-25; `editor/src/asset_import.*`,
`import_files.*`): File > Import..., or files and folders let go on the
editor's window.
- **What a model is made of** goes with it, as its importer finds it: the
  `.mtl`, the `.bin`, the images, an image's own material. A model with
  such files gets a folder of its own, `Content/Models/<name>/`; one alone
  in its file goes into `Content/Models/`. An image from outside the
  model's folder goes to `textures/` beside it. A folder goes whole, but
  for other programs' scenes and the models that do not read: both are
  named.
- **The unit and which way is up,** when the file does not say, are
  guessed (3.1) and written into the model's `.import.json5`: the model
  exported again comes out the same. One whose origin lies aside from it,
  or in its very middle, is stood on the ground.
- **Its card:** a picture beside a person, the height, the width and the
  length, what it lacks; the file's unit, each with the height it would
  give, the axis, two ticks. Each change is one undo step, the model built
  again. "Unit and axes..." in "Assets" opens the card of any model of the
  project.
- **One question at most:** another file of that name is in the project:
  "Replace", "Keep both (a number added)" or "Skip", for all at once.
- **Undo** takes all its files out of the project, with the folders made
  for them, and puts back those they replaced; redo brings them again.
  They lie in `Library/Undo/` for a week.
- Let go over the Edit picture, a single model is placed there once it is
  built; over "Assets", the files go into the folder open in it.
- A `.blend`, an archive and the like are refused, with what to do.
- Reading, copying and the pictures are the workers'; "Cancel" leaves the
  project as it was.
- **MCP:** `asset_import`, `asset_import_settings`. **Test:**
  `editor_import`.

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
(scale, lod_distances, mirror_z for glTF, unit, up, two_sided and
on_ground (3.1), max_size, mipmaps; kind and compression kept for later),
everything else carried; keys by xxh3 with the rule's, importer's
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
with its .sd, a .gltf with its files; a taken name asks). A `.gltf`, a
`.glb`, an `.obj` or an `.fbx` is built into a model's `.orc` (3.1). A
route built for the first time while the launcher runs is in its list when
the game or the editor closes (`core::mount_new_built_routes`, 2026-12-09);
the editor itself starts again on it (2.4). Not yet: `.wav`, `.ogg` and `.sms` are carried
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
- PATHS, ACTIVITIES, `.rtsdb` (its signals' part is the track scene's
  since 2026-12-28: stage 5, part 10), electrification, `ttype`,
  `speedpost`, `carspawn` and the other `.dat` files.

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
(`MstsObject` kind and flags, `MstsTrackItems` the TrItemIds of a post, a
platform, a siding or a pickup, `MstsSignal`, `MstsTransfer`, `Forest`,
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

### 2.6 Autosave (built 2026-12-26)

An editor that did not end by itself (it fell, was killed, the power went)
loses two minutes of work at most, not everything since the last save.

- **What is copied.** All that the question about what is not saved asks
  about (`Host::Impl::close_dialog`): the scenes (the track with them), an
  open prefab, models' lamps, the ground, the planting, the cars' data, the
  consist and the looks changed in the Model window. Each part as the files
  its own save would write, byte for byte, by the same writers
  (`World::unsaved_files`, `TerrainTools`, `ScatterField`, `CarDataModel`):
  a scene's text is made object by object by the code `save_scene` uses
  (`scene::scene_text_object`).
- **Where.** `Library/Autosave/<one a run>/` in the project: `Library/` is
  neither built, packed, listed among the assets, watched nor given to git.
  Nothing of it is ever written over the project's own files. With no project
  open there is no copy.
- **When.** Two minutes after the first change that is in no copy yet; only
  what changed since the last copy is written again. Not in the middle of a
  gesture (a drag, a brush's stroke, a height map being set up): right after
  it. Files moved in the Assets window rewrite the project's scenes, so a new
  copy is made at once.
- **Whole or none.** A copy's files have names of their own, each flushed to
  the disk under a temporary name and then renamed; `copy.json5`, written last
  the same way, names them with their sizes and hashes. Till it is there the
  copy before it stands. Reading checks every size and hash.
- **The frame does not wait.** It gives a copy a thirtieth of its time (1 to
  8 ms): the objects' texts and the tiles' samples are taken piece by piece;
  those already taken stay good till their object changes, so work going on
  does not start the copy over. Joining, the PNGs, the hashes and the disk are
  a thread's of their own. On the largest project here (931 MB,
  a track scene of 17.5 MB) a copy after edits of every kind is whole some
  20 s after it began and takes 1.6 to 2.5 ms of its longest frame (measured
  2026-12-26, 30 frames/s).
- **The question.** The project's route shown again, "Changes of 14:32 were
  not saved" lists what there is.
  - "Put them back": they are edits not saved, as before the end; the
    project's files stay as they are till the person saves. There are no steps
    to undo in them. What cannot be put back stays in the copy, the log says
    what.
  - "Open what was saved" (Esc too): the project as its files have it. The
    copy stays till the next one is made, and is asked about again the next
    time: a slip of the hand loses nothing.
  - A part whose files were saved after the copy is left as it is; the
    question says how many.
- **When it goes.** Everything saved, or closed "without saving": no copy is
  left. An editor that ends with nobody asked (the video card is lost) makes a
  last one.
- **Two editors on one project** have a copy each and hold it by a lock the
  system takes back when the program dies (`project::FileLock`, the one moving
  assets uses): neither offers nor deletes the other's. Their saves are as
  before: the last one wins.
- A damaged copy, one not whole or another version's never stops a project
  from opening: a line in the log. Another version's is not touched.
- MCP: `editor_state` tells of the last copy and of one that waits
  (`autosave`), `project_recover` answers the question.

**Checks:** `openrts.project_autosave` (a copy damaged in every way, two at
once, one saved since, the build and the archive with one there),
`openrts.editor_autosave` (edits of every kind, the project as a killed editor
left it, put back and saved: the same bytes as without the end; the other
answers, closing, the video card lost). The same live on that
project: the process killed, the project's 16776 files untouched, "Put them
back", saved: the same bytes as in the copy.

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
  is copied into the project first (2.3, "Models from the disk").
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
  (`TrackNetwork::locate`); Shift + drag copies, one step of the undo with
  its way. The picture is a button of ImGui's, and ImGuizmo takes a click
  only where no item is: for its call the button is put aside
  (`PictureAside`). Until 2026-12-28 it was not, and a drag of an arrow drew
  the choosing box. The test `openrts.editor_gizmo` drags the arrows, the
  rings and the handles with the mouse in the whole editor;
  `OPENRTS_TEST_POINTER=<file>` does it in the game (automated runs: a line
  a frame, `move <x> <y>`, `down 0`, `up 0`, `wait`).
- **Commands:** Ctrl+D, Delete, Ctrl+C/V (JSON5 on the clipboard, new ids,
  onto the ground under the cursor), Ctrl+G groups, Ctrl+A chooses all in
  the chosen's scenes (nothing chosen: in the tile under the camera, or in
  the open prefab), F2, hide, lock, F; a model dragged from "Assets" is a
  ghost on the ground until let go, Esc cancels.
- **Names:** a track drawn and a group get none; the lists show "Track,
  1984 m" and "Group, objects: 3" (`World::label`) until one is typed.
  Files made before 2026-12-26 have the undo step's words for a name
  ("Draw track", in that editor's language): shown as none, the files left
  as they are.
- **Undo**, `editor::UndoStack` (`editor/undo.*`): a step is its two ways
  and its size; the limit is 256 MB, the oldest steps go first. The
  world's steps keep each object's JSON5 before and after (`touch`,
  `changed`, `commit`), so making, changing and deleting undo alike, the
  objects' order in their scene too: the file is the same again; edits
  merge while an ImGui item is active. In the editor the F12 inspector's
  lamp editor puts its steps on the same stack ("Change the lamps"; its
  Undo/Redo buttons name the shared stack's steps).
- **The inspector** (`editor/field_ui.*`): the components the chosen
  objects share, rows from the reflection, labels in Russian
  (`ui/src/text_fields.cpp`); a value that differs shows "—", an edit sets
  it on all; "Add a component" from the registry, "Remove the component".
- **glTF** (`assets/gltf_import.*`, cgltf; `.gltf` with its `.bin` and
  images, or `.glb`):
  - taken: the nodes with their names and matrices; triangles, strips and
    fans with positions, normals (made when missing), uv0, uv1, COLOR_0;
    `_LOD<n>` levels (100 m × 4ⁿ unless the import settings say, the last
    never cut off; the lowest number there is the nearest);
    metallic-roughness (and the older specular-glossiness) as the model's
    own PBR layer, the base colour texture drawn; a glass seen through by
    its transmission is blended; a double-sided material's triangles drawn
    from behind too; a skeleton with its weights and clips (`animation.md`;
    a placed object stands at rest, a mod's plays); translation and rotation
    animations of nodes at 30 frames a second. Tangents are made by MikkTSpace as
    for every model.
  - **Textures' places:** each by its uv set and its shift, turn and tiling
    (`KHR_texture_transform`), two ways of laying on one material: the
    base colour's and another; a third is drawn as the first, and said.
  - **Nodes:** a node keeps its turn; its stretch, slant or mirror goes
    into the vertices; a wheel set's (`WHEELS*`) stands along the model's
    axes, as a shape's, so that the wheels roll.
  - **Metal not said:** a material wholly metal and wholly rough with no
    map of either (glTF's numbers where a file says nothing) is taken as
    matte: openRTS's metals only reflect the sky, and such a model was
    black in its shade.
  - left out with a warning: morph targets, scale animation of nodes (a
    skeleton's is kept). A file that needs Draco's or meshopt's compression, or an
    extension openRTS cannot do without, is refused, the extension named.
  - Z is mirrored and the winding reversed (`mirror_z: false` in its
    `.import.json5` keeps the axes as they are).
  - Images the file carries (a `.glb`'s, data URIs) are written by the build
    beside the model as `<file>.imageN.<ext>`; an unbuilt model's (a mod's)
    are read out of it (`assets/src/carried_images.*`). A material without a
    texture gets `<file>.colourN.png`, its base colour: RTS's light draws a
    part without a texture black.
  - Every number's place in the file is checked before it is read: a
    damaged or cut file is an error with its reason, a `.bin` shorter than
    the `.gltf` says too.
  - JPEG is read by `formats/jpeg_file` (stb_image). The game also reads an
    unbuilt `.gltf` or `.glb` straight from the VFS; a built one of an older
    importer is drawn as it was built where its source is not there.
  - Checked on the Khronos samples Box, BoxTextured, BoxAnimated and
    DamagedHelmet (kept out of the repository) and on models written by
    Blender 5.3.
- **OBJ and FBX** (2026-12-25; `assets/model_import.hpp`: one way in for
  every format, `assets/src/obj_import.cpp` and `fbx_import.cpp`): built,
  shown and placed as a glTF is, unbuilt ones too.
  - **OBJ** by a reader of openRTS's own, with its `.mtl` (the `mtllib`
    lines', else the one named as the model; one not there, or with
    nothing in it, is said): faces of any number of
    corners cut into triangles, normals made by the smoothing groups (or
    past 40° sharp) when it has none; of a material `Kd`, `Ke`, `d` or
    `Tr`, `Ns`, the PBR lines (`Pr`, `Pm`, `norm`, `map_Pr`…), `-s` and
    `-o` of its maps. An OBJ has no nodes: one part per material, its
    objects named `_LOD<n>` the distance levels.
  - **FBX** by ufbx 0.25 (`third_party/ufbx`, MIT): binary and text files
    of versions 3 to 7.7; the nodes with their names, standing along the
    model's axes (a turn and a scale go into the vertices, so wheels and
    doors move as a shape's); LOD groups and `_LOD<n>` names; PBR and
    older materials; images beside it and carried in it (written as a
    `.glb`'s); hidden nodes and collision hulls (`UCX_`…) left out; a
    skinned mesh drawn as it stands.
  - **Animation:** moves and turns at 30 frames a second. openRTS plays a
    model's first animation only, so parts animated each by itself are
    joined in it; of Blender's "every action for every object" an object
    keeps the ones named after it.
  - **Units:** an FBX says its own; an OBJ's by a comment naming them,
    Blender's metres, else guessed by the largest side (to 60: metres, to
    3000: centimetres, more: millimetres) and said. `unit` ("m", "cm",
    "mm", "in", "ft" or metres to one), `up` ("y", "z"), `on_ground` (its
    middle over the origin, its lowest point on it) and `two_sided` in its
    `.import.json5` have the last word.
  - **Images** are looked for as written (an OBJ's in its `.mtl`'s folder
    first), then by their name beside the model and in `textures`,
    `../textures` and the like: a path from the author's disk is no
    trouble, and is never opened. An image with cut-out places is drawn
    cut out, a normal map with its green down is turned.
  - **A wrong file is an error with its reason** ("cut short", "an FBX of
    too old a version", "no faces"), never an empty model; what was left
    out (curves, shape keys, a missing image) is said in the build's log,
    in the interface's language. `openrts.model_import` spoils and cuts
    files of each: OBJ and its `.mtl`, binary and text FBX, `.glb`, `.gltf`
    and its `.bin`; `openrts.bmp_tga` does the same to BMP and TGA.
  - Not taken: an FBX's skeletons' movement (a glTF's is, `animation.md`),
    morph targets, cameras and lights;
    several images layered on one material (one is drawn).
  - Checked on one wagon written by Blender 5.3 as OBJ, FBX, glTF and
    GLB: the same sizes, sides, nodes and materials.
- **Materials of their own** (2026-12-25): one material for many models.
  - **The file:** `Content/Materials/<name>.material.json5` (any folder of
    the project will do), in the format of a texture's
    (`pbr-materials.md`); `base_color: null` is a plain colour without a
    picture. A model's part takes it by an entry of the model's own file,
    `{ match: { ... }, material: "../Materials/steel.material.json5" }`;
    the entry's other fields go over it.
  - **What it replaces:** the part's look whole, the colour and the maps
    the model came with. Only the part's picture stays when the material
    names none. A file beside the texture itself still lies under it.
  - **The build** writes the material out into the built model's own file,
    its maps by their paths from there, so the game reads nothing new. A
    material or a map of it changed: the models it lies on are built again,
    at once in the editor. One that is not there is a warning in the log,
    the part drawn as the model has it.
  - **The window "Materials"** (View; `editor/src/material_window.*`):
    each material a lit ball, the search, "New" with fourteen to begin with
    (paint, steel, glass...); an empty project shows them at once. The
    chosen one: its ball, name, colour and picture, roughness, metallic,
    relief; the rest of its fields under "More"; the models it lies on,
    each with a cross to take it off. The file is written when the mouse is
    let go, in its places, its comments kept: one step of the undo.
  - **A picture of a set** (`..._Color`, `..._NormalGL`, `..._Roughness`,
    `..._ARM`, as the material sites name them) chosen for a material
    without maps brings the others of its name.
  - **Onto a model:** the ball, or the file in "Assets", dragged over the
    Edit picture shows the part under the mouse with the material on it,
    outlined; let go, it lies there; with Ctrl on the whole model. Another
    route's model, a train's or GLOBAL's is not the project's to change:
    said by the mouse.
  - **Undo** puts the files back byte for byte. One changed by another
    program meanwhile is left as it is, and said.
  - The balls are worked out on the processor as the physically based light
    does it, in one studio for all (`assets/material_preview.*`); a
    material's file in "Assets" has one as its picture. RTS's own light
    draws the colour and the picture only, and the window says so.
  - **MCP:** `materials_list`, `material_read` (a model's parts too),
    `material_edit` (make, change, rename, delete), `material_apply`,
    `material_drop` (the drag). **Tests:** `editor_materials`,
    `material_preview`, `material`, `project_build`.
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
  (GLOBAL, another route) is shown, not edited: the window "Model"
  edits those. A lamp cannot be copied, grouped or given another parent.
- **Thumbnails** (`assets/thumbnail.*`, on the processor): a model's
  nearest level seen from the front right and above, twice supersampled,
  its textures on, lit; an image fitted. Three at a time are made
  on worker threads (`viewer/editor_thumbnails.*`), the latest asked first,
  256 px, at most 320 kept; after a build each stays till it is made
  again. "Assets" shows the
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

    The empty route opens, and its objects can be edited. "New project"
    builds it and opens it by itself: nothing else to press.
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
  hierarchy, the inspector or the map overlays' window (opened if
  closed) to the front; `open_project_route` restarts
  the editor on the project's built route (refused while something is not
  saved: the user is asked). Each changing call is one step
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
  Moving them to CDLOD is "Later". A route with any tile of its own
  (an edited project, a route partly converted) draws its MSTS tiles
  through CDLOD too, made own as they are read
  (`assets::terrain_tile_from_msts`, the same ground within 5 mm), so
  there is no seam where the two meet (2026-12-18).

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
- Left as limits: water is per 64-cell block; grass only on tiles with patches; the palette is 512², and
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

**Tiles:** "Add ground" makes tiles where there is none, joined to the
ground beside them and covered as it is; "Remove a tile" takes away a tile
with nothing on it, its files kept in the project's trash (`Trash/`) till
deleted for good.

GeoTIFF and HGT: stage 7 (relief from elevation data, built 2026-12-21).

**Built 2026-12-18:**
- **The engine**, `editor::TerrainEdit` (`editor/terrain_edit.*`, no
  ImGui): a stroke or a heightmap over `TerrainTiles`, the project's tiles
  in memory (its own `Terrain/<x>_<z>.terrain.json5`, else the route's
  MSTS tile made own on first touch, as 3.5 makes them). Work is in
  metres over the global 2 m grid; a sample on a tile's edge is written
  into every tile holding it, so edges stay shared: a stroke reaching a
  tile's edge makes the MSTS tile beside it own with it, the shared
  edge written into both; the MSTS tiles it does not reach stay MSTS and
  meet the own ones within half a height step (5 mm). A height out of the
  tile's floor and step range takes a new floor and step for the tile.
- **Brushes:** radius, strength, a falloff curve (smooth, linear, round,
  sharp) with a full-strength share of the radius, spacing (dabs every
  share of the radius along the stroke). Raise and lower (a dab up to
  2.5 % of the radius times the strength); smooth (towards the mean of
  the samples round, its reach an eighth of the radius); flatten to the
  first point's height and set a height (a dab's share of the way);
  noise (fBm: a seed, the largest hills' size, octaves, a height; the
  same seed the same noise, within a stroke it never piles up); ramp
  (press at its start, let go at its end: a top of the given width from
  one height to the other, sides falling off over the radius; the end
  can be moved while held); paint a layer (a route material, its tiling;
  the tile's layer found or added, at most 8, Ctrl rubs it out); holes
  (cells cut or, with Ctrl, filled). Held still, the height brushes keep
  dabbing ten times a second. Shift smooths with any brush, Ctrl does
  the opposite, Esc while held drops the stroke.
- **Dabs by the path and by time, never by frames** (2026-12-18): one
  each spacing along the stroke and, for the height brushes (raise,
  lower, smooth, flatten, set a height), one where the cursor is after a
  tenth of a second with no dab (held still or moved slowly); either
  starts both counts again, and a dab due between two frames lands where
  the path was then. Raise at full strength lifts a quarter of the
  radius a second (5 m/s at 20 m); a stall counts as half a second at
  most. One press-and-hold of the button is one undo step however long
  it lasts.
- **One stroke, one undo step:** what it changed is kept per tile as a
  compressed `.orc` container (heights, the floor and step, weights,
  holes, layers, or the whole tile), joined into the world's step
  (`World::add_to_step`), so objects moved with it undo with it. While a
  stroke or a heightmap's preview is under way the world is "stepping":
  Ctrl+Z and the agents' edits wait.
- **"Keep objects on the ground"** (on by default): objects whose root
  stood within 1.5 m of the old ground move up or down with it; the
  track's fixed ones and lamps stay (the status says how many of each).
  Not for paint or holes. The 1.5 m rule stays until objects get an
  explicit "stands on the ground" property ("Later").
- **Saving:** Ctrl+S (or MCP `objects_history` save) writes the changed
  tiles with the scenes: `Terrain/<x>_<z>.terrain.json5` and its
  `.height.png`, `.splat0/1.png`, `.holes.png`, `.water.png`, each
  atomically; images the tile no longer has are deleted. The Edit menu's
  Save counts them, the status line says how many wait.
- **The window** "Ground" (the Ground tool, T;
  docked by the Inspector the first time): the brush as a row of
  choices, its settings with their meaning in the labels ("Strength: a
  dab moves the ground up to 0.50 m"), [ and ] change the radius in the
  picture, the status line the tile and the height under the brush.
- **The brush in the picture:** `viewer/src/editor_brush_decal.*`, a
  decal by the depth: after the tone curve one triangle over the Edit
  picture reads the main pass's depth (sample 0 when multisampled; the
  editor's picture keeps its depth when the brush is shown), finds each
  pixel's point and draws a ring at the radius, a thinner one where full
  strength ends, a light fill, a dot at the centre, in the brush's
  colour; a ramp's mark is the band from its start to the cursor. Over
  the ground and the objects alike, never over the sky. After an MCP
  stroke the brush stays where it ended (its kind and radius) until the
  mouse comes over the picture.
- **The game side:** each frame the edited rectangles go to the
  renderer (`TerrainRenderer::update_own_heights`, new
  `update_own_cells` for weights and holes, `set_own_tile` for whole
  tiles; CDLOD now notices a new floor or step of a tile changed in
  place) and to the trains' ground (`TrainView::set_ground_tile`), so
  the cursor, the objects' snapping and the trains stand on the edited
  ground. After a build reads the route's files again, the unsaved
  tiles are given again.
- **Importing a heightmap:** PNG16 (grey) or RAW16 (width and height, 0
  for a square; byte order). Placed by the route's coordinates (its
  north-west pixel's tile and metres, metres between pixels, or "The
  corner where the brush is") or by its edges' latitude and longitude, on
  the route as the project lies on the globe (`formats/route_geo.*`: its
  own point, or MSTS's map; stage 7). A new project with no place yet
  refuses it and says where to give it one. A unit's
  metres and an offset (the window shows what 0 and 65535 become);
  replace, add, the higher, the lower, or a mask (a grey PNG lying as
  the image); a feather fading it in from its edges; Catmull-Rom bicubic
  resampling. "Preview" draws it at once (nothing saved, the world
  stepping), "Show again" after a change, "Apply" makes one undo step,
  "Cancel" puts the ground back. Where there is no ground, tiles are
  made (on by default), filled with the heightmap's heights as they are
  whatever the blend (no ground there to add to, keep or mask), past the
  image its edge pixels; a made tile's edge beside existing ground keeps
  that ground. A made tile is covered with the project's new ground (else
  the ground its tiles have most; none, grey), as "Add ground" covers a
  tile with no ground beside it; so is a tile made by relief from
  geodata. A heightmap over more than 256 tiles is refused. Before
  "Apply" the window says how many tiles it makes and changes and their
  memory (heights about 2 MB a tile, in memory and in video memory, the
  edit's copies while shown); the MCP preview answers the same
  numbers.
- **MCP:** `terrain_heights` (heights at route points as the editor has
  them, holes, whether the tile is the project's), `terrain_stroke` (a
  brush along points with any settings, one step "MCP: <brush>"),
  `terrain_import` (preview, apply, cancel); `editor_state` has
  `terrain` (the brush, unsaved tiles, a preview shown).
- A fix found on the way: `assets::HeightField` asked an MSTS tile's
  south edge of an own tile south of it, and that tile's north edge of
  the MSTS one, for ever (a stack overflow once a tile was edited beside
  MSTS ones); the point is now taken just inside the neighbour.
- Tests: `editor_terrain` (falloffs; a stroke over a corner of four tiles
  the same in each; edges; undo and redo; a deep lower moving the floor;
  smooth, flatten, set height, ramp, noise by seed, painting a first and
  a second layer and a ninth refused, holes cut and filled; spacing;
  cancelling; the sampler the same as the game's; saving and reading
  back; heightmaps: PNG16, RAW16 both byte orders and a wrong size,
  replace, add, max, min, mask, feather, made tiles dropped on a new
  preview, undo; latitude and longitude; the Goode projection there and
  back; a project with a house following the ground and a high object
  staying, one undo step, saving, the three MCP tools; added
  2026-12-18: the same stroke at 30 and 240 frames a second the same
  dabs and ground, a held second 5 m, a stall half a second; a
  press-and-hold one undo step; a stroke at a tile's edge making the
  MSTS tile beside it own, the shared edge equal, the other edges on
  MSTS's ground within half a step and no step across them in the
  game's ground; made tiles of the heightmap's heights for each blend,
  the counts), `terrain_tile` (an own tile beside MSTS ones),
  `terrain_cdlod` (two tiles' shared edge without a crack from 10 eyes:
  plain, exact levels, beside a tile made of MSTS's). Checked live on a converted test route:
  brushes, paint, holes, a heightmap previewed, applied, undone, saved,
  built and read back after a restart; the ring by MCP snapshots.

**Built 2026-12-20: adding ground and removing a tile** (a route builder
asked for TSRE's "add a tile"; "remove a tile", which TSRE lacks, came
with it). Before, new tiles came only from a heightmap's import.
- **The Ground window's modes** as buttons on top: "Brushes" (all of the
  above), "Add ground", "Remove a tile".
- **Add ground:** the squares with no ground within 4 tiles of the view
  are drawn as a grid on a plane at the window's height ("New tile's
  height, m": typed, or the ground's in the middle of the view by its
  button or when the mode is first chosen in a project that has none set;
  a typed one is kept in `project.json5`, `new_ground.height`). A click makes a
  tile on the square under the cursor (ground nearer in front of it
  hides it), a drag marks several (Esc drops the marking), letting go
  makes them as one undo step. The window and the label by the cursor
  say how many tiles it makes and their memory (about 2 MB a tile, and
  2 MB of video memory) before it is done; 64 tiles at most at once, 32
  tiles a side.
- **Joined to the neighbours** (`TerrainEdit::add_tiles`): a new tile's
  sample on an edge shared with ground takes that ground's height point
  for point, numbered with the tile's own floor and step (1 cm steps
  while its heights span 655 m or less), so the shared edges come out
  exactly equal (the tests: 0 mm). A sample on an edge with no ground
  beside it goes to the window's height, eased in (an S curve) from an
  edge corner held by ground over a quarter of the tile (512 m). Inside,
  Laplace's equation (each sample the mean of its four neighbours: the
  smoothest surface between the edges, no new hills or pits), solved
  coarse to fine: the tiles' corners first, then the spacing halved down
  to 2 m, red-black over-relaxation at each level from the coarser
  level's answer. Tiles made together are one grid while it fits in
  2049 x 2049 samples, then each tile on its own, the edges they share
  taken from that grid; a tile made after another takes that one's edge
  as it is. A tile with no ground beside it is flat at the height. A tile
  takes about 0.1 s.
- **No crease at a shared edge (2026-12-20, second pass):** after the fill
  each edge shared with ground gets the ground's slope across it: the gap
  between the ground's slope (over 4 samples, 8 m) and the fill's is
  smoothed along the edge (a box of ±16 samples, twice: the ground's 1 cm
  steps are not carried as ripples) and faded in over 128 m from the
  edge's ends, then added inside as `gap * d * (1 - d/256)^2` within 256
  samples (512 m) of the edge: the height at the edge stays the ground's,
  the slope across it becomes the ground's, nothing changes farther in.
  The tests: edges 0 mm off, 10 mm from smooth, the slopes across the
  seam 0.4 % apart. Where the ground's slope changes sharply along the
  edge (a cutting, an embankment) the smoothing leaves a local kink there.
- **The new tile's ground** (`edge_cover`, `cover_tile`): each tile takes
  the ground that covers most of the 128 m strips along the edges it
  shares with ground; each such neighbour votes by the share its strip has
  of each ground (a layer's weights, an MSTS tile's patches: the patches
  along the edge by their shader's texture); a corner neighbour only
  counts when no edge is shared. Tiles made together with no ground
  beside them take their nearest new neighbour's (rounds outward), else
  the project's new ground. A converted neighbour's ground is MSTS's
  patches: the new tile gets 16 x 16 patches of that shader (one of the
  neighbour's patches' texture coordinates, its water flags dropped), so
  the texture runs on at the same scale with no seam; a painted
  neighbour's is its layer at full weight. The project's new ground
  (`project.json5` `new_ground`, shown and set under "Add ground"): a
  route material (`material`, `.material.json5`, with `tiling`, metres a
  repeat) or an MSTS texture of TERRTEX (`texture`, with `microtexture`,
  `microtex.ace` when left out); not set, the ground most used by the
  project's tiles (their descriptions in `Terrain/` counted); no ground at
  all, grey as before. `terrain_add_tiles` answers each tile's `covers`
  (`ground`, `from_beside`).
- **Remove a tile:** the tile of ground under the cursor is outlined on
  it, green when it may go, red when it stays, and the window says why
  in plain words ("objects stand on it (N)", "track runs over it").
  Objects: its scene's, and the track scene's standing on it (signals,
  posts); track: the track scene's paths walked every 10 m (a track
  object whose paths are not known counts where it stands), or, for a
  project whose track scene has no track (converted before stage 4),
  the built route's TDB sections. A click removes it, one undo step.
- **What removing does to the files** (second pass: nothing is deleted,
  for imported routes people worked on for years): in memory the tile is
  gone at once (the game draws no ground there,
  `TerrainRenderer::set_no_tile`; the trains' ground has a hole there).
  Saving moves its `Terrain/<x>_<z>.terrain.json5` and images and, for a
  converted tile, its MSTS files in the project (`Content/TILES/<name>.t`,
  `<name>_*.raw`) into `Trash/<date> <time> <x>_<z>/`, their folders kept
  (`Trash/.../Terrain/...`, `Trash/.../Content/TILES/...`), with
  `trash.json5` (`format: "openrts-trash/1"`, `tile`, `removed`, `files`
  relative to the project). The next build deletes what they made, so the
  built route has no ground there. The tiles beside it keep their edges.
  Undone after a save, the tile comes back and, saved, its files come
  back from the trash. Not saved yet, a build that reads the route's
  files again gives the game "no ground" there again
  (`Host::edited_terrain_updates`, the unsaved tiles whole, a removed one
  as none). A tile made over a removed one's place: saved, the old files
  go to the trash first.
- **The trash** (`editor::move_to_trash`, `trashed_tiles`,
  `restore_from_trash`, `delete_from_trash`): `Trash/` is outside what the
  build reads (`Content/`, `Scenes/`, `Terrain/`) and what the watcher
  follows, never in the Library. Under "Remove a tile" the Ground window
  lists it, "Trash: removed tiles", the latest first: each tile, when it
  was saved away and its files' count, with "Put back" and "Delete for
  good" (asked first). Put back moves its files where they were (an
  editor restarted meanwhile too) and shows the tile (an MSTS tile alone:
  once the route is built again); refused, and the window says why, where
  ground is in its place again (a tile made there: remove it first), while
  the tile's changes are not saved, or when one of its files is there
  again. Delete for good erases its folder.
- **The game keeps the editor's tiles** (`TerrainRenderer`, second pass):
  a tile the editor gave (made, removed, changed, not saved) is kept by
  the renderer while the view is away and drawn from memory when it comes
  back; before, a tile made far from the view, or left behind, came back
  as the route's files had it (none for a new tile) till saved.
- **MCP:** `terrain_add_tiles` (tiles, height; answers made, covers,
  had_ground, memory), `terrain_remove_tile` (tile_x, tile_z, check to only
  look; answers removed, objects, track, why), `terrain_trash` (the
  trash's items), `terrain_trash_restore` (item), `terrain_trash_delete`
  (item, confirm: true), `terrain_new_ground` (height, material, tiling,
  texture, microtexture, clear; answers them, the usual ground and the
  window's height); `set_tool` takes `terrain_mode` (brushes, add_tiles,
  remove_tiles; geodata, stage 7); `editor_state.terrain` has `mode`, `new_tile_height` and
  `trash_items`.
- Tests (`editor_terrain`): a tile between two tiles of relief, its edges
  equal to both, its free edges at the height, smooth inside and within
  its edges' heights; two made together, their shared edge one; a lone
  tile flat; refused where ground is and past 64 tiles; cancelled; a
  tile removed, undone, redone, saved: its sources and its MSTS files
  deleted, the neighbour's kept; a tile made where one was removed,
  undone: the place stays cleared; in a project: a tile added beside the
  project's tile (the edge equal, the game told, undone, redone, saved),
  a tile with two objects kept, one with the route's TDB track kept, an
  empty one removed, undone, saved and its source gone; both MCP tools.
  Second pass: no crease (the slope across the seam within 0.004 over
  8 m); the ground of a tile beside a painted tile, beside a converted
  one (road and field patches, water flags dropped), a row, a corner, a
  lone tile with the project's ground and without (grey); the trash: a
  save moves the files there, undo after the save brings them back, redo
  sends them again, put back refused while a file is in place, put back,
  delete for good, a path outside the project refused, a tile made over a
  removed one's place; in a project: put back refused over ground and with
  changes not saved, `terrain_new_ground`, the MCP trash tools;
  `project_build`: `new_ground` read and written again.
- Checked live by MCP on a scratch copy of converted Malohitovka: two
  tiles added beside ground shaped by brushes (heights continuous across
  the seam); a tile removed, undone, redone, saved and built: its sources
  and its MSTS files deleted, after a restart the route has no ground
  there; an unsaved removed tile stays gone when its source is built
  again; a station tile kept (objects and track); the window's modes in
  Russian by a snapshot with windows. The mouse's clicks and drags in the
  picture were not tried (no input sent to the desktop). Second pass, the
  same copy: tiles made into gaps with ground on 2, 3 and 4 sides (the 4
  beside ground shaped by brushes) and a row of 8 in one call (0.3 s), each
  covered as its neighbours (`terrain.ace`, `terrain_n.ace`), a lone tile
  with the project's ground; undo and redo of making and removing; the
  edges 0 mm off on every side; a low sun (`--time 07:30`) in the picture
  and in the lighting view showed no line along the seams, the texture
  runs on across them; saved, the editor closed and opened again: the made
  tiles there, the removed ones gone, the trash listed, put back refused
  over a made tile, then put back after removing it (the converted tile's
  `.t` and `_y.raw` back in `Content/TILES`); delete for good.

**Built 2026-12-31 (covers, the first ground):**
- **The covers' folder**, `Content/Ground` (`Project::ground()`, the drop
  folder `ground`), made with a project; an older project gets it with its
  first cover. A picture put there is a cover at once: its
  `<name>.material.json5` is written beside it (the picture, roughness
  0.9, no metal) and built; a set by its names (`moss_color.png`,
  `moss_normal.png`) is one cover. PNG, JPG, TGA, BMP, ACE.
- **The Paint brush** (`editor/ground_covers.*`) shows what it paints
  with: the cover's picture, name and metres a repeat, then the covers
  as tiles: the folder's, TERRTEX's materials, those the ground has from
  elsewhere, all the project's materials by a tick box. "Add a
  picture..." or pictures let go on the window (or on the picture of the
  world while painting) are copied into the folder: one step of the undo.
  A material dragged from the Materials window is taken too. The tool's
  line names the cover.
- **"Fill tile X, Z"** covers the tile in the middle of the view (looking
  far off, the one the camera is over) all over, one step; its heights,
  water and holes stay; its edge is drawn green while the button is under
  the mouse.
- **A new project's ground** is no longer empty: its start tile flat under
  a grid drawn by the program (`Ground/grid.*`: squares of 10 m, lines
  each metre), the same grid `new_ground` for "Add ground". Relief from
  geodata takes the place of that tile while nothing was done to it.
  Older projects are not touched.
- **MCP:** `terrain_covers` (the list; `add`, `choose`, `all`),
  `terrain_fill` (a tile, a cover, its repeat). Tests:
  `editor_ground_covers`.
- A layer's own roughness and occlusion maps are not read by the ground
  (its shader takes the colour, the normals and one packed ORM map), so a
  set's separate ones are left out.

### 3.4 Map overlays (the editor's only, never built into a route)

**Files:** `Overlays/*.overlay.json5`. An overlay is one of:
- one's own image (PNG or JPG), tied by its corners' latitude and
  longitude or by 2–3 control points: 2 points give a similarity, 3 an
  affine map;
- a source of XYZ tiles: a URL template and the largest zoom;
- marks and lines out of a `.gpx` or `.kml` file (at the end of this part).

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

**Built 2026-12-18:**
- **Files:** `Overlays/<name>.overlay.json5` in the project (JSON5 with a
  comment at the top): `kind` image or tiles, `shown`, `opacity`, `order`
  (a larger one drawn over a smaller); an image's file (in the project or
  a full path) and either `corners` (`north`, `south`, `west`, `east` in
  degrees, `projection` mercator, a web map's screenshot, by default, or
  degrees, rows even in latitude) or 2–3 `pins` (`u`, `v` an image pixel
  from its top left; `tile_x`, `tile_z`, `x`, `z` the route place). Two
  pins give a similarity (moved, turned, scaled; never mirrored), three
  an affine map; pins on one place or one line are refused. Tiles: `url`
  (`{z}`, `{x}`, `{y}`, https only; OpenStreetMap's by default),
  `max_zoom`, `attribution`. The build never reads the Overlays folder:
  nothing of it goes into a route or a pack (a test checks the built
  route).
- **Drawing: a decal over the Edit picture, not in the terrain shader**
  (a change from the plan above: the game's terrain pipelines stay as
  they are, and the overlays lie on whatever faces up, a platform or a
  roof, as on the ground). The editor works out a picture for each of
  the 3 × 3 terrain tiles round the Edit camera (1024² texels, 2 m each,
  premultiplied, with mip levels) on a thread of its own, pixel by pixel
  in 16-texel blocks: a route point → latitude and longitude by the
  project's place on the globe (`formats/route_geo.*`, stage 7; worked out
  anew when it changes) → the image's pixel (pins, or the
  corners by Mercator or degrees) or a map tile's (Web Mercator, the
  finest zoom whose tiles are in memory for the block). The viewer
  (`viewer/src/editor_overlay_decal.*`) keeps them in a texture array of
  9 layers and, after the tone curve, reads the main pass's depth as the
  brush does, finds each pixel's tile and place, and lays the tile's
  picture on it from straight above: fading out on faces steeper than
  about 50°, never on the sky, unlit. Each overlay over the ones before
  it by its opacity. Show → "Map overlays" hides them all.
- **Map tiles, by OSM's tile usage policy** (its page read 2026-12-18):
  `platform::http_get` (WinHTTP, taken out of `game/src/update.cpp`,
  which uses it now): https only, a User-Agent always,
  `openRTS-editor/<version> (+https://openrts.dev)`, no header against
  caching, HTTP/2 where Windows has it. Only the tiles the Edit view
  shows: the ground (a plane at the height under the picture's centre)
  in 64 m blocks within 4 km that are in the view, each at the zoom
  whose pixel is about its pixel on the screen (2 m at the finest),
  nearest first, at most 96 a source; asked again about three times a
  second as the view moves, the queue replaced (nothing fetched for a
  view gone, nothing ahead, no areas, no offline mode); one request at a
  time on a thread. The cache, `openRTS/cache/map-tiles/<host>-<hash>/`
  in the user's folder (never in the project): each tile kept as
  Cache-Control's max-age less its Age says, else Expires against Date,
  else 7 days; never less than 5 minutes, or than its
  stale-while-revalidate up to an hour (OSM's CDN answers copies already
  older than max-age; asking again at once brings the same copy: found
  on the first live run, which asked four tiles in a loop for some
  seconds, and fixed); once stale it is shown while it is asked again
  with If-None-Match / If-Modified-Since. 403 leaves the server alone an
  hour, 429 and 5xx five minutes or its Retry-After; a failed tile is
  asked again after 5 minutes. 256 tiles in memory.
- **Attribution:** while map tiles are shown, "© OpenStreetMap
  contributors" (or the source's own text; OSM's server's tiles never
  without OSM's) in a white box in the lower right corner of the Edit
  picture; no setting hides it. The window has "A mistake on the map:
  report it at https://www.openstreetmap.org/fixthemap".
- **The window** "Map overlays" (Show → "Map overlays: the window"):
  the project's overlays with "<name>: shown", what each is ("Image
  256 × 256, tied by 2 pins."), opacity, "Lower (drawn under)", "Higher
  (drawn over)", "Delete" (asks; the image stays); the cache's counts
  (in memory, waiting, loaded, checked again, failed, the last failure)
  and what the tiles' loading keeps to; "Add an overlay": a name, an
  image tied by its corners or by pins (a pin's button puts it on the
  ground under the picture's centre) or map tiles.
- **MCP:** `terrain_overlay` (list, add, set, remove, and for marks
  `marks` and `show`, below; `list` gives the
  overlays with their status, the cache's counts, the attributions
  shown, the pictures made).
- Tests: `editor_overlay` (files written and read back, OSM's
  attribution never lost, http and a template without `{y}` refused, an
  image tied by nothing or by two pins on one place refused; pins: a
  similarity north up and turned, three exact, three on a line refused;
  Web Mercator there and back, a known tile, zooms, a tile's box; the
  cache: max-age, Age, no-cache, Expires and Date, no headers, OSM's
  CDN's stale copy an hour; a tile fetched with the program's
  User-Agent and nothing against caching, fresh not asked again (also
  from disk in a new run), stale asked with If-None-Match and kept by
  304, a server's 429 leaving it alone, the queue only the view's tiles,
  a stale copy asked for once; the tiles a view shows: at most 96,
  nearest first, no finer than about 2 m, the ground looked at, nothing
  behind the eye; a tile's picture: an image by pins at half opacity,
  premultiplied, nothing past it, a later overlay over an earlier one,
  map tiles over the whole tile, mip levels; in a project: add by MCP,
  OSM's attribution shown and gone when hidden, list, an http source
  refused, the picture of the plan's tile with its levels, Show off
  nothing drawn, remove; the built route without overlays), `update`
  (on the shared GET). Checked live on the converted test route: an
  image by two pins under OSM's tiles at 0.7, both lying on the ground
  (MCP snapshots); 16 tiles fetched, 3 stale ones checked again, then
  nothing more asked while the view stood.
- **Checked live again (2026-12-18), on the converted Kuban** over its
  largest station (tile -4548 14591, 45.04° N 41.03° E), the editor's
  windows in the snapshots (MCP `snapshot` with `windows`, below), with
  only the tiles that view needed (18, then 12 more from higher up):
  - corners: OSM's cached zoom-16 tiles there sewn into one 1024 × 768
    image, inverted, tied by its Mercator corners and laid at 0.5 over
    OSM's tiles at 1.0: the two cancel to an even grey (95.6 % of the
    picture within 4 of 128 of 255; the rest the models' steep faces),
    so the image lies on OSM's own tiles to the pixel;
  - pins: the same image tied instead by three pins (pixels put on route
    places by Mercator and MSTS's map) gives the same picture (mean
    difference 0.002 of 255);
  - against the route: an image of rings drawn at the station's 96
    switches by the track scene's places, tied by three pins at its
    corners, puts each ring on its switch's toe in the picture;
  - opacity: 1.0 hides the ground, 0.5 cancels as above, 0.25 shows the
    lines through; order: the image moved under an opaque OSM leaves the
    picture exactly OSM's (no pixel differs), over it at 0.5 cancels;
  - attribution: "© OpenStreetMap contributors" in the Edit picture's
    lower right corner while OSM's tiles are shown;
  - the window: each overlay, what it is and how it is tied, its
    opacity, "Lower"/"Higher" (Lower off for the lowest), "Delete"; a
    hidden one's tick now reads "<name>: hidden" (it read "shown" in both
    states);
  - Kuban's own place on the globe is not exact: OSM shows no railway
    under that station's tracks in the 700 m view (a route is placed by
    its builders by hand; the overlays follow MSTS's map as the route
    has it, and pins are the way to line an image up with the route).

**Marks and lines out of .gpx and .kml (2026-12-27).** A track recorded on
the ground, or drawn in a map program, as a layer of its own: kilometre
posts, signals, the tracks' lines where the satellite pictures and OSM are
out of date.
- **Files:** a third `kind` of `Overlays/<name>.overlay.json5`, `marks`:
  `file` (`Overlays/<name>.gpx`, `.kml` or `.kmz`, the layer's own copy),
  `colour` (`"#rrggbb"`, what has no colour in the file), `own_colours`
  (true: the file's colours are kept; false: one colour for all of it),
  and `shown`, `opacity`, `order` as the others have. The file added is
  copied into the folder and never changed.
- **What is read** (`formats/geo_marks.*`, with a small XML reader of its
  own):
  - GPX 1.0 and 1.1: `wpt`, `rte`, `trk`; a track's segments stay apart;
    a colour from Garmin's `DisplayColor`;
  - KML 2.x: `Placemark` with Point, LineString, LinearRing, Polygon (its
    outlines), MultiGeometry, `gx:Track`; the names of Folder and Document;
    the line's and the icon's colour from Style and StyleMap of the same
    file; a `.kmz`: its first `.kml`;
  - UTF-8, UTF-16, windows-1251.
- **What is not:** nothing is loaded from the network: NetworkLink, the
  icons' addresses, GroundOverlay are counted, and the window says so in
  one line. DOCTYPE is passed over, its entities are not expanded. At most
  64 MB, a million points, 100 elements in one another. A file that does
  not read is refused with the reason and the line. Points with wrong
  coordinates are left out and counted.
- **In the picture:** the lines lie on the ground, a little above it, with
  a point every 8 m near the camera and every 32 m farther, up to 10 km;
  where there is no ground, at height zero. They are drawn over the frame
  after the tone curve (`viewer/src/editor_map_lines.*`): two to six pixels
  wide with a thin dark rim, faint behind a hill or a train. The marks are
  pins with their names; far ones are dots without a name. No name lies on
  another: the nearer one stays. The ground's edits move them.
- **Speed:** the file is read and placed on a thread of its own; only the
  terrain tiles round the camera are laid on the ground, 1.5 ms a frame at
  most, and nothing is worked out again while nothing changes.
- **The place** is the project's own (`formats/route_geo.*`, stage 7): tied
  to another point of the globe, the marks go there too. A project with no
  place yet is offered "Tie it by the file's middle": its start tile goes
  there, one step of the undo.
- **The window:** "Add marks and lines (.gpx, .kml)" opens the system's
  dialog (several files at once). A layer says how many marks and lines
  it has and what was left out; its colour, "The file's own colours",
  "Show it" (the camera over the file's middle), "The list" with a search
  by names, folders and descriptions: a click takes the camera there. A
  layer farther than 10 km from the project's ground says how far it is.
  The same marks and lines are on the map of the geodata window.
- **Undo:** adding, removing and changing any overlay, a picture's too, is
  a step of the undo. A layer of marks is removed with its copy of the
  file; the undo brings both back.
- **MCP:** `terrain_overlay`: `add` with `kind` marks and `file`; `marks`
  (the marks and lines with their places; `query`, `limit`); `show` (the
  Edit camera over one, by `index` and `line`, or over the file's middle);
  `list` gives `metres_from_route` for a far one.
- **Left out on purpose:** the track is not pulled to the lines, and no
  signals or posts are made of the marks.
- Tests: `geo_marks` (both formats, folders, colours, gaps, entities,
  CDATA, encodings, broken files with their lines, depth, DOCTYPE),
  `editor_marks` (a known latitude and longitude on its tile and metres by
  both kinds of tie; the lines cut at the tiles' edges; names never over
  one another; the layer added, undone, done again, read again, changed,
  removed, placed anew; the lines on the ground and without it; 60 000
  points and 5000 marks; the window with a mouse; MCP; the built route
  without the layer).

### 3.5 The converter: terrain into openRTS's own

- Heights are resampled by MSTS's rule of triangles.
- Patches → the patch layer.
- Water patches (bits 0xC0) → the water's mask and heights.
- `_f.raw` → holes, once its hole bit is confirmed on the installed
  routes. `_f.raw` is not read now.
- **Accepted when** the captures are close to the original's and the
  ground under objects is within 1 cm.

**Built (2026-12-11 with 3.2's CDLOD, finished 2026-12-18):**
- Heights by MSTS's triangles, the patches as the patch layer, water
  patches as water cells with the corners' heights: built with the
  CDLOD renderer (3.2, `assets::terrain_tile_from_msts`,
  `openrts-route-convert --native-terrain`). Captures then: Kuban and
  Malohitovka against their MSTS originals, mean difference 0.12–0.18
  of 255.
- **`_f.raw` read** (2026-12-18): `formats::TerrainTile::flags`, the file
  a tile names by `terrain_samples_fbuffer` (token 145; a tile naming
  none has none), a byte per quad at its north-west sample. On the
  installed routes 12 tiles name one and the only bit set is 0x04: 29
  quads round Kievskij hod's depot along its track (its pits), 7 at
  Lviv's tunnel mouth, exactly where the hill stands up to 10 m over the
  rails at 797.2 m, the rest a few scattered ones (Lviv, Pavlovsk,
  Uspensk). So 0x04 is the hole bit: a hidden quad becomes 4 x 4 hole
  cells of the own tile (other bits ignored). The editor's first touch
  of an MSTS tile (3.3) and a route's MSTS tiles drawn through CDLOD
  beside own ones carry the holes too.
- **The holes on routes left MSTS's** (the user, 2026-12-18): MSTS's own
  drawing (`TerrainRenderer` on MSTS tiles) leaves a hidden quad's two
  triangles out (degenerate, so the patches' counts stay), at every
  distance (MSTS's tiles have no coarser levels), and `HeightField` on
  MSTS tiles has no ground there, as on own tiles; the conversion takes
  the heights round a hole by `HeightField::surface`, which ignores
  holes. Where the tunnel's model or another one is missing the hole
  stays as the route's data has it.
- **What covers a hole** (`assets/terrain_holes.*`): a tile's hidden
  quads in holes (8-connected), and for each the models within 40 m of
  it (statics and collision objects that may cover it, the track too
  when missing: a tunnel's tube). A hole nothing the game has covers, or
  with a model missing near it, gets a line in the log once a run when
  its tile is first drawn: "terrain: tile %d %d: a hole of %zu quads at
  x, z: models near it are missing: <files>", or "... that no model
  covers". On the installed routes: 10 tiles with 67 hidden quads; 17
  holes told, Lviv's tunnel mouth with its six missing models (the
  portal, the tunnel's end and tube from a route not installed), the
  rest single quads (Uspensk, Lviv) with nothing near them.
- **The holes the same before and after the conversion**
  (`terrain_tile`, `openrts.content.terrain_tile`): hidden quads inside
  a tile, on each edge, in each corner and a cluster of five: MSTS's
  mesh as the game draws it (each quad's two triangles drawn or not),
  the own tile's 4 × 4 cells, CDLOD's rule as its shader has it (a
  fragment's place in the tile, the same at every level, so in each
  CDLOD level and in its depth passes), and both samplers, at each quad
  and at points a centimetre inside each edge and corner round a hole:
  no difference; the own samples round a hole on MSTS's ground within
  1 cm. The same on every installed tile with hidden quads (MSTS's
  sampler not compared past a route's edge, where it has no
  neighbour). Lviv's tunnel mouth on the plain route, captured as
  before: now as the converted one (mean difference 0.054 of 255), the
  hill no longer drawn over the mouth.
- A fix found on the way: a tile without a neighbour east or south took
  its last 8 m column and row of 2 m samples from the nearest MSTS
  sample (18.6 cm off under one object on Kievskij hod's slope); they
  are now on the tile's own triangles, its last column and row carried
  on.
- **The ground under objects, every installed route**
  (`openrts.content.terrain_tile`): the 2496 MSTS tiles under world
  tiles made own as the converter does, the MSTS ground and the own
  ground under each of 811,090 objects within 8.4 mm (Novokuznetsk, one
  of 3 tiles spanning more than 655 m, so stepped a little over 1 cm);
  6 objects stand over holes. About 25 s on 16 threads.
- The editor: "File → Convert an RTS route..." has "The terrain made
  openRTS's own too (2 m tiles with MSTS's holes, water and patches;
  takes more disk)", off by default; MCP `route_convert` takes
  `native_terrain`. The log says how many terrain tiles were made own and
  which were left MSTS's.
- Checked live: Lviv converted with its terrain (832 tiles, 324 MB of
  sources: hills keep less than Kuban's flat ones), built, captured
  against the original, DLSS and TAA off: over its hills mean
  difference 0.045 of 255, 0.03 % of pixels over 8; at the tunnel mouth
  the hidden quads open (the original draws the hill over them; the
  tunnel's own shapes come from a route not installed here, so the cut
  shows the hill's inside).
- Tests: `terrain_tile` (hidden quads by bit 0x04 only, their 4 x 4
  cells holes, the south-east corner's quad, no ground over them, none
  without flags; the holes' geometry as above; what covers a hole: a
  portal there, one missing named, a missing tube told, nothing near),
  `openrts.content.terrain_tile` (every installed route as above; the
  flags' only bit 0x04; Lviv's 7 hidden quads, the hill over the track
  and the mouth open in MSTS's tile and the own one; every tile with
  holes compared, the uncovered ones listed).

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
  `math`, run in the `script` module's sandbox under a budget of
  operations (the same on every computer, `scripting.md`, "Budgets"). An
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
- Ctrl turns it off while held (as the gizmo's snapping; Alt is the
  view's turn in this editor).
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

**Built 2026-12-18, part 1 (the model and the converter's track
scene):**
- **`track/`** (`openrts_track`): `geometry.*` (a pose in plan, the
  elements straight, arc and clothoid with the skew of RTS's sections,
  a point along one: clothoids by Gauss-Legendre in steps of at most
  2 m; the adaptive Simpson's integration of a heading for the checks
  and the generator later), `alignment.*` (an IP chain into elements:
  at each IP the arc between its two clothoids, the tangents' lengths
  solved so the legs meet the IPs; a vertical profile of parabolic
  vertical curves; cant run out along the transitions; issues: too few
  points, two on one place, a corner too sharp for its radius, a turn
  back, transitions longer than the curve allows, curves overlapping
  on a leg), `components.*` (`TrackPiece`, `TrackAlignment`, joints;
  registered with the world's components, Russian labels),
  `piece.*` (`.trackpiece.json5`: connectors, paths, main route,
  clearance, model and the blades' frames; made from a tsection.dat
  shape), `model.*` (connectors and points of a placed piece or
  alignment in the route's metres), `convert.*` (the TDB and the world
  files into the track scene).
- **The model as written above**, with these settled: a connector's
  heading points out of the piece; a joint is (ObjectRef, connector
  number) on both sides; route metres (tile × 2048 + local) in the
  scene; a library piece made from a tsection.dat shape keeps the shape
  number, its connectors merged within 1 cm and 1°; curves overlapping
  by 1 mm or less pass (the TDB's own rounding).
- **The converter's track scene:** `openrts-route-convert` and "File →
  Convert an RTS route..." write `Scenes/track.scene.json5` beside the
  tiles' scenes: each TrackObj the TDB runs over becomes a `TrackPiece`
  (its model, `MstsLink` and tsection shape kept) when the TDB's
  sections lie on it (both run ends within 0.5 m of its connectors);
  Dyntrack, and runs whose object is missing, of an unknown shape or
  elsewhere, become `TrackAlignment`s (an IP per arc part of at most
  90°, the profile from the sections' heights by RTS's chord rule);
  junctions become pieces; joints from consecutive runs and the TDB's
  pins, only where the ends meet within 0.5 m and the connector is not
  taken. The world tiles keep their objects for now: the game still
  runs on the TDB; the track scene is what the next parts edit and
  build. The log and the report give the counts and what was left out.
- **The installed routes** (`openrts.content.track_scene`, 11 s): every
  TDB section run against its piece or alignment: pieces' ends within
  0.5 mm median (99 % within 4.4 cm, the worst 0.42 m: a few placed off
  their TDB in the routes), alignments within 1.2 cm at most (Lviv's
  missing switches); Kuban 3616 pieces, 5439 joints, 173 free ends for
  its 174 end nodes; Lviv 21 750 pieces, 178 alignments (258 runs with
  their objects missing), 30 490 joints. Kuban's project with its track
  scene builds (7106 files, none failed).
- Tests: `track_model` (clothoids against the integration within 1 µm;
  an alignment of two curves: joints continuous, legs, radii,
  transitions, total turn, cant run-out; its issues; a profile's
  vertical curve; a turnout piece from a synthetic tsection shape, its
  file round trip and a rotated placement; the scene file and built
  round trip; Russian labels), `openrts.content.track_scene` (above).

**Built 2026-12-18, part 2 (drawing and the magnet):**
- **The track scene in the live world:** `World` knows a third kind of
  scene, `Scenes/track.scene.json5` (in the route's metres as the
  route's scene, listed after it as "The track scene"). Its own objects,
  those without an `MstsLink`, go into the game's live tiles while the
  editor runs: a piece as a `track` placement of its model, an alignment
  as a dynamic track placed unturned at its start, its curve sampled
  every metre and at each element's ends (`TrackCurve`: place, heading,
  grade and the cant as a roll, the outer rail up). Each gets a UiD of
  its own in its tile (from 0x40000000 up, far above any world file's),
  so a click picks it back and the chosen object's frame is drawn; undo,
  redo, deleting and saving work as for the tiles' objects. Deleting
  track frees its neighbours' joints; a duplicate is joined to nothing.
  The converted objects (with `MstsLink`) stay fixed and are not placed
  from this scene: the tiles' objects still show them till part 6
  builds the track of this scene (part 6 did: all of them are placed
  from it now).
- **Drawing:** `bend_dynamic_track` is widened to a sampled curve
  (`bend_track_curve`): the piece of track bent along any alignment, its
  clothoids, grades and the roll of its cant, cut every `subdivision`
  metres as before. Each stretch is its own model, made again when its
  curve changes.
- **`track/`** grows: `network.*` (an object's connectors in the route,
  the scene's, a joint set and parted on both sides, a joint's gap,
  kink and grade difference, within 1 mm and 0.01°), `magnet.*` (a piece
  landed on a free connector: its connector exactly on it, facing it, on
  its grade; turned round when it faces the wrong way; of a turnout's
  connectors the one that moves it least; a point's nearest free end;
  the reach is 1.5 m or 12 pixels, whichever is larger, the angle 15°),
  `drawing.*` (an alignment through clicked points from a connector,
  along it, and into one, a corner added on its line; corners' radii
  made smaller where the legs are short; the heights from the ends,
  their grades kept near them, vertical curves where the grade changes;
  its curve for the game).
- **The Track tool** (Y, `editor/src/track_tools.*`), with its window
  "Track laying":
  - Pieces: tsection.dat's shapes (the route's and GLOBAL's: 12 053 on
    Kuban) in a list with a filter; a click lays the chosen one, the
    magnet landing it on a free end near the cursor; [ and ] turn a free
    piece by 15° (Shift: 1°). The preview shows its paths (yellow free,
    green landed), its connectors and each one's joint with a free end
    near it: green within 1 mm and 0.01°, red past them, with the gap
    and the kink.
  - Drawing: a click starts on a free end (the magnet) or on the ground;
    clicks put the corners; a click on a free end ends there; double
    click or Enter ends at the last point; Backspace or Ctrl+Z takes a
    point back, Ctrl+Y puts it again; Esc drops the drawing. Another tool
    leaves it as it is, for later. The preview draws the alignment as it would
    be with the cursor's point, its corners and legs, red with its
    issues. Radius and transitions are the window's; the vertical curves'
    radius and a grid for the points are under its "More".
  - Ctrl held turns the magnet off. Its settings are kept with the
    editor's.
  - The window's order: the mode, the magnet's switch, what is laid (the
    pieces' list; the drawing's radius, transitions and grade; the
    formulas), the aids and the ground, then "More" folded: what is set
    once (the free piece's heading, the magnet's reach, pixels and angle,
    the mirror image, the own pieces read again and saved, the vertical
    curves' radius, the points' grid); "Problems" and "Track map" are the
    last row.
  - Laid and drawn track joins every free connector its own ends meet
    (within 1 cm and 0.5°).
- **Not yet:** the magnet's other targets (intersection points, cutting
  a track's centre line, the grid as a target), mirroring a turnout,
  `.trackpiece.json5` pieces in the list (part 7 did), moving laid
  track with the gizmo (the Track tool lays and deletes; the gizmo
  leaves the track scene alone), and the game outside the editor drawing
  it (part 6).
- **MCP:** `track_library` (the pieces, by a filter), `track_connectors`
  (near a route place, nearest first, free ones or all),
  `track_lay_piece` (a shape onto a connector, its own connector chosen,
  or at a place and heading with the magnet), `track_draw` (an alignment
  through places, from and to connectors); `set_tool` takes `track`,
  `show_window` takes `track`, `objects_tree` and the objects' keys take
  `track: true`, `openrts://editor/scene/track` reads the track scene.
- **Checked on Kuban** (a scratch copy of its converted project): a
  50 m straight laid onto a free end of the depot fan joined to it, an
  alignment drawn on from it with two corners (332 m, no issues), a
  free curved alignment of three corners in the field east of the
  station (458 m) drawn as a smooth bent track; the scene's 3616 pieces'
  and their alignments' connectors made in well under a second.
- Tests: `track_model` grows (the magnet: landing exactly on a free end
  and on its grade, turning round, an angle and a distance past the
  reach not taken, pixels widening the reach, the magnet off, a
  turnout's toe or diverging heel by the least move; joints set and
  parted both ways; drawing: from a connector through points into
  another within 1 µm and along both, the grades kept, a tight corner's
  radius made smaller; its curve on the alignment within 1 mm, 100 mm of
  cant a roll of atan(0.1 / 1.5), its hash), `dynamic_track` (a piece
  bent along a sampled quarter circle on a grade with a roll: every
  vertex on it), `editor_track` (new: a project's World and the Track
  tools: pieces laid and landed, a turnout turned round, an alignment
  from its diverging heel and a loop closed between two connectors, the
  live placements and picking by UiD, undo and redo with the joints, a
  piece deleted and its neighbours freed, converted track fixed and not
  placed, the four MCP tools, saved and read again).

**Built 2026-12-18, part 3 (the section generator, `TrackFormula`):**
- **The component** `TrackFormula` (in `components.*`, Russian labels):
  the length; the curvature `k(s)` or, with "given as a radius", `R(s)`
  (0: straight); the cant `h(s)`; the grade `i(s)`, or empty: from the
  grade at its start to the one at its end in a straight line; the
  preset that filled it in; its two joints. It starts at the object's
  origin along its +z; the Transform places and turns it.
- **Signs:** the formulas are written as railway design writes them,
  **left positive** (a left curve's curvature and radius are positive).
  The rest of the track (the elements, the alignments, the connectors)
  keeps MSTS's right positive; the generator turns the sign round, so
  the window and the plots show the formula's sign and the model the
  track's. The cant is the outer rail's rise, on the side the curve turns
  to; where the stretch runs straight, on its sharpest curve's side.
- **The formulas** (`track/src/formula.cpp`): each one is read by Luau's
  parser first (an error comes with its column in the formula; a name
  other than `s`, `L` and `math` is an error at its column; more than
  one value, or another line, too), then compiled and run in the
  `script` module's sandbox, each value under a budget of 1 million
  operations (a formula that never ends is stopped) and the whole
  stretch under 50 million: counted, not timed, so a stretch that is
  built on one computer is built on every one. Real time is only the
  watchdog (2 s a value, 10 s a stretch).
  A value that is not a number or not finite (1/0), a radius under 1 m,
  a cant past 1000 mm or a grade past 1000 ‰ is an error at the `s`
  where it came.
- **The geometry:** steps of at most 0.5 m; each one's curvature and
  grade checked against Simpson's rule on its halves and halved till the
  heading is within 1e-10 rad and the height within 1e-8 m a step, or
  the step is a quarter of a millimetre (a jump of curvature: it is
  kept there, the samples break at it). Between a step's three values
  the curvature, grade and cant are parabolas: the heading and height
  their exact integrals, the plan by Gauss-Legendre's five points. The
  clothoid preset lies within a micrometre of the geometry's clothoid,
  a jump from a straight onto an arc within a millimetre of the circle.
  A curve that waves wildly (more than 400 000 steps) is refused.
  Shapes are cached by their fields: equal stretches share one.
- **Presets** (filled in from the radius, the transitions' length, the
  cant, the length, left or right): a straight, an arc, a clothoid
  (curvature linear in `s`, the cant with it), Bloss's transition
  (3t² − 2t³), the sine transition (t − sin 2πt / 2π), a whole curve of
  transition, arc and transition (`if … then … elseif … else …`), and
  the cant run out in a straight line or along an S. They stay
  formulas: changing `L` stretches them.
- **"To alignment":** where the curvature is straights, arcs and
  clothoids from straight to arc (the runs of a linear curvature found
  step by step, jumps allowed), each curve becomes an intersection point
  where its tangents meet (its radius, transitions in and out, the arc's
  cant), the grade's runs straight grades and vertical curves (radius =
  length / change of grade), a sharp change of grade a point. The
  alignment is checked against the formula every half metre: within a
  millimetre, the cant within 1 mm, no issues; else it is refused with
  why (Bloss's and the sine transitions are not clothoids). The object
  keeps its id and joints.
- **In the world:** a stretch by formulas is drawn as an alignment is (its
  curve every metre and at its breaks, a dynamic track bent along it);
  with a mistake it is not drawn and has no connectors. Its connectors
  are an alignment's (0 start, 1 end); they and the pieces' now carry
  their curvature, so a joint tells its kink and its jump of curvature
  and cant.
- **The Track window's third mode, "Formulas":** the presets (the chosen one's name on its own row, the
  list, its numbers, "Fill the formulas in"); the length, "given as the
  curvature / the radius", the three formulas, each with its mistakes
  under it (a caret under the column, then the field, the column, the
  `s` and the message); with an empty grade formula, the grades at its
  start and end. Then the stretch's length and turn, the plots of `k`,
  `h` and `i` along `s` (each with its range on its own row) and, for a
  chosen stretch, each joint's gap, kink, curvature jump and cant jump
  (green when it fits) and "To alignment".
  - A click in the picture lays a stretch by these formulas: on a free
    end (the magnet) along it, its grade going on there; else at the
    cursor along the heading ([ and ] turn it, as a free piece's). The
    preview draws it as typed and its end's joint with the free end
    nearest it (gap, kink, curvature jump). Its end joins a free end it
    meets. With an empty grade formula, a joined neighbour's grade is
    its grade at that end.
  - A chosen stretch is edited in the window: what is typed goes into it
    while it has no mistake, one step of the undo till the field is let
    go; a mistake leaves it as it was (its last good shape) and is shown
    under the field.
- **MCP:** `track_formula` (lay a stretch from a connector or at a place
  and heading, or edit one by `object`; a preset filled in first, the
  fields given over it; mistakes answered with field, column, `s` and
  message, nothing changed) and `track_formula_to_alignment`.
- **Checked on Kuban** (the scratch project): a whole curve to the left
  (300 m radius, 60 m transitions, 120 mm cant, 400 m) laid in a field
  over MCP turns 64.94° and is drawn bent with its cant; edited into
  Bloss's transition, refused into an alignment, made a whole curve to
  the right again and turned into an alignment 2·10⁻¹² m off; a mistake
  typed into the window shows its caret under column 8.
- **Not yet:** the checks of radius, grade and cant limits and of the
  cant ramp's steepness (part 5's "Issues" list; the joint's jumps are
  shown now), solving a formula to end on a given connector (it ends
  where its formulas take it; the preview shows how far). Luau's rarer
  messages stay English (the common ones are Russian since part 4).
- Tests: `track_model` grows (the clothoid preset against the clothoid,
  within a millimetre: 1 µm in fact; into an alignment within 1 mm; a
  whole curve left, its turn and its alignment with the cant; a jump
  onto an arc against the circle; Bloss's refused; every preset both
  ways; grades from the ends, eased into a vertical curve of 20 km;
  mistakes at their columns: an operator, an unknown name, an unclosed
  bracket, a second value; wild values: 1/(s − 50) caught at 50, 1/0,
  nil, an infinite cant, a radius of half a metre, a script's error at
  `s` = 0, a formula that never ends, a curve waving wildly; the
  connectors and curve in the route; a joint's curvature and cant
  jump), `editor_track` (a stretch laid from a free end and joined, a
  mistake laying nothing, an edit's mistake leaving it as it was, an
  edit and its undo, turned into an alignment with its joint and back,
  the MCP tools, saved and read again joined).

**Built 2026-12-18, part 4 (lines of several tracks, `TrackBundle`):**
- **Part 3's follow-ups:**
  - Luau's common messages are Russian: a value missing ("unexpected
    …"), a bracket not closed (with its column), something expected,
    a number written wrong, arithmetic on nil, a call of what is not a
    function, a comparison, a field of nil, `math`'s argument wrong or
    missing, the operations limit. A message is an English template with
    `%s` and its arguments; the window fills `tr(template)` with them,
    `<eof>` shown as "the formula's end". The rarer ones stay English.
  - The window no longer stops while formulas are worked out: the shape
    is computed in the background (one job at a time; the newest text
    waits for it), the preview keeps the last shape with "Working the
    formulas out…" till the new one comes, and a click lays nothing
    till then. A syntax mistake still shows at once (the parser alone).
    Typed changes go into a chosen stretch when their shape arrives.
  - The integrated formulas (a core) are cached apart from the grades at
    the ends: a stretch whose grade formula is empty shares its core
    with every pair of end grades, the grades' straight line added
    exactly (128 cores, 256 shapes).
  - The stretch's budget's error goes to the formula that took the most
    operations, not to the one running when they ran out, and tells what
    one value of it costs ("this one takes about 4003 a value"): what
    the author is to make simpler.
- **The component** `TrackBundle` (in `components.*`, Russian labels) on
  the axis's object (a `TrackAlignment` or a `TrackFormula`): the axis
  (track 1-4, or the middle between the outer tracks), the tracks (2-4,
  numbered from the left; each its own cant or the axis's, its two
  joints), the spacing points (from chainage; gaps 1-2, 2-3, 3-4; changed
  over a length before the point, by two arcs, a reverse S, or a cosine;
  before the first point its gaps), the crossovers (from chainage,
  between track n and n + 1, the library's shape).
- **The geometry** (`track/src/bundle.cpp`): each track an exact offset
  of the axis, `p = A + o·R`, its heading and curvature from `o`, `o'`
  and `o''` (the S's two arcs: `R = (h² + d²) / 2d` a half), sampled
  every half metre and at the axis's breaks, the changes' ends and the
  crossovers' ends. The length along each track by its own speed. A
  track's sharpest radius was checked against 150 m where it is offset
  from the axis (part 5 checks it against the project's limits); a
  track past its curve's centre is told. Where a
  spacing changes across a jump of the axis's curvature (no transition
  curve), the track kinks: past 0.01° it is told, with the angle.
- **Crossovers:** a library piece whose two straight paths run parallel
  along its z, ends abreast, with a path joining them. It lies on the
  left track at its chainage, along it and on its grade; the gap is held
  at the crossover's own inside it; at its ends a gap not its own is
  told (the joints show it). Its tracks are cut there into runs; it is
  told when it is not in the library, is no such crossover, does not
  fit inside the line, overlaps another on a shared track or lies on a
  curve (its far end more than 1 mm off).
- **Its ends:** each track's start and end are the object's connectors
  (track n: 2n and 2n + 1), so the magnet, the joints and the drawing
  take any of them. Making a line frees the axis's own two joints
  (part 5: they go on with the axis track's ends); a track taken away
  frees its joints.
- **In the world:** each run is drawn as a dynamic track along its
  curve, each crossover by its model, all with UiDs of the line's object
  (a click picks the line).
- **"Split into separate alignments":** each run becomes an alignment
  of arcs (chains of arcs fitted within half a millimetre, ends exactly
  tangent; the grade's straight runs within a millimetre), named "line:
  track n", each crossover a piece; the runs and crossovers joined, the
  outside joints carried over, the line's object removed: one step of
  the undo. It is refused when a run cannot be fitted within 1 mm.
- **The Track window's section "A line of several tracks"** (for a
  chosen alignment or stretch): make a line of n tracks with a gap and
  an axis; then the number of tracks, the axis, the spacing points (the
  gaps, the length and the kind of change, add and remove), each track's
  own cant, the crossovers (chainage, between, the shape from the
  library's crossovers), each track's length and sharpest radius and
  its joints' fit, the issues in red, "Split" and "Take the line off".
  An edit is one step of the undo till the field is let go.
- **MCP:** `track_bundle` (make or edit a line: tracks, axis, spacing
  points, cants, crossovers; or remove it; answers each track's length,
  sharpest radius, cant and runs, the crossovers' places, the issues
  and the connectors) and `track_bundle_split`.
- **Checked on Kuban** (the scratch project): an alignment of 755 m
  with a 300 m curve made a line of three tracks over MCP, the axis in
  the middle, 4.1 m widened to 5.3 m over 80 m on the curve, track 3
  with its own cant: drawn as three bent tracks, radii 274, 299 and
  295 m, no issues; split into three alignments within 0.5 mm. Kuban's
  library has no single crossover whose diagonal joins the tracks: its
  2-track crossovers (`M2tXover*`) have a diagonal path whose ends are
  off the tracks, the `A1tXover*d` shapes are diamonds; both are told
  as "not a crossover". The Russian crossovers come with the user's
  sections (the library, part 7).
- **Not yet:** a crossover made of two library turnouts and a straight
  between (built in part 5); transition curves in the split alignments
  (each run is a chain of arcs within 0.5 mm, enough for now); moving a
  line's crossover with the mouse; the limit of 150 m was provisional
  (part 5's limits replaced it).
- Tests: `track_model` grows (a line of two tracks on a curve with
  transitions: 4.1 m within a millimetre to the change, 5.3 m after it,
  the S halfway at its middle, the inner track's radius 495.9 m; a
  crossover meeting its runs within 1 mm and 0.01°; four connectors and
  their joints; each run split into arcs within a millimetre, no plan
  issues, its end along the run's; crossovers on a wider gap, past the
  end and unknown told; the middle axis; three tracks along a formula;
  five refused; a spacing change over a curvature jump: the kink told,
  no false radius; the Luau messages' templates and arguments; the
  cache sharing a core; the slow formula blamed), `editor_track` (a
  line with a crossover: four ends, four runs and the crossover's model
  in the game, a straight joined to track 2's end, split into four
  alignments and a crossover joined both ways and to the straight within
  1 mm, undone, taken off and back; the MCP tool on a drawn alignment:
  three tracks, six ends, a gap not the crossover's told, five refused,
  crossovers removed and put back; read again with the crossover placed
  once the library is given).

**Built 2026-12-18, part 5 (the checks and the "Problems" list):**
- **Crossovers of two turnouts** (first, as the user asked: the
  installed content has no crossover pieces): a line's crossover is a
  crossover piece or a library turnout (two paths from one toe, one
  straight, the diverging one aside within 45°). Two turnouts and the
  straight between their diverging ends: a right-hand one leaves the
  left track forward at the chainage, a left-hand one the right track;
  the second lies turned round on the other track. Its length is
  2·along + (gap − 2·|side|) / tan|angle| on the plan (a grade's cosine
  taken into account); a gap narrower than the two turnouts' 2·|side| is
  told. The straight is a run of its own (`links()`), drawn and split
  as the tracks' runs; the Track window lists the library's crossovers,
  then its turnouts with their least spacing, a filter by file name. A
  single piece that is neither is still told as "not a crossover nor a
  turnout".
- **A new line's axis joints:** with track n as the axis its old joints
  go on with track n's ends (connectors 2n and 2n + 1), the neighbours'
  joints renumbered; with the middle they are made free as before.
- **The limits** (`project.json5`'s `track_limits`, written only when
  changed; `project::TrackLimits`, the checks' `track::TrackLimits`):
  the least radius of main tracks 300 m (a railwayman among the testers:
  from 300 m in the mountains up to 2000 m on a high-speed line; the
  setting says so under its field) and of station tracks 200 m (our
  assumption: the testers did not remember; change it as the route
  needs). The rest are our assumptions (the testers said it needs a
  look into design norms): the steepest grade 30 ‰ on main tracks and
  1.5 ‰ on station ones (2.5 ‰ in hard conditions, the hint says), cant
  150 mm, its run-out 1 mm a metre usually and 3 at most (told past 3),
  a transition curve wherever a curve under 3000 m meets a straight.
  Under a limit is a warning, never an error.
  The line's own 150 m stub of part 4 is gone.
- **A track's use** (`use`: a main track or a station track, the main by
  default): on pieces, alignments, stretches by formulas and each track
  of a line, in the Inspector ("Назначение").
- **The checks** (`track/check.hpp`, `check_track`): errors are
  - joints over 1 mm or 0.01°, joined one way only, or to an object or
    connector that is not there; between two objects converted from
    MSTS (`MstsLink`) only a gap over 0.2 m (a break in the track);
  - two objects' centre lines crossing within a metre of height with no
    diamond (a diamond is one piece whose own paths cross; ends that
    meet at a connector do not count);
  - the objects' own: an alignment's plan issues, a stretch's formula
    mistakes, a line's issues, a piece not in the library;
  and warnings are
  - two converted objects' joints apart up to 0.2 m: "the MSTS sections'
    imprecision";
  - a jump of curvature as from a straight onto a curve under 3000 m
    with no transition curve, at a joint (not at a turnout's or a
    crossover's heel, built so) or inside an alignment, a stretch or a
    line's track; a jump of cant over 1 mm;
  - past the limits: radius (single-path pieces, curves sampled every
    metre and either side of their breaks, a line's tracks and
    crossovers named "track n" or "crossover n"; a turnout's, a
    crossover's or a diamond's own curves are its design and are left
    out), grade by the use, cant, its run-out;
  - free ends, and two free ends within half a metre not joined (once
    as a pair);
  - the converter's notes: where an RTS route's TDB sections were made
    an alignment (the object missing, its shape not in tsection.dat, or
    its paths more than 0.5 m off the sections: `TrackConversionNote`
    on the alignment, written by the converter);
  - the terrain's holes no model covers (part 1's `_f.raw` holes, an
    own tile's hole cells too), looked for in the background over the
    route's files (`assets::uncovered_holes`), with their area and the
    models missing near them.
- **The "Problems" window** (Track: the window's button, the Track menu
  and `show_window` "problems"; docked beside the Log): "Check again",
  "Check again after each change" (the track settled for 0.4 s), the
  counts of errors and warnings and the time taken, the holes' search,
  the limits with their hints and "The defaults", a tick for each kind
  with its count (all on but "Past the limits": railwaymen among the
  testers found the radius hints needless, so it is off till ticked,
  and the tick is kept in the project, `track_limits.listed`), and the
  list: severity, kind and text in Russian, one
  line each, scrolling sideways. A click on a line chooses its objects
  and takes the camera there (60 m off, 35° down, along the camera's
  heading).
- **MCP:** `track_check` (the list by kinds, offset and limit, each with
  its severity, objects and place; `go_to` an index; `holes_again`) and
  `track_limits` (set and written; `defaults`; `listed`, the tick).
- **Checked on Kuban** (the scratch project): 3616 track objects
  (11051 connectors) checked in about 50 ms (150 ms the first time):
  1284 joints apart (the converted MSTS sections, 1 to 195 mm, half of
  them over 10 mm; 31 bent over 0.01°: all within 0.2 m, so warnings of
  the sections' imprecision), 293 jumps of curvature at
  joints, 226 radii under 300 m, 173 free ends, no holes. A line of two
  tracks 5.3 m apart on a 250 m curve with no transitions, with two
  crossovers of Kuban's turnouts (`A1tPnt5dRgt` at 20 m, `A1tPnt5dLft`
  at 230 m, a 3.61 m straight in each), laid over MCP: no line issues;
  the list told each track's two jumps, its radius (250.0 and 244.7 m)
  and the four free ends; split into twelve parts within 0.5 mm, the
  same and no joint apart. The limits set to 2000 m over MCP: 329 radii
  told; the defaults back, `track_limits` gone from `project.json5`.
  `go_to` took the camera to the place and chose its two objects.
- **Not yet:** paths and items that refer to removed track (part 6, when
  converted track can be removed); two tracks lying on top of each other
  along a stretch (collinear lines are not crossings); the checks run on
  the editor's thread (fast enough on Kuban's track); a converted
  route's own tile holes once a project's tiles are made its own are
  read from the built route, not from Terrain/ before a build.
- Tests: `track_model` grows (each kind where it is and none where the
  track is right: a 100 m curve under 300 m and its two jumps, a
  straight across it, two free ends 0.2 m apart told once, a joint one
  way, a turnout's heel not told, a station track's 5 ‰, a cant run out
  at 7.5 mm a metre, the converter's note, an unknown piece, 26 free
  ends and nothing more; converted pieces 5 mm apart a warning of the
  MSTS sections, 0.3 m apart an error; by kind; the limits eased; a
  turnout's curve
  not held to the radius; a line's station track named "track 2", its
  jumps told once each; the line of two-turnout crossovers on 10 ‰:
  its four free ends only; turnout crossovers: a straight of the
  computed length, six runs, twelve ends within 1 mm and 0.01°, a gap
  too narrow told), `editor_track` (two turnout crossovers in a line
  split into ten parts all joined within 1 mm; a new line on track 2
  carrying the axis's joint; the Problems checked, the limits written
  to `project.json5` and read back, the defaults left out of it,
  `track_check` going to a free end, no holes without the route's
  files), `project_build` (the limits read back, an unknown one told),
  `content.terrain_tile` (each installed route's uncovered holes the
  same through `uncovered_holes`, each with its ground's height).

**Built 2026-12-18, part 6 (building the track into the route):**
- **The built route's track is the track scene's.** Instead of a
  `track.orc` container the build writes the route's track in MSTS's
  own form: `<route>.tdb` (the original's name on a converted route,
  `<id>.tdb` on a new one; UTF-16 with its SIMISA line) and the route's
  `tsection.dat` (Content's, with the track's own sections after it).
  So every reader works unchanged: TrackNetwork, the traveller, the
  signals, `.pat`, path-check, signal-check, track-check, the server.
  Content's own `.tdb` and `tsection.dat` are then the build's input
  (the original's numbers and items), not carried as they are. The
  track scene's own `.orc` (`Scenes/track.scene.json5.orc`) keeps the
  exact geometry for drawing.
- **`track/build.*`** (`track::build_track`): the track objects as
  units (pieces by their tsection.dat paths, alignments, formulas,
  lines' runs and crossovers), joined through the scene's joints (a
  line's own runs by their ends, within 2 cm); a junction where two or
  more paths touch a connector; chains between junctions and ends (a
  closed ring with neither is told and left out; two junctions joined
  toe to toe each end there). Laid: a piece by its shape's sections
  (laid backwards, by their mirror in the library, else its own);
  alignments and formulas exactly where they are straights and arcs,
  clothoids fitted by biarcs within 0.5 mm, heights by RTS's rule of a
  grade per section within 5 mm; its own sections numbered after the
  library's last. Arc fitting, `SectionTable` and the tile places moved
  out of the ZDS converter into `track/sections.*`, which the converter
  now uses.
- **Numbers kept** (`Scenes/track_ids.json5`, written by the build when
  they change, not part of the build's key): each node is known by its
  ends (the object and connector, a line's track or crossover, a
  piece's path), a vector by its first and last run, an end by its
  chain. A known key keeps its number; a converted route's nodes not in
  the file are matched to its TDB's by the world object, the run's
  direction and the distance of its start, middle and end; junctions by
  their MSTS UiD. New numbers come after all the old ones. An unmoved
  converted node (each section's start within 0.2 m, heading within
  0.01 rad) keeps its TDB's sections as they were, and its junctions'
  UiDs and `TrJunctionNode` fields. So on Kuban the built database is
  the TDB, byte for byte in text, and the raw `.pat`, `.act` and
  `.rtsdb` stay right.
- **Track items** come from the original TDB: kept on their node when its
  number and length (within 1 cm) are the same; otherwise put again on
  the track nearest their old place (within 1 m aside, 2.5 m ahead; a
  signal turned with its track), told as "put again"; none near: told
  as "lost", kept in the table but on no node. New items come with stage
  5.
- **Tile scenes:** a tile's TrackObj and Dyntrack that the original TDB
  refers to are left out of the built tile (the track scene's object
  stands for it); `RouteContent` adds the built track scene's
  placements (`track::TrackPlacer`, `track/placements.*`: a converted
  piece keeps its world file's UiD, laid track gets one from
  0x40000000) to every tile it reads, the tiles' own copies of them left
  out, and lists the tiles only track is in.
- **The editor:** the World places every track object (converted or
  laid) through the same placer; the first placing is compared with the
  built route's, so a tile goes live only when its track differs. The
  converted objects are edited as laid track (the lock is lifted); a
  tile scene's copy of one says that the track scene's object stands for
  it. A copy of a converted object loses its world file's link and the
  converter's note. A click picks converted track back by its world
  UiD; a new object in that tile gets another one.
- **The session:** Play drives the track network the route was opened
  with. When the track scene changed, the toolbar shows "Update
  the track" (Play drives the one loaded till then): a click saves,
  builds and opens the route again (the editor starts again on it, the
  camera where it was on that route, its
  windows kept). Building the network again inside a running session is
  left (every track view holds the network).
- **Problems:** a new kind "The build's notes" (warnings): the track
  built as the build would (about 50 to 120 ms on Kuban) and its notes:
  pieces whose definition is not known, rings, junctions toe to toe,
  track items put again or lost. The window says the numbers (nodes, new
  numbers, items kept, put again, lost); `track_check` answers them as
  `build`.
- **Checked on Kuban** (the scratch project, the route built into a
  scratch root): 919 vector nodes, 555 junctions, 173 ends; all 1647
  numbers kept, 919 nodes with the TDB's own sections, 3518 items kept;
  the database's text equal to the TDB's. track-check, signal-check
  `--run` and path-check (a VL10 path, 300 s) print the same as on the
  converted route before. In the editor: a converted straight lifted
  3 m over MCP was drawn there and not at its old place too; the
  Problems told its two joints apart, the build 918 nodes kept as they
  were.
- **Not yet:** paths (`.pat`) that refer to removed track are not
  checked; building the network again inside a session; signals and
  other items of the track scene's own (stage 5).
- Tests: `track_build` (an own network: an alignment with transitions on
  10 ‰, a turnout, a straight, one laid backwards, a diverging alignment:
  three vector nodes, a junction, three ends; fitted within 0.5 mm,
  sections and the junction joined within 1 mm, heights within 5 mm;
  TrackNetwork with no issues; the traveller along both branches with no
  gap over 1 mm; built again the same; the numbers read back; a branch
  made longer keeps its number; a piece apart gets three new ones;
  items kept, put again, lost), `content.track_scene` (every installed
  route's converted track scene built against its TDB: Kuban's numbers,
  items and text the same, built again the same; set
  `OPENRTS_TRACK_BUILD_DEBUG=<route>` to build one route and list what
  did not match), `project_build` (a track scene built into
  `<id>.tdb` and `tsection.dat`, its numbers kept in
  `track_ids.json5`, built again the same, a longer alignment keeping
  its numbers), `editor_track` (a converted piece edited, placed with
  its world UiD, picked back by it; its copy without the link).

**Built 2026-12-18, part 7 (the library and the "Track map"):**
- **Own pieces** (`track/library.*`): a piece of the project's own is a
  `.trackpiece.json5` file anywhere in Content (the piece's format of
  part 1: its name, model, connectors, paths by sections or elements,
  main route); its path in Content is its name in the built route too.
  A track object names it by `TrackPiece.piece`; `msts_shape` stays for
  tsection.dat's shapes. When both are given the file wins, and a file
  not found falls back to the shape. A piece with no model is drawn as
  its paths (a curve each, like an alignment), so a turnout whose model
  is not made yet can be laid and driven. This is where the Russian
  turnouts (Р65 1/9, 1/11, 1/18, 1/22, crossovers) go: their geometry
  and models come from the user; the repository has none.
- **The build:** an own piece becomes a TrackShape of the route's own
  `tsection.dat`, numbered after the library's last shape (in the order
  of their files' paths), its paths laid by the sections of the
  SectionTable; its junctions name that shape, so TrackNetwork, the
  turnout speeds and the electronic map read it as any other. The
  game's `RouteContent` reads own pieces from the built route through
  the VFS. The build also answers where each object lies on the
  network (`BuiltTrack::spans`: a node, the distance along it, the
  object).
- **The Track tool's library** lists the project's own pieces first
  ("Own: name (file)", how many connectors and paths, "no model" for
  one drawn as its paths), then tsection.dat's shapes. "Save the shape
  as an own piece" writes the chosen shape to Content/Track as a file to
  start from (its geometry and model are then edited in the file);
  "Read the own pieces again" reads the files after they changed (the
  track placed again, nothing to save). A file that does not read is
  listed with its error.
- **The "Track map" window** (the Track window's button, the toolbar's
  "Show ..." menu, `show_window` `track_map`): the track scene's network from above, as
  the build makes it, drawn by the Track control's map (`trackmap`):
  the track, junctions, platforms, sidings and station names. Over it:
  the Edit camera (a blue triangle along its heading), the chosen track
  objects (yellow), the problems the Problems window lists (red rings
  errors, yellow warnings). The wheel zooms, a right drag pans; "To the
  camera" and "The whole track" move the view. A click chooses the
  track object there and takes the camera over it (as a click on a
  problem in the Problems list). The map is made again once the track settles after a change
  (0.4 s), while the window is open; the view is kept.
- **One build for both:** the Problems' build notes and the map share
  one build (`editor/src/track_built.*`), made again only when the track
  scene or the library's pieces changed (`World::track_revision`), not
  on every choice in the scene as before.
- **MCP:** `track_library` lists own pieces (`piece`, `name`, `own`),
  `reload` reads them again, `save_shape` saves a shape as one;
  `track_lay_piece` takes `piece` (an own piece's file) instead of
  `shape`; `track_map` answers the build (nodes, junctions, ends, its
  time, the network's issues) and the track object nearest a route place
  (`at`, `reach`), `choose` chooses it and takes the camera there, `open`
  shows the window.
- **Checked on Kuban** (the scratch project, the route built into a
  scratch root): the map's build of 919 nodes, 555 junctions and 173
  ends takes about 50 ms, the network with no issues. A 5° turnout
  (shape 71) saved as an own piece and laid on a free end over MCP:
  921 nodes, 556 junctions, no build notes; `track_map` found it
  within 0.3 m and chose it. Saved and built: the route's tsection.dat
  has it as TrackShape 41006 with its three sections, its junction
  names that shape; opened again, the editor and the map have it.
- **Not yet:** mirroring a piece (done after part 7, below); the
  Russian turnouts' own files (the user's); a piece's model made from its paths; the map's own layers of
  the track scene (signals and items come with stage 5).
- Tests: `track_build` (a shape saved as a piece and read back; the
  piece's key and a new file's name; a file missing falls back to the
  shape; a turnout of its own between straights built as a junction on
  an own TrackShape after the library's, its two paths, TrackNetwork
  with no issues, its spans; the placer draws its two paths),
  `project_build` (an own turnout with no model in Content/Track after an
  alignment: the route's TrackShape 2 after GLOBAL's 1, its junction
  naming it, its file carried; the game's RouteContent draws it as its
  two paths) and `editor_track` (a shape saved over MCP, listed first, laid by its
  file, an unknown file refused; `track_map` finds it where it lies and
  chooses it, nothing far from the track; read again after its file
  went).

**Built 2026-12-18, after part 7 (mirrored pieces, shape numbers kept):**
- **Mirrored pieces:** a flag on the object, `TrackPiece.mirrored`: the
  piece laid as its mirror image across its own z axis (a left turnout
  of a right one), its connectors and paths in the same order
  (`mirror_piece`). There are no twin files; the build makes the
  mirrored shape itself, a TrackShape of the route's own keyed
  "shape N mirrored" or "<file> mirrored". A mirrored piece is drawn
  by its paths (a model's mirror image is not drawn yet: the renderer
  culls back faces in one winding). The Track tool lays one with "Lay as
  the mirror image" (kept in the editor's settings); `track_lay_piece`
  takes `mirrored`.
- **The route's own TrackShapes keep their numbers** from build to
  build in `track_ids.json5` (`shapes` by the piece's key, `next_shape`):
  the converter's TrackObj copies in the tiles' scenes name shapes by
  number, so a number once given stays with its piece and is never
  given to another.
- Tests: `track_build` (a mirrored turnout's heel and heading the other
  way; numbers kept when built again, a new mirrored shape after them,
  saved and read back), `editor_track` (a turnout laid mirrored over
  MCP: its diverging heel to the left).

**Built 2026-12-25 (turnouts thrown by hand):**
- On foot by a turnout (within 5 m) Enter throws it: any in a free run;
  in a scenario and on a server only those thrown by hand, as in RTS,
  the shapes `tsection.dat` marks `ManualJunctionShape` (GLOBAL's
  `...Mnl.s`). The library's list says which are.
- **Any laid turnout made one:** the object's field `TrackPiece.by_hand`
  ("Thrown by hand"; over MCP `object_set`). The build gives it a shape
  of the route's own ("shape N by hand") with `ManualJunctionShape`, its
  model stays the piece's. An own piece's file has the same field,
  `by_hand`, taken with a shape saved as one.
- Tests: `track_build` (by the object's field and by the piece's file:
  the junction's shape says so, the rest of it as it was).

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

**Built 2026-12-18, part 1 (signals on the track: the model, the
converter, the build):**
- **Where the signals go.** The objects on the track live in the track
  scene with the track they stand on (`track/items.hpp`). A converted
  signal keeps its world file's tile and UiD (`MstsLink`) while it stays
  in that tile; its tile's copy stays in the tile's scene (as the
  converted TrackObj do), and the game, the editor and the build show the
  track scene's signal instead (`RouteContent`, `World`). This is the
  key the native signals take over (native-signalling-implementation.md:
  a signal is its world key and its place on the track, node, offset and
  facing); the signal editor and the topology editor (stage 7 there)
  will edit these objects. For now they are RTS's signals: TrItems of
  the TDB, sigcfg/sigscr's logic, SignalSystem as it is.
- **`TrackAttachment`:** the track object (`track`), its path (a
  piece's path; a line's track from the left; an alignment's or a
  formula's 0), the distance along it (a line's: the axis's chainage),
  `reversed` (facing against the path; a signal: the way the trains it
  governs run), the side, `sideways`, `height`, `ahead` and `turn` of
  the object from that place (`track/attach.hpp`: a path as a line, an
  attachment's place, the offsets that keep an object where it stands,
  the nearest place on the track to a point). The Kuban signal looked
  at stands 2.4 m to the right, turned under half a degree: an RTS
  signal model's +z looks the way its trains run.
- **`TrackSignal`:** the SignalSubObj mask, the StaticFlags and
  CollideFlags, the heads: a sub-object, its item's number (none: the
  build gives one), the sigcfg type, TrSignalType's flags and angle,
  the junction links (TrSignalDirs as RTS wrote them), `backward` (a head
  for the trains the other way), `offset` (its item further along the
  path), `kept` (its item stays as the TDB has it, where the converter
  could not put it on the scene's track). The model is the sigcfg
  shape's file (`Model`).
- **The converter** puts each world Signal on the track object and path
  its first head's TDB item lies on (the item's node and offset, the
  object's path whose ends are that run's, the way the run's heading
  goes into it), each other head along the same path; the object's
  place from there its attachment's offsets. The scene then holds the
  signal items (`TrackItemsOwned`, on an object "Track items").
  `openrts-route-convert` and the editor's conversion say how many.
- **The build:** each head a SignalItem where its attachment puts it:
  its node, its offset, its direction by the facing and the way the
  node runs; its RData there. Where it stayed (the same node, within a
  centimetre, the same way) the TDB's item is written as it was. Heads
  of a number an earlier head took share it when both stand at one
  place (RTS's signals may name one item), else the later one gets a
  new number; new numbers come after the table, kept in
  `track_ids.json5` (`items` by the head's key "s <object>/<sub-object>",
  `next_item`) and written into the built scene, so the game's
  placement names them. A kind the scene holds: the TDB's items of it no
  head names (their signal deleted) are left off the track, kept in the
  table; the other kinds are carried as before. A head whose track is
  gone is off the track, a build note ("Problems").
- **Checked on every installed route** (`content.track_scene`): every
  world signal made and placed back from the scene, the heads as many,
  none off the track; on Kuban 1091 signals and 1953 heads, every head
  where the TDB has it (node, offset to the millimetre, way), the built
  database still the TDB itself. On the other routes the few heads off
  their TDB place stand where the track itself is built differently
  (another node's number). The converted Kuban built into a scratch
  root: `openrts-signal-check` finds 1091 signals and 1953 heads (no
  copies), and its run with trains along every path meets the same
  signals in the same aspects as on the RTS route.
- **Not yet (part 2 on):** the editor's own tools, "Check the signals"
  and TrSignalDirs worked out from the track (all built in part 2,
  below); speed posts, kilometre posts, platforms, sidings and level
  crossings as components (still the TDB's items); the track map's
  layer of the scene's signals.
- Tests: `track_build` (signals on an alignment, a piece laid the other
  way and a branch: each item on its node where the attachment puts it,
  facing its trains, its RData there, along its node in order; numbers
  given, kept when built again, shared by a copy at one place, new for
  a copy moved; a head on no track off it with a note; as a converted
  route, an owned kind's item no head names dropped; the nearest place
  and the offsets worked back), `project_build` (a signal on an
  alignment built into a SignalItem on its node, its number kept; the
  game has the track scene's signal naming it, not the tile's copy) and
  `content.track_scene` (above).

**Built 2026-12-18, part 2 (the signals' tools, objects following the
track, the heads' ways):**
- **The Track objects tool (U)** and its window "Track objects:
  signals", docked beside the Inspector, on the open project's built
  route (the Edit tab):
  - the route's signal shapes (sigcfg.dat) with a filter; the side new
    signals stand on (on their trains' right or left; Tab changes it),
    their distance from the track's centre line (2.5 m: the Kuban
    signals' median), the reach the track is looked for in (25 m) and
    the drag's step (1 m);
  - a click on the track places the chosen signal on the cursor's side,
    for the trains that see it on that side, one undo step: its model
    the shape's file, the sub-objects shown those not optional and
    those on by default, a head for each shown signal head with its
    sigcfg type, facing its trains;
  - a click on a signal's mark chooses it, a drag moves it along its
    track in the step's steps (one undo step; Esc puts it back);
  - the chosen object: its attachment in words; "To the other side
    (Tab)"; "Turn round (F)" (it stays where it is and serves the
    trains running the other way); the sub-objects shown (a head comes
    and goes with its sub-object); each head with its item and its way,
    "Choose its way: click the switch's track" and "No way". In this
    tool Tab and F do this for the chosen objects on the track; with
    none chosen Tab changes the side for new signals and F focuses as
    elsewhere.
- **Objects follow their track (`World`).** When a step changes a track
  object, every object attached to it is put where its attachment says
  in the same step (one undo puts both back). An attached object moved
  by hand is attached again where it stands: to its own path while it
  stands beside it (within 10 m), else to the nearest track within that
  reach; it keeps the way it faces, and its offsets are worked out
  again. An attachment edited in its fields moves the object. A copied
  signal's heads lose their items: the build gives the copy its own.
- **The heads' ways (TrSignalDirs from the track).** A head's way
  (`SignalHead::route`, `route_path`) is the switch's track it is for:
  the switch piece and its path. RTS's link names the last switch of
  the way, met facing (into its branch) or trailing (out of it); on
  Kuban 225 of the 520 links name the first facing switch ahead, the
  others a switch farther on or one passed trailing, so a link is not
  "the next switch". The converter gives every linked head its way
  (the branch track next to the link's junction). The build: a head
  left where the TDB has it keeps RTS's link (a head with none gets the
  way's); a new or moved head gets the link worked out: from the head
  its way on (all branches of a facing switch, the trunk of a trailed
  one, up to 10 km), the junction whose branch starts with the way,
  `[1, branch, 0]`. A way not ahead: the links are left as they were,
  a note in "Problems". Answer 1 of the user's: only new and moved
  heads get links worked out; converted ones keep RTS's.
- **Checked on every installed route** (`content.track_scene`): on
  Kuban each of the 520 ways gives back RTS's own link; on the other
  routes a way gives either RTS's link or none ahead on the built track
  (Lviv 198 of 471, Novokuznetsk 21, Chernyshevsk 7, Stepy 7, the test
  route 2), never a different switch. Left in place they keep RTS's
  link; a moved one gets a note. Along the TDB itself fewer of those
  links name a switch not ahead of the head (the converter's count,
  below): Novokuznetsk 21, Chernyshevsk 7, Lviv 2, the test route 2,
  Stepy 1; Lviv's other 196 come from its track built differently from
  its TDB (not looked into yet).
- **"Check the signals"** (in the window, and over MCP): the track built
  as the build would, then the game's SignalSystem over the scene's
  signals (and the tiles' signals while the scene does not hold them),
  in the background: the counts (signals, heads, placed, not on the
  track, types sigcfg.dat does not know, without a script) and the
  heads not placed or not known, a click choosing the signal. On the
  converted Kuban: 1091 signals, 1953 heads, all placed, in 56 ms.
- **MCP:** `track_signal_shapes` (the route's sigcfg shapes and their
  sub-objects), `track_place_signal` (a shape at a route place, the
  nearest track within reach, the side by the place or given),
  `track_object_attach` (an attached object: its attachment's fields,
  `along` to move it, `other_side`, `turn_round`), `track_signal_head`
  (a head's way or none, a sub-object shown or hidden),
  `track_check_signals`.
- **Run in the editor** on the converted Kuban (a scratch project and
  root): a signal placed over MCP stood 2.5 m right of a double-track
  piece's second track, facing its trains; the piece moved 1 m: the
  signal with it, both back with one undo; moved 30 m along, its way set
  on a plain track: "Check the signals" placed all 1954 heads and the
  track check noted the way not ahead.
- **After part 2 (the user's answers):**
  - a head's way is only a switch's branch track (`BuiltTrack::
    switch_ways`: each junction's branch track next to it, by its object
    and path, the track built as the build would); any other track is
    refused, by the tool and over MCP, and the window says why: "Not a
    switch's track: choose a switch's branch". While a way is chosen the
    track under the cursor is drawn green when it is a switch's branch,
    red when not. The build's note stays for heads whose way is lost
    later (the switch removed or moved);
  - the converter counts the heads whose RTS link names a switch not
    ahead of them along the TDB (from the head's item its way on, within
    10 km, as the build looks): `openrts-route-convert` and the editor's
    conversion say "RTS's links not to a switch ahead: N". Those links
    stay as RTS's while their heads are not moved.
- **Not yet:** the heads' ways drawn in the picture (only the window
  shows them); speed posts and kilometre posts (built in part 3,
  below); platforms, sidings and level crossings (built in part 4, below);
  the track map's layer of the scene's signals.
- Tests: `track_build` (ways: a switch met facing, trailed from its
  straight and from its diverging track, each the link `[1, branch,
  0]`; built again over its own database the links kept and checked; a
  kept head with no links given the way's; a way behind the head: links
  kept, a note), `editor_track` (a signal placed by the cursor's side,
  its sub-objects, heads and place; its track moved: it follows in the
  same step, undo and redo; moved by hand: attached again; turned round
  and to the other side; a head's way, a sub-object shown and hidden; a
  copy without items; the MCP tools) and `content.track_scene` (above).

**Built 2026-12-18, part 3 (speed posts and kilometre posts):**
- **`TrackSpeedPost`** (`track/items.hpp`): an RTS speed post on the
  track. What it says by its SpeedpostTrItemData flags: 2 a limit, 2 and
  1 its end, 1 a warning board, neither a kilometre post. Its speed (km/h;
  mph with 0x100), its number (a kilometre post's), its angle as RTS
  wrote it (none: worked out from the way it faces); its items, one on
  each track it is for: the track object, path and distance, the trains
  (0x20 passenger, 0x40 freight, 0x80 all; each item's own, as RTS has
  them), the TDB number, and RTS's values when they are not what the
  post would write; the world Speedpost's `Speed_Digit_Tex`,
  `Speed_Sign_Shape` plates and `Speed_Text_Size`. Its `TrackAttachment`
  is on its first item's track, facing the trains its angle is for.
- **The converter:** each world Speedpost becomes a speed post object of
  the track scene (its `MstsLink` kept, its tile's copy shown as the
  track scene's, as the signals'), each of its TrItemIds an item where
  the TDB has it; an item on a node the scene does not hold is kept as
  the TDB has it. The scene then owns the kind (`TrackItemsOwned`:
  "speed post"). On the installed routes: Chernyshevsk 1715 posts with
  2230 items, DZHD 54/61, Kievskij hod 739/1508, Kuban 304/629, Lviv
  228/461, Malohitovka 65/116, Novokuznetsk 2044/2546, Pavlovsk 483/1001,
  Stepy Priazovya 893/1324, TestRoute 59/78, Uspensk 370/642; none kept
  off the track, none with values of their own (one post's items differ
  only in their trains, which each item keeps).
- **The build:** SpeedPostItems from the scene's posts, each where its
  place on its track is (kept ones where the TDB has them), their numbers
  kept, new ones given from the free numbers; the angle kept while the
  post faces the way it says, else worked out from its attachment (a
  post turned round: for the trains the other way). On every installed
  route each built item has the TDB's number, values and place (0.000 m)
  and the kilometre posts read the same; Kuban's built database is still
  the TDB itself.
- **The game's objects:** a world Speedpost naming its items; a model
  attached to the track with no item (a picket) a static object.
- **Its items move with it:** a post moved along the track (dragged, over
  MCP, moved by hand and attached again) takes its items: those on its
  own path as far from it as they were (on its new path, the other way
  if that runs the other way), those on other tracks as far along theirs
  as the places nearest to it moved (within 50 m); the kept ones stay.
  The World does it once a step, from where the step began.
- **The tool:** the Track objects window's "A click on the track places:
  a signal / a speed post / kilometre posts". A speed post: its model one
  of the track scene's posts' (a new post copies its plates, digits and
  flags), what it says (a speed limit, the limit's end, a warning board,
  a kilometre post), its speed (km/h or mph) or number, the trains (all,
  passenger, freight), and the tracks within so many metres that get an
  item too (0: its own track alone; each track beside it once: a
  double-track piece's other track counts, a switch's paths where they
  run together are one, a track ending short of it is not beside it). The chosen post: the same, each
  change one step; its items listed (track, path, distance, trains,
  number); "Its items made again on these tracks" (the numbers kept on
  the tracks it stays on).
- **The kilometre post generator** (`TrackChainage`,
  `track/chainage.hpp`): an object on the track. Its kilometres at its
  place grow the way it faces; the track covered (10 km); kilometre posts
  every 1000 m, pickets every 100 m (0: none); the posts' model (with a
  template post's plates and digits) and the pickets'; their side and
  distance from the centre line; the tracks within 6 m get the posts'
  items too. From its place along the track (across the joints, through
  switches the straighter way, to where the track ends) a mark at each
  whole step of the pickets' chainage: a kilometre post at each whole
  step of the posts' (a speed post with no limit, its number the
  chainage in kilometres: 1371 at 1371.000 km; or, by the switch "A
  post's number: the chainage at the post / the next kilometre", the
  kilometre that begins there: 1372), a picket's model elsewhere. They are root objects of the track scene with a
  `TrackGenerated` naming the generator, placed by a click as one step;
  made again (the old ones deleted, a post's item numbers kept where the
  same number falls on the same track) with each change of its settings
  in the window, when it is dragged along its track (once the drag ends,
  in the move's undo step, not on the way), turned round or put on the
  other side, or with "Make them again"; "Delete what it made". Both
  models: the track scene's speed post models listed first, any other
  dragged from the Assets window onto the field or typed.
- **MCP:** `track_speed_post_models` (the track scene's speed post
  models, with counts by kind), `track_place_speed_post`,
  `track_speed_post` (what a post says, its trains, its items made again
  on the tracks within `abreast` metres; 2026-12-25 its sign too:
  `digit_texture`, `plates`, `text_size`, for a model no post of the
  scene has yet), `track_chainage` (a generator
  placed or changed, its posts made again; `number`: `at_post` or
  `next_km`; `remove`: deleted).
- **Run in the editor** on Kuban converted again (a scratch project and
  root): the scene's models listed (203 kilometre posts, 99 limits, 2
  ends); a 40 km/h limit placed over MCP by a kilometre post got items on
  both tracks of its double-track piece, the template's flags (0x202) and
  no angle; moved 30 m along, both items with it; a generator from 1600
  km over 3 km made 4 posts (0x100 as Kuban's, numbers 1600–1603), each
  with an item on both tracks. Saved and built: the 629 speed post items
  of the TDB unchanged, 10 new ones (the limit's 642 40 and the posts'
  384 1600–1603, their angles from their facing).
- **Choices made here:** a kilometre post's number is the chainage at it
  in kilometres by default, as the testers (a dispatcher among them)
  say a post is numbered: the one between 1371 and 1372 km carries 1371,
  the kilometre that ends there (the other way is one switch); pickets have no TDB
  items, as in RTS's routes; the generator's posts take their
  template's flags (Kuban's kilometre posts carry 0x180) and the
  window's trains; a generator moved by the gizmo or a typed position
  makes its posts again with "Make them again".
- Tests: `track_build` (a limit with items on two tracks, each its own
  trains; a kilometre post; built where their items are, the angle from
  the facing, the values in RTS's order; built again over its own
  database the same; turned round: the angle the other way; deleted: its
  item dropped; numbers written into the scene; placed as a Speedpost;
  the walk across a turnout the straight way and onto a piece laid
  backwards, to the track's end and back; a generator's marks where
  their chainage puts them, built into SpeedPostItems, the pickets
  static objects), `editor_track` (a limit placed with an item on the
  track abreast, changed into the limit's end for passenger trains,
  moved with its items, undone; a generator's posts and pickets in one
  step, undone and redone, changed, deleted; moved 200 m along, its
  posts made again in the move's step; numbered by the next kilometre;
  the MCP tools) and
  `content.track_scene` (every route's speed posts and kilometre post
  readings as above).
- **Two-sided kilometre posts and numbered pickets** (the testers'
  answer): a kilometre post has two sides, each showing the kilometre
  that ends there for the trains that see it: at the post between 1371
  and 1372 km a train running up the chainage sees 1371 (1372.1 comes
  next), a train the other way 1372 (1371.10 comes next). Pickets the
  same, numbered 1 to 10: at 1371.300 km the trains up the chainage see
  3, the others 4. `TrackSpeedPost` has `front_number` and
  `back_number` (what the trains its attachment faces see, and the
  trains the other way); the game's placement gets the openRTS-only
  `speed_sign_texts`, one per plate: a plate facing the trains running
  the post's way shows the front number, the others the back one (a
  plate's facing from its `Speed_Sign_Shape` turn and the post's
  rotation). The viewer draws them; RTS never sees them (the track
  scene's placements are made at load, no `.w` file is written). The
  generator's posts are two-sided (the chainage at the post and the
  next kilometre); the number switch now sets only the TDB item's
  number (what the game's track monitor reads). Its pickets are
  numbered when their model's plates are known (a speed post model of
  the scene: its plates and digits copied): a speed post with no items
  (no TDB reading, as in RTS) with both sides; any other model stays a
  plain model. The speed post tool: "Two-sided: the trains it faces see
  its number, the others the next kilometre" for a kilometre post (on
  by default), the window saying what each side shows; MCP `two_sided`.
- **Not yet:** the converted routes' kilometre posts stay as RTS draws
  them (one number on all plates).

**Built 2026-12-18, part 4 (platforms, sidings, level crossings):**
- **Components** (`track/items.hpp`): `TrackPlatform` (its name, its
  station, the least wait (180 s), passengers waiting (20), its length
  the way it faces, the TDB numbers of its first and last ends, kept)
  and `TrackSiding` (name, length, the two numbers, kept) on an object
  attached to the track at the first end; the span runs `length` metres
  the way the attachment faces. `TrackLevelCrossing` on a crossing
  model's object: RTS's LevelCr values (`LevelCrParameters`,
  `CrashProbability`, `LevelCrData` flags and tracks, `LevelCrTiming`,
  static and collide flags), its items (one on each track it crosses:
  track, path, distance, TDB number, kept) and its road items (the road
  database's numbers, kept as they are).
- **What the TDB has** (every installed route read): a platform or a
  siding is two items on one track node naming each other; the first
  has flags 0 and the lower number, the last 0xFFFF0000; the first is
  not always nearer the node's start (194 platforms and 251 sidings run
  the other way); both carry RData only. A few ends have no partner (5
  platforms, 9 sidings) or the pair's values differ (3). Level crossing
  items: data flags 6, PData and RData; a world LevelCr names its rail
  items (`TrItemId 0`) and as many road items (`TrItemId 1`); some
  LevelCrItems have no world crossing (Kievskij hod 13, Stepy 2).
- **The converter:** each pair becomes an object ("station: name"; a
  siding its name) attached at its first end, facing its last end, its
  length their distance; ends that are not one pair, or not on the
  scene's track, are kept as the TDB has them. Each world LevelCr
  becomes a crossing object (its `MstsLink`, model and values, its items
  where the TDB has them, attached at its first item on the track; its
  tile's copy shown as the track scene's); a LevelCrItem with no world
  crossing an object with no model (kept when off the track). The scene
  then owns the kinds (`TrackItemsOwned`: "platform", "siding", "level
  crossing"). On the installed routes (platforms / sidings / kept;
  crossings / their items / kept): Chernyshevsk 116/876/0, 190/250/0;
  DZHD 11/23/0, 30/36/0; Kievskij hod 326/586/31, 80/162/11 (lone items
  off the track); Kuban 84/345/0, 31/64/0; Lviv 170/42/0, 64/126/0;
  Malohitovka 11/41/0, 8/12/0; Novokuznetsk 158/872/0, 149/260/0;
  Pavlovsk 155/669/1, 66/129/0; Stepy Priazovya 165/304/1, 23/50/0;
  TestRoute 8/8/0, 2/4/0; Uspensk 86/443/0, 23/31/0.
- **The build:** PlatformItems and SidingItems: the first end at the
  attachment's place, the last `length` metres along its track node the
  way it faces (past the node's end: put at the end, with the note "its
  track node ends N m short of its far end"); their numbers kept, new
  ones given from the free numbers; the first with flags 0, the last
  0xFFFF0000, each naming the other; RData only. LevelCrItems from each
  crossing's items (PData and RData). Kept ones where the TDB has them.
  An item within 0.01 m of where its TDB record was keeps that record's
  place, so Kuban's built database is still the TDB. The numbers are
  written back into the scene. On every installed route each platform,
  siding and crossing item says what the TDB says; on Kuban each is
  where the TDB has it.
- **The game's objects:** a crossing becomes a world LevelCr naming its
  rail items by their built numbers and its road items; one with no
  model is not placed. Platforms and sidings have no world objects (as
  in RTS). Every route's world crossings are placed as their world files
  have them.
- **Their items move with them:** a crossing's as a speed post's (on the
  other tracks as far along as the nearest places moved); a platform's
  or siding's ends are worked out by the build from its attachment.
- **The tool:** "A click on the track places: … a platform / a siding /
  a level crossing" (the choices wrap at the window's edge). Platforms
  and sidings: name, station, length, least wait, passengers; a click
  puts the first end on the track's centre line under the cursor; it
  runs the way the trains that see it on the chosen side run (F turns it
  round). The picture draws every platform (orange) and siding (cyan)
  near the camera along its track, the chosen one thicker with its
  label. The chosen one: the same values, each change one step; its
  ends' numbers; a kept one says so. Level crossings: the model from
  the track scene's crossing models (most used first; a new one copies
  one's timing and flags) or any from the Assets window; the tracks
  within so many metres (10) get an item too. The chosen crossing: the
  closing time and distance, the gates' animation, each one step; its
  items listed; its items made again on the tracks within.
- **MCP:** `track_place_platform` (`kind`: platform or siding, `name`,
  `station`, `length`, `min_wait`, `passengers`), `track_platform`,
  `track_level_crossing_models`, `track_place_level_crossing` (`model`,
  `abreast`), `track_level_crossing` (`close_time`, `close_distance`,
  `animation`; `abreast`: its items made again).
- **Run in the editor** on Kuban converted again (a scratch project and
  root; the converter said 84 platforms, 345 sidings, 31 crossings with
  64 items, none kept): the scene's crossing models listed
  (R-rrcros_2tracks_with_bar.s 26, R-rrcros_1track_no_bar.s 4,
  rm_vorota1.s 1); a 120 m platform placed over MCP, drawn along its
  track; a crossing on a double-track piece got an item on both tracks
  and the sample's timing; a generator from 1600 km over 2.5 km with
  pickets made 3 posts and 23 numbered pickets (the first one's sides 1
  and 2).
- **Choices made here:** the converted kilometre posts stay one-number
  as RTS draws them; generated posts and new kilometre posts are
  two-sided; pickets are numbered only with a model whose plates are
  known; a new crossing gets no road items (road traffic does not stop
  at it until the road tools); a platform's or siding's first end sits
  on the track's centre line; lone ends and pairs not on one node stay
  as the TDB has them.
- **Not yet:** road items for new crossings (the road tools); a
  platform's or siding's length dragged in the picture (typed only); the
  turnout generator by parameters (built in part 5, below).
- Tests: `track_build` (a platform with name, station, wait and
  passengers; a siding turned round; a crossing over two tracks with its
  PData; the six items where they should be, their flags and links;
  numbered back into the scene; built again the same; a platform past
  its node's end: the note, its last end at the node's end; a crossing
  moved with its items; a siding deleted: its two items dropped; placed
  as a LevelCr naming its items, the platform not placed; the
  generator's two-sided marks and a post's and a picket's plate texts),
  `editor_track` (a platform placed in one step, its span along the
  track, its length changed; a siding; a crossing over both tracks, its
  items made again on one, undone, moved with its items; the MCP tools)
  and `content.track_scene` (as above).

**Built 2026-12-18, part 5 (turnouts by their parameters):**
- **Part 4's follow-ups:** a kilometre post generator with no pickets'
  model chosen takes the track scene's most used speed post model with
  plates (its kilometre posts' models first: on Kuban
  T_TrackSign_Milepost_Regional.s), so its pickets are numbered; the
  window says which. With none, or a model whose plates are not known,
  the Problems list has a warning of a new kind, "The objects on the
  track's notes" (`track_objects`): "its pickets carry no numbers" or
  "no pickets", with the hint to drag a speed post model with plates
  from the Assets window onto the pickets' model field. A pickets' model
  changed over MCP takes its plates (or none) as the window's does.
- **`track/turnout.hpp`:** a turnout worked out from its parameters,
  for the turnouts no ready piece is there for: the frog's mark 1/N, the
  switch curve's radius (on the track's axis), the straight from the toe
  (the stock rails' joint) to the switch's point, the run past the
  frog's centre on both routes, the gauge (1.520 m), the spacing of the
  axes at the fouling point (4.1 m), the side. In the piece's frame the
  straight route runs along z; the diverging one is a straight to the
  switch's point, the switch curve turning by the frog's angle
  atan(1/N), a straight to the frog's centre and on past it. The frog's
  centre is where the diverging track's left rail crosses the straight
  track's right rail: its axis S(1 + cos a)/2 off the straight's, which
  gives the straight from the curve's end to the frog (a curve that
  would end past the frog is refused: "take a smaller radius or a larger
  N"). The straight route ends as far past the frog's centre as the
  diverging one. The clearance (MSTS's ClearanceDist, where the trains
  on the two routes stop fouling each other) is where the diverging
  axis, run on straight, is the spacing off the straight's. A left one
  is the right one's mirror image. Its piece: connectors 0 the toe, 1
  and 2 the routes' ends; path 0 the straight (the main route), 1 the
  diverging; no model (drawn as its paths). Its file is an own piece's
  (`.trackpiece.json5`) with the parameters beside the piece
  (`turnout`), so it can be made again. 1/11 with R 300 m, 3 m to the
  switch and 4 m past the frog: the angle 5.1944 degrees, the curve
  27.198 m, the straight to the frog 3.146 m, the switch's point to the
  frog's centre 30.363 m, the straight route 37.363 m, the diverging
  37.344 m, the clearance 61.71 m. These numbers are the generator's
  defaults, not a set of any standard: real turnouts' numbers come from
  their drawings.
- **The Track window** (pieces): "Turnouts by parameters": the
  parameters, the design worked out as they are typed (or what is
  wrong), a plan of both routes (across stretched) with the switch's
  point and the frog's centre; "Save it to the library and choose it to
  lay" writes Content/Track/turnout_1-N_R…_right.trackpiece.json5 (named
  "Turnout 1/N, R … m, to the right" unless given a name), reads the
  library again and chooses it: a click lays it, the magnet lands it on
  a free end as any turnout. A chosen piece made by parameters: "Take
  its parameters" and "Make it again with these" (the file written
  again; the pieces laid with it follow it; joints at its heels that
  part show in the Problems list). The build makes it a TrackShape of
  the route's own (its sections, ClearanceDist, its main route the
  straight).
- **MCP:** `track_turnout` (`mark`, `radius`, `front`, `tail`, `gauge`,
  `spacing`, `left`, `name`; answers the design; `save`: written and
  chosen; `remake`: an own piece made by parameters written again;
  `read`: its parameters the start).
- **Run in the editor** on the scratch Kuban project: 1/11 R 300 saved
  over MCP and laid by `track_lay_piece`, drawn as its two paths; a left
  1/9 R 200 worked out over MCP; a generator with no pickets' model took
  T_TrackSign_Milepost_Regional.s (14 numbered pickets over 1.5 km);
  given rm_vorota1.s its pickets lost their plates and `track_check`
  listed the note.
- **Choices made here:** the radius is the curve's on the track's axis
  (a drawing's radius on a rail is that plus or minus half the gauge);
  the switch curve starts at the switch's point with no angle (a tangent
  switch); the frog's straight and the straight route's end are worked
  out, not typed; the defaults are rounded numbers, not a standard
  turnout; no model is made (a model or blades' frames are set in the
  file); crossovers stay the line tool's (two turnouts of the library).
- **Not yet:** a turnout's model made from its paths; switches with an
  angle at the point (straight blades); curved (bent) turnouts and
  symmetric ones.
- Tests: `track_build` (1/11 R 300: the routes' lengths, the rails
  crossing at the frog's centre, the diverging heel at the frog's
  angle, the clearance 4.1 m apart; a left one mirrored; its file read
  back with its parameters, a plain piece's without; a curve past the
  frog and a mark of 1/1 refused; laid between straights and built: a
  junction on a shape of the route's own, its main route the straight,
  its ClearanceDist, the network with no issues; pickets with no
  numbers: the note, none with plates), `editor_track` (a 1/9 R 200
  saved to Content/Track, read into the library and chosen, its
  parameters read back, laid; made again with R 150: the laid piece
  follows; a curve past the frog refused; a file not made by parameters
  refused; `track_turnout` designed, saved, remade, refused; the
  pickets' model by default).

**Built 2026-12-25, part 6 (train paths, `.pat`):**
- **The tool**: "a train path" among what a click on the track places
  (the Track objects window, U). A click on the rails is the start, a
  second one the end. The way between them is found by itself, on the
  track built as the build would build it, and drawn at once along the
  rails: arrows the way it runs, a mark at each switch (a plus: straight,
  a minus: off it), its length and switches by the cursor. Shift+click: a
  point on the way. Where the train has to run past a switch and come
  back, the turn is put in by itself. Esc or Ctrl+Z takes the last point
  back, Ctrl+Y puts it again; another tool leaves the points for later.
- **No way**: the picture marks the place and says what is there: a gap
  of so many metres (its ends joined by a dashed line), rails lying end
  to end but not joined, more than one turn back needed. No path is made.
- **The chosen path** is drawn thick with its ends' names. A point is
  dragged along the rails, the line itself onto other rails (a point on
  the way appears there); a change that leaves no way is refused. The
  window: the paths with their lengths (or "no way"), the name, the start
  and the end in words, "Turn round (F)", "The way back too" (one more
  path beside it), "Delete"; under "More" the points on the way (runs
  through, waits so many seconds, turns back) and the file's name. Each
  change is one step of the undo.
- **Names**: the ends are named by the platform's station or the siding
  within 400 m, the path "start — end", its file the same in Latin
  letters. A name made of the ends changes with them, one given stays.
- **Kept** as the component `TrackTrainPath` on an object of the track
  scene (`track/train_paths.hpp`): its points are places on track objects
  (the object, its path, the distance along it and where on the route
  that was). They go with the rails when these are moved or changed; when
  the rails under a point are deleted it stays where it was and takes new
  rails laid there (within 0.5 m).
- **The build** writes each path that has a way to `PATHS/<file>.pat`
  (`project/train_paths.hpp`): its points and each switch between them,
  as in RTS's paths, by the code the game saves Track control's path
  with. The project's own `.pat` files of Content/PATHS are carried over
  as they are and keep their names (a path of the scene gets `_2`). A
  path with no way is not written: a note of the build and an error of
  the Problems list (the kind "Train paths") with the place and the track
  where it breaks.
- **A point after the start**: where the straight line from the start to
  the next point does not run the way the rails do there, one more point
  is written to the `.pat`, 20 m on at most: RTS and openRTS read from
  that line which way the train stands. So are the paths Track control
  saves.
- **MCP:** `train_paths` (the paths with their ways and switches, or
  where they break; the project's own `.pat` files), `train_path_draw`
  (`start`, `end`, `through`, names), `train_path_edit`,
  `train_path_reverse` (`beside`: the way back beside it); deleted as any
  object (`objects_edit`).
- **Chosen here:** the train stands with its rear at the path's start, as
  in the game; the way is the shortest, straight through the switches of
  equal ones; a path has one way (no MSTS passing sidings,
  `next_siding`); a point goes no nearer than 2 m to a switch's toe or a
  track's end, or a `.pat`'s millimetres would not tell the branch it is
  on.
- Tests: `editor_train_path` (a path over two turnouts, named by a
  station and a siding; the turn past a switch; refusals with the gap's
  place; the end moved, a point added, undone, redone; names; turned
  round and the way back beside it; a straight taken out from under it
  and put back; the rails under its start deleted and new ones laid; MCP;
  saved, read, built: the `.pat` files read as the game reads them run
  over the same rails; the project's own `.pat` untouched; a path with no
  end not written), `path` and `project_build`.

**Built 2026-12-25, part 7 (Play puts the train, "Play from here"):**
- **Play** (Ctrl+P) puts the train on the chosen train path. With none
  chosen the trains stay as they stand, and where there are none the
  train goes on the route's first path; on a route with no paths, by its
  start (the rails nearest it, the way with more track ahead).
- **"Play from here"** (the Game menu, Ctrl+Shift+P): on the rails the
  Edit tab looks at, within 100 m of the middle of the picture, else the
  nearest to the camera (up to 2 km). The train stands with its front
  there and runs the way the view looks; where the rails behind it are
  too short for its cars it is moved on.
- **The consist** is the last one chosen: the one loaded now, else the
  start menu's; one chosen in the game itself is remembered too. While
  none is chosen, a message over the picture says where to do it, and
  one chosen then stands at the same place.
- **New track.** The game drives the track the route was opened with.
  When the rails have changed since and Play is asked on a chosen path or
  "from here" (or the route was opened with no rails at all), the route
  is saved, built, opened again, and the game starts by itself
  (`--editor-play`). A plain Play with changed rails runs on the opened
  track, as before. A train path does not change the rails: Play takes it
  at once.
- **With no train** (no rails, no consist) the game's camera stays where
  the Edit tab looked, not under the ground at the route's start; a
  message over the picture says why.
- **In the game itself** a route with no `.pat` puts the chosen consist by
  its start too; nothing changed for routes that have paths.
- **"Try it"** in the "Consist" window: Play with the consist open there, on
  the track where it is shown, else from here (`consist-editor.md`, "The 3D
  view").
- **MCP:** `play_control` takes `path` (a train path's id), `from: "view"`
  and `consist: true` (the consist editor's consist);
  `play_note` of `editor_state` says why the game did not
  start or runs with no train.
- Tests: `editor_train_path` (nothing chosen, a path chosen, "from here",
  no rails near, the rails changed, a route with no rails, after opening
  again: once and not built a second time).

**Built 2026-12-25, part 8 (the ground to the track, the profile along
the ground):**
- **"The ground to the track"**, a part of the Track window under the
  ruler's buttons: an embankment where the chosen track (or the way of the chosen train
  path) lies over the ground, a cutting where it lies in it. Two
  settings: the bed's width (7.5 m) and the slopes (1 to 1.5); under
  "More" how far the bed lies under the track's base (0.05 m: the
  standard pieces' ballast is 0.2 m over it) and a stretch of it, from
  and to. What comes of it is drawn in the picture at once: the bed's
  edges white, the slopes orange on an embankment and blue in a cutting;
  the volumes and the greatest height stand by the button. One step of
  the undo.
- **The rails stay free**: the ground is at the bed over its whole
  width, nowhere over the track's base and nowhere hanging under it, on
  curves and grades too. Ground more than 12 m off the track is left for
  a bridge or a tunnel, and how much of the track that is, is said; the
  same again when the ground is brought once more. Two
  tracks side by side get one bed, sloping from one to the other where
  their heights differ; where one track crosses over another the ground
  is the lower one's.
- **What stays as it is**: a track beside that was not chosen (neither
  buried nor undercut); platforms and level crossings (the bed goes on
  under them, the ground stays 0.2 m under their top); objects within
  4 m of the axis. Other objects standing on the ground move with it
  (the Ground window's "Keep objects on the ground").
- **Drawn track lies along the ground** ("Profile along the ground", on
  by itself): as near it as grades no steeper than the limit let it
  (10 per mille), as deep in a hill as high over a valley, in runs of
  one grade from 100 m, with vertical curves between them. The ends'
  heights are kept, and at a connector its grade; ends too far apart in
  height for the limit get the gentlest grade there is, and it is said.
  Off: straight between the ends, as before.
- **MCP:** `terrain_to_track` (`objects`: track or a train path, else
  the chosen ones; `from`, `to`, `width`, `slope`, `below`, `dry_run`);
  `track_draw` with `profile` (`ground`, `straight`) and `max_grade`:
  answers the steepest grade, the deepest cutting and the highest
  embankment.
- **Not done**: ditches, a cover of its own on the slopes, a new profile
  for track laid already.
- Tests: `editor_track_ground` (the profile: flat, gentle and steep
  ground, the limit, the ends' heights and grades, a gap in the ground;
  the ground: widths, slopes and volume, on a curve and a grade 0 to
  0.12 m under the sleepers, brought twice the same, two beds, a track
  beside, a platform, a valley under a bridge, a tunnel's mouth, a
  crossing over; in a project: one step,
  undone, redone, saved, the house moved, the mast and the platform kept,
  a stretch, a train path; MCP).

**Built 2026-12-25, part 9 (the contact line):**
- **The tool**: "a contact line" among what a click on the track places
  (the Track objects window, U). A click on the rails starts a stretch, a
  second one ends it; the way between them is found along the rails, and
  the masts, the brackets and the wires over it are shown while the mouse
  moves, with the number of masts and the length by the cursor. Esc or
  Ctrl+Z takes the start back, Ctrl+Y puts it again; with another tool it
  waits, and goes with the rails under it, said so.
- **The masts place themselves** (`track/catenary_lay.hpp`). The spans go
  by the curves' radius: 65 m on the straight, less where the wire, straight
  from mast to mast, would leave the pantograph (0.45 m from its middle,
  the wind counted): about 52 m at R 600. No mast stands on a turnout
  (by one past its blades, where there is no other place), within 8 m of a
  level crossing, in another track's clearance (3.1 m from its axis to the
  mast), on a signal or another stretch's mast; by a platform it stands
  behind it (5.7 m). With two tracks abreast each stretch keeps to its own
  outer side. Tracks on both sides leave no room: the tool says so, a
  gantry over them is placed as a model for now.
- **The settings**: the masts' model (dragged from Assets; none: openRTS's
  own concrete ones), the side, the longest span, the wire's height over
  the rail heads (6.25 m; 5.75 to 6.8). Under "More": the current
  (alternating 25 kV, direct 3 kV, none), the contact wires (by the
  current: one, two for direct), the messenger's height over them, the
  masts' distance from the axis, a model's turn and openRTS's brackets on
  it. They are a new stretch's until one is chosen, then that one's: its
  masts are placed again where they depend on them.
- **A chosen stretch**: its ends are dragged along the rails (the masts
  placed again), a mast between them too: that one alone moves and stays
  where it was put when the others are placed again ("Back to its own
  place" lets it go). Each change is one step of the undo. With another
  tool on, it is shown whole along its wires, not in a box.
- **Masts by hand** (built 2026-12-31): over the list of the lines stand
  "A stretch", "A mast" and "Hang the wires".
  - "A mast": a click beside the track places one there, on the cursor's
    side, at the distance from the axis set in the window (farther off
    behind a platform and clear of a track beside; red, with why, where
    there is no room). It stands with its bracket and carries no wires.
    Over a finished stretch it goes into it, the wires over it; with Ctrl
    it stands apart.
  - "Hang the wires": the masts clicked in turn, up to 100 m apart, along
    the rails; each click after the first is a step of the undo. A mast
    alone and a stretch's end take the wires; two stretches joined so are
    one, with the longer one's settings and name. Esc ends it.
  - They are one stretch then, as any other: `TrackCatenary` with one mast
    is a mast alone. Masts by hand are not placed again by the settings,
    and each moves alone, an end too (by up to 100 m from its neighbour).
    At the end of such a stretch the wires end on the bracket; "The wires
    end on its bracket" taken off brings them down to the mast, with its
    stays, as at a laid stretch's end.
  - A chosen mast of any stretch: "Take it out" (it stands alone, the
    wires close up), "Delete the mast" (the Delete key too), and a model
    of its own instead of the line's.
- **The points of a mast's model** (built 2026-12-31): where the messenger
  and the contact wire are fixed on it, metres from the mast's axis
  towards the track and over the rail heads. Ticked in the window and in
  the model's import card, they are four numbers, and two dots on the
  chosen mast, dragged in the picture. They are kept beside the model
  (`mast` in its `.import.json5`, 2.3) and go to every line with it; the
  line keeps a copy for the build. Without them the wires are where
  openRTS's bracket would have them, as before. openRTS's own mast shows
  its two dots at once.
- **The wires**: the contact wire runs straight between the masts, pulled
  0.3 m aside in turn on the straight, 0.4 m to the outside in a curve;
  the messenger over it hangs in a parabola, a dropper at most every
  8.5 m. The stretch starts and ends on an anchor mast, where the wires
  leave the track's axis in the last span. In the picture they are
  geometry of their real thickness, widened to a pixel far off
  (`renderer/thin_wires.hpp`), in both renderers.
- **Kept** as the component `TrackCatenary` on an object of the track
  scene (`track/catenary.hpp`): its masts are places on track objects, as
  a train path's points, and go with the rails.
- **The build** writes the masts and the wires into the tiles' scenes
  (pieces of five spans) and, for the stretches that carry a current,
  `<route>.electrotype` and `<route>.electrodb`
  (`project/catenary_power.hpp`): each stretch a section fed by its own
  substation, 27.5 kV or 3.3 kV all along, the wire from its first mast to
  its last. An electric locomotive runs under it and loses the line past
  its end. Not written, with a note of the build, when the project has its
  own `.electrotype` or `.electrodb`, or when the route is marked
  Electrified with neither: its whole line is live already, and a
  database would leave the tracks without a stretch dead.
- **The Problems list** (the kind "Contact lines"): a mast or a span
  without rails, a mast nearer than 3.1 m to a track, a span longer than
  the curve lets it be, a contact wire more than half a metre off the
  track's middle by its model's points.
- **MCP:** `contact_lines` (each with its settings, problems, masts),
  `contact_line_draw` (`start`, `end`, settings), `contact_line_edit`
  (settings, ends, `again`), `contact_line_mast` (`place`, `side`, `away`,
  `free`, `model`, `mast_turn`, `brackets`, `on_bracket`, `take_out`,
  `delete`), `contact_mast_place` (one mast, into the stretch over it or
  `alone`), `contact_line_hang` (`masts` in turn), `contact_mast_points` (a
  model's points); deleted as any object (`objects_edit`).
- **Not done**: gantries and flexible cross-spans; overlaps between two
  stretches and neutral sections; points' crossing wires. Wires of a
  converted route are its models as before: nothing is drawn from
  `CatenaryTypes`.
- Tests: `catenary` (the masts' places, the wires' geometry, the pieces
  over tiles' borders, what the renderer makes of them) and
  `editor_catenary` (a stretch past a platform, a turnout and a crossing;
  two and three tracks abreast; refusals; settings, a mast, an end,
  undone and redone to the byte; masts by hand placed, hung, joined, taken
  out, put in, deleted, by the mouse too; a model's points; the rails
  moved and taken away; MCP; built: current under the wire, none past its end; the project's own
  files left alone).

**Built 2026-12-28, part 10 (a signal's RTS values):**

- **What a signal keeps**: its `.rtsdb` unit, `TrackSignal::unit` (and
  `unit_back`, for its heads that face the other way, which are a signal
  of their own to RTS): the name (the letter a console and the game
  show), `UnitFlags`, `DefaultAspect`. The converter takes each unit to
  its signal the way the game does (docs/reverse/dispatcher.md): Kuban's
  1405 units and 901 names all land on a signal.
- **"Not told"**: a field the scene does not have. It is then as the
  project's own `.rtsdb` (in `Content/`) says for that signal, and with
  none there no name, 0 and `STOP`. So a project converted before this
  day opens as before and loses nothing. What the scene tells wins over
  the file: a unit edited by hand in `Content/` is not seen once the
  scene tells its field.
- **The build** writes the units into the built route's `.rtsdb`: a moved
  signal keeps its name at its new place, a new one gets a unit, a
  removed one's goes. The rest (route points, station routes, segments,
  blocks openRTS does not know) stays byte for byte, and with nothing
  changed the whole file does. With no `.rtsdb` in the project one is
  written once a signal of the scene says something. Names saved by a
  console into the built route are not taken into the project: the file
  is put aside as `Library/<name>.built.rtsdb` and the build says so.
- **Route points and station routes stay where they are**: they lie on
  the track, not on signals. Those a changed track has left are told in
  Problems, not guessed.
- **The window** (Track objects, a signal chosen): "Letter", "Type"
  (the sigcfg shape), "Default aspect", the ticks "Entry signal"
  (`UnitFlags` 1), "Open from the start" (2) and "Automatic block" (4);
  other bits are kept and shown as a number. 2 and 4 are CONFIRMED
  (docs/reverse/dispatcher.md); 1 as an entry signal is PROBABLE, by the
  data: on the installed routes nearly all with it have an entry signal's
  name (Kuban all 56), a few such names are without it, and the code only
  marks it red on the console's map. `DefaultAspect` is written, but RTS
  holds no aspect by it at the route's load (CONFIRMED, the same page).
  Then each head's type, of those that fit its
  part, and its way. "Raw RTS values", closed: `UnitFlags` whole,
  `StaticFlags`, `CollideFlags`, a head's flags and angle; its TDB item
  is only shown. Several signals at once: a value they differ in is
  shown as mixed, a change is one step for all.
- **Placing**: after the click the letter is typed at once. Enter in the
  empty field takes the name offered there: the next odd number after М
  and plain numbers, the next number after the others, or the last two
  names' own step. A click in the picture gives the name typed so far;
  Esc drops it. A copied signal has no letter.
- **Letters are drawn** beside the signals' marks (within 350 m) and on
  the Track map when it is near enough to read them.
- **Problems**, the kind "Signals' letters": two signals of one station
  with one name (Kuban has 5 such names of its own), two at one place, a
  unit with no signal, route points off the track. Worked out in the
  background: the stations take up to 1.3 s on a big route.
- **What the installed routes show** (all of them counted): every head
  has the type its shape names for that part, so a signal's type is
  chosen as a shape first. A part marked `BACK_FACING` always has its
  item facing the other way (1724 of 1724 signals facing both ways): a
  head shown on such a part now governs the trains the other way.
- **MCP:** `track_signal_values` (one or several; read or set),
  `track_place_signal` with `letter`, `track_signal_head` with `type`.
- **Not done**: a head's links and its TDB item by hand (its way sets the
  links); moving a route point or a station route.
- Tests: `signal_units` (the converter, the scene's file, the build:
  the rest byte for byte), `editor_signal` (the window, the undo, MCP,
  Problems), `track_scene` with a content root (every installed route's
  units there and back).

## Signalling: the author's level (built 2026-12-31)

The interlocking works from the track and the signals alone
(`native-signalling-implementation.md`, "The derivation"). Here its author
sees what it made of the map, is asked what it could not tell, and tries
the lights out. It is one window, "Signalling" (menu "Route" > "Build the
signalling", `show_window` `signalling`), docked beside the Log. Sections,
flank switches, route tables, speeds, bans open in the same window on their
wish: "Signalling: in detail" below. For map authors in plain words:
`plain/map-signalling.md`.

**"Build the signalling".**
- The same line as the server makes of the built route
  (`signalling/route/*`, `build_route_line`), of the track scene as it is
  now, unsaved edits in it. The project's build is not needed for it; the
  installed route shown by the game is, as for every tool of the track.
- It is made on a thread of its own: the window goes on, "Cancel" ends it
  (a diagram being drawn too). After the first time it follows the map by
  itself, 0.4 s after the last change of the track, an answer at once.
- What is made again: the route's graph (stations, routes, blocks), whole,
  as it is quick; the diagrams, nine tenths of the work, only of the
  station being checked, and only when that station changed
  (`LineExtras::drawn`).

| Route | Stations, routes | The graph | One station changed | Every diagram |
| --- | --- | --- | --- | --- |
| Kuban | 14, 3014 | 0.15 s | 0.12 s | 1.2 s |
| Pavlovsk | 28, 5212 | 0.20 s | 0.20 s | 4.8 s |
| Novokuznetsk | 42, 9177 | 0.49 s | 0.32 s | 5.9 s |
| Uspensk | 28, 4638 | 0.13 s | 0.13 s | 11.7 s |

  One station's diagram: 0.1 to 1.6 s, the largest (Uspensk's Успенская)
  10 s. In the editor on Kuban: 0.2 s on its thread; the window's own share is
  under 15 ms, and the track's build, which every change of the track costs
  already (56 ms). Memory: 50 MB more.

**The list.** On the left the stations and stretches with the number of
their questions, on the right the questions, a row each: what, where, the
answers, the proposed one first and marked. A click on a row takes the
camera there and chooses the signal. "Does not matter" sets a question
aside ("Set aside: N", "Ask again").

| Question | The answers |
| --- | --- |
| a signal with no letter | the next free one of the station: "Name it Н3" (none for a signal of a stretch: its number is its kilometre's) |
| what is the signal for | the purposes; what openRTS holds it for first |
| no route leads from a signal | it is not in the signalling |
| a track with no number | the next free number |
| a station made by its platforms, its tracks without numbers | a number; or a siding's name put on the track |
| the station ends with no entry signal | — |
| what is the block of a stretch | automatic, semi-automatic (four aspects, by the cab signal alone: in the Inspector) |
| does each track carry one way only | one way, both ways |
| too many ways between two signals | the row says how many were left out |
| the map has changed under an edit | keep mine, take the found one |

  Heads whose lamps are under the ground, as the maps' hidden helpers have
  them, are no signals to ask about, nor are those of level crossings.

**The author's edits** go into the project's `Content/signalling.json5`
(`signalling-file.md`) with the next save, and into the autosave; letters
and tracks' numbers are the map's own, in the track scene.
- Each is `{ set, was }`: what the author set and what openRTS had derived.
  Building again never takes an edit off. When the derived value is
  another one by then, the edit is held, not applied, and is a question.
- In the editor an edit belongs to the signal's object: a signal moved,
  into another tile too, keeps its edit, a deleted one brought back has it
  again. One whose signal is gone when the file is read is a question.
- Undo and redo are the editor's own, together with the objects'.
- What the file holds besides (zones, other words, comments) stays as it
  was. A file that does not read is not written over: the window says so.

**A signal in the Inspector.** Its card, "Signal", is the first: the letter
(two for a signal facing both ways), and under "In the signalling" the
purpose, the block of its stretch and, with two tracks or more, how trains
run on each. By each value: "found by the map", "by default" or "set by
hand", there with "Take the found one: …".

**"Check the lights"** (a station's button).
- A click on a signal, then on a track, in the world or on the diagram: the
  route is set in an interlocking of its own (`signal_trial.hpp`), a train
  stands as many free blocks past the signal as "Free ahead: 0 1 2 3" says,
  and the masts in the world burn as in the game: through
  `server/src/signalling_lights.cpp`, the pick of the lamps the server uses.
- Above the diagram: what the signal shows and by what ("in, over a
  diverging switch, the next signal is open"). A mast without such lamps:
  "The mast has no such lamps, it burns: …".
- The diagram is the consoles' (`diagram/`), its clicks too.
- Esc, "Back to the questions", another project: the game's own lights
  come back.

**MCP:** `signalling_build`, `signalling_questions` (`go_to`),
`signalling_answer`, `signalling_edit` (purpose, letter, block, one way),
`signalling_check`; `show_window` `signalling`.

**Not done:**
- the console's simulator on the unsaved map ("sit at the console"): build
  the route and run `openrts-arm --sim --route <id>`;
- a stretch's "no wire" is not hatched on the check's diagram;
- the stations' names and borders, the sections' joints by hand;
- signals left in the tiles, not in the track scene, cannot have edits;
- a question set aside about a signal is asked again once the signal is
  moved into another tile.

Tests: `editor_signalling` (a line of two stations made from nothing by the
editor's commands, its routes, the questions, twelve pictures of lamps on
the masts, saved and opened again, a signal moved, a switch deleted, the
conflict), `signalling_author` (with a game folder: each route's line from
the diagrams of before is the one made from nothing), `signalling_file`.

## Signalling: in detail (built 2026-12-31)

What the interlocking made of a station, and the author's own values over
it. The first screen stays as it was: a station chosen has one more button,
"In detail" (`editor/src/signalling_details.cpp`). Esc goes back.

| Page | What is on it |
| --- | --- |
| Routes | the table: on, from and to and through what, kind, switches, speed, automatic working; a search ("Н → 3", "9-", "shunting") and the kinds. Of the one chosen: its sections, length, what cannot be set together with it and why; "On the map", "Check the lights" |
| Tracks and sections | what each is, switches, length, whom a track is for |

"Everything" adds:

| Page | What is on it |
| --- | --- |
| Routes | flank switches (found, by hand, offered and how many routes an offered one would keep out), what has to be free beside, the approach |
| Tracks and sections | the codes in the rails |
| What signals show | each signal's aspects with the next one closed, asking for less speed, open; the lamps the masts have not; the note on the map's own table of aspects |
| Bans | "do not open, if…": the conditions from lists, the reason in the author's words |

- **The author's edits**, one step of the undo each: a route on or off, its speed, a
  flank switch added or taken off; whom a track is for, its codes; a ban. All
  go into `signalling.json5` with `was` (`signalling-file.md`), and building
  again never takes them off. What is by hand is blue, with "Take the found
  values" by it.
- **"Changed by hand: N"** under the questions, once there is one: the list of
  all of them on the map, the way to each and back to the found value. An edit
  the map has changed under is yellow there and a question.
- **Layers** (the map and the diagram): the sections in their colours, those
  occupied in "Check the lights", what the chosen route hangs on (its track, the
  flank switches, what is beside, the approach). They are off in the plain
  check until the details have been opened.
- The station's diagram is in the window where there is room, else by its
  button; a click on a section or a signal chooses it in the tables.
- **A table of aspects of the map's own** (`aspects` in the file) is read,
  checked and compared with openRTS's; it is not used: programs of a network
  game with another table would show other lights.

MCP: `signalling_station` (the pages; `go_to` takes the camera there), `signalling_rule` (a route's, a
track's values, a ban), `signalling_edits` (all that is by hand; take one
back). Tests: `editor_signalling` (every kind of edit made, undone, saved,
opened again, a signal moved, a track renumbered, taken back),
`signalling_own_rules`, `signalling_author`.

## Before stage 6: a small acceptance run (plan, 2026-12-20)

Stages 1–5 were built in two weeks and checked by tests and captures; no
route has been made in them yet. Before stages 6–8 are built on top, one
small route is made from nothing with what is there, to find the real
gaps:
1. an empty project;
2. ground from a PNG16 heightmap;
3. 3–5 km of track with one station (turnouts, a platform, signals,
   posts);
4. two or three models of one's own in glTF;
5. built, packed, run on another PC.

What breaks or is missing is fixed first or goes into the stages below.

## What the acceptance run found (2026-12-25)

The small route above was made from nothing over the editor's MCP alone:
an empty project, ground of three tiles from a PNG16 heightmap with a
grass cover of its own, 5 km of track (a main line, a station with a
600 m loop on two turnouts of the library), a platform, a loop track's
marker, eight signals on a `sigcfg.dat` and a `sigscr.dat` written for
it, kilometre posts, five glTF models made by a script (a booth, a
bench, a lamp post, a platform slab, a kilometre post). Built, packed,
the archive put into an installation that has only GLOBAL, TRAINS and
SOUND, with an empty user folder and no project: the route opens, a
train of the installation stands on the rails at the station, its cab
shows the track, the kilometre posts show their numbers to both
directions, and along a path the dispatcher holds the way through both
turnouts for the train (4200 m, the next signal clear). Not driven
under power: that needs the keyboard, which the run did not use.

**Fixed in the run** (each with a test beside the stage's tests):
- `openrts-build --new` made a project without its route scene (the
  editor's File > New wrote it): now both do.
- A heightmap laid exactly on tile borders made the ring of tiles round
  it too (15 tiles for 3): a tile the picture touches only along an
  edge or at a corner is not made.
- A route with no ENVFILES had no sun, no sky and no light (grey on
  grey): the game takes openRTS's own environment (sun, moon, native
  sky; no rain or snow textures) and says so once in the log. A new route
  begins at tile 0, the south pole of MSTS's map, where that sun stayed 10°
  up all day and the RTS renderer lit the ground teal at 11:00: off the map
  it goes by 50° north now, its colours steady (2026-12-26).
- The ground's height was not known on a route without track (objects
  and the first track went to height 0): the editor reads the project's
  tiles itself there.
- `track_draw` into a connector: a last place already on the
  connector's line became a corner halfway (a 50 m curve for the 200 m
  asked); two connectors facing each other on one line got a "curve"
  and its warnings. Both are a straight now.
- Packing had no MCP tool: `pack_route` (the built route to
  `<id>.zip`).
- `sigscr.dat` saved in UTF-16 (as `sigcfg.dat` is) gave "no script"
  for every signal without a word: read now.
- A kilometre post of an own model could not get its plates (a route
  made from nothing has no post to copy them from, `object_set` does
  not take them): `track_speed_post` sets the sign (`digit_texture`,
  `plates`, `text_size`), the next posts and the generators copy it
  (a generator made before: its `post_model` given again).
- Between two tracks 5 m apart a signal or a post went to the nearer
  one, whichever was meant: the placing tools take `track` (the track
  object's id).
- `openrts-pack unpack` of a built route's archive spilled its files
  over the installation's root: they go to `ROUTES_OPENRTS/<id>`.

**Left, by weight:**
1. *A train's start.* A route made from nothing has no paths (`.pat`)
   and the editor makes none: the game puts no train ("the route has no
   paths"), Play in the editor has no train either; only Track control
   by mouse works. A two-point `.pat` written by hand in
   `Content/PATHS` does work (the dispatcher finds the way between the
   points). Built 2026-12-25: train paths in the editor, Play on a path
   and "from here", a game with no paths by the route's start (stage 5,
   parts 6 and 7).
2. *Signals.* A new route has no `sigcfg.dat`/`sigscr.dat`, and writing
   them is not an author's work: the run's own files drive the logic,
   but their lights' places were guessed for the model, and close by
   the head looks dark (the lights show from afar). Needed: openRTS's
   own small set (a signal model, the two files) offered to a new
   project. Goes with the native signals plan.
3. *Ground cover.* A new project's ground has no material; the author
   makes a texture and a `.material.json5` by hand. Needed: a few
   starter materials and a picker (stage 6, assets).
4. *The track's profile.* `track_draw` takes heights only at the ends;
   there is no "ground to the track" tool, only the ramp brush stroke
   by stroke. Built 2026-12-25: embankments and cuttings along the
   track, a drawn track's profile along the ground (stage 5, part 8).
5. *A new project over MCP.* Only File > New and `openrts-build --new`.
   Built 2026-12-25: `project_new`.
6. *Station tracks.* A loop's 200 m curves are reported against the
   main line's limits; a track cannot be marked as a station track.
7. *Play before the first build of the track* starts under the ground
   with no train; opening the route again after the build helps. Built
   2026-12-25: the route is built and opened again by itself (stage 5,
   part 7).
8. *Small things.* The archive is zstd inside ZIP, which Windows' own
   unpacker does not read (put the `.zip` into ROUTES_OPENRTS as it is,
   or `openrts-pack unpack`); a post's sign changed by
   `track_speed_post` is drawn anew only after the route is opened
   again; traffic without a path does not move. Mended 2026-12-25:
   `object_set` takes list fields (plates, text sizes); a tile whose
   edits are all undone is not unsaved any longer (`unsaved_tiles`, the
   question at closing); any turnout can be made one thrown by hand
   (stage 4, part 7); a new project's route has 120 km/h, 25 km/h at a
   restriction.

## Stage 6: assets (plan, 2026-12-20)

The user's wish (2026-12-20): a project as in Unity or Unreal,
authors arranging their files as they like, assets shared between people. Already there: any folders under
`Content/` (the build walks them all); "Assets" with folders, the search,
thumbnails, dragging into the world, building again what changed; the
F12 inspector's PBR material (`inspector.md`).

- **References stay paths, no GUIDs** (`assets.md`, "The path, not a
  GUID"): mods replace files by path and MSTS refers by path, and a
  `.meta` beside every file would be a second truth that drifts.
  - Moving and renaming in "Assets" rewrites every openRTS file that
    refers to the asset (scenes, materials, prefabs); MSTS files
    referring to it are listed, not changed.
  - "Where used" and "What it needs" (its dependencies) on any asset.
  - A file moved in Explorer: the build sees a source gone and a new one
    with the same content hash (xxh3, kept in `Library/build.db`) and
    offers to fix the references.
- **Prefabs** (`scene.md`, "Prefabs"; built, below): a scene used as an object in another
  (`prefab: "path"`), nested, with overrides per instance by object id
  and field. The prefab changed, every instance follows but for its
  overrides. "Make a prefab of the chosen", "Open the prefab", "Apply the
  overrides to the prefab", "Revert".
  - Examples: a platform with lamps and benches; a catenary mast with its
    insulators; a shop with a mod's Luau component (`mods-api.md`, the
    world objects' components); an industry with its loading points.
  - A prefab with objects on the track (a level crossing with its
    signals) is laid onto the track as stage 5's objects are and binds
    to it there.
- **Importers:** OBJ; FBX through ufbx (MIT), never Autodesk's FBX SDK
  (its licence does not go with the GPL). Built 2026-12-25 (3.1, "OBJ and
  FBX").
- **Materials as assets of their own:** the PBR material in a file,
  shared by models, with a preview on a lit sphere, dropped onto a
  model's part. Built 2026-12-25 (3.1, "Materials of their own").
- **"Assets" in two views** (the user, 2026-12-20): a table as now
  (name, kind, "In the route", size) and tiles, each file its thumbnail
  with the name under it, the tiles' size set by a slider. The view and
  the size are remembered.
- **A preview on hovering** (the user, 2026-12-20): now a model or an
  image shows its picture when the mouse is on it. Also a prefab, drawn
  whole with its children (lamps lit); a model or a prefab hovered a
  moment longer turns slowly in the preview, and a click on the preview
  pane lets it be turned and zoomed with the mouse.
- **Packages for sharing** (`.orpack`, a ZIP):
  - inside: models, textures, materials, prefabs, Luau components and
    `package.json5`: id, name, version, author, licence, a picture, the
    packages it needs (ids and versions);
  - "Export": the chosen assets and all they need, gathered by "What it
    needs"; content from outside the project (GLOBAL, another route,
    TRAINS) only when its licence is filled in;
  - "Import": into `Content/Packages/<id>/` (no names clash), its
    licence shown first; a newer version replaces the older;
  - the licence is required; NC and ND are shown on each of the
    package's files in "Assets", and ND warns before an edit;
  - later the base of a catalogue on content.openrts.dev (the packs'
    bucket and its loader).
- **Tests:** a move rewrites the references; a file moved in Explorer
  found by its hash; a prefab's change reaches its instances, overrides
  kept; a package there and back; importing a package that needs a
  missing one says which.

### Asset references (built 2026-12-25)

**What is read** (`project/references.hpp`, no ImGui). A reference is a
file's name inside another file; each is looked for where the game looks
for it, in any case and with either slash.

| File | Its references | Looked for in |
|---|---|---|
| `.scene.json5`, `.prefab.json5` | the model; the track piece and a copy's prefab; a forest's texture; the posts' models and digits (the track scene's too); the route's environments; the same in what a prefab's copy has otherwise | `SHAPES`, `GLOBAL/SHAPES`, then from `Content`; from `Content`; `TEXTURES`, `GLOBAL/TEXTURES`; `ENVFILES` |
| `.material.json5` | the maps (`base_color`, `orm`, `normal`, ...); a shared material on a model's part (`material`) | beside the file |
| a model's `.material.json5` | `match: { image }` too | among the model's own images, by the file name |
| `.terrain.json5` | the layers' materials; the patches' textures | from `Content`; `TERRTEX` |
| `.scatter.json5` | the planted models | as a scene's |
| `.trackpiece.json5` | the model | as a scene's |
| `.gltf`, `.glb` | the buffers' `uri`; the images' `uri` | beside the file; as the import finds images |
| `.obj` | its `.mtl` files (`mtllib`) | from its folder, else by the name beside it |
| `.mtl`, `.fbx` | the images | as the import finds images |
| `.openrts`, `.rml`, `.rcss` | a screen's document, script, font; pictures and styles | beside the file |
| `project.json5` | the new tiles' ground | from `Content`; `TERRTEX` |
| MSTS: `.s`, `.w`, `.t`, `.trk`, `.env`, `.sms`, `.ws`, `.dat`, `.haz`, `.sd`, `.ref` | the files they name | as the game looks for them |

- MSTS files, FBX and Luau scripts are only read: their references show,
  and are never rewritten. So are the `.w` and `.trk` blocks a scene keeps
  as they were (`other`).
- An image an FBX carries is no reference. A model's image counts as found
  where its importer finds it (3.1), so what a model needs is what its
  import opens.
- **Tied by the name:** not written as a reference, counted all the same:
  `x.s` has `x.sd`; `x.obj` has `x.mtl`; any model its `.openrts` and
  `.material.json5` (`x.s.openrts`, `x.fbx.material.json5`); an image its
  `.material.json5` and its variants in `SNOW`, `NIGHT`, `AUTUMN` and the
  other folders; any file its `.import.json5`.
- The scenes' fields that name files are one list (`naming_fields`): a
  scene is read by it, rewritten by it on the disk and in memory.
- A file is known by its folder of the project (`Content`, `Scenes`,
  `Terrain`, `Scatter`) and its path in it: `Content/Scenes` is not the
  project's `Scenes`.
- Scenes, ground and planting not saved yet are taken as the editor holds
  them.
- Read on a thread of its own; the second time only the files that changed
  (by size and time).
- A folder that is a link to another place (a junction) is not gone into. A
  folder that does not read, a file whose name does not, is told of
  (`References::unread`).

**"Where it is used" and "What it needs"** are at the right of the project
tab of "Assets", under the chosen file's picture (the "Picture and links"
tick).
- A click on a file opens its folder and chooses it; a GLOBAL file opens in
  the "The game's files" tab.
- A click on a scene's object chooses it and brings the Edit camera to it;
  the project's route has to be open.
- A tile of the planting says how many of the model stand on it.
- What is neither in the project nor in the game is red.

**MCP:** `asset_used_by`, `asset_needs`.

**Test** `openrts.project_references`: references in every kind of file,
names with blanks, Cyrillic letters, another case and the other slash; names
written into a file with every other byte in its place; each field of the
list rewritten alike in the file and in an open scene; the planting alike in
its file and in memory, how many of each model; a new text field of a
scene's component fails the test till it is said whether it names a file; the
OBJ, MTL, FBX and glTF files need exactly what their importers open.

**Gaps:** a `.s`'s image names not in Latin letters do not read (nor does
the game read them), "Assets" says so; overlays (`Overlays/`) are
not looked into; in scripts only names written whole are seen.

### Moving assets (built 2026-12-25)

**"Rename or move..."** is in the menu of a file and of a folder in the
project tab of "Assets" (or F2). The window takes the new path and lists
the whole change under it at once:
- the files that go;
- the references rewritten, by file, each "was -> will be";
- the references of MSTS and FBX files that will lose it: those files are
  not changed;
- warnings, and the files that did not read.

Nothing is written before the "Move" button. When the project's files
changed meanwhile, the new list is shown and it is decided again.

**What goes with a file** is what belongs to it by its name: `x.s` takes
its `.sd`, `.openrts` and material, an OBJ its `.mtl`; an image its material
and its seasons' variants with theirs. Going to another folder, a `.gltf`
takes its `.bin` and an OBJ an `.mtl` of another name when that is beside it
and nobody else's; an FBX, whose names cannot be rewritten, its images nobody
else has, laid about it as they were. A material shared by two images stays,
and that is said. Said too: a file waiting at the new place that will belong to
the one moved by its name, and the other way round.

A name of another kind is refused: the extension stays, both of them in
`x.trackpiece.json5`, `.scene.json5`, `.material.json5`. So are the folders
`Content/Scenes`, `Content/Terrain`, `Content/Scatter`: the built scenes,
ground and planting have those names.

**A folder that goes whole** takes with it the project's folder for dropped
files (`drop_folders` in `project.json5`) when that is it or is in it; a
file moved out of the folder does not, though it was the last. That one name
is rewritten, the rest of `project.json5` stays to the letter, with its
comments and what was changed by hand.

**How the new reference is written:** from the folder it was counted from,
with the slash it had; `../` only when nothing else leads there. The name
alone changes, every other byte of the file stays (comments, order,
blanks). A path in a `.gltf`, an `.obj` or an `.mtl` that led to its file as
written leads there as written again: other programs read these files too. A
match in a material follows its image's name in the glTF or the `.mtl`; a
`.s` and an FBX keep the old name, and so does their material's match.

**Another case alone** (`Models` to `models`) is a move too: the file or
the folder is called so on the disk. A folder with other files in it keeps
its spelling when a file goes into it.

**So that nobody's work is lost** (`project/move.hpp`):
1. First everything is worked out: each file whole, before and after.
2. Copies "before" and "after" and the list of steps are written into
   `Library/move/`.
3. The files are replaced and renamed. Any failure puts back all that had
   changed by then.
4. The program closed in the middle of it: when the project is opened the
   files are put back as they were, with a line about it in "Assets". A
   file edited between the two stays as edited, and is named.

- **Another program.** Each file is read again right before it is replaced:
  one changed meanwhile is not overwritten, the move is put back and the
  file named.
- **Another editor** with the same project: one at a time moves files. The
  lock (`Library/move.lock`) is held by the system while the program lives,
  so a closed or fallen one leaves none.
- **A file another program holds** is waited for (0.3 s). One that still
  does not open: nothing is moved or taken back, it is named. When a move
  cut short is put back, the journal waits for it till the next opening.
- **A folder that does not read whole** (a path longer than 260 characters,
  no rights), a file whose name does not read (half a letter in it): nothing
  is moved, it is named. The build counts it as an error in "Assets" and
  keeps what was built of the folder's files.
- **Nothing is written outside the project**, through a link (a junction, a
  symbolic link) in it neither: such a move is refused and the link named.

**Undo** is one step of Ctrl+Z, and it takes back what the move did, no
more: the files, and the references it rewrote, each at its place (the
object, the field). A reference that had the new name before the move keeps
it. Each file not changed since comes back byte for byte, in the others the
names alone go back; a name that cannot be told whose it is stays, and the
file is named. Scenes, ground and planting not saved are renamed in memory:
a saved scene stays saved, one not saved stays so. The Ground brush's
material and the Fill tool's models go with their files too. When it cannot be undone (another
program holds a file) the step stays on the undo's list. The files' texts
wait for it in a temporary file in `Library/`, not in memory: a big move
does not push earlier edits off the list. With no room on the disk the names
alone go back.

The game shows the new models once the route is built; the build starts by
itself after a move.

**A file moved in Explorer.** The build keeps each source's fingerprint
(xxh3, `Library/build.db`). When a source is gone and a file with the same
bytes appeared in another place, "Files moved outside the editor: N" and
the "Fix the references..." button show over the list in "Assets".
- By itself it changes nothing: the window says where each file's
  references would lead, with the whole list of changes, as a move's.
- Several files the same: the person chooses, nothing is ticked before.
- A file that lay there beside the one gone is not taken for it.
- "Do not offer these again" forgets them. A file back in its place: the
  offer goes.
- The fix is one step of the undo too; the files stay where they were put.

**MCP:** `asset_move` (without `apply` only the list of what changes;
`dialog` opens the window for the person to decide), `assets_moved_outside`
(the files moved in Explorer and their references), `assets_view` (shows a
file or a folder in "Assets"); undone with `objects_history`.

**Tests** `openrts.project_move`, `openrts.editor_asset_move`: a file, a
folder, an image, a `.gltf`, an OBJ with its `.mtl`, an FBX with its images
moved, and the route built after it; the undo byte for byte; a failure in the
middle; the program closed after every step of a move, and of putting it
back; a file another program holds or changes meanwhile; a second program
opening the project; links; a folder and a name that do not read; another
case alone; a match in a material; what is tied by the name alone; a big
scene's move on the undo's list, the disk refusing its texts; `Content`'s own
`Scenes` and `project.json5`; the old and the new name both in the
references before the move, undone and done again; a scene, ground and
planting not saved, the brushes; a file moved by hand, and two the same.

**Gaps:**
- an FBX's image renamed: the FBX goes on asking for the old name, the list
  says so before the move;
- files in the ground's trash (`Trash/`) are not rewritten;
- files the game finds by their name and place (`.trk`, `.tdb`, `.w`, `.t`,
  `.dat`) move with a warning;
- edits in the game's "Model" window not written yet when the file moves are
  written under its old name;
- objects copied before a move and pasted after it, and the post and
  crossing models chosen for placing, have the old name;
- a file made for the new name after the move (`y.s.openrts`) stays there
  when the move is undone;
- the window waits while a move is done: some 6 s for a folder of 10 000
  files in a project of 20 000 files and 1000 scenes, some 9 s for its undo;
  several times longer when other programs load the PC.

### Tiles (built 2026-12-25)

The "Tiles" tick in "Assets" shows the files as pictures with the name
under each; a slider beside it sets their size (96-256). In both tabs, the
project's and the game's files. The view and the size are remembered
(written when the editor closes, like its other settings).
- The tiles fill the window's width; a long name goes on to more lines,
  broken after "_", "-" or a blank where it can be, its row as high as its
  longest name. Another folder or search starts at its top, in the table
  too.
- A texture lies on a light ground, so that a see-through one is seen.
- A file with no picture is a sheet with the letters of its kind (`PDF`,
  `MATERIAL`), a folder a folder. A `.sd` beside its model takes no tile of
  its own; it is in the table, in a search, and when something is wrong
  with it. A build's error and "not built yet" are a line under the
  name.
- The menu, a model dragged onto the map and the double click into a folder
  are the table's.
- Pictures are made for the tiles in sight alone, 288 at once at most; the
  project's files have theirs while its route is open.

### Prefabs (built 2026-12-25)

`editor/src/prefab_ui.cpp`, the "Prefabs" part of `editor/world.hpp`; the
file and the build: `scene.md`.

- **Making one:** objects chosen, "Make a prefab..." (the Edit menu, the
  Hierarchy's menu), a name (the window shows a picture of what it will
  be). They go into
  `Content/Prefabs/<name>.prefab.json5` and a copy takes their place,
  everything standing where it stood. One object: the prefab's origin is
  its own; several: the middle of them, at the lowest's height.
- **Placing:** dragged from "Assets" into the picture as a model is. A copy
  moves, turns, is duplicated, copied and deleted as one object: a click
  in the picture chooses it whole (one box round it all), the next click
  its part, Esc the whole again.
- **In the Hierarchy** a copy and its parts have the prefab's icon and
  colour, a copy with changes of its own says "(changed)", one whose
  prefab does not read says so in red.
- **A copy's own changes:** a part moved or edited is changed in that copy
  alone, one deleted is switched off in it. The Inspector marks the
  changed fields, each with "Revert"; for the whole copy a card of its own
  lists what is changed, with "Apply to the prefab" (every copy gets it,
  what was put under this copy too) and "Revert to the prefab".
- **"Take apart into objects"** (the Hierarchy's menu of a copy): its parts
  become objects of their own under it, it their group; the prefab and its
  other copies stay as they are, and a copy inside it stays a copy of its
  own prefab.
- **"Open the prefab"** (the Inspector, the Hierarchy's menu, a double
  click in "Assets"): its own objects are edited where the copy stands; from
  "Assets", at the copy nearest to where the camera looks, or there on the
  ground when no copy is within 150 m. The Hierarchy shows them
  alone, a line over the picture says the edits go to every copy, "Done"
  or Esc closes it. What is placed meanwhile, a row of the Fill tool too,
  goes into it. A prefab inside the open one opens the same way.
  - One with a sick prefab inside opens too, and what is wrong is said:
    the sick copy can be deleted or given another file there.
  - The copy it is open at shows the prefab without this copy's own
    changes, so that copy is not edited until it is closed.
- **Its objects put under other parents** (grouped, taken out of a group):
  a part some copy has a place of its own for stays where it stood in that
  copy. This is done in the tiles read by then and those near the camera;
  **in a tile not read yet** the copy keeps its old numbers, now counted
  from the new parent, and the part stands elsewhere there: look those
  copies over ("Where it is used"), or "Revert" the part's place.
- **Refused, the step undone, with why** (next to the copy's file in the
  Inspector, in the answer to an AI client): a prefab put inside itself,
  whichever way it is tried, too many of them one inside another, too many
  objects (`scene.md`).
- **Undo:** each of these is one step. Undoing "Make a prefab" puts the
  objects back and takes the file away.
- **Saving:** the prefabs first, then the tiles, last the files of the
  prefabs undone, those only when all the rest is written. What one step
  changed in several files ("Apply to the prefab", a copy moved over a
  tile's border) is written in all of them or in none: when another
  program holds one, the others stay as they were and are saved next
  time.
- **Its picture** in "Assets" is all of it as it stands, its lamps
  glowing, the edits not saved yet in it (`assets::models_thumbnail`,
  `editor::Bridge::scene_thumbnail`).
- **A file as the others** in "Assets": a tile with its picture, "Open the
  prefab" in its menu, "Where it is used" (its copies, those inside other
  prefabs too; a click leads to the copy, for an object of a prefab the
  prefab opens), "Rename or move...": the copies follow, the open prefab
  stays open, `.prefab.json5` stays at the end of the name. A model a
  copy has otherwise than its prefab is a reference like any other.
- **2000 copies of ten objects in one tile** (2026-12-25, an order of
  magnitude: the machine was busy): the tile read in 0.05-0.1 s; one copy
  dragged told to the game in 0.1 ms a move; an object of the prefab
  changed, every copy follows in 0.05-0.15 s; the frame costs what the same
  20,000 objects placed one by one do.
- **MCP:** `prefab` (list, make, open, close, changes, apply, revert,
  take_apart); `object_create`, `objects_tree` and the objects' keys take
  `prefab`; `asset_picture` of a prefab's file; `show_window` takes
  `make_prefab` (the dialog, the person gives the name).
- **Tests:** `prefab` (the parts and their ids, overrides, nested ones, a
  loop, the limits, one file by several names, a missing and a broken one,
  applying, objects regrouped, the build: what is built again, the last
  output kept) and `editor_prefab` (all of the above in the editor with
  its undo, saved, built and read again, a save with a file held by
  another program, the windows and the MCP tool), `gltf_import` (the
  picture of several models);
  `prefab_links`: who names a prefab and what it names, one renamed, a
  model of one, their folder (the drop folder in it, a prefab edited and
  not saved), in the files and in the editor's memory, undone and done
  again.
- **Not yet: a prefab with objects on the track** (a level crossing with
  its signals); making one of them is refused, with why. How it is to be:
  - such a copy stands in the track scene, with a `TrackAttachment` of its
    own: where the prefab's origin is on the track;
  - the prefab keeps each object's place along the track from there: the
    metres along it, the track beside it, the side, the turn;
  - the parts' attachments are worked out of the copy's by going along the
    track through its joints: a signal 200 m before the crossing stands on
    the curve, not beside it;
  - what stands off the track (the crossing's cabin, lamps) goes with the
    copy: the track's placer and build learn to place it;
  - the copy is dragged along the track as a signal is.
- **Not yet, smaller:** a prefab's file changed by another program is not
  read again by an open editor (nor are the tiles' scenes).

## Stage 7: geodata (plan, 2026-12-20; relief from elevation data built 2026-12-21)

Already there before (3.3, 3.4): PNG16/RAW16 heightmaps placed by the
route's coordinates or by latitude and longitude, a multiplier, an
offset, blending, a preview, undo, tiles made where there is no ground;
overlays of one's own images and OSM's tiles. The tiles themselves were
tied to the Earth by MSTS's Goode projection (`formats/msts_geo`); since
2026-12-27 a project has a place of its own (below).

**Built 2026-12-27: the project's own place on the globe, undistorted**
(testers: the farther from one fixed point, the more the relief and the
satellite picture were pulled out of shape; the relief lay on tiles past
10,000 while the view stayed at zero).

- **Why.** MSTS's map keeps north up only by its central meridian, 30° E,
  and stretches lengths: at 55° N a tile is 2.3 km north to south and
  1.8 km east to west, near Novokuznetsk also a parallelogram whose sides
  lean 27° off north. Its tile numbers are in the thousands, a new project
  begins at 0, 0.
- **What.** A route lies on the globe either by MSTS's map (every RTS
  and MSTS route, every project made of one) or by **a point of its own**:
  a tile and metres in it tied to a latitude and a longitude (WGS 84).
  Round that point the oblique stereographic projection (EPSG's method
  9809, by way of the conformal sphere, scale 1): a metre of the route is
  a metre of the ground, north is up, angles hold everywhere; lengths grow
  by 0.006 % 100 km away, 0.06 % at 300 km. Past 1000 km nothing.
  `formats/route_geo.hpp`: `ObliqueStereographic`, `RouteGeo`.
- **A new project.** The first click on the map (or the middle of the
  first box) is where its start tile 0, 0 goes; the relief is placed there,
  where the view is already. The place is written in the same step of the
  undo as the relief: undone, both go. The next piece, the overlays, a
  heightmap by degrees and a click on a tile in the picture go by it.
- **The map window's top line** says where the project is tied ("Tied to
  the globe: tile 0, 0 at 53.7600, 87.1300"), and an orange mark on the map
  shows the point. "Change...": a point of its own or MSTS's map, the
  tile, the latitude and longitude of its middle in one field (as a web map
  copies them), or "Pick it on the map". One step of the undo. The ground
  already placed stays on its tiles.
- **Older projects** with ground, or a start, on MSTS's map (v0.79.0's
  relief) stay on it; "Change..." offers the place the tile under the view
  has there.
- **Where it is kept.** The route's scene: a component `RouteAnchor`
  ("Place on the globe") beside `Route` (`map` own_point or msts_map,
  `tile_x`, `tile_z`, `x`, `z`, `latitude`, `longitude`). A scene without
  it is on MSTS's map and is written as before. The build writes the
  `.trk`'s own block `ORTSGeoAnchor` ([vfs.md](vfs.md)); RTS and other
  readers skip it.
- **Who goes by it:** relief, heightmaps by degrees, the overlays, the
  map; in the game the sun's height and the mods' `World.ToLatLon` (the
  server's too). Nothing of it goes over the network: every player reads
  the same route.
- **The map keeps its place in the window:** the lines and the open
  sections over it take half of the window at most and scroll past that.
- Relief is not loaded across the 180th meridian (one line says so).
- **Tests:** `route_geo` (EPSG's published example to a millimetre; there
  and back, scale and angles at the point and 100 km away, the south, 180°;
  the `.trk` block), `editor_dem` (a new project: heights at known metres
  against the ellipsoid's, the undo, a second piece, the build read back;
  a project on MSTS's map as before), `editor_overlay`, `world_scene`,
  `rts_sky`.

**Built 2026-12-21: relief from elevation data, nothing to download by
hand** (testers could not make PNG16 heightmaps).

- **The simple way.** The Ground window's button "Real relief: choose
  on a map..." opens a map of OSM's tiles (the overlays' loader and cache,
  `%LOCALAPPDATA%\openRTS\cache\map-tiles`): the right button drags
  it, the wheel zooms; no search box. A click chooses a tile, Ctrl+click
  adds one, a drag chooses a box; 64 tiles at a time at most (said in
  the window; a box over more is refused). A project with ground: its
  tiles drawn, the map opened over them, they chosen at first (64 or
  fewer). "Load the relief": the editor downloads the elevation itself
  (no key, no account), samples it onto each tile's grid and shows it
  (one line: the heights from and to); "Apply" makes the tiles missing
  and sets the heights, one step of the undo ("Relief from geodata").
  Progress and errors in one line of plain words.
- **An empty project:** the place chosen becomes its start tile's (above).
  On MSTS's map (chosen on purpose, or an RTS route's project) the relief
  goes to that map's tiles: its middle tile becomes the project's start
  (`project.json5` `start_tile`, the route scene's start in the same step
  of the undo), and when it is too far from the route shown to be seen
  there, the window says so and offers "Save, build and open the route
  there" (the editor starts again on it).
- **The Ground window's mode "Real relief (click the tiles)":** a click on a tile
  in the Edit picture, or a drag over several (as "Add ground"), loads
  their relief; a tile with no ground is made. The same preview and
  apply.
- **More settings** (a closed section of the same window):
  - the source: Terrain Tiles (the default), Copernicus GLO-30, or one's
    own files;
  - own files: `.hgt` / `.hgt.gz` and GeoTIFF (`.tif`, `.tiff`; 16- and
    32-bit integers, 32-bit floats; strips or tiles; none, deflate or LZW,
    with predictors; WGS 84 degrees or UTM north and south; BigTIFF too),
    files or folders parted by `;`. A file missing for a place is named
    with its folder in one line ("No file for this place: N53E087.hgt (or
    a GeoTIFF over it) is needed in ...");
  - a place by its coordinates: one field takes "53.76, 87.13" as copied
    from a web map, also with the letters N/S/E/W, degree, minute and
    second signs, Russian "с.ш./в.д."; a wrong text gives one line, never
    a crash; "Show it on the map and choose its tile";
  - with a box: "Only inside the box" (the tiles' ground outside it
    kept); an offset, a multiplier, smoothing (0 to 8 passes), the edge
    blend (metres, easing into the ground kept beside), filling the voids;
    the cache's folder and "Empty the cache (N MB)".
- **Sources** (their addresses, files and terms checked 2026-12-21):
  - **Terrain Tiles** (Mapzen/Tilezen, on AWS's Registry of Open Data):
    `https://s3.amazonaws.com/elevation-tiles-prod/skadi/N53/N53E087.hgt.gz`,
    1° squares of gzipped HGT, 3601 posts a side (1", about 30 m) or 1201
    (3"). A mix of SRTM, GMTED, ETOPO1 and national data by the place;
    its credit is that list (Tilezen joerd's `docs/attribution.md`),
    written whole. The dataset's old page said its S3 tiles are meant for
    use from AWS's own machines: a few squares a user are fine; a mirror
    of ours (content.openrts.dev) if it is used widely (open).
  - **Copernicus GLO-30**:
    `https://copernicus-dem-30m.s3.amazonaws.com/Copernicus_DSM_COG_10_N53_00_E087_00_DEM/Copernicus_DSM_COG_10_N53_00_E087_00_DEM.tif`:
    a Cloud Optimized GeoTIFF of 32-bit floats (deflate, predictor 3,
    tiles of 1024), fewer columns to the north (2400 at 53°). A surface
    model: the tops of trees and roofs (about 2 m above Terrain Tiles in
    the live check). Squares over the sea are missing (404): no data, 0 m.
    Free, commercial use too, with the notice "produced using Copernicus
    WorldDEM-30 © DLR e.V. 2010-2014 and © Airbus Defence and Space GmbH
    2014-2018 provided under COPERNICUS by the European Union and ESA; all
    rights reserved" and its sentence on no liability; no endorsement
    implied.
  - The source's credit is shown in the window and written into the
    project, `Content/ELEVATION_CREDITS.txt` (built into the route with
    it).
- **The cache:** `%LOCALAPPDATA%\openRTS\dem\<source>\N53\N53E087.hgt.gz`
  (or `.tif`), shared by every project; a square once there works with no
  network; a square with no data (the sea) remembered by a `.none` file;
  a damaged file deleted and downloaded again; 512 MB a file at most.
  "Empty the cache" deletes only the sources' folders.
- **The engine:** `editor::load_dem` (`include/openrts/editor/dem.hpp`,
  `editor/src/dem.cpp`, no ImGui): readers of our own (HGT; TIFF, BigTIFF
  and GeoTIFF's keys; LZW; deflate by zlib), UTM by Snyder's series
  (checked against Krüger's to a millimetre), voids filled from around
  them, smoothing; the squares put together at the finest step (4096 a
  side at most), then `TerrainEdit::heightmap` (geographic edges, bicubic)
  changing only the chosen tiles (`HeightmapSettings::tiles`, a clip
  box), the edge blend easing into the ground kept beside. A thread
  (`DemLoader`) with its progress and cancel.
- **MCP:** `terrain_geodata` (action: load, status, apply, cancel, map,
  anchor, open_there; tiles, box, clip, point, map, tile, source, files,
  offset, multiplier, smoothing, feather, fill_voids, cache); `anchor`
  reads the project's place, or with `map` (own, msts), `tile` or `point`
  sets it; `set_tool` takes `terrain_mode` geodata;
  `editor_state.terrain.geodata` holds the settings and the `place`.
- **Tests** (`editor_dem`, offline, made-up data): an HGT read and
  sampled; GeoTIFFs in UTM (north and south; strips and tiles; none,
  deflate, LZW; predictors) give the heights the same place's HGT does;
  voids filled; coordinates read, wrong ones refused; the cache: one
  download, then none with no network; a square of sea; a damaged copy;
  own files: the missing one named; onto MSTS's tiles: heights within
  1 m, only the chosen tile changed, the blend into a kept neighbour, the
  clip box; in a project: one step of the undo, the start tile, the
  credits file, MCP.
- **Live check** (2026-12-21, scratch folders): an empty project, the
  place 53.76, 87.13 (Novokuznetsk). N53E087.hgt.gz downloaded by the
  editor (9 MB): heights 193 to 302 m on the tile, the Tom's valley 200
  to 210 m, hills to the south-west 220 to 240 m. Copernicus over the same
  tile: 199 to 314 m, 2 m higher on average (trees, roofs), the two
  correlated 0.92. The second load came from the cache; "Save, build and
  open the route there" opened the route on that tile.

Still planned:

- **Satellite and aerial images:** one's own, or from sources whose
  terms allow their use in another program (Sentinel-2 at 10 m a pixel,
  open national orthophotos). Google's, Bing's and Esri's do not.
- **OSM data** (railways, roads, water, buildings) from an extract or
  the Overpass API, under the ODbL: "© OpenStreetMap contributors" in the
  route; a database made from it, if shared, under the ODbL as well.
  Used as guides: railway lines under the track tool; roads, water and
  buildings as outlines to place by. Never turned into finished track
  (OSM's geometry is too rough for it).
- **Test:** an OSM guide lies on the ground where the overlay shows it.

## Stage 8: filling the route (plan, 2026-12-20; the brush, rows and the track's aids built 2026-12-25, roads, platforms and fences 2026-12-26)

- Forest and grass brushes (on `vegetation.md`). Built: the scatter brush
  (part 1). Grass, and a renderer of the forest's own, wait.
- Objects along the track and along a free spline: a step, an offset,
  one side or both; random turn and scale within set ranges, a seed.
  Built: rows along the track and along a line of straight legs (part
  2); the random turn and scale are the brush's, a row has none yet.
- Generators: catenary from the track's data; platforms; fences; roads
  as splines. Built: roads (part 4), platforms (part 5),
  fences (part 6).
- Snapping to vertices and to other objects (now: the ground, grid
  steps, the track).

**Built 2026-12-25, part 1 (the scatter brush):**

- **The tool:** "Fill" on the Edit toolbar (I), its window docked with
  the Inspector: the brush, or a row of objects (part 2). The brush has
  a mix of models (dragged from the Assets window, or the chosen
  object's; each with its picture and its share), "Plant" or "Erase"
  (Ctrl in the picture: the other), the radius ([ and ]) and the
  density (instances on 100 m² where it is thickest). Under "More"
  (open as it was left): random turn, size from and to, leaning with
  the slope, the steepest slope, heights from and to, the clearance
  from the track, clearings, the seed.
- **In the picture:** the brush's circle on the ground (green planting,
  red erasing) and a dot for every instance a press there would plant,
  in its model's colour. A press and a drag is a stroke: it plants along
  its path as the mouse goes, and the trees stand at once. One stroke is
  one step of the undo (Ctrl+Z, Ctrl+Y); Esc during a stroke drops it.
- **Where an instance goes** is a matter of the place and the seed, not
  of the stroke. The route is cut into squares, their side
  10 / sqrt(density) metres; each square has one place for an instance
  (anywhere in the middle 60 % of it), a model by the shares, a turn and
  a size, all made of the seed and the square's number. A stroke plants
  the squares within the radius of its path, each once. So the same seed
  over the same ground gives the same forest however it was painted,
  and painting over it again adds nothing. Low noise of the same seed
  thins it into thickets and clearings ("Clearings": 0 even, 1 wide
  clearings); the outer quarter of the circle is thinned to a soft edge.
  Another density is another grid: a new instance keeps 0.4 of its
  square's side from every instance already there.
- **Kept clear:** the track (the clearance from each track's axis, 6 m
  unless set; 12 m at least along a platform), ground steeper than the
  limit (30° unless set), ground outside the heights given, places with
  no ground or over a hole. The track is the track scene's; a route's
  track kept only as its database is not seen.
- **The eraser** takes away the instances of the mix's models inside
  the circle (of any model when the mix is empty); other models' stay.
- **Stored** per tile, as `vegetation.md` part 4 has it:
  `Scatter/<x>_<z>.scatter.json5` in the project, a list of instances
  (its number, model, place to a centimetre, turn in whole degrees,
  size, lean), not objects of the tile's scene: twenty thousand trees
  are a 0.8 MB file (40 bytes an instance) and no rows in the Hierarchy.
  The build writes `Scatter/<x>_<z>.scatter.json5.orc` (a blob
  container, section `SCAT`) and `RouteContent` adds a tile's instances
  to its placements; a tile that has nothing but instances is listed
  too. Ctrl+S saves the changed tiles with the scenes (the status bar
  counts them with the ground's: "N tiles unsaved"); a tile emptied has
  its file removed. A file that is there but cannot be read (another
  program holds it) is told of and never written over, here as in the
  scenes, the ground and the track's numbers. A file's name and the
  `tile` in it must agree: one copied by hand under another tile's name
  is refused by the editor and by the build, as is a name like `05_3`.
- **Drawn** as any placement of the tile: static objects of the route
  streamer, UiDs from 0x80000000 (the scenes' objects from 1, the track
  scene's from 0x40000000). No renderer of their own yet: the levels of
  detail and far impostors of `vegetation.md` wait, as does grass kept
  out of trunks. They are not chosen by a click and have no Inspector.
- **The ground under them:** a Ground brush's stroke (and its undo)
  moves the instances standing there to the new height once the stroke
  rests (10 frames).
- **Limits:** a stroke plants 100,000 at most (the window and MCP say
  so); a radius of 1–500 m; a density of 0.01–400.
- **Tied with the assets' references** ("Asset references", "Moving
  assets" above): a model's "Where it is used" lists the tiles it is
  planted on, with how many; a model moved or renamed goes by its new name
  in them, in the files and in memory, in the brush's mix and the row too.
- **The streamer** (`renderer/src/route_streamer.cpp`): many changes of
  one tile at once (64 and more) are applied in one pass over its
  objects (a stroke of 20,000 was a pass per instance); changes that
  come while a tile is being read are kept and applied when it has
  loaded (they were lost).
- **MCP:** `scatter_stroke` (a stroke along route places with the
  settings given, those left out the window's; one step, "MCP: ..."),
  `scatter_preview` (what a press at a place would plant, by model; the
  circle and the dots shown there for a few seconds, for a snapshot),
  `scatter_state` (how many, the tiles, how many unsaved, a tile's
  models and counts); `set_tool` "fill", `show_window` "fill".
- **Files:** `include/openrts/assets/scatter.hpp`,
  `assets/src/scatter.cpp` (the format), `assets/src/route_content.cpp`
  (built tiles), `project/src/build.cpp` (the build's rule),
  `editor/src/scatter.*` (the brush on the processor),
  `editor/src/fill_tools.*` (the window, the picture, MCP),
  `editor/src/world.cpp` (`set_tile_extras`, `touch_tile`),
  `ui/src/text_fill.cpp` (Russian).
- **Checks:** `openrts.editor_fill` (`tests/editor_fill_test.cpp`): the
  source and the built file read back the same; a stroke, its undo and
  redo; one stroke and two give the same forest, another seed another;
  the shares of a mix; the eraser by model; the track's clearance and a
  platform's; slopes, heights, a tile's border; the preview equals what
  is planted; saving, building, opening again; MCP. Its timing on
  22,564 trees (no window): the stroke 26 ms, handing them to the game
  3 ms, undo 25 ms, redo 16 ms, saving 53 ms (902 KiB), reading 179 ms,
  building 220 ms (275 KiB built), the game's tile 186 ms; 100,000 in
  one stroke 224 ms. Live (2026-12-25, a project made from nothing,
  models of 108–160 triangles, the experimental path, a picture of
  1394 × 730, other builds running on the PC): a stroke of 20,325 trees
  0.07 s through MCP, undo 0.03 s (0.13 s with as many more left
  standing; a stroke of 52,535 is 0.16 s, its undo 0.33 s), saving
  0.04 s; the frame's processor work 3.3 ms and the video card's 5.9 ms
  against 1.6 and 1.6 with no trees; the editor ready 16.5 s after its
  start against 14 s. With 87,600 instances: strokes 0.06–0.2 s each,
  saving 0.1 s (3.9 MB), the frame 15 ms and 9 ms. The built route
  opened by the game with no editor shows them (87,998 placements in
  three tiles).

**Built 2026-12-25, part 2 (a row of objects):**

- **The Fill window's "Row":** one model or prefab (dragged in, or the
  chosen object's) repeated every "Step" metres along the track or along a line
  drawn on the ground: poles, fences, masts. "Offset" from the track's
  axis or the line, the side (left, right, both); under "More": turned
  along the run (on by default; those on the left are turned round, so
  both sides face the run) and a turn more in degrees (without "turned
  along the run" all look that way, 0 north).
- **Along the track:** a click on the track is the row's start, a
  second click its end (later clicks move the end; Backspace or Ctrl+Z
  takes the end, then the start away, Ctrl+Y puts them again). The row follows the track between them
  across the joints, through switches the straighter way, for 30 km at
  most each way from the start.
- **Along a line:** clicks put its corners; a row aside of the line
  keeps its distance round the corners (mitred; a sharp corner's mitre
  is cut at 4 offsets).
- **Before it is placed** every object is shown in the picture where it
  would stand: a post with a tick the way it looks, the run as a line,
  the count and the run's length in the window. "Place" (Enter in the
  picture) makes them, "Start over" (Esc) drops the row.
- **Placed,** they are plain objects of their tiles' scenes with the
  model (a prefab's row: its copies), each on the ground under it (at the track's height where there
  is no ground), all of them one step of the undo and chosen. They are
  not a generator: each can be moved or deleted afterwards. A row has
  5,000 objects at most.
- **MCP:** `row_place` (points, model, along, step, offset, side,
  follow, turn; `preview: true` shows the row in the picture and places
  nothing).
- **Files:** `editor/src/fill_row.*` (the track's run, the rows, placing
  them), the row's part of `editor/src/fill_tools.*`.
- **Checks:** `openrts.editor_fill`: a row every 10 m of 100; both
  sides and their turns; a corner inside and outside; all one way; the
  limit; the track's run across a joint and round a curve; `row_place`
  previewed, placed (one step, chosen), undone, redone; refusals. Live:
  33 masts each side of 1.9 km of double track round a curve (their
  brackets over the tracks), 200 spans of a fence, a fenced yard along
  a closed line.

**Built 2026-12-25, part 3 (the Track tool's aids: a ruler, a track
beside, a curve between straights; players' suggestion, 2026-12-22):**

- **Where:** three buttons in the Track window right under its modes,
  above the library (below it until 2026-12-31, where they were not found):
  "Ruler", "Track beside", "Curve between straights". One is taken up at
  a time (a second press, another mode or Esc puts it down; Esc first
  drops what was begun). While one is, the clicks in the Edit picture
  are its own and the laying waits. They work with the Track tool
  chosen.
- **The ruler:** two clicks. It tells the distance in plan, the metres
  along the track when both points are on one run of it (across the
  joints, through switches the straighter way), the rise and the grade
  (per mille). A point lands on the track's nearest mark within 12
  pixels: a track's end or a joint, a curve's start or end (every
  boundary of an alignment's elements), an alignment's corner (where its
  tangents cross), else the track's axis, else the ground; Ctrl held:
  the place itself. The marks round the cursor are drawn. A third click
  starts over. Nothing in the scene changes.
- **A track beside:** a click on a laid track is its start, a second
  its end (later clicks move the end); the spacing between the axes
  (4.1 m unless set, 1–100 m) and the side, left or right of the way
  from the first click to the second. The new track is an alignment of
  its own at the laid track's heights. Where the run is straights and
  plain curves between them (a transition in, an arc, a transition out;
  either transition may be none), each curve stays a curve: an arc
  about the laid one's centre, its radius less or more by the spacing,
  its transitions shorter or longer by the square root of the radii's
  ratio (their shift, L²/24R, then stays the same, which is what keeps
  the arcs about one centre). Along a transition the spacing is then
  off by millimetres (0.5 mm beside R 600 with transitions of 80 m);
  were it off by more than 8 mm, and for other track (a run that starts
  or ends on a curve, a compound curve, formulas' transitions, a kink
  at a joint), the offset is fitted with arcs within half a millimetre
  (`track::fit_alignment`, the lines' way). Laid of an installation's
  pieces a track turns a little at every joint, and is a millimetre or so
  aside: fitted as closely as that, the line beside ran in a zigzag of
  5–40 m radii. Where the laid track turns at a point, the turn is spread
  over metres, the line within 3 cm of its offset (400 stretches on each
  of four routes: half of them within 5 mm, their sharpest radius 0.93 to
  0.98 of the laid track's own). A step aside at a joint that would turn
  the line sharper than 80 m is refused: end the stretch before it. A
  spacing the curve has no
  room for on its inside is refused. Before it is laid the run and the
  new line are shown with the new track's length and sharpest radius;
  "Place" (Enter) lays it: one step of the undo, its ends joined to the
  free ends they meet (1 cm, 0.5°).
- **A curve between two straights:** a click on each. Each straight is
  followed from its click to its free end on the corner's side; the
  corner is where the ends' lines cross. The curve is an arc of the
  radius given with transitions of the length given (the same
  `plan_alignment` as drawing). A straight that ends short of the curve
  is reached by the new track's own straight; one that runs past the
  curve's start is shortened to it: a drawn one only (an alignment, not
  a line of several tracks, a library piece or a formula), within its
  last straight, only when nothing stands on the part that goes, and at
  its start only when nothing stands on the track at all (objects, speed
  posts and crossings are kept by their metres from the start). The new track is one alignment from the one end to the other,
  joined to both; its heights run from the first's end to the second's,
  their grades kept at the ends (vertical curves of the Track window's
  radius, less where there is little room); its outer rail's cant is the
  window's, 0 unless set ("A curve in parts" below). Refused with
  the reason in the window: parallel straights, a place on a curve, one
  straight twice, a radius or transitions too long for the turn or for
  the straights, an end that is joined already. Shown before it is laid
  (the curve, its tangents to the corner, the turn, its length, how
  much each straight grows or shrinks); "Place" (Enter) lays it, one
  step of the undo with the straights' shortening in it.
- **MCP:** `track_measure` (from, to, snap; `show`: the ruler taken up
  with the two points), `track_beside` (from, to, gap, side, preview),
  `track_curve_between` (first, second, radius, transition,
  transition_out, cant, in_parts, beside, beside_gap, preview). A preview lays nothing; with the Track tool
  chosen it is shown in the picture as after the clicks (Enter there
  lays it).
- **Files:** `editor/src/track_aids.*`; `TrackTools::more_ui` (what the
  Track window draws under its modes); the track's run with its poses
  in `editor/src/fill_row.*`.
- **Checks:** `openrts.editor_track_aids`
  (`tests/editor_track_aids_test.cpp`): the ruler's numbers, the marks
  it lands on (a joint once, curves' ends, corners), a corner to its
  curve's start equal to the tangent, 450 m along the track across a
  joint; a track beside on the inside and the outside of a curve with
  transitions (its radius, its length shorter or longer by the turn's
  share of the spacing, the spacing all along) and of one without, from
  the middle of an arc (fitted), a curve with no room refused; beside 18
  pieces with kinks and steps at their joints (no zigzag, 3 cm at most, the
  radius near theirs), a step of 9 cm refused; a curve
  between two straights short of it and between two that cross (one
  shortened at its end, one at its start, its grade kept), undone and
  redone, what is refused; the MCP tools and their previews. Live: 25°
  at R 600 with transitions of 80 m between two straights 77 m and 127 m
  short of it (joined to both), then 1.94 km of second track 4.1 m
  beside (R 595.9, three points, 0.5 mm off).

**Built 2026-12-31 (a curve in parts, its cant, a second track, moving
track; players' suggestion):**

- **Cant in "Curve between straights":** the field "Cant, mm". The outer
  rail rises along the transitions and holds round the arc; the run-out
  (mm a metre) is written beside it. The rules are the project's own for
  alignments (`track_limits`): the greatest cant and the steepest
  run-out; with no transitions there is nowhere for it to rise, said
  before it is laid.
- **The second track at once:** below, "Second track": none, left or
  right, and the spacing in the curve. Only the sides are given where
  both straights have free straights of a second track beside them; the
  second arc is about the first one's centre, its radius and transitions
  fitted to its own straights and shown. A line of several tracks
  (`TrackBundle`) works as one straight: a curve is laid for each of its
  tracks. All of it is one step of the undo. Once laid the window has "A
  track beside this curve": "Track beside" with this curve taken whole.
  The same button is on any curve's card.
- **What a curve is made of:** the Inspector shows a drawn track's plan
  as a strip and rows: straight, transition, arc, with their lengths,
  radii and cant. A row (or a second click on the chosen curve in the
  picture) chooses a part: it is lit, and its length, radius and cant are
  edited apart. The part's start stays; the curve's end, if it moves,
  parts from its neighbour, which is said.
- **Taking apart and putting together:** "Take apart" makes several of
  one alignment: straights, transitions and arcs, each an object of its
  own joined to its neighbours. "Put together" makes one alignment of the
  parts chosen in a row (or of the whole curve). Place, heading,
  curvature, cant and height at the joints are the same: 0.1 mm in plan
  and 0.05 mm of cant, else it is not done. Track objects, posts and
  signals go to the part they stand on, their place in the world the
  same. "Lay it in parts" in the curve's window does it as it is laid,
  and is remembered. Old projects do not change: in the file these are
  the same `TrackAlignment`.
- **Move and Rotate:** the tools work with track and with the objects on
  it as with ordinary objects (they had no arrows before). The arrows
  stand on the track itself where it is seen. The turn is about the
  vertical. Chosen track moves with what stands on it. A joint with a
  neighbour not chosen parts: an orange ring at each and "Joints parted:
  N" while dragging, and a line after; with a chosen neighbour it stays.
  A free end that comes to another free end lands on it by the magnet (a
  green ring, "Joints made: N"), its place and a small turn fitted; no
  magnet with Ctrl. An object on the track moved by hand stays on the
  track (within 10 m) with its offset. One movement is one step of the
  undo, the joints with it.
- **Scale** is not for track: there is one gauge. The tool's line says so.
- **The chosen track** is outlined along its ballast, a line at each edge
  and one across each end (the active one yellow, the others blue), not by
  its model's box: of a line of several tracks and of a switch the edges
  all round. Its points are as close as the curve asks; far off, where the
  edges are one line, the axis alone (`editor/src/track_outline.*`).
- **MCP:** `track_parts`, `track_part_edit`, `track_take_apart`,
  `track_put_together`, `track_move` (objects, east, up, north, turn,
  about, magnet).
- **Files:** `track/parts.*` (an alignment's parts, put together and
  taken apart without the editor), `editor/src/track_parts.*`,
  `editor/src/track_move.*`, `editor/src/track_aids.*`.
- **Checks:** `openrts.track_parts`, `openrts.editor_track_parts`,
  `openrts.editor_track_aids`.

**Built 2026-12-26, part 4 (roads):**

- **Where:** the Fill tool's third mode, "Road"; the tool taken with a
  road chosen opens in it. The window has the
  surface (asphalt, concrete slabs, gravel, dirt), the width, the white
  lines (none, the middle one, the edges' too; asphalt and slabs only)
  and the shoulder. Under "More": a material of the project's own (or
  drop one on the road in the picture), how many metres its picture
  covers, the length of the hills smoothed out, the steepest climb, the
  rounding at a junction. What is set is the chosen road's, and the next
  one's when none is chosen.
- **Drawing:** click where it begins, then its points; Enter or a double
  click ends it, Backspace takes the last point back, Esc drops it all.
  From the first move of the mouse the picture shows the road itself on
  its own ground, not a line. A bend takes as much room as its
  neighbours leave (or a point's `radius`). The window's changes are
  seen at once on the road being drawn.
- **Changing:** a click on a road chooses it; its points are dragged, a
  drag of the road between two points puts one in, Backspace over a
  point takes it away. A click on an end goes on from there. An end put
  on another road's end: the two become one road when they are alike,
  else they meet at one height. The gizmo, the Inspector, copying and
  deleting work as on any object.
- **One object, one step.** A road is one object of the track scene
  (`TrackRoad`, `track/road.hpp`): its points, its settings, and what is
  worked out when it is laid (`levels`, `crossings`, `joins`). Its
  ground is changed in the same step of the undo. A road being drawn is
  one unfinished step: another tool, Ctrl+S or the question "Save the
  changes?" end it, it is never lost.
- **How it lies:** the ground along the axis with its waves shorter than
  "Smooths out hills shorter than" taken out, no steeper than the
  steepest climb, through the rail heads of the tracks it crosses and
  the surface of the roads it joins. The ground is brought to it as to a
  track (`ground_to_track`): a bed as wide as the road and its
  shoulders, slopes 1 to 1.5, no more than 12 m up or down. The tracks
  and the other roads there are neither buried nor undercut. A track 3 m
  or more over or under the road is a bridge's or a tunnel's: no
  crossing there (the bridge is a model the author places).
- **Its ground is remembered** while the project is open: a road moved
  or deleted gives back the ground as it was, where nobody has worked it
  since. After the project is opened again the ground is taken as it is.
- **When anything under it changes** the road is laid again within the
  same step: the track moved, raised or deleted, another road it joins
  changed. A new name or material lays nothing. "Lay on the ground
  again" does it by hand after the ground was worked with the brushes.
- **A level crossing** comes by itself where the road meets a track at
  30° or more: the road at the rail heads, in the plane of the track's
  cant and grade, a deck of concrete panels (planks on gravel and dirt)
  between the rails and 2 m from the axis outside, with grooves for the
  flanges along both rails, on a curve too. The window offers "Place the
  crossing's barriers": a level crossing object for the tracks side by
  side, of the model chosen in the Track objects tool.
- **Junctions:** an end on another road's side is rounded to its edge by
  arcs; that road's edge line stops there. An end that goes past the
  road by less than 8 m stops at it: no stub on the far side. Two roads
  across each other are flat there and their lines stop; the better
  surface goes through (asphalt and slabs, gravel, dirt), then the
  wider, then the older, and the other follows its height.
- **No trees on it:** the scatter brush's instances on a new road are
  taken away in its step; MSTS forests plant nothing on it (they are
  planted again half a second after a road is let be); no grass grows
  through it.
- **What stands on it:** objects put down with the mouse, "onto the
  ground", a row of objects and MCP's `object_create` without `y` stand
  on the road's surface; the driver on foot walks on it.
- **Drawn** as pieces of some 100 m, three levels of detail each
  (`formats::StructureShape`, made in `track/src/road_shape.cpp`, drawn
  by `renderer/src/structure_shape.cpp`), by the same code in the editor
  and in the game: no model files are written and the built route needs
  no project. The surfaces are worked out by openRTS
  (`renderer/src/structure_surfaces.cpp`): grain, cracks, patches, slab
  joints, wheel tracks and the wear of the whole width, which does not
  repeat with the picture. The RTS renderer draws the colour alone, the
  experimental one with relief, roughness and snow.
- **"Problems":** a track crossed at less than 30° (no deck), a crossing
  with no level crossing's object, a road along a track where its trains
  go, one steeper than asked (its crossings force it), a track gone from
  under it.
- **MCP:** `road_draw` (points, the settings, `preview`), `road_finish`
  (`keep`), `road_set` (settings, points, `again`, `crossings`),
  `road_list` (`id`: with its heights). `road_draw` with `preview` needs
  the tool in its mode: `set_tool` `fill` with `fill_mode` `road`
  (`brush`, `row`).
- **Files:** `track/src/road.cpp`, `road_shape.cpp`, `road_check.cpp`;
  `editor/src/road_lay.cpp` (laying and its ground),
  `editor/src/road_tools.cpp` (the tool, the window, MCP).
- **Checks:** `openrts.road` (the line, the heights, the crossings and
  joins, the mesh with no gaps between its pieces and its grooves clear
  for the flanges on a curve, the surfaces), `openrts.editor_road` (in a
  project: drawn, dropped, undone and done again with the project's
  files the same to the byte, points, ends, two roads made one, the
  track moved under it, side roads, trees, the built route, MCP).

**Built 2026-12-26, part 5 (platforms):**

- **Where:** the Fill tool's fourth mode, "Platform"; the tool taken with
  a platform chosen opens in it. The window has the station and the
  platform's name, the height over the rails (200, 550 or 1100 mm), the
  width, "An island, to the track beside" and the surface (asphalt,
  paving, slabs). Under "More": the models along it, the railing, the
  yellow line and the tactile paving, a wall or posts under the edge, a
  ramp, stairs or a wall at each end, any other height, its own distance
  from the track, a material of the project's own.
- **Placing:** a click on the track where it begins, a click where it
  ends. From the first metre the picture shows the platform itself on its
  own ground, along the track between the two, on the side the mouse is
  on; its length keeps to whole metres. Enter ends it, Esc drops it.
- **Changing:** a click on a platform chooses it; its ends and its back
  are dragged by their handles, the settings in the window are the chosen
  one's. "To the other side of the track", Tab does the same; the gizmo,
  the Inspector, copying and deleting work as on any object on the track.
- **One object, one step.** A platform is one object on the track: its
  `TrackAttachment`, `TrackPlatform` (the name and the station, what the
  activities and the timetables know) and `TrackPlatformBody` (what is
  built, `track/platform_body.hpp`). Its ground is changed in the same
  step of the undo. A platform of the track that has nothing built (a
  converted route's) has the button "Build this platform" in the Track
  objects tool: along its stretch, on the side the other tracks leave
  free.
- **Its edge** goes along the track as the trains do, over the joints and
  through the switches, measured in the plane of the canted rails: 1.920
  m from the axis for a platform over 200 mm high, 1.745 m for a low one,
  36/R m more on a curve of the radius R (GOST 9238; the same numbers in
  the TSI INF, 4.2.9.3). The track moved, raised or bent: the platform
  goes with it by itself, its ground in the same step.
- **An island** takes its far edge from the track beside, so its width is
  what the two tracks leave. A new platform wider than the room up to the
  next track becomes one by itself. "A platform for the other track too"
  puts a `TrackPlatform` with the next name on the other track, abreast of
  the first.
- **The ground** under it and a step behind it is flat, 0.375 m under the
  rail heads; slopes, what is remembered of the ground before it, the
  tracks and the roads beside are as with the roads (part 4). Roads and
  platforms do not bury or undercut each other.
- **Things along it:** a model from the Assets window, its step, where the
  first one stands, how far from the edge, its turn. None are put there
  unasked. A prefab does not go there: a row of objects (part 2) does, it
  stands on the platform's surface. So does everything put down with the
  mouse, "onto the ground" or by MCP without `y`; the driver on foot
  walks on it, up its ramps and stairs too.
- **Drawn** as the roads are (`track/src/platform_shape.cpp`): the coping,
  the yellow line, the tactile strip, the wall or the posts with their
  beams, the railing, in pieces of some 100 m, three levels of detail.
- **"Problems":** a platform on no track, one the track ends before, an
  edge inside the clearance of its own track or of another, one standing
  on a track or at a switch, an island with no track beside, one narrower
  than 1.5 m, shorter than a metre.
- **Not yet:** `TrackPlatform` lives on one node of the track's database:
  the built route's activities know a platform over a switch up to the
  switch only (the platform itself is built whole). No canopies: they are
  models the author places.
- **MCP:** `platform_list` (`id`), `platform_place` (from, to, the
  settings, `preview`), `platform_finish` (`keep`), `platform_set`
  (settings, name, station, length, side, `first`, `last`, `second`).
  `platform_place` with `preview` needs `set_tool` `fill` with
  `fill_mode` `platform`.
- **Files:** `track/src/platform_body.cpp`, `platform_shape.cpp`,
  `platform_check.cpp`; `editor/src/platform_lay.cpp` (its ground),
  `editor/src/platform_tools.cpp` (the tool, the window, MCP).
- **Checks:** `openrts.platform` (the edge by the clearance on a straight,
  a curve, a cant, over joints and switches, the island, the mesh with no
  gaps, the things, "Problems"), `openrts.editor_platform` (in a project:
  placed, dropped, undone and done again with the project's files the
  same to the byte, dragged, the track moved, an island, one of the track
  built, roads beside, trees, the built route, MCP).

**Built 2026-12-26, part 6 (fences):**

- **Where:** the Fill tool's fifth mode, "Fence"; the tool taken with a
  fence chosen opens in it. The window has the kind (concrete panels,
  corrugated sheets, wire mesh, railing, wall), the height, how far apart
  the posts are, and "On a slope": in steps or along it. Under "More": the
  sheets' colour, a material of the project's own.
- **By points:** a click a point, a double click or Enter ends, Backspace
  takes the last one back, Esc drops it. An end lands on another fence's
  end or corner near it (Ctrl: not). **Along the track:** a click beside
  the track where it begins, that far from the axis it goes, a click where
  it ends; the track moved, it goes with it by itself.
- **Changing:** a click on a fence chooses it; its points (its ends along
  the track) are dragged, a drag between two bends it there, Backspace
  over a point takes it away. "Add a gate": a click where it is to be; it
  is dragged along the fence, its width is in the window.
- **One object, one step:** a `TrackFence` (`track/fence.hpp`), with a
  `TrackAttachment` when it is along the track.
- **On the ground:** the posts are evenly apart between two corners, near
  the step asked for, one on each side of a gate; a concrete panel's
  plinth, a wall and the posts go under the ground everywhere, in a hollow
  too. The game has no ground when it places a fence, so the fence keeps
  the heights along it (`levels`, each metre); any step that changes the
  ground, a road or a platform under a fence sets it down again in the
  same step of the undo. It stands on a road and a platform it crosses.
- **Drawn** as the roads are (`track/src/fence_shape.cpp`), in pieces of
  some 100 m; the sheets have their real profile from near, painted on the
  right of the way the line goes, the posts and the rails on the other
  side. A mesh and a railing are not drawn past 500 m.
- **"Problems":** a fence nearer the axis of a track than 2.45 m (one up to
  1.15 m high: than a platform's edge), across a track, across a road with
  no gate there, on no track.
- **Not yet:** the gates are openings: their leaves are models the author
  places. A ready row of models is the "Row" mode (part 2), as before.
- **MCP:** `fence_list` (`id`), `fence_draw` (`points`, or `from` and `to`
  beside the track; the settings, `gates`, `preview`), `fence_finish`
  (`keep`), `fence_set` (the settings, `points`, `gates`, `from_axis`,
  `first`, `last`). `fence_draw` with `preview` needs `set_tool` `fill`
  with `fill_mode` `fence`.
- **Files:** `track/src/fence.cpp`, `fence_shape.cpp`, `fence_check.cpp`;
  `editor/src/fence_tools.cpp` (the tool, the window, MCP).
- **Checks:** `openrts.fence` (the posts, the corners, the gates, beside a
  track in a curve, the mesh of each kind, in steps and along the slope,
  the scene, "Problems"), `openrts.editor_fence` (in a project: drawn,
  dropped, undone and done again with the files the same to the byte,
  points, gates, a hill and a road under it, the track moved, the built
  route, MCP).

**Built 2026-12-31 (figures):**

- **Create → Figure:** a cube, a plane, a wedge, a cylinder, a sphere,
  stairs. It follows the mouse over the ground and the other figures; a
  click puts it, Shift puts one more, Esc puts it away. Afterwards it is an
  object like any other: chosen, moved, turned, copied, put into a prefab,
  undone.
- **The size** is in metres, never a scale, so a picture is not stretched:
  the fields of the Inspector's "Figure" card, or the small squares at the
  figure's sides in the Select and the Scale tool (Ctrl turns the snapping
  round). The other side and the pictures stay where they are. The gizmo of
  the Scale tool is left for groups and models.
- **The material** is one of the project's own (3.1): dragged from the
  "Materials" window onto a face (Ctrl: onto the whole figure), or chosen in
  the card for the face chosen with one more click on it. A picture lies by
  metres: how many one covers, its shift and its turn; "Fit to the face"
  lays it once over the whole face. A face with no material is light grey
  with a line every metre. A material renamed or moved takes the figures'
  faces along; one deleted leaves its name in the scene, and the build says so.
- **The data** is the scene's `Block` (`scene.md`, "Blocks"): faces, not a
  kind of figure, so a cube and a drawn block are the same thing.
- **In the built route** there are no figures: the tile's blocks are put
  together into ordinary models, `Blocks/<x>_<z>_<n>.s` (in the squares of
  128 m, by their materials), so an older game shows them too. Faces that
  lie wholly against or inside other blocks are left out. The materials are
  written into the models. A scene without blocks is built as before, byte for byte.
- **Drawn** by both renderers as any object is, with shadows; a material's
  see-through and cut-out modes work without the experimental path as well.
- **Not yet:** the game's traveller on foot and the camera pass through
  figures as they do through every model; a face lying over part of another
  is not cut, only whole hidden faces go.
- **MCP:** `figures_list`, `figure_create` (kind, size, place, material),
  `figure_edit` (size, sides, a face's material, step, shift, turn, `fit`).
- **Files:** `scene/src/block.cpp` (the geometry), `assets/src/block_model.cpp`
  (what is drawn), `project/src/block_models.cpp` (the built models),
  `editor/src/block_tools.cpp` (the menu, the handles, the card, MCP),
  `editor/src/picture_view.hpp`.
- **Checks:** `openrts.scene_block` (the geometry, the pictures by metres,
  reading and writing), `openrts.project_block_models` (put together, hidden faces,
  a build and an incremental one, bytes), `openrts.editor_figures` (put,
  dragged, a material dropped, undone, a prefab, MCP).

**Built 2026-12-31 (blocks):**

- **The Block tool** (O) draws a block over a grid: drag the base (or click
  its two corners), move up for the height, click. The grid's step is 0.1,
  0.25, 0.5 or 1 m, by the window's buttons or by `[` and `]`; Ctrl: a
  centimetre. The sizes are shown at the edges. Over the ground the grid is
  the tile's, over a block's face it is that face's, so blocks fit together.
- **Faces:** a face is dragged out or in; with Shift a new block comes out
  of it. **Edges** and **Corners:** a click takes one, Shift adds one, the
  arrows move them. A block stays convex: a move that would bend it
  inwards is not made, and the tool's line says why.
- **Cut:** a line drawn over a face cuts the block straight in; both parts
  stay, or one (the other is shown red).
- **The window** has the rest: pull a face out by metres, make a block
  hollow with walls of a given thickness (a chosen face stays open), make a
  cylinder's or a sphere's sides flat so that its corners can be moved.
- **"Save as a model":** the chosen blocks become `Models/<name>.glb` with
  its materials file beside it, an ordinary model of the project; once it is
  built it takes their place. Undone in two steps: the blocks back, then the
  model's files gone.
- **No cutting of one block out of another** (no CSG): walls and openings
  are made of several blocks.
- **MCP:** `block_edit` (`corners`, `move_face`, `move_corners`,
  `make_flat`, `cut`, `extrude`, `hollow`, `save_model`), `set_tool` with
  `block`, `block_mode` and `grid`.
- **Files:** `editor/src/block_edit.cpp` (the tool, the window, MCP),
  `assets/src/block_export.cpp` (the model's file).
- **Checks:** the same three tests: drawing, faces, edges and corners by
  the mouse, a cut, a hollow box, a saved model in the blocks' place.

## The acceptance test: a whole route (plan, 2026-12-20)

openRTS has a route editor of its own once this goes through with no
TSRE, no JSON5 edited by hand and no converter outside it:
1. an empty project;
2. real ground imported;
3. 10–15 km of track with two stations;
4. one's own models and materials imported;
5. infrastructure, signals and surroundings placed;
6. the route built;
7. handed to another player;
8. a network game on it.

Needed for it beyond stages 6–8:
- **Network games on openRTS routes** (now only the hash check; "Later").
- **Signals on a route made from nothing:** RTS's logic needs
  `sigcfg.dat` and `sigscr.dat`, and the installed routes' files may
  not be copied (their authors' rights). A set of openRTS's own, or native signals
  (`native-signalling.md`).
- Trains on it: a placement (`placements.md`) is enough, no activity.

## Big routes: modules, generated stretches, far zones (idea, 2026-12-20)

The user's ideas (2026-12-20); written down to plan, nothing built. The
example wanted: Київ — Дніпро (the train 079/080) as a real line.

- **Stations as modules, a route as a puzzle.** Київ-Пасажирський, Львів,
  Дніпро-Головний each a module: its tiles, track, signals and
  surroundings. A player puts together the ones they want; the stretches
  between them join them.
  - A module has **ports**: the track ends at its throats where a stretch
    joins, each with its place, direction, height, number of tracks, the
    kilometre and the block type.
  - Modules stand at their real coordinates (the tiles are tied to the
    Earth), or in a chain with shortened stretches (a setting of the
    assembled route).
- **Stretches generated or authored.** A stretch between two ports is made
  from a description: length, the profile from elevation data (stage 7),
  the curves along OSM's railway as a guide, the number of tracks, the
  block type, sidings and block posts. An authored stretch may later
  replace a generated one.
  - **Replacing must not break anything** (the user, 2026-12-20): the
    timetables, the stations' ids and the neighbouring modules stay as
    they were. So stations, ports and tracks have stable ids of their own
    (never derived from geometry); timetables refer to stations and ports,
    not to positions or kilometres; the two ports are the stretch's whole
    contract with its neighbours.
- **Big jobs for an AI over MCP** (the user: "lay 100 km of track and a
  little surroundings by asking an AI"). MCP tools at the level of a job,
  not of a sleeper: "lay a line from port A to port B along this guide by
  these rules", "fill the stretch's surroundings within N m by these
  rules". The editor's own generators do the work (seeded, repeatable)
  and answer with a summary and a preview to accept or undo, so the AI's
  part stays a few calls, not thousands.
- **Far zones.** Along a stretch the view reaches 4 km to each side, more
  from a line on a height. Near the track: objects and forest placed by
  the generators; farther: sparse impostor forests and fields; at the
  horizon: a coarse far terrain ring from elevation data
  (`research-leads.md`, 4), its radius by the eye's height.
- **The city around a station**, the hardest: near the track and the
  station square authored by hand or as prefabs; the blocks beyond made
  from OSM (`research-leads.md`, 2); a coarse far city.
- **Reproducible:** every generated piece keeps the generator's version,
  its settings, the seed and the source data's date; the built route
  holds the result, so all players see the same.
- **Licences:** OSM (ODbL), each elevation and image source's own terms,
  and modules by different authors, each under its licence (stage 6's
  packages).
- **Order:** after the acceptance test. First modules with ports and one
  generated stretch between two modules; then the MCP jobs; then the far
  zones; the city last.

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
- the status line says "MCP: port N" while it waits for a client, then
  "MCP: <client>";
- a read-only mode.

**Running calls.** The HTTP thread queues a call; the main thread runs it
between frames. A capture waits for the next frame drawn. A call that ends
in an exception takes back what it began (a stroke, a preview, an open step);
what the person holds stays.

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
  `renderer_capabilities` (the graphics device, docs/renderer-capabilities.md), `snapshot`
  (with `windows`: the whole editor window as drawn, its windows,
  menus and the picture's attribution in it, 2026-12-18),
  `set_camera`, `set_preview`, `play_control`, `switch_tab` (Edit, Play
  or Map), `select` (a
  Select click at a point of the Edit picture, or nothing chosen),
  `set_tool`;
- stage 2: finding assets, "where used", importing and importing again,
  building the route, converting. Built (2026-12-09): `assets_find` (the
  project's sources with their build state, or the game's files under a
  folder), `asset_used_by` (every file of the project naming it, with the
  field, the line and the scene's object; 2026-12-25, in place of the
  search over objects and `.s` alone), `asset_needs` (what a file needs and
  where each name leads), `asset_move` (a move with the references
  rewritten), `assets_moved_outside` (files moved in Explorer),
  `assets_view` (what the "Assets" window shows), `asset_reimport`,
  `build_route`, `route_convert`, `asset_picture`; (2026-12-25)
  `pack_route` (the built route to `<id>.zip`), `project_new` (a new
  project, opened), `project_recover` (2.6), `materials_list`, `material_read`, `material_edit`,
  `material_apply`, `material_drop` (3.1), `asset_import`,
  `asset_import_settings` (2.3);
- stage 3:
  - objects: the tree (by pages), reading an object, creating one from an
    asset at a point, fields, components, deleting, duplicating, the
    parent, the choice, saving, undo and redo;
  - terrain: heights at points, a brush stroke, a heightmap, an overlay,
    painting a layer. Built (2026-12-18): `terrain_heights`,
    `terrain_stroke` (every brush, painting too), `terrain_import`,
    `terrain_overlay`; (2026-12-20) `terrain_add_tiles`,
    `terrain_remove_tile`, `terrain_trash`, `terrain_trash_restore`,
    `terrain_trash_delete`, `terrain_new_ground`; (2026-12-31)
    `terrain_covers`, `terrain_fill`; (2026-12-21)
    `terrain_geodata` (stage 7); (2026-12-27) `terrain_overlay` with layers
    of marks and lines (3.4);
- stage 4: connectors near a point, a section to a connector, a free
  stretch, a stretch by formulas, a line of several tracks, checking the
  track. Built (2026-12-18): `track_library`, `track_connectors`,
  `track_lay_piece`, `track_draw`, `track_formula`,
  `track_formula_to_alignment`, `track_bundle`, `track_bundle_split`,
  `track_check`, `track_limits`;
- stage 5: an object onto the track, a signal's type, making pickets.
  Built (2026-12-18): `track_signal_shapes`, `track_place_signal`,
  `track_object_attach`, `track_signal_head`, `track_check_signals`,
  `track_signal_values` (2026-12-28);
  `track_speed_post_models`, `track_place_speed_post`,
  `track_speed_post`, `track_chainage` (part 3); `track_place_platform`,
  `track_platform`, `track_level_crossing_models`,
  `track_place_level_crossing`, `track_level_crossing` (part 4);
  `track_turnout` (part 5). The placing tools take `track` (2026-12-25):
  the track object the thing goes on, between tracks side by side;
  `train_paths`, `train_path_draw`, `train_path_edit`,
  `train_path_reverse` (part 6); `play_control` with `path` and
  `from: "view"` (part 7); `terrain_to_track`, `track_draw` with
  `profile` and `max_grade` (part 8); `contact_lines`, `contact_line_draw`,
  `contact_line_edit`, `contact_line_mast`, `contact_mast_place`,
  `contact_line_hang`, `contact_mast_points` (part 9).
- stage 6: assets. Built (2026-12-25): `prefab`, `asset_used_by`,
  `asset_needs`, `asset_move`, `assets_moved_outside`, `assets_view`.
- stage 8: a brush's stroke, a row of objects, the track's aids. Built
  (2026-12-25): `scatter_state`, `scatter_stroke`, `scatter_preview`
  (part 1); `row_place` (part 2); `track_measure`, `track_beside`,
  `track_curve_between` (part 3); `track_parts`, `track_part_edit`,
  `track_take_apart`, `track_put_together`, `track_move` (2026-12-31, a
  curve in parts and moving track); `road_draw`, `road_finish`, `road_set`,
  `road_list` (2026-12-26, part 4); `platform_list`, `platform_place`,
  `platform_finish`, `platform_set` (2026-12-26, part 5); `fence_list`,
  `fence_draw`, `fence_finish`, `fence_set` (2026-12-26, part 6);
  `figures_list`, `figure_create`, `figure_edit`, `block_edit` (2026-12-31,
  figures and blocks).
- signalling. Built (2026-12-31): `signalling_build`,
  `signalling_questions`, `signalling_answer`, `signalling_edit`,
  `signalling_check`, `signalling_station`, `signalling_rule`,
  `signalling_edits`.
- cars (`car-editor.md`). Built (2026-12-25): `car_data`,
  `car_data_set`, `car_data_reset`, `car_data_save`; `car_open`,
  `car_tree`, `car_view`, `car_place`, `car_attach`, `car_mirror`.

**Resources:** the editor's documents, a tile's scene, the log. Built
(2026-12-09): `openrts://editor/state`, `openrts://editor/log`,
`openrts://editor/docs/{editor,scene,assets}` (a release's
`sdk/editor/*_en.md`, a build's `docs/`), and the template
`openrts://editor/scene/{tile_x}/{tile_z}` (`resources/templates/list`;
`…/scene/route` the route's scene, `…/scene/track` the track scene): a
live scene as its file has it, the unsaved edits in it.

**Graphs** (2026-12-31): `graph_open`, `graph_read`, `graph_edit`,
`graph_check`, `graph_history`, `graph_view`, `graph_preview`:
`graph-editor.md`, "MCP".

**Texts:** interface and log strings through `tr()`/`trf()`, in Russian
first. The tools' descriptions for the model are in English.

**Checks:**
- a unit test: `initialize` → `tools/list` → a call that makes an object
  → undo;
- a test of HTTP parsing and of refusals without a token or with a
  foreign `Origin`;
- a live run with `curl` and Claude Code.

## Later

Moved to stages 6–8 (2026-12-20): prefabs, renaming with "where used",
GeoTIFF and HGT, forest and grass, catenary from the track, roads as
splines.

- **The editor:**
  - the Scene and Game views at once;
  - windows on other monitors;
  - HDR output and VR in the editor;
  - snapping to vertices, outlines of the chosen objects, overdraw and
    shadow cascade views.
- **Signals and infrastructure:**
  - signals of openRTS's own, as an experiment;
  - procedural rails, sleepers and ballast.
- **Terrain:**
  - one's own overlays baked into layers (OSM tiles never);
  - objects get an explicit "stands on the ground" property: a model's
    origin may sit mid-height (a lamp post), so the 1.5 m test of "Keep
    objects on the ground" can be wrong (the rule stays until then, the
    user, 2026-12-18);
  - MSTS routes on CDLOD once the captures match.
- **Content:**
  - path, activity and timetable editors;
  - train and cab editors;
  - Luau tools;
  - the ZDS converter writing openRTS projects.
- **Network games and saves** on openRTS routes, beyond the hash check.
- **Track tools** (players' suggestion, 2026-12-22). Built already: drawing
  through clicked corners, each with its radius and transitions, the legs
  trimmed to the curve; heights from the ends with vertical curves; lines
  of 2-4 tracks on one axis at a given spacing (`TrackBundle`). Built
  2026-12-25 (stage 8, part 3):
  - a ruler: the distance between two points (a curve's corner to its
    start, say);
  - a curve between two laid straights: transitions and arc from a radius
    and lengths given, the straights shortened or lengthened to it (a
    straight is shortened only when it was drawn; the transitions' two
    lengths differ only through MCP);
  - a track beside a laid one at a given spacing, left or right of its
    axis.

  Wanted still:
  - laid track edited by its points: its ends moved, its length changed,
    a point added mid-track (cut there, for a turnout), a point's height
    (the profile).
- **Editing together** (players' suggestion, 2026-12-11): several
  people on one map over a local network or the internet. The hard part
  is keeping copies in sync and settling conflicting edits (who holds a
  tile or an object, what is merged, what is undone).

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
  projection into `formats/msts_geo.hpp` (made for 3.3's heightmaps: a
  point's route place and back; the converter still has its own).
- `formats/src/route_geo.cpp`: where a route is on the globe, by its own
  point or MSTS's map (stage 7).
- `editor/src/terrain_edit.cpp`, `terrain_tools.cpp` and
  `viewer/src/editor_brush_decal.cpp`: the terrain tools (3.3).
- `editor/src/overlays.cpp`, `overlay_tools.cpp`,
  `viewer/src/editor_overlay_decal.cpp` and `platform/src/http.cpp`: the
  map overlays (3.4).
- `editor/src/material_library.cpp`, `material_window.cpp`,
  `picture_maker.cpp`, `assets/src/material_preview.cpp`,
  `project/src/materials.cpp` and `core/src/json5_edit.cpp`: the shared
  materials (3.1).
- `assets/src/terrain_holes.cpp`: a tile's holes and what covers them;
  `renderer/src/terrain_renderer.cpp`: MSTS tiles' hidden quads left
  out, the uncovered holes told (3.5).
- `track/src/*.cpp`: the track's model and the converter's track scene
  (stage 4, part 1); `tools/route-convert/src/route_convert.cpp` writes
  it. `track/src/network.cpp`, `magnet.cpp`, `drawing.cpp`,
  `editor/src/track_tools.cpp`, the track scene in
  `editor/src/world.cpp` and `bend_track_curve` in
  `renderer/src/dynamic_track_shape.cpp`: drawing and the magnet
  (part 2). `track/src/formula.cpp` and the Track window's formulas in
  `editor/src/track_tools.cpp`: the section generator (part 3).
  `track/src/bundle.cpp`, the line's section of the Track window and the
  lines' placements in `editor/src/world.cpp`: lines of several tracks
  (part 4). `track/src/check.cpp`, `editor/src/track_issues.cpp` and
  `assets::uncovered_holes`: the checks and the Problems list (part 5).
- `track/src/items.cpp`, `attach.cpp`, `chainage.cpp`, `build.cpp`,
  `placements.cpp` and `editor/src/track_object_tools.cpp`,
  `track_speed_posts.cpp`, `track_spans.cpp`: the objects on the track
  (stage 5: signals, speed posts, kilometre posts, platforms, sidings,
  level crossings). `track/src/turnout.cpp` and
  `editor/src/track_turnouts.cpp`: turnouts by their parameters (stage
  5, part 5). `track/src/train_paths.cpp`, `project/src/train_paths.cpp`
  and `editor/src/train_path_tools.cpp`: the train paths (part 6);
  `editor/src/play_start.cpp`: where Play puts the train (part 7).
  `track/src/ground_profile.cpp`, `editor/src/track_ground.cpp` and
  `track_ground_tools.cpp`: the profile along the ground, the ground
  brought to the track (part 8).
  `track/src/catenary.cpp`, `catenary_lay.cpp`, `way.cpp`,
  `renderer/src/catenary_shape.cpp`, `project/src/catenary_power.cpp` and
  `editor/src/catenary_tools.cpp`, `catenary_masts.cpp`: the contact line
  (part 9).
  `project/src/signal_units.cpp` and
  `editor/src/track_signal_values.cpp`: a signal's RTS values (part 10).
- `signalling/route/author.cpp`, `signal_trial.cpp`,
  `signalling/src/signalling_file.cpp` and `editor/src/signalling_*.cpp`:
  the signalling ("Signalling: the author's level").
- `assets/src/scatter.cpp`, `editor/src/scatter.cpp`,
  `editor/src/fill_row.cpp`, `editor/src/fill_tools.cpp`: the scatter
  brush and the rows of objects (stage 8, parts 1 and 2);
  `editor/src/track_aids.cpp`: the ruler, a track beside, a curve
  between straights (stage 8, part 3). `track/src/road*.cpp`,
  `editor/src/road_lay.cpp`, `editor/src/road_tools.cpp`,
  `renderer/src/structure_*.cpp`: roads (stage 8, part 4).
  `track/src/platform_*.cpp`, `editor/src/platform_lay.cpp`,
  `editor/src/platform_tools.cpp`: platforms (stage 8, part 5).
  `track/src/fence*.cpp`, `editor/src/fence_tools.cpp`: fences (part 6).
  `scene/src/block.cpp`, `assets/src/block_model.cpp`, `block_export.cpp`,
  `project/src/block_models.cpp`, `editor/src/block_tools.cpp`,
  `block_edit.cpp`: figures and blocks.
- `graph/src/canvas.cpp`, `editing.cpp`, `editor/src/graph_*.cpp` and
  `anim_graph.cpp`: the Graph window (`graph-editor.md`).
- `project/src/autosave.cpp`, `project/src/file_lock.cpp` and
  `editor/src/autosave.cpp`: the autosave (2.6).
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
  - 3.5: close to the original (done: Kuban and Malohitovka 0.12–0.18
    of 255, Lviv 0.045, the ground under 811,090 objects within 8.4 mm).
- Track and signals: `openrts-path-check`, `openrts-signal-check` and
  `openrts-track-check` on the original and the converted Kuban_RTS.
- The server: `server_test` on a small built route, and a live start on
  the converted one.
- The editor: `openrts_viewer --editor … --no-sound --fps-limit 30
  --no-discord`. Edits are checked by a script through MCP: a stroke → a
  capture → a comparison.
- Interface and log strings through `tr()`/`trf()` with their Russian
  text; a test scans the sources.
