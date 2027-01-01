# A map's signalling file (`signalling.json5`)

Built 2026-12-31. A map, or a mod over it, may carry a file that says what
openRTS cannot derive of the map's signalling by itself. It does two things:

- the **author's edits**: what a signal is for, how the trains of a stretch
  are kept apart, whether its tracks are one way; a route's speed and flank
  switches, whom a track is for, bans of their own. The map editor writes them
  (`docs/editor.md`, "Signalling"); nobody has to write them by hand;
- the **zones** where the signals' lights are lit by openRTS's interlocking
  and not by the map's scripts.

A map without the file works as before, to the bit.

- Where: `ROUTES/<route>/signalling.json5`. In a mod:
  `MODS_OPENRTS/<mod>/ROUTES/<route>/signalling.json5`, the mod named in
  `openrts.ini`'s `[Mods]`. The map's own files are not touched.
- Who reads it: the server, with the interlocking on the route on
  (`--signalling-route`); the simulator of the console (`openrts-arm --sim
  --route`) and `openrts-signalling` read the edits too. Players and
  consoles need neither the file nor the mod: the server sends them the
  lights and the line.
- Single player does not read it yet (see "Limits").

## The file

```json5
{
    format: "openrts.signalling", version: 1,
    profile: "cis",
    base: { tdb: "sha1:…", world: "sha1:…", sigcfg: "sha1:…" },
    zones: [
        {
            name: "Титаровка — Ведмидивка",
            stations: ["Титаровка", "Ведмидивка"],
            tracks: ["Титаровка — Ведмидивка:I", "Титаровка — Ведмидивка:II"],
        },
    ],
    // May be left out: which rails carry codes.
    coding: { side_tracks: false, diverging: false, invitation: false, semi_automatic: false },
    stations: { "Титаровка": { tracks: { "3": { coded: true } } } },
}
```

| Word | What it is |
| --- | --- |
| `format`, `version` | `openrts.signalling`, `1` |
| `profile` | the country's rules; `cis` |
| `base` | the map's files the author had, by SHA-1: `tdb` the track database, `world` the WORLD folder, `sigcfg` `sigcfg.dat`. The server's console prints them: `signalling base` |
| `zones` | the zones: a `name`, whole `stations`, `tracks` of stretches written `<station> — <station>:<track>`. The smallest zone is one station or one track |

`format`, `version` and `profile` are needed; `zones` only for the lights,
`base` only with them.

### The author's edits

```json5
    signals: {
        "0,-1#17": { functions: { set: ["shunting"], was: ["exit"] } },
        "0,-1#21": { group: ["28", "30"] },
    },
    stretches: {
        "Берёзово — Сосновка": { block: { set: "pab", was: null }, one_way: true },
    },
    routes: {
        "Берёзово:Н-3П": { speed: { set: 25, was: 40 }, flank: { add: [{ switch: "7", at: "plus" }] } },
        "Берёзово:Ч-1П": { way: "1+ 3-", enabled: { set: false, was: true } },
    },
    stations: {
        "Берёзово": { esr: "524001", tracks: { "3": { coded: { set: true, was: false }, use: ["freight", "shunting"] } } },
    },
    bans: [
        { signal: "Берёзово:Н", if: [{ section: "Берёзово:3П" }, { switch: "Берёзово:7", at: "minus" }],
          text: "На 3 пути грузят вагоны" },
    ],
    hidden_doubts: ["0,-1#23:nowhere"],
```

| Word | What it is |
| --- | --- |
| `signals` | by the signal's place in the map's files, `<tile x>,<tile z>#<UiD>`. `functions`: what it is for (`entry`, `route`, `exit`, `block`, `shunting`; the first in this order counts); an empty list: it is not in the signalling. `group`: is it one mast for several tracks with no signal of their own that way: `true` with every track found, a list of them, or `false` ([native-signalling-implementation.md](native-signalling-implementation.md), "Group signals") |
| `stretches` | by the stretch's name. `block`: `ab3`, `ab4` automatic block of three and four aspects, `also` by the cab signal alone, `pab` semi-automatic; `one_way`: each track is for one way |
| `routes` | by the route's key, `<station>:<signal>-<end>`; `way` (its switches as they lie) only where several routes lead between the same ends. `enabled: false`: nobody can set it. `speed`, 5 to 400 km/h: in a zone the cab is told no more than that past the open signal; the lights are not changed. `flank`: `add` flank switches with their position, `remove` those openRTS found |
| `stations`: `<name>`: `tracks`: `<number>` | `use`: whom the track is for (`freight`, `passenger`, `suburban`, `shunting`), shown and nothing more; `coded`: the codes in its rails, below |
| `stations`: `<name>`: `esr` | the station's code, for the train papers of the server |
| `bans` | "do not open, if…", below |
| `aspects` | a file with a table of aspects beside this one: read and checked, **not used**: every program of a network game has to have the same one |
| `hidden_doubts` | the questions of the editor its author set aside |

- `was` is what openRTS derived when the edit was made. The map has changed
  since and it derives something else: the edit **is not taken**, the
  server's journal names it, the editor asks which of the two is right. A
  plain value (`one_way: true`) has no `was` and is always taken.
- An edit whose route, track or switch the map has no more is not taken
  either, stays in the file and is a question of the editor.
- A `group` at a signal no two such tracks lead to is not taken: the server's
  journal and the editor's list of what is set by hand say so.
- `ab4` and `also` run as an automatic block of three aspects for now.

### Bans

A ban keeps a signal closed while **all** of its `if` is so. The dispatcher is
told why in the author's words, `text` (one line, up to 200 letters).

| Condition | It is so while |
| --- | --- |
| `{ section: "<station>:<section>" }` | the section is occupied |
| `{ switch: "<station>:<number>", at: "plus" }` (`minus`) | the switch lies so |
| `{ route: "<route's key>" }` (with `way`) | that route is set |
| `{ stretch: "<stretch>:<track>", toward: "<station>" }` | the stretch's track runs that way |

- `signal`: by any route of that signal; `route`: by that one alone.
- **A ban only forbids.** It is asked when a closed signal is to open, beside
  all the interlocking's own conditions. It opens nothing, unlocks nothing and
  does not close a signal that is open. The route is set and locked; the signal
  waits and opens by itself once the ban lets go.
- The invitation signal is not affected: it is the dispatcher's own
  responsibility.
- A ban one of whose conditions names what the map has not is left out whole,
  as is one that could never let go (the route from the very signal it holds):
  the journal says so, the editor asks.

### Which rails have codes

| Word | What it is |
| --- | --- |
| `coding` | the codes in the rails (АЛСН) in the zones: `side_tracks` a station's tracks that are not main ones, and the ways onto them (`false`); `diverging` the throat of a route off the straight way, onto another main track or off a side one too (`false`: white from the signal on; the track and the stretch it leads to are coded, and so is a way that turns off over gentle switches alone, 1/18 and flatter); `invitation` a route set by the invitation signal (`false`); `semi_automatic` stretches with the semi-automatic block (`false`: the cab reads the signals there) |
| `stations`: `<name>`: `tracks`: `<number>`: `coded` | one track by itself, whatever `side_tracks` says |

**Read strictly.** Anything wrong (a word missing, twice, of another kind, a
hash that is none) and the file is not taken at all: the journal lists every
fault with its line, and the map lights every signal. A word the server does
not know is passed over and named in the journal.

**On the map.**
- `base` is not the installed map's: the journal says which file is another,
  and the zones are lit all the same, as they are named by stations and
  tracks.
- A zone names a station or a track the map has not: that zone is left to
  the map whole. Cut short it would have other borders than its author
  meant.

## Not to be taken for `packs/signalling`

| | `signalling.json5` | `packs/signalling/<route>.json5` |
| --- | --- | --- |
| Whose | the map's author's, or a mod's | openRTS's own |
| Where | in the map or in a mod | `GLOBAL/OPENRTS/SIGNALLING` in the pack `openrts-signalling.zip` |
| What for | the author's edits; who lights the signals | where openRTS's derivation is wrong on a map openRTS does not own: trap switches, names, block kinds, humps, group signals |
| Changes the line consoles get | the edits do | yes |

Both may be there at once: openRTS's corrections come first, the author's
edits over them.

## Who lights the signals

In a zone the interlocking says the aspect and the server picks for the
mast's heads the draw states that burn exactly those lamps
(`server/src/signalling_lights.cpp`). The scripts of these heads are not run
meanwhile. What another script, the cab signal, the КЛУБ and a train's
computer read from the signal is the RTS aspect and the speed the mast's own
script has with those lamps (`simulation/src/signal_outcomes.cpp` runs the
script with every answer the map may give).

- **Which head.** The one whose way is set as the switches lie; when none
  is, the first that has the light.
- **No such lamps on the mast.** The nearest picture that lets no more past.
  `signalling lights check` lists them.
- **Not touched:** route indicators, letters and digits, by the mast or on a
  mast of their own: their scripts run as before.
- **An aspect picked by hand** (the console's «manual», `signal …`) is
  refused in a zone: the signal opens with its route.

### The codes

In a zone openRTS's КЛУБ, its speed recorder and a cab without a DLL of its own
get the code of the section the cab stands on, and not one by the next signal
(native-signalling-implementation.md, "Codes in the rails"). The locomotives'
DLLs read the signals as before.

### The borders

- **The map's signal before a zone's** reads our signal as it reads any. A
  closed one says `STOP_AND_PROCEED`, as the scripts have it, so the signal
  before it shows yellow and not red.
- **A zone's signal before the map's** looks at the lamps of the map's
  signal: closed, open at a reduced speed, open. When the interlocking has
  another word for that signal, the stricter counts. A difference that
  stands 2 s goes into the journal, once a case.

### Switching

The form's «Огни в зонах карты», `--signalling-lights openrts|map`, and on a
running server:

| Command | What it does |
| --- | --- |
| `signalling lights` | the zones, who lights them, the signals, the time a step takes |
| `signalling lights map` / `openrts [<zone>]` | all the zones, or one by its number, given over |
| `signalling lights check` | the lights the zones' masts cannot show |
| `signalling codes [<station>]` | the codes under the trains' heads, or of a station's sections, and why |
| `signalling base` | the map's hashes, for `base` |

A zone does not go over while a track of it is occupied, a route is set in it
or a stretch is being turned; the answer names what is in the way.

## Limits

- **Single player** runs the map's scripts itself, without a server and
  without the interlocking. A server on the same computer does for a try.
- Exit signals of many maps have no lamps for the invitation beside the red:
  the red alone burns.
- A mast that draws «white» by its red lens burns red, and says «closed» to
  the cab; the map's script says «open» there.

## Checks

- `openrts.signalling_author`: the edits written over a file by hand (its
  comments and other sections kept), read, taken, in conflict; the
  questions. `openrts.content.signalling_author`: the same on the installed
  maps.
- `openrts.signalling_own_rules`: the author's routes, tracks and bans at work:
  a ban holds, says why and lets go; in 4000 random steps no signal is open
  with bans that would be closed without them; a route switched off, its speed,
  its flank switches; the consoles' text. `openrts.content.signalling_own_rules`:
  edits of every kind on the installed Kuban, the line built again.
- `openrts.signalling_file`: the reading, 38 wrong files, a mod's file over
  the map's, the zones on the training line.
- `openrts.content.signalling_zone` (the installed Kuban, by a file made on
  the spot): the borders both ways, the switching and its refusals, a change
  of direction, burnt lamps, the invitation, every route of two stations,
  traffic through the zone, and the codes and speeds a train gets against the
  scripts' for the same lamps.
- By hand, on any map: `openrts_signalling_zone_test <game folder> masts
  <route>`, `words <route>`, `run <route> <minutes> <seed> <trains> all`.
