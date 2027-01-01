# Graphs: the document an editor shows and a file keeps

Status: **built 2026-12-31** (`graph/`, `include/openrts/graph/`), its first
kind is the animation graph (`animation.md`). It is edited in the map
editor's Graph window: `graph-editor.md`.

A graph is a **document**, apart from whatever runs it: nodes with typed
properties, each at its place on a canvas; links between them; graphs inside
nodes; parameters given from outside. The document knows nothing of
animation or scripts. What kinds of nodes there are and what may be joined
to what is a **schema**; what is done with it is the business of whoever
takes the document (for an animation `anim::make_program`).

| | Header | What |
|---|---|---|
| The document | `graph/document.hpp` | `read`, `write`, `find`, `rename`, `erase`, `free_id` |
| The schema | `graph/schema.hpp` | `Schema`, `NodeKind`, `LinkKind`, `PropertyType`, `Pin`; `check`, `rename_node`, `rename_parameter`, `make_node` |
| A condition | `graph/condition.hpp` | `read_condition`, `write_condition` |
| The canvas | `graph/canvas.hpp` | `lay_out`, `hit`, `taken`, `arrange`, `align`, `CanvasView` |
| Editing | `graph/editing.hpp` | `Editing`: the open graph, the choice, every command and its step of the undo; `search` |

## The file

JSON5, versioned:

```js
{
  version: 1,
  kind: "animation",       // whose schema
  label: "A person",       // for people
  parameters: [
    { name: "speed", type: "float", default: 0, min: -6, max: 12, unit: "m/s", label: "Over the ground" },
    { name: "goes", type: "bool" },
  ],
  nodes: [
    {
      id: "body", kind: "machine", at: [0, 0], start: "stand",
      nodes: [
        { id: "stand", kind: "clip", at: [0, 0], clip: "stand" },
        { id: "walk", kind: "clip", at: [240, 0], clip: "walk", ground_speed: "speed" },
      ],
      links: [
        { from: "stand", to: "walk", when: ["goes"], time: 0.3 },
        { from: "walk", to: "stand", when: ["!goes"], time: 0.35, note: "why, for people" },
      ],
    },
  ],
}
```

- **A node**: `id` (letters a–z, figures, `_`, `-`; unique among its
  neighbours), `kind`, `at` (its place on the canvas: to the right, down),
  `note`, `nodes` and `links` (the graph inside it). Everything else is its
  properties.
- **A link**: `from`, `to` (ids; `"node.pin"` where the kind has pins;
  `"*"` from any node, where the schema allows it), `note`, its properties.
- **A parameter**: `name`, `type` (`float`, `int`, `bool`, `trigger`),
  `default`, `min`, `max`, `unit`, `label`.
- **A path** names a node from the top: `body/walk`.
- **A condition** is a line of text: `"speed > 0.2"`, `"goes"`, `"!goes"`,
  `"state == 3"`; a trigger's is its name alone. A list of them holds
  together.
- What the schema does not know is **kept and written back**: a file of a
  newer openRTS does not lose it in an older editor. A file of a newer
  *version* is refused with a message.
- `read` never throws and reads as far as it goes. A `Message` has its
  severity, its text in the interface's language, the node or the link, the
  line and the column: `line 12, column 5: body/walk: no clip "wlak": the
  model has stand, walk, run`.

## The schema

`Schema` has the kinds of nodes, their properties, what lies in what:

- `PropertyType`: the name, the kind of value (`boolean`, `integer`,
  `real`, `text`, `choice`, `point`, `texts`, `parameter`, `node`,
  `reference`, `entry`, `conditions`, `records`), the label, the unit, the
  value when nothing is written, the limits, the choices, whether it is
  required, whether a number may be a parameter's name instead.
- `NodeKind`: its properties, its pins, which kinds lie inside it
  (`contains`), what it gives those (`child_properties`: a blend's `value`,
  a state's `enter`), how those are linked (`links`), how many there must
  be.
- `Schema::top`: the document itself as such a node (an animation's
  layers).
- The labels are English and go through `tr()`; the test `openrts.ui_text`
  goes over an animation's schema and asks for their Russian.

`check(document, schema)` finds what is wrong: an unknown kind or property,
a value of a wrong type or outside its limits, a name that leads nowhere, a
link that may not be, two nodes with one id. Errors: it cannot run;
warnings: it runs without what is said.

## What the editor takes from it

- **The list of nodes to add**: `Schema::nodes` by `group`, those in the
  open graph's `contains`; `make_node` makes one with what it must have.
- **The form of a node**: its kind's `properties`, then the outer kind's
  `child_properties`; `property_type` gives one by name.
- **The canvas**: `Node::at`; a node without a place gets one from the
  editor, and `write` keeps it. `any_at` (optional, `[x, y]`, beside the
  `links` of a node or of the document): where the source "from any" stands
  when it was moved by hand.
- **What the order means**: `NodeKind::ordered` (the nodes inside go one over
  another: an animation's layers; the canvas numbers them and moves them up
  and down), `place_by` (they stand along a number: a blend's `value`; "Put in
  order" places them by it).
- **Going inside**: a node with `contains` opens; `graph_in` gives its nodes
  and links.
- **Renaming** a node or a parameter with everything that names it:
  `rename_node`, `rename_parameter`.
- **Undo**: a `Document` is a value: a copy is a step.
- **Problems**: `check`, then what the graph's own kind says
  (`anim::make_program` with a model's rig: "no such clip").
- **References** (`PropertyKind::reference`, `refers: "clip"`, `"bone"`): the names
  come from outside; for an animation from the model's rig.
- **Live**: `anim::Animator::playing` (each node's weight, phase, the link it
  goes along), `go` (a state made the current one), `state`, `share`,
  `phase`, `value` by path and name.

## Another kind

1. Write a `Schema` (as `anim/src/schema.cpp`): nodes with pins if they are
   joined by pins (a script's), with whole-node links if not.
2. Take a checked `Document` and make what runs of it (as
   `anim/src/program.cpp`): names into numbers, once; the document is not
   needed while it runs.
3. Tell the editor of it: `editor::add_graph_kind` (`graph-editor.md`,
   "Another kind of graph").
4. The labels' Russian into `ui/src/text_*.cpp`, the schema into the scan of
   `tests/ui_text_test.cpp`.
