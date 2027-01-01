# openRTS's own signalling and interlocking: a plan

Status: a plan (2026-12-13), not started. The user's request follows the
ideas of Trainz's sU and zxPath (a configurable signal, a route table found
from the track); nothing of their code is taken. It folds in the earlier idea of 2026-11-19 (Metrostroi's lens tables
and route modes). It waits behind network protocol v2 steps 1–3
(`net-protocol-v2.md`) unless the user orders otherwise.

**The implementation plan** (modules, files, interfaces, data, stages and
their acceptance criteria, every screen drawn) is
`native-signalling-implementation.md` (2026-12-13). It follows the research
of 2026-12-13, which corrected this plan in five places, marked
*(corrected)* below: auto working is not automatic route setting; the
approach depends on the signal's kind; `UnitFlags` are values, not bits;
parks and districts are different things; stage 1 goes with protocol v2
step 3, not step 1.

## The request, and what this plan changes in it

Kept as asked:
- the infrastructure apart from the rules that light the signals;
- every decision on the server; clients show what it replicates;
- a route set as one atomic operation after all its checks; a controlled
  signal opens only by a set route, never because its switches happen to
  lie right;
- the ДСП, the ДНЦ and the automation on one API;
- no mixing with RTS's scripts.

Changed, and why:
1. **The CIS only, for now** (the user, 2026-12-13). The CIS rules (ПТЭ,
   ИСИ) are built; the boundary for others stays an interface until a
   country is asked for. Four national systems up front would be months of
   work nobody plays or checks.
2. **Derived, then corrected.** Stations, stretches, detection sections and
   routes come from the track and the placed signals; the author fixes
   what the derivation got wrong. Parks group a station's tracks for the
   consoles (a ДСП may open his park alone); no locking logic needs them.
   *(Corrected)* A district is another thing: the objects one controller
   commands (by the CIS rules each ДСП alone commands his district); a
   shared throat belongs to one district.
3. **The interlocking is not new.** Most of zxPath's list already runs on
   the server for RTS routes (below). It is taken out of `game_server.cpp`
   and generalised first, so RTS routes keep using it and games keep
   testing it.
4. **Rules as data first.** Rows of "condition → lenses, meaning, code", as
   Metrostroi's; Luau only where a table cannot say it.
5. **One kind of detection.** Track circuits, axle counters and "virtual
   detection" are the same to the simulation: a section occupied or not.
   Their faults (a lost shunt) can come later as fault injection.
   A dispatcher among the testers (2026-12-13): the circuit itself (its
   feed and relay ends, shunt sensitivity, faults) is not needed; the ALS
   coding by insulated sections is: each section carries the code its
   signal ahead gives, and the train's cab takes the code of the section
   it is on. It can be a layer over the RTS database as it is, the
   sections' ends at first the signals (their markers); stage 2a in the
   implementation plan.

## What exists (2026-12-13)

| Part | Where | What it does | In this plan |
|---|---|---|---|
| Track graph | `simulation/track_network` | TDB vector, junction and end nodes; bounded walks; junction state with reservations and clearance | used as is |
| Occupancy | inside `SignalSystem` | every train's extent over node intervals, with change tracking | taken out, shared by both signalling modes and the interlocking |
| RTS signals | `simulation/signals` | sigcfg/sigscr VM; heads and objects; the server's units (manual, open, automatic block) from `.rtsdb`; holds and overrides | stays, unchanged: the RTS mode |
| Station routes | `simulation/station_routes` | `.rtsdb` route points and station routes through listed junctions | RTS mode's route table; the native table generalises it |
| Interlocking | inside `server/src/game_server.cpp` (8 000 lines) | the shortest way with points and branches (`preview_route`); checks with reasons (`leg_blocked`, `oncoming_route`); sections cut at signals and the orders train, shunting, invitation (`fit_to_occupancy`, `first_met`); junctions held till the rear passes; approach locking by ЭЦ rules (3 min, 1 min, 4 s; `releasing_routes`); routes without a train (`set_free_route`, `approaching_free`); a segment queue with priority, hold and "why it waits"; the approach bell | taken out into a module of its own, then serves both modes |
| AI paths | `simulation/dispatcher` | RTS's junction reservations for trains on `.pat` paths | RTS mode |
| Readers of signal state | `SignalSystem::ahead/positions` (look-ahead, SPAD); `trainplugin/dll_world.cpp` (aspects ahead as SIGASP numbers for the DLLs, which make ALSN of them); `simulation/klub.cpp` (aspect → ALSN code with delays); `electronic_map`; `traffic`; `viewer/signal_view.cpp` (draw state → lit lights); `trackmap`; `0x460C` (heads to the clients) | each reads the heads directly | behind one read interface (below) |

## Principles

1. **Two signalling modes, per route.** RTS (sigcfg/sigscr as now; the
   default on every RTS route) and openRTS (this plan; the route has a
   signalling file). Never both at one signal. Per route rather than per
   signal: a native station between RTS block signals needs rules for both
   sides at the border, and nothing asks for that now.
2. **One interlocking for both modes.** In RTS mode its permission opens
   the RTS unit, as the server does now; in openRTS mode it permits the
   native signal.
3. **Server authority.** Single player runs the same server core
   (`net-protocol-v2.md`, decision 6).
4. **Ownership and determinism** (`net-protocol-v2.md`, refinement 7): the
   interlocking's state belongs to the world's owner and changes only in
   the tick's serial phase; it reads the occupancy as at the tick's start;
   commands come through a queue, applied in a stable order.
5. **The core knows no colours.** It knows "permits or not, at what speed,
   what code" only as data the rules give.

## The model

Five layers. Layers 1, 3 and 4 are C++ core; layer 2 is data; layer 5 is
the pluggable rules.

### 1. Topology and detection (core)

- **The graph:** `TrackNetwork` as it is.
- **Joints:** the points that bound detection sections. Derived at every
  signal point, at each junction's fouling points (its clearance distance
  on every branch), at stretch borders; the author may add or remove one.
  *Why:* sections are what an ЭЦ locks and releases; today
  `fit_to_occupancy` cuts the way at signals again on every check.
- **`Section`:** its graph intervals, its kind (track, junction, block),
  its junctions. State: occupied (from the trains' extents), locked by a
  route (which), released.

### 2. Infrastructure (derived and authored data)

- **`SignalPoint`:** the place (node, offset, facing), the name (литера),
  the station or stretch, the functions (a set: entry, exit, route, block,
  shunting, protection, repeater, distant), the lenses (a letter, a
  colour, a place on the model; on RTS routes from the sigcfg lights of
  the object's heads), the route indicators, whether the sections before
  it carry ALS codes. Several functions on one signal (an exit is a train
  and a shunting signal): the route's kind decides which applies.
- **`Station`:** name, ESR code (optional; the destination idea), its
  border (its entry signals), its tracks (numbers, useful lengths), its
  parks (reception, departure, sorting…: a name and their tracks). On RTS
  routes the tracks and parks come from the TDB track labels, which name
  the station, the track and the park ("Краснодар-1 п.7 … парк прибытия";
  seen on Kuban's Краснодар-1, 2026-11-23).
- **`Stretch`** (перегон): between two stations' entry signals; its
  tracks; per track the block (AB-3, AB-4, semi-automatic, none), one way
  or two, the current direction (a state and a resource); its block
  sections from the block signals on it.
- **`Switch`:** the junction and its control: central or by hand, its time
  to throw: about a second (the user, 2026-12-13: now it seems instant), a
  setting. In both modes, since the interlocking is one: while it moves
  the switch has no position, its routes' signals stay closed.

*Why stations and stretches:* routes are named and classed (reception,
departure, through) by them; a stretch holds the block kind and the
direction; the ДНЦ works by stretches.

### 3. Routes: the interlocking table (core)

- **`Route`:** id; name (signal–track, `Н-3`, `Ч1-ЧД`); kind (train,
  shunting); class (reception, departure, through, shunting); the start
  signal; the end (a signal, a track's stop point, a dead end); its
  sections in order; its switches and their positions; flank protection
  (guard switches and positions, derived); the approach (the block section
  before the start signal, as approach locking uses it now); the speed (by
  the turnouts' diverging speeds: defaults 1/9 40, 1/11 50, 1/18 80, 1/22
  120 km/h, to check, editable); auto working allowed *(corrected: auto
  working keeps a set route and opens it again after each train; a route
  that asks for itself is automatic route setting, a client of the
  commands)*; invitation allowed.
- **Conflicts**, derived once when built: a shared section, a shared
  switch in another position, opposing on a track or stretch.
- **Generation:** from each signal point along its facing, every way
  through the junctions to the points that can end a route of that kind,
  bounded by length and junction count. On RTS routes every `.rtsdb`
  station route must be found among them (a check).
- **The author's edits** are kept as a difference from the generated
  table (removed, renamed, a speed, a guard switch), so building it again
  keeps them.

*Why a table:* it makes the atomic set cheap and explainable, and it is
what the editor and the consoles show.

### 4. The interlocking at run time (core, server)

Resources: sections, switches, signal permissions, stretch directions.

**A route's life:**
1. **Asked** (ДСП, ДНЦ, the automation, an auto route): into the queue
   with a priority.
2. **Checked:** its sections free of other routes; its switches free or
   already right and not locked against it; flank switches; no conflicting
   route set; the stretch's direction; cars on its sections by its order
   (the train, shunting and invitation rules of today). Something not free:
   it waits, saying why (as "why it waits" now); never possible: refused.
3. **Locked**, all its resources in one serial-phase step, or none.
4. **Switches thrown**, each in its time, and checked in position.
5. **Open:** its start signal is permitted; the rules light it. Losing any
   condition (a section occupied ahead on a train route, a switch out of
   position) closes the signal at once; the route stays locked.
6. **The train enters:** the signal closes behind its head; a cancel now
   follows approach locking.
7. **Sectional release:** a section frees once the train has occupied it
   and left it, in the route's order (the order guards against a
   flickering section freeing early).
8. **Ended** when its last section frees.

**Cancel:** approach free, at once (4 s as now); approach occupied, the
timed release (3 min a train route, 1 min a shunting one, as now). The
ДСП's artificial release of a stuck section, with the same delay.
**Invitation:** a command on a signal; its invitation lights (ИСИ: flashing
white with the red) only while the ДСП holds it: as in МПЦ, the route
prepared, the directive given, then ПКМ (the right mouse button) held until
the train's head has passed the signal (the dispatcher among the testers,
2026-12-13); no time-out. Only at a signal whose mast has a lunar-white
lens (rules 16, 2026-12-25): an additional entry signal's yellow, red,
yellow has none. **Auto working** *(corrected)*: the route stays set after its
train and locks again; a manual cancel ends it. Routes that ask for
themselves (by a plan, or when a train approaches) are the automation's,
outside the interlocking. **Changing a stretch's direction:** allowed
when the stretch is free and no route is set onto it; per track, the same
order on single- and double-track stretches (in life they differ; a
dispatcher among the testers, 2026-12-11): the ДСП of the station that is
to send presses «Смена направления» for the track, the receiving ДСП
«Дача согласия»; then on two-way automatic block the block signals of the
opposing direction go dark and those of the set direction light. Turning
back, and turning a neighbouring track, go the same way. **Entries from the
wrong track:** on two-way automatic block each stretch track has at the
station an entry signal for trains on the wrong track too (НД, ЧД), by the
right track's entry, on the left of the way its trains run; they work as
the right track's entries: the same reception routes, commands and display
(a dispatcher among the testers, 2026-12-14); a reception from the wrong
track needs that track's direction set towards the station. **Switches:**
thrown one by one (refused locked or occupied), locked against throwing,
later handed to local control. **A track closed:** its sections refused to
routes.

### 5. The rules (a module per signalling system)

`evaluate(situation) → indication`, a pure function, run when its inputs
change (the core tracks them, as it does for RTS heads now).

**The situation** (read only, from the core): the signal's functions; the
route set from it (kind, class, speed, main or diverging, its end signal)
and whether it is permitted; the invitation; free block sections ahead
(Metrostroi's FreeBS: 0 when the first is occupied or closed, else the
next signal's plus one, capped); the next signal's indication (its meaning
and speed); the stretch's direction.

**The indication:**
- lit lenses (letter, steady or flashing) and the indicator's text;
- the meaning: stop, proceed with caution, proceed; the speed at the
  signal and the target speed at the next;
- the ALS code for the sections before it (CIS: green, yellow, red-yellow,
  none; a code byte for other systems);
- an RTS aspect (a SIGASP number) for the locomotive DLLs and the ЭК,
  which know only those.

**The CIS module:** per signal, a table of rows (condition → lenses,
meaning, code; the first match wins), filled from ИСИ templates by the
signal's functions and its routes' geometry; the author edits the rows.
Lens letters W1, W2… where a colour repeats. Two yellow, the upper
flashing when the next signal is open; invitation; shunting white and
blue; two greens on an exit onto a branch; white alone onto a branch
without block (the 2026-11-19 notes, checked against ИСИ).
Built 2026-12-31 as one table for every signal,
`signalling/data/cis/aspects.json5` (`native-signalling-implementation.md`,
"The aspect table"): what the interlocking's code showed, row by row and by
name; the ИСИ templates and an author's own rows are not.

Route-dividing signals (testers, 2026-12-21, Krasnodar-1, where tracks 1,
2, 3 and 4 are split into parts А and Б):
- a train route through the dividing signal onto the far part (ЧМ2 past
  НМ4АП onto 4А): the dividing signal ЧМ4БП shows **blue** (it is not
  opened as a train signal), the route signal before it (ЧМ2) **two
  yellows**;
- a reception up to the dividing signal (ЧМ2 onto 4Б): the route signal
  before it shows three yellows (the route database names these routes
  «… [три желтых]»);
- a route from the dividing signal itself, set later to carry the train
  on (ЧМ4БП past НМ4АП onto 4А, after a reception onto 4Б): it shows
  **one yellow**.
Kuban's RTS scripts give flashing yellow or blue in the first case,
depending on the switch beyond the next signal; the RTS tier keeps them.
Built of these: the second (rules 18, 2026-12-26; which receptions it
takes is in `native-signalling-implementation.md`, "Three yellows up to a
dividing signal") and the third, which is what a straight reception
shows anyway. The first, a train route through the dividing signal with
its blue, is not built.

**A mast opens with the lights it has** (rules 19, 2026-12-27; a dispatcher
among the testers: Краснодар-1's НII onto the stretch, two yellows with the
upper one flashing in the game and not one lamp lit on the console's diagram).
The rules above are for a mast with every lens they speak of; the routes'
authors stand masts with fewer, and the game's own head draws only what it has:
- two yellows and no green (НII, ЧМI; an additional entry signal «Ж К Ж»): two
  yellows whatever the way, the upper one flashing with the next signal open;
  onto the wrong track the yellow and the lunar white;
- one yellow and no green: the yellow, flashing with the next signal open; for a
  departure from a mast with a lunar white and no blue, the two together. A
  route signal with such a mast shows one yellow (Немцово's НМ2А onto track II,
  2026-12-28, a dispatcher among the testers), its white being the invitation
  and the shunting;
- a green and no yellow: the green, whatever is ahead.

**A block ends where the game's does** (rules 20, 2026-12-27; a dispatcher among
the testers: Краснодар-1's НII open on the console and red in the game). A
stretch is cut into sections at every joint: at the block signals either way, at
a switch on the stretch, at a barrier signal of a crossing. The game's own signals
know fewer borders: a head looks along the track up to the next head of
`SIGFN_NORMAL` facing the same way, and stays red while a train is anywhere before
it. So the block is that long here too. НII looks over ЧД-1, the switch section
9СП and ЧД-2, up to the block signal 1; before, only ЧД-1 was asked for, and НII
opened on the console with a train still on ЧД-2.
- A border is a head of `SIGFN_NORMAL` with a name or without one: the dark heads
  against the traffic, for the cab signal, are borders as well.
- A barrier signal (`SIGFN_INFO`) and a joint with no head of its own that way are
  none: the block runs on past them, and the console shows such a signal dark.
- A route whose sigcfg does not read keeps a border at every joint.

**A green and red mast onto a depot's track** (въездной, rules 21, 2026-12-28; a
dispatcher among the testers). Where such a mast stands before a depot's or a park's
tracks and no train has a way on past it, it is no exit signal: it shows green for a
shunting route onto the track past it, whichever signal that route starts from, and
red otherwise. How it is told from an exit signal is in
`native-signalling-implementation.md`, "A signal onto a depot's track".

**Luau:** a rules module may be Luau (a pure function, no writes to the
world, a time budget), for other countries. The CIS module is C++ with
tables. The automation (a dispatcher algorithm, an LLM on top) is a
client of the command API, a server mod, never inside the interlocking.
Whether a route has it and in which form, its **national profile** and the
server's setting «Автоматика маршрутов» decide (2026-12-14: CIS stays CIS,
Japan stays Japan): in the CIS the ДСП and the ДНЦ set routes, the
automation is off by default (a server may let it hold the stations nobody
took, or the trains a ДСП gives it); the Japanese
PRC with AUTO/MANUAL comes only with the Japanese profile. Details in the
implementation plan, "National profiles".

*Why this boundary:* national systems differ in their aspects and what
they mean, not in how routes lock. The inputs above cover CIS AB-3/AB-4,
German Hl/Ks, British four-aspect and American speed signalling.

### The read side: one interface for every reader

`SignallingView` (name to settle): for a train, the signals ahead with
distance, permissive or not, speed, RTS aspect, and the ALS code of the
section it is in; for drawing, each signal object's lit lights; for the
maps, the sections' and routes' states. The RTS `SignalSystem` serves it
from its heads, the native mode from its indications. *Why:* eight readers
take the heads directly now; without it each would need a second path.

## RTS compatibility

- RTS routes stay in RTS mode by default, untouched: sigscr, units,
  `.rtsdb`, station routes, the console's behaviour.
- Taking the interlocking out keeps RTS mode's behaviour: `server_test` and
  `content.server_kuban` unchanged.
- **The native mode on an RTS route** (opt-in, a signalling file in a mod
  over the TDB): a signal object's heads become one `SignalPoint`; its
  lenses are the heads' sigcfg lights, merged by place; the heads' scripts
  are not run, their lights drawn from the native indication. Functions are
  prefilled from `.rtsdb` (`UnitFlags` values *(corrected: not bits)*: 1
  a home signal, 4 an automatic one, 5 a home signal under auto working)
  and the names.
- The locomotive DLLs keep working: they get RTS aspects from the
  indication. openRTS's КЛУБ takes the ALS code itself.
- On the network both modes go as state through protocol v2; RTS mode's
  `0x460C` stays on the old protocol until v2 replaces it.

## Authoring

- **Before the editor's stages 4–5:** in Track control and the console's
  map, which already have signals, junctions and routes: a signal's
  functions and station, the generated routes shown and edited, the
  diagnostics; kept as `signalling.json5` in the route's mod.
- **With the editor:** the `Signal` component gets a native kind
  (functions, lenses from the model's lens markers, indicators); stations
  and stretches as components where the derivation needs help; the route
  table as a window; a live preview (a FreeBS slider); the diagnostics
  list.
- **Diagnostics:** a signal with no station or stretch; a route with no
  end; a section without joints at both ends (a junction's fouling point
  missing); a block signal inside a station; rows naming lenses the signal
  has not; rows never reached; a two-way stretch without signals for the
  other way; a route without a speed.

## The console's station diagram (the user, 2026-12-13)

Not the map as Track control draws it (the track's real geometry), but the
schematic picture of an ЭЦ panel or a ДСП's workstation, made from the
station's topology:
- **The layout:** the station's tracks as horizontal lines, numbered, the
  main tracks in the middle, the others above and below as they lie beside
  them (their order from the real geometry, the odd and even sides as the
  track numbers say); the throats at both ends, their switches as
  diagonals in the order they come along the track; the entry signals at
  the outer ends, the exit signals at the tracks' ends, shunting signals
  where they stand; the stretches leaving left and right to the
  neighbour station's name, each track of a stretch with its approach and
  departure sections only, two of them, and no block signals (a
  dispatcher among the testers, 2026-12-13: a ДСП's console does not show
  them). A stretch block by block is the ДНЦ's view. Per track of each
  adjacent stretch the console has its cells (the same dispatcher): the
  stretch's control lamp, an arrow (free: green when the station sends,
  yellow when it receives; red with a train on the track; flashing during
  a change), over the track on the diagram too, the «Смена направления» and «Дача согласия»
  buttons, drawn under the diagram (screen 01).
- **Made, then corrected:** the layout is computed (the order of tracks
  across, of switches along, compacted to a grid); the author or the
  dispatcher may move a track up or down or a switch along, kept as a
  difference in the signalling file, so a rebuilt diagram keeps it.
- **Lengths at the station's scale** (dispatchers, 2026-12-24: «лучше пусть
  станция не влезает, чем будет каша»): every numbered track is drawn
  about as long as it is on the ground beside the others, a sorting park
  as long as the tracks beside it, never squeezed to a stub so that the
  station fits the window; a big station is wider than the screen and
  scrolls. No crossing is drawn for it that the track does not have.
  Every platform in a station's area is drawn on its console, whatever it
  is named (a stop's «о.п.» platforms are not the station's). A platform is drawn its whole length on the side of its track where it
  stands on the ground, in the gaps the rows leave (no empty row for it),
  its bar close by its track's line so that it reads as that track's: an
  island as one narrow bar between its two tracks, its sections end to end,
  the two tracks one row apart where that holds (the bar a small margin from
  each), else two rows apart with the bar in the middle; a side platform as a
  bar of one thickness at that margin from its track; a platform's track and the next track on its
  side two rows apart at most (where more is left, the tracks beside it
  move a row closer, with no empty row opened along a platform); the
  track's signals and number go to the side of
  the line without a bar near them where that side has room (two tracks
  one row apart never both into the gap between them, and no view of the
  station or a park gets an overlap from it), and a signal or a name that
  still stands over a bar has a backing. A line of
  tracks may step a row at a dead end's tail or a branch that curves
  away, so a group of short tracks at one end of the station no longer
  holds empty rows across the whole of it; kept only where no crossing,
  overlap or bad switch is added (on a console, no label over another
  either).
- **Main tracks straight, crossovers short, at every station** (a
  dispatcher among the testers, 2026-12-27, by a photo of a real panel):
  a main track goes straight at a switch and over switches, the branch is
  what turns off («Сверху 1 и 2 главные пути изломаны. Это нормально… а
  вот стрелками и по стрелкам ломать нельзя!!!»); it bends only between
  two switches. A crossover is short, between rows side by side, never
  drawn across the whole park (Околицы's 63/69: «можно левее перенести и
  не делать его таким длинным»). A way goes beside its neighbours, with no
  needless climb over empty rows («зачем такое корыто», 2026-12-28). What is done and what is left:
  native-signalling-implementation.md, "The main lines straight over
  their switches".
- **What it shows**, as a workstation's diagram (a dispatcher among the
  testers, 2026-12-13): a train route set green, a shunting route yellow,
  a track or section occupied red, free grey, an occupancy shown within
  its signals (each signal stands at an insulated joint, the end of a
  track circuit: the sections end there); switches with their position, a
  small red circle on the point without control; the branch it is
  set to joins the point, the other has a wide gap (both while it moves, nothing else: no flashing), and a
  short constant stroke along the plus branch marks the normal position,
  the switch's number over or under that stroke (the same dispatcher,
  2026-12-14); signals as micro-signals with all their lenses as on site,
  the lit ones in their colours, the dark ones dark («Розжиг настоящий»,
  the same dispatcher; in RTS mode the lenses its aspect lights), the
  entries from the wrong track among them; the routes
  waiting and why; train numbers on their sections.
- **Worked as an ЭЦ panel:** as on an МПЦ (a dispatcher among the
  testers, 2026-12-13): a left click on the start signal, a left click on
  the end (the route's end signal, for a reception from Ч onto track I its
  НI, not ЧI; or the track), then a confirmation by the right button, in a
  free place or on the end signal, sets the route (the same command as
  everywhere); Esc before the confirmation drops the choice. Every
  action needs the right button's confirmation (the same dispatcher): its
  directive on the command bar by the left button, its object(s) by the
  left button, then the right button; a route's cancel is «Отмена», the
  start signal, the right button; so are switches, invitation, artificial
  release, blocks. Responsible commands keep their reason and second
  confirmation on top.
- **Parks:** a ДСП opens his station or only his park (the diagram, the
  routes list, the bell's stations); a large station split between
  several dispatchers.
- **Lines:** the ДНЦ's view, the stations as boxes along their stretches,
  each opened into its diagram.
- **In RTS mode too:** it needs the stations and sections, not the native
  signals: stations from `.rtsdb` and the track labels, sections from the
  interlocking of stage 1.

## Multiplayer

- The interlocking and the rules run on the server (or in single player's
  own server core).
- **Replicated as state** (protocol v2): switches (position, locked, by
  which route), sections (occupied, locked, releasing and the time left),
  signals (lit lenses, indicator, meaning), routes (state, why waiting),
  stretch directions, the queue. By interest: a ДСП gets his stations in
  full, a driver the signals near him.
- **Commands, one API:** set a route (from, to, kind, options), cancel,
  artificial release, throw or lock a switch, invitation, change a
  direction, close a track; checked by role (a station's ДСП, an area's
  ДНЦ, an admin, the server's automation).
- **Determinism:** commands applied in the serial phase, in a stable order
  (the tick they came in, then their id).

## Stages

1. **The interlocking out of `game_server.cpp`** into
   `simulation/interlocking`: sections at signals and fouling points,
   resources, the route state machine, approach locking, the queue, the
   reasons. RTS mode unchanged. It goes with protocol v2 step 3, where the
   state's ownership moved (2026-12-13) *(corrected)*.
2. **`SignallingView`**, every reader moved onto it, the RTS
   `SignalSystem` behind it. No change in behaviour (render checks,
   `server_test`, the КЛУБ tests).
3. **The native model** (stations, stretches, signal points, sections,
   generated routes, conflicts) and the CIS rules as tables, headless on
   synthetic tracks; then one station of an RTS route as an overlay, the
   viewer drawing native lenses.
4. **The station diagram** on the consoles, with parks; on RTS routes as
   well (stations and parks from `.rtsdb` and the track labels).
5. **Native signals in play:** opened only by the interlocking, AB-3 and
   AB-4, stretches with directions, ALS codes by section, invitation, auto
   routes; single player first.
6. **Multiplayer** on protocol v2 (needs its steps 1–3).
7. **Authoring** in Track control with the diagnostics; the editor's
   components later.
8. **Luau rules**; another country only when the user asks for one.

Nothing here comes before the multiplayer is stable (the testers'
advice); stage 1 goes with protocol v2 step 3. The implementation plan adds
stage 1a (the diagram builder, no play change, any time), stage 2a (ALS
codes by section over the RTS database, after stage 2) and stage 9 (train
plans, forecast, automatic route setting, the graph, after stage 6).

## Tests

- **Interlocking on synthetic graphs:** a refused set leaves nothing
  changed; conflicts (shared section, switch against, opposing); flank
  protection; sectional release order (a flickering section does not
  free early); approach locking times; the queue's order and reasons;
  stretch direction change refused while occupied.
- **RTS mode after stage 1:** every existing server and route test
  unchanged, `content.server_kuban` the same numbers.
- **Generation:** route counts on synthetic stations; on an RTS route
  every `.rtsdb` station route found.
- **CIS rules:** AB-3 and AB-4 sequences behind a train; a diverging route
  two yellow, the upper flashing when the next is open; invitation;
  shunting white and blue; an exit's two greens; ALS codes by section as
  the train runs.
- **The read interface:** RTS mode's readers give the same results before
  and after (render checks, КЛУБ, ЭК, traffic).
- **Determinism:** commands arriving in another order within one tick are
  applied in the stable order: the same state.
- **Network:** headless bots over the real protocol set and cancel routes
  from two consoles at once; the replicated state equals the server's.

## The user's answers (2026-12-13) and what is open

- The native mode over RTS routes: possible, but how its signals are set
  up there is to be worked out later (open).
- The first station: not chosen (open).
- A switch throws in about a second, a setting (above). The research found
  2.5–3 s for a real switch and 5–6 s for a paired one: a "realistic"
  preset; the default stays the user's second until he says otherwise.
- Parks (a big station's groups of tracks: reception, departure,
  sorting): wanted, so a ДСП can open his park alone; no locking logic
  needs them.
- The console's station diagram from the topology: wanted (above).
- Only the CIS for now.
