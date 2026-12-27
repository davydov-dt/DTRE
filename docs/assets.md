# Assets for the editors (design)

Status: a design (2026-12-04), nothing built. Everything an editor works
with besides its scene's objects (`scene.md`): models, textures, materials,
shaders, sounds, scripts, text, data. Modelled on Unity's assets, kept
simple and on top of the VFS (`vfs.md`). **Proposed** marks what is
suggested. Changed 2026-12-05 (the user): a project's sources are imported
into a representation of openRTS's own and built into a route; the
details and the order of work are in `editor.md` (stage 2).

## What an asset is (proposed)

- **An asset is a file in the VFS.** Its VFS path is its name
  (`ROUTES/Kuban_RTS/SHAPES/lamp.s`); its type comes from the extension,
  the double ones too (`.material.json5`, `.scene.json5`).
- **Sources and the built form** (2026-12-05). A project's files are
  sources: `.s`, glTF, ACE, PNG, JSON5 and the rest. An importer turns
  each into its type's one form in memory (`assets::Model`,
  `assets::Texture`…, with no WebGPU in them). Building keeps that form in
  a `.orc` container at the source's path (`SHAPES/lamp.s.orc`), and a
  built route holds only those (`editor.md`, 2.2–2.3). Content outside the
  project (GLOBAL, TRAINS, packs, MSTS routes) is imported when loaded and
  cached. Nothing turns a built route back into sources.
- **The path, not a GUID.** Unity names an asset by a GUID in a `.meta`
  file beside it. Here MSTS content refers to files by path, and a mod
  replaces a file by having one at the same path (`vfs.md`): GUIDs would
  break both. No `.meta` files. Renaming or moving in the editor rewrites
  the references to it (below, "Where used").
- **The editor writes into the project only** (`editor.md`, 2.3); the
  built route is the build's output. On MSTS / RTS routes the F12
  inspector keeps writing what it does now: its `.openrts` files, into a
  mod folder `MODS_OPENRTS/<mod>/` or beside the shape (`inspector.md`).
  Everything else is read-only: an asset from a pack, `GLOBAL` or another
  mod is edited as a copy put into the project at the same path, the way
  mods work. Never into an RTS installation.

## Types (proposed)

| Type | Files | Imported into | The editor shows |
|---|---|---|---|
| Texture | `.ace`, `.dds`, `.png`, `.jpg`, `.tga` | `assets::Texture`: BC1–BC7 or RGBA8 levels (ACE kept as it is) | a thumbnail, size, format |
| Model | `.s` (+ `.sd`), `.gltf`, `.glb` | `assets::Model`, one form for every format | the model turning, its parts, LODs |
| Material | `.material.json5` (`pbr-materials.md`) | a PBR material | a sphere with it; its fields |
| Shader | `.wgsl` | a shader module (the program's files, not built into routes) | the text, compile errors |
| Sound | `.wav`, `.ogg`; `.sms` (a sound set) | an audio clip; a set of streams | a play button; the streams and triggers |
| Script | `.luau` | a Luau module (`scripting.md`) | the text, load errors |
| Text | `.txt`, `.md` | text | the text |
| Data | `.data.json5` | a typed record | its fields |
| Scene | `.scene.json5` (`scene.md`) | a binary scene | its objects |
| Prefab | `.prefab.json5` | a scene used as an object | its objects |
| MSTS / RTS | `.eng`, `.wag`, `.con`, `.pat`, `.act`, `.w`, `.t`, `.sd`, `.cvf`, `.trk`, `.tdb` | `formats` as now; the converter turns `.trk` and `.w` into scenes (`editor.md`, 2.5), the rest is carried as it is until its stage | what `formats` reads; read-only at first |
| Other | anything else | bytes | the file, its size |

- **Data assets** (Unity's ScriptableObject): one record of a type with
  `fields()`, as a component has (`scene.md`): a cargo kind, a signal type,
  a valve's table, a station's list of destinations. Written like a
  component:
  ```json5
  { format: "openrts.data", version: 1, type: "CargoKind",
    name: "Уголь", density: 0.85, loading: "pour" }
  ```
- **A registry of types,** as for components: extension → type, how to
  load it, how to preview it, its import settings. A plugin or a pack adds
  its own types.

## Import settings (proposed)

- Only where something differs from the default: a file beside the asset,
  `<file>.import.json5`, its fields through `Fields` again (the editor's
  inspector shows them).
- Textures: compression, mipmaps, colour or data (a normal map: not sRGB),
  largest size.
- Sounds: loop points, 3D or 2D, volume.
- Models: scale, axes (a glTF from Blender), the unit and the way up of
  an OBJ or an FBX (`editor.md`, 3.1), tangents, LOD distances.

## The database (proposed)

- `assets::Database`: an index of the VFS. Each asset: path, type, size,
  time, the layer it comes from (route, pack, mod, project), its import
  settings.
- Built by a scan at the start, kept in the user data folder between runs;
  in the editor kept up to date by watching the project's folder.
- Questions it answers: a folder's assets, by type, by name.
- **Where used:** what refers to an asset.
  - openRTS files: the `AssetPath` fields of scenes, prefabs, materials and
    data, found through `Fields`.
  - MSTS files, where `formats` knows them: `.w` → shapes, `.s` →
    textures, `.eng` → `.s` / `.sd` / `.sms`, `.con` → `.eng` / `.wag`.
  - Renaming or moving an asset in the project rewrites the openRTS files
    that refer to it; MSTS files referring to it are listed, not changed.

## Loading (proposed)

- `assets::Handle<T>`: shared, by path. Loaded once, freed when no handle
  is left; loaded on worker threads, the handle says loading, ready or
  failed (and why).
- **The cache** (Unity's Library): a project's imports are kept in its
  `Library/` (with `build.db`, what building skips); installed MSTS content
  imported when loaded is kept in the user data folder (`cache/assets/`),
  by path, size, time and the importer's version, with the BC7 textures
  as now. Never in the VFS. Deleting it only costs time.

## Hot reload (proposed)

The editor lives in the game (`scene.md`), so whatever it or another
program changes must show in the running game at once, without loading the
route again.
- **Watching:** the VFS watcher stays the one mechanism. With `HotReload`
  on it already watches every source (`vfs.md`), a file taken 300 ms after
  its last write (`VfsWatchOptions::debounce`; Blender and image editors
  write in several goes). The editor adds the project's folder: a changed
  source is imported and built again, then `Vfs::refresh(paths)` updates
  the database and tells the handles of that path.
- **Each type reloads itself:**
  - textures: the GPU texture replaced under the same handle, the
    materials using it bound again;
  - models: the meshes replaced, every object showing it (and its LODs)
    drawn with the new one;
  - materials: their parameters and textures bound again;
  - shaders: the pipelines using them built again;
  - sounds: a clip replaced; streams playing it start it again;
  - sound sets (`.sms`): the cars and objects using them take the new
    streams;
  - scripts: the module loaded again, its state carried by its `OnSave` /
    `OnLoad` (`scripting.md`);
  - data assets: whoever reads them told to read them again (a cargo kind,
    a signal type);
  - scenes: changed objects applied to the world by object id (one object
    added, removed or changed, not the whole tile loaded again).
- **A bad version keeps the good one:** a file that does not load (a
  shader that does not compile, a broken JSON5) leaves the last good one in
  the game, with its error, file, line and column in the Log window.
- **Handles:** a handle sees the asset's latest version; who keeps
  something built from it (a pipeline, a bound group) is told by a
  callback, not by checking every frame.
- Without the editor, the game reloads what the VFS watcher reports, as
  now (`HotReload`), and builds nothing.

## The editor's windows (proposed)

As in Unity, docked around the game's own window (`scene.md`, "The
layout"; `editor.md`, stage 1):
- **Assets:** the project's sources with their import state (built, out of
  date, failed and why), and the VFS as folders, each file with the layer
  it comes from; a filter by type and name; thumbnails; drag into the
  scene.
- **Hierarchy:** the scene's objects as a tree.
- **Inspector:** the chosen objects' components, or the chosen asset (a
  data asset's fields, a material, import settings), through `Fields`.
- **Edit and Play:** the game's window, the map edited in Edit
  (`scene.md`, "The map editor").
- **Log:** load errors with their file, line and column.

## Steps

The order of work is `editor.md`: the container, the model of openRTS's
own and its importers, then projects and building (stage 2, 2.2–2.3); the
asset inspector, glTF and thumbnails with the objects (stage 3, 3.1;
glTF and thumbnails built 2026-12-08, the asset inspector not yet).
`Handle<T>`, the database and "where used" come with them.
