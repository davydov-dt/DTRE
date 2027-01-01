# The graph editor

Status: **built 2026-12-31**. The map editor's Graph window: a canvas of
nodes and links, the form of what is chosen, the parameters, the list of
errors, a preview. The first kind of graph is an animation's
(`animation.md`). The file and the schema are in `graphs.md`.

The window **knows nothing of animation**. Which nodes there are, what is
joined with what, the fields' names and limits come from `graph::Schema`;
what a schema has not (where the clips' names come from, what else to check,
what to show beside it) from the "kind of graph" (below). There are no
scripts yet, but nodes with pins and wires between pins already work: a test
with a schema of its own checks them.

## Working in it

**Open:** a double click on a `*.animgraph.json5` in Assets (the project's or
the game's files); "Create > Animation graph" there; View > Graph; Tools >
Graph editor. No map and no project is needed: "Open a file..." opens a graph
without them. Several may be open, each with a tab.

The window stands beside Edit. Where there is little room (a small screen,
large text) the first graph opened takes the whole editor; "Back to its
place" and "Whole window" (`Shift+Space`) switch.

| | Mouse | Keys |
|---|---|---|
| Move the canvas | the right or the middle button | |
| Zoom to the pointer | the wheel | `Home` shows all, `F` the chosen |
| Choose | a click, a frame; `Ctrl` or `Shift` adds | `Ctrl+A`, `Esc` |
| Add a node | a double click in the empty, the right button | `Space` |
| Link | pull the ring at the right (with pins: a pin) | |
| Add and link | let the link go in the empty | |
| Link elsewhere | pull a link by its end | |
| Move | drag; to the grid, off it with `Ctrl` | the arrows |
| Into a node and out | a double click; the path on top | `Enter`, `Backspace` |
| Rename | the menu | `F2` |
| Copy, cut, paste, double | the menu | `Ctrl+C`, `X`, `V`, `D` |
| Delete | the menu | `Delete` |
| Undo, redo, save | the buttons | `Ctrl+Z`, `Ctrl+Y`, `Ctrl+S` |

- **A node:** the title's colour is its kind's group, the icon its kind, the
  lines under the name the chief of its properties. A red ring: an error in
  it or inside it.
- **A link:** its words are the condition and the time. Two opposite ones
  take different arcs. "From any" is a source of its own; moved by hand it
  keeps its place in the file (`any_at`).
- **"Put in order"** places the nodes by their links from the first one;
  "Align" has six sides and even gaps.
- **A big graph** has a small map at the lower right, to go by.
- **A copy is a text** (JSON5) and goes into another graph too: names taken
  there change, the parameters and the masks the nodes need come along.
- **A transition's conditions** are put together of a parameter, a sign and
  a value, or written as text ("As text").
- **Parameters and masks** are at the left under the preview: add, rename
  everywhere, limits, unit, order. Each parameter has a slider, a box or a
  button there: they drive the preview.
- **The search** finds nodes and parameters by name, kind and values; a click
  goes there.
- **The errors** are below, in words; a click goes to the place. First the
  schema speaks, then the kind (an animation's: the model, "no such clip").

**The undo** is each graph's own: a step is one act, a drag of the mouse or a
slider one step. The Edit menu undoes in the graph while its window is worked
in.

**Files.**
- A project's graph is saved into `Content` and the route is built; the
  project's `Ctrl+S` saves it too. What is not saved the autosave keeps, and
  closing asks about it.
- The game's own files and archives are only looked at, with "Save a
  copy..."; a graph of a mod's folder is worked on in its place.
- A file changed outside is read again by itself when nothing here is unsaved
  (a step of the undo too), else a line in the window asks.
- What the schema does not know is kept. **JSON5 comments are lost when it is
  written**; when the file has them the window says so once.
- A file with a reading error does not open (a save would lose what was not
  read): it says where the error is.

## The animation's preview

A model with bones plays the open graph. It is chosen from a list: the one
beside the graph with its name, the project's models (`.glb`, `.gltf`,
`.fbx`), the game's people with their sets of colours. The project remembers
the choice (`Library/graph_models.json5`), the graph does not; without a
project the editor's settings folder does.

- Pause, one frame on (1/30 s), the speed, "Anew", "Bones"; the left button
  turns the view, the right one moves it, the wheel comes closer, a double
  click puts it back. The floor goes by under a walking model.
- **The canvas shows what plays:** the current state has a rim, a
  transition's share runs along its arrow, a blend's and a layer's weight is
  a number, a clip a strip. "Make it the current state" is in a node's menu.
- An edit is seen at once: the state and the parameters stay where they can.
  While the graph has an error the last good one plays on.
- A model written again (an export from a 3D editor) is read again by itself.

## Another kind of graph

It takes a schema (`graphs.md`, "Another kind") and one entry:

```cpp
editor::add_graph_kind({
    .schema = &script_schema(),
    .extension = ".script.json5",
    .what = "Script",          // "Create > ..."
    .file = "script",          // a new file's name
    .fresh = [] { return new_script(); },
    .companion = [] { return std::make_unique<ScriptCompanion>(); },
});
```

`GraphCompanion` is all a schema has not, and all of it is optional: `names`
(for the fields that name things), `check` (errors beyond the schema),
`icon`, `draw_facts` (under the form), `draw_preview`, `draw_parameter`,
`live` (what to light up), `may_enter` and `enter`, `tool` (for MCP). Without
one the canvas, the form, the editing and the files work.

Pins and wires come with `links.pins` of the kind the nodes lie in and `pins`
of the nodes. A pin's colour is its type's; different types are not joined,
and the canvas says why; an empty type takes any.

## MCP

| Tool | What |
|---|---|
| `graph_open` | opens a graph of the project, the game or the disk; makes a new one |
| `graph_read` | the graph: nodes, links, parameters, masks; `schema: true` the kinds and the properties |
| `graph_edit` | a list of commands as one step of the undo: `add`, `link`, `delete`, `set`, `unset`, `rename`, `move`, `arrange`, `copy`, `paste`, `duplicate`, `parameter`, `record`...; one fails: none is done |
| `graph_check` | the errors |
| `graph_history` | undo, redo, save, close |
| `graph_view` | goes into a node, chooses, shows all; the nodes' places on the screen |
| `graph_preview` | the model, parameters, a trigger, a state, a step of time, the view; what plays |

## How it is built

| Where | What |
|---|---|
| `graph/canvas.hpp` | the places on the canvas: boxes, pins, arcs, the view, what is under a point, the frame; without ImGui |
| `graph/editing.hpp` | the open graph, the choice and every command; a step is "before, after, name" |
| `editor/src/graph_kind.*` | a kind of graph and their list |
| `editor/src/graph_canvas.*` | the canvas drawn, the mouse and the keys |
| `editor/src/graph_form.*` | the form of the chosen and the parameters; plain fields are the Inspector's (`field_ui`) |
| `editor/src/graph_window.*` | the window, the tabs, the files, the errors, the search |
| `editor/src/graph_mcp.cpp` | the MCP tools |
| `editor/src/anim_graph.*` | the kind "animation": names from the model, the check by it, the preview |
| `viewer/src/bones_studio.*` | the preview's picture: a model loaded for it, a floor with a grid, a shadow |

The editor plays the graph (`anim::Figure`), the game only draws the model in
the pose it is given: `editor::Bridge::bones_view`. Without it (in the tests,
with no graphics card) the preview shows the skeleton. One picture serves
every open graph, and takes the card's memory while a preview is seen.

Tests: `openrts.graph_canvas` (the canvas's logic, every command with its
undo, a schema with pins, 500 nodes), `openrts.editor_graph` (the window by a
mouse and keys, files, the autosave, the preview, MCP).

Not there yet: watching a player's or an object's graph live in a running
game. It takes choosing a figure in the scene and giving the window its
`Animator::playing()` in place of the preview's (`GraphCompanion::live` shows
any source already).
