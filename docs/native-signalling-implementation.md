# Native signalling: the implementation plan

Status: the plan (2026-12-13); stage 1a and parts 1 and 2 of stage 1 built
2026-12-18 (their state under the stages). It turns `native-signalling.md`
(what and why) into modules, files, interfaces, data and stages with their
acceptance criteria. Its inputs: the code as it is (surveyed 2026-12-13,
"What the code has" below) and the research of 2026-12-13 (real CIS
interlocking, other simulators, RTS assets, station diagrams, national
systems, Japanese dispatching), consolidated with its contradictions and 63
recommendations outside the repo. Where the research corrected the first
plan, this plan follows the correction and says so (`native-signalling.md`
is corrected with it). The pictures of every screen are in
`images/signalling/` ("The user's side").

Defaults marked **(default)** stand until the user decides otherwise; the
open choices are listed at the end. The user's review of 2026-12-13
(lasting train ids, route instances, the tick's order, safe failures,
extensible indications, confirmation tokens, replication's numbering, no
dependency cycles) is folded in; it refines the architecture and adds no
function to the first version.

## Terms

The words the code, the interface and `tr()` use, one meaning each:

- **Section** (секция): a detection section, bounded by joints; occupied or
  free as a whole. Kinds: track, switch, block. A part of a throat past its
  switches' fouling points is of the switches' kind with no switch in it
  (`Section::plain`; "Cars past the fouling point hold no switch" below).
  A diamond crossing is no
  kind of its own: the spans of its two tracks exclude each other (a
  **crossing**, «State (2026-12-20): diamond crossings»).
- **Joint** (изостык): a section boundary: at a signal (not at logical
  heads), at a switch's fouling point (its clearance on each branch), at a
  stretch border, or placed by the author.
- **Route** (маршрут): from a start signal to an end, its sections in order,
  its switches with positions, its flank switches, its approach.
- **Approach** (участок приближения): the sections before a start signal
  that make a cancel timed; by the CIS rules, per signal kind: an entry
  signal's is one block section on AB-3 and two on AB-4 (research A §2.4).
  One definition for approach locking, the bell and the rules.
- **Preliminary / full locking** (предварительное / полное замыкание): how a
  route is locked, by its approach being free or occupied when it locks.
- **Auto working** (автодействие): a set route stays set and opens again
  after each train; a manual cancel ends it. A property of the
  interlocking. *Correction:* the first plan used the word for "a route that
  asks for itself when its approach is occupied"; that is automatic route
  setting.
- **National profile** (национальный профиль): a country's whole set: the
  aspects and rules, the interlocking's functions, the roles and station
  modes, the console and the automation's form. One per route; "National
  profiles" below.
- **Automatic route setting** (автоустановка, PRC): a client of the command
  API that asks for routes by a plan or by trains approaching. Never part of
  the interlocking. Its form and default come with the profile and the
  server's setting «Автоматика маршрутов».
- **AUTO / MANUAL** (АВТО / РУЧН): whether automatic route setting works on
  a district (or a throat) in one direction. The Japanese profile only.
- **District** (район управления): the objects one controller commands.
  **Park** (парк): a group of a station's tracks for viewing. *Correction:*
  the first plan mixed them; a ДСП opens a park to see it and commands his
  district.
- **Responsible command** (ответственная команда): a dangerous command
  (artificial release, auxiliary switch throw, invitation, auxiliary
  direction change, opening a closed track): confirmed twice, with a
  reason, counted, logged.
- **Invitation** (пригласительный): as a route (an invitation route) or as
  a command on a signal; lit only while the ДСП holds it (in МПЦ the route
  prepared, the directive given, then ПКМ, the right mouse button, held
  until the train's head has passed the signal; the dispatcher among the
  testers, 2026-12-13), no timer.
- **Variant route** (вариантный): chosen by a variant button, «В<n>», a
  point on the scheme with no signal and no joint, on a piece of track only
  the other path uses; set as start, then the variant button (several if
  needed), then the end (the dispatcher among the testers,
  2026-12-14, an МПЦ console's photo: «В4 — это кнопка вариантного
  маршрута», «начало — вариант — вариант (если надо несколько) — конец»).
  **Compound route** (составной): a chain of routes set as one
  ("Compound routes" below).
- **Train plan** (план поезда): stops, tracks, times, order and holds; drawn
  as a train's line on the graph.

## What the code has (2026-12-13)

Short, with the places the plan changes. Line numbers as of 2026-12-13.

- **Topology.** `formats/track_database.hpp` (TDB nodes and items),
  `simulation/track_network.hpp` (`TrackNetwork`, `JunctionState` with
  `selected`, `occupied`, `reservations`, `clearance`; `throw_junction`
  instant; `take_wanted_switches`), `simulation/track_traveller.hpp`
  (`TrackTraveller::leave` writes junction state from the train's step).
  Identities: a junction or vector node is its TDB node index, items their
  TrItemId. **No section identity anywhere.**
- **Occupancy.** Private to `SignalSystem::Impl` (`signals.cpp`, rebuilt from
  every train's extent in `update`), duplicated by `GameServer::Impl::extent`.
- **RTS signals.** `simulation/signals.hpp` (`SignalSystem`: sigscr VM, heads,
  server units from `.rtsdb`, holds, overrides; `update` on a 0.05 s step).
- **The interlocking today** lives inside `server/src/game_server.cpp`
  (8 460 lines): `HeldRoute`, the `routes` map keyed by train id (free routes
  by an id offset), `locked` junction set, `leg_blocked` (checks with
  reasons), `fit_to_occupancy` (sections recut at signals on every check),
  `release_route` and `releasing` (approach locking: 180 s, 60 s, 4 s, the
  firm and quick parts of 2026-12-10), `waiting_routes`, `step_segments`
  (`.rtsdb` segments), `open_signals`/`close_signals` (a manual RTS unit set
  open; sigscr lights it). Routes come from five places: by signal names,
  the map's request (`preview_route`), free routes, RTS's hand route 0x4619,
  `.rtsdb` segments.
- **Release** frees a junction once the train's rear is 30 m past it: not
  section by section.
- **Consoles.** Text commands in `server/src/console.cpp` (`route`,
  `junction`, `signal`, `segment`); console messages in `net/play.hpp`
  (`ConsoleRouteAsk`/`Answer`, `ConsoleWaitingRoute`, …); the viewer's
  `TrackControl` (geographic map, menus), `ConsolePanel`; `trackmap::TrackMap`
  is geographic only. Every console is equal: no district, no role.
  Refusals are free text plus a code 0/1/2.
- **Tick.** `GameServer::tick`: own trains, consoles' broadcast, wanted
  switches, segments, waiting routes, release, releasing timers, signals on
  a 0.05 s accumulator with real `dt` (trains use `dt × speed`), unit and
  head diffs, the approach bell. Single-threaded.
- **Editor.** `editor::Host` (docking, Edit/Play), `UndoStack`, `field_ui`
  (reflection-driven inspector), `scene` components; the track and signal
  stages (4, 5 of `editor.md`) not built.
- **Tests.** `signal_test`, `server_test` (`switch_track`, `throat_track`
  fixtures; `map_routes`, `section_hold`, `station_segments`, `approach_bell`,
  Kuban `content`), `track_test`, `path_test`; tools `signal-check`,
  `track-check`, `path-check`.

The gaps the plan closes: no section model; global junction state written
from the train's step (against "State ownership" 6 in `net-protocol-v2.md`);
two reservation systems (AI paths and server routes); instant switches and
ad hoc locks; no route table, conflicts or flank protection; release not by
sections; signals opened through RTS units; real-time signal step against
game-time trains; consoles without schematic, districts or roles.

## Modules

| Module | Target | Depends on | What it holds |
|---|---|---|---|
| `core/` | `openrts_ids` (new, INTERFACE, headers only) | — | the lasting 64-bit ids: `TrainId`, `CarId` (moved from `net/v2/ids.hpp`, which keeps aliases), `IdCounter` |
| `signalling/api/` (new) | `openrts_signalling_api` (INTERFACE, headers only) | ids | what readers and producers outside need: `Interval`, `TrainExtent`, `WorldKey`, the read interface `SignallingView` and its values (`SignalAhead`, `CabReading`, `LitLights`, `Permission`, `Speed`, displays, data items) |
| `signalling/` (new) | `openrts_signalling` | core, formats, simulation, signalling_api | the infrastructure model, occupancy, the interlocking, the native rules and their engine, the derivation, the read side's adapters (`rts_view`, `native_view`); headless, no ImGui, no network |
| `diagram/` (new) | `openrts_diagram` (layout), `openrts_diagram_ui` (drawing, with the UI) | core, signalling (data only); ui, imgui for drawing | the station diagram's layout builder and its edits; drawing a layout with live state into an ImGui draw list |
| `simulation/` | `openrts_simulation` | + signalling_api | stays: `TrackNetwork`, trains, RTS `SignalSystem` (RTS mode); loses the writes of junction state from the train's step; its readers (КЛУБ, traffic, the electronic map) read through `SignallingView`; trains give their `TrainExtent`s |
| `trainplugin/` | `openrts_trainplugin` | + signalling_api | the DLLs' aspects through `SignallingView` |
| `server/` | `openrts_server` | + signalling | hosts one `signalling::World`; commands in, changes out; roles |
| `net/` | `openrts_net` | + ids | protocol v2 messages for signalling (`net/v2/signalling.hpp`), plain fields and ids; it never links `openrts_signalling` |
| `dispatch/` (new) | `openrts_dispatch` | net, ui, imgui (no backend), trackmap, audio, diagram_ui | the consoles' windows and their client side: today's console (Track control, the console panel, players, chat, voice, the radio call, the bell) moved out of `viewer/src/`, then the native windows; hosted by two programs |
| `arm/` (new) | `openrts-arm` | dispatch, imgui_gl | the АРМ as a program of its own: no 3D, no trains simulated, no models; only the consoles, drawn by OpenGL, no WebGPU ("A program of its own") |
| `viewer/` | — | + dispatch | hosts the same windows: the dispatcher through the game client, as now (`--mp-console`) |
| `editor/` | `openrts_editor` | + signalling, diagram_ui | the signal and topology editors as editor windows |
| `signalling/route/` (new) | `openrts_signalling_route` | signalling, signalling_derive, diagram, simulation, formats | a real route as a line: the track, the derived stations, their diagrams and the interlocking's infrastructure in one call (`build_route_line`) |
| `tools/signalling-check/` (new) | `openrts-signalling` | signalling, diagram | derivation reports, golden numbers, layouts to PNG, scripted interlocking runs |

*Why a module of its own and not `simulation/interlocking`:* the server,
the viewer (single player runs the same server core), the editor, the tools
and the tests all link it; `simulation` already has 44 sources; the
interlocking has its own owner and phase ("State ownership"), which a
separate library makes visible. *Why the diagram apart from `trackmap`:*
`trackmap` draws the real geometry from above; the diagram is a computed
schematic; the server's window and the editor need either.

**No cycles.** The links go one way:

```
openrts_ids ─┬─> openrts_net ──────────────────────────────┐
             └─> openrts_signalling_api ─> openrts_simulation ─> openrts_signalling ─┬─> openrts_server
                         │                       │                                    ├─> viewer, editor, tools
                         └─> openrts_trainplugin ┘                                    └─> openrts_diagram ─> openrts_diagram_ui ─> openrts_dispatch ─> viewer, openrts-arm
```

`simulation` and `trainplugin` know signalling only through the abstract
`SignallingView` and the plain types of `openrts_signalling_api`; the
adapters that implement it (`rts_view` over `SignalSystem`, `native_view`
over `World`) live in `openrts_signalling`, above `simulation`, and are
handed down by the server or the viewer at start. Nothing below
`openrts_signalling` links it. *Checked:* a test (`openrts.deps`) reads
CMake's `--graphviz` output of the configure and fails on any cycle and on
a link from `openrts_simulation`, `openrts_trainplugin` or `openrts_net` to
`openrts_signalling` or `openrts_diagram`.

## Data

### Files

- **`signalling.json5`**, in the route's mod (authored): the zones whose
  signals openRTS lights (built 2026-12-31, signalling-file.md; the plan had one mode, `rts` or
  `openrts`, for the whole route), the national profile (`cis`), the rules' variant, the sources' prints
  (`base`: sha1 of the TDB, the world files, sigcfg), and **only the
  author's edits** (read and checked, of no effect yet), each with `was` (the derived value it replaced). The
  diagram's edits, the districts, the parks, the stations' names and
  numbers live here too.
- **`signalling.derived.json5`**, written by the derivation into the user's
  cache (never in the mod): every derived value with `from` (which rule or
  data gave it) and `doubts`. The author sees it; the game never needs it
  (it derives again if the prints differ).
- **The rules' templates**, `signalling/data/<profile>/*.json5` (`cis` first), embedded in the
  binary at build time (`cmake/embed_file.cmake`) and overridable by a mod
  file of the same name. Built 2026-12-31: `aspects.json5` ("The aspect
  table"); a mod's file does not take its place yet.
- **A personal layout** (a dispatcher's own diagram edits) in the user's
  profile, keyed by route and station.

A derived value that changed under an edit whose `was` no longer matches is
a conflict in the report, never silently overwritten (research B: TSW's and
Zusi's lesson).

### National profiles (decided 2026-12-14)

The developer, 2026-12-14: «надо сделать чтобы СНГ было
СНГ, а япония была японией, и так с другими странами»; automatic route
setting from the Japanese research is «по сути лишнее» for the CIS and
stays only «отдельной настройкой где-то аж на сервере». So the countries of
the research are not merged into one console: a route has one **profile**,
and a profile brings its whole set.

- **Where:** `signalling.json5` names it (`profile: "cis"`), set by the
  route's author; the derivation's default is `cis`. The server shows it
  and cannot change it. The rules' templates are per profile,
  `signalling/data/<profile>/`.
- **What it decides:** the aspects and the rules; the interlocking's
  functions (auto working, invitation, auxiliary throw…); the roles and the
  station modes; the console's commands and screens; the automation's form
  and the default of the server's setting below. In code a `Profile`
  (`signalling/include/openrts/signalling/profile.hpp`), data read by the
  interlocking, the server and the consoles. A function outside the profile
  is not offered: its command is refused «нет в профиле», its screen not
  shown.
- **СНГ** (`cis`, the only one built in stages 1–9): the ДСП and the ДНЦ
  set routes (start, end, ПКМ); station modes диспетчерское (the ДНЦ, ДЦ),
  автономное and резервное (the ДСП), local control of throats and
  switches given by the ДНЦ; auto working (the blue base); the ГИД that
  writes itself; the ДНЦ's orders and the radio. No AUTO/MANUAL by
  direction and no route suggestions (research E §7: route setting by the
  graph is not described for CIS systems).
- **Япония** (`jp`, research E): the graph runs the routes (PRC): AUTO /
  MANUAL by station, direction and throat, in MANUAL the suggestions
  «задать / отложить / пропустить», station handling (駅扱い), notices to
  drivers from graph edits with «Принял». Built only with a Japanese route;
  its screens are drawn then (research E's concept В5 is the reference).
- **Other countries** (research D: Poland, Germany, Great Britain, the USA,
  ETCS/CBTC): each a profile of its own when its research and a route come.
- **No mixing:** a function of one profile never appears in another; the
  server's setting below narrows or widens only what the profile allows.

**The server's setting «Автоматика маршрутов»** (screen 48): three values,
the profile's default:
- **выкл** (**the CIS default**, the developer,
  2026-12-14): only people set routes; at an empty station trains wait at
  the signals, routes on auto working still open again; the ДНЦ takes an
  empty station into ДЦ, or a ДСП asks for it and gets it by the ДНЦ's
  directive (screen 23);
- **только пустые станции**: the automation holds the
  stations nobody took; a station a ДСП or the ДНЦ holds is theirs alone,
  the automation sets no route there and suggests none; a person taking an
  empty station takes it whole, the automation's requests there dropped;
- **разрешена**: also at a held station, in the profile's form. CIS: the
  holder gives the automation trains (one, several or all) and takes any
  back at any time (screens 15, 30, 33); still no AUTO/MANUAL and no
  suggestions. Japan: AUTO/MANUAL by direction and throat, as PRC (the
  Japanese default).

In every form the automation is a client of the same interlocking as the
consoles (research E §10.2): its routes are checked as anyone's.

### Keys (what an edit names)

Edits and saved state name objects by keys that survive a rebuild:
- a signal: world tile + world object UiD, and a print of its place (node,
  offset, facing) to notice a moved object;
- a switch: its number (from the CIS rule or the author), stored once with
  its junction's place;
- a track: its number from a track label, `.rtsdb`, platforms or generated;
- a route: its ends' names + its switches' keys with positions;
- a station: its name (normalised: case, Latin look-alikes to Cyrillic).
Plus a station's topology hash, to tell "rebuilt the same" from "changed".

Run-time ids (`SectionId`, `RouteId`, …) are dense indices given by the
build, stable for one build of one route; they go on the wire, keys go in
files. Two kinds of ids are not indices:
- **`TrainId`**, the lasting 64-bit train id of protocol v2
  (`core/ids.hpp`), in every interface that names a train; never a 32-bit
  number.
- **`RouteInstanceId`**, 64-bit, given once per setting of a route and never
  again in a world's life (an `IdCounter`, kept in saves). `RouteId` names a
  route of the table (its definition); a `RouteInstanceId` names one setting
  of it, from its request to its end. Setting the same route again, or auto
  working locking it again after a train, makes a new instance; the
  instances of one auto working run share a `series` (the first instance's
  id).

### The infrastructure (immutable after a build)

`include/openrts/signalling/infrastructure.hpp`:

```cpp
namespace openrts::signalling {

enum class SectionId : std::uint32_t {};
enum class SwitchId  : std::uint32_t {};
enum class SignalId  : std::uint32_t {};
enum class RouteId   : std::uint32_t {};
enum class StationId : std::uint16_t {};
enum class StretchId : std::uint16_t {};
enum class DistrictId: std::uint16_t {};
enum class ParkId    : std::uint16_t {};

struct Interval { std::uint32_t node; float from_m, to_m; };   // on a TDB vector node

enum class JointKind : std::uint8_t { signal, fouling, stretch_border, authored };
struct Joint { simulation::TrackLocation at; JointKind kind;
                bool out_of_gauge{}; };        // негабаритный: drawn red (from the sections, or by the author)

enum class SectionKind : std::uint8_t { track, switch_area, block };   // a diamond: Infrastructure::crossings
struct Section {
    SectionId id; std::string name;            // "9-11СП", "3П", "1П" (block: "1П-2")
    SectionKind kind;
    std::vector<Interval> intervals;
    std::vector<SwitchId> switches;
    StationId station{}; StretchId stretch{}; DistrictId district{};
    AlsCoding als;                              // coded or not, carrier
    bool out_of_gauge_with_neighbours{};        // негабаритная
};

struct Switch {
    SwitchId id; std::uint32_t junction_node; std::string number;
    float throw_s;                              // per switch; settings give the default
    std::optional<std::uint16_t> pair;          // paired group, thrown in turn
    std::array<SectionId, 1> section;
    bool movable_frog = false;                  // optional, set by the author only: the label reads "N/NС"
};

struct VariantPoint {                           // a variant button, «В4»: a small white dot and its name
    std::string name;                           // from В1 within the station
    StationId station; EdgeId edge;             // the piece of track it stands on; no signal, no joint
};

enum class Function : std::uint16_t {          // a set: a mast may be several
    entry = 1, exit = 2, route = 4, block = 8, shunting = 16,
    protection = 32, repeater = 64, distant = 128, barrier = 256 };
struct Lens { char letter; char index; Colour colour; glm::vec3 model_pos; LensKind kind; };
struct SignalPoint {
    SignalId id; WorldKey key; simulation::TrackLocation at;
    std::string name;                           // литера; generated ones marked
    std::uint16_t functions;
    bool wrong_track = false;                   // an entry from the wrong track (НД, ЧД): left of its trains' way
    std::vector<Lens> lenses;                   // all the shape's heads, merged by place
    std::vector<Indicator> indicators;          // route indicators, invitation lamp
    StationId station{}; StretchId stretch{};
    std::uint16_t rules;                        // index into the rule tables
};

enum class RouteKind : std::uint8_t { train, shunting, invitation };
enum class RouteClass: std::uint8_t { reception, departure, through, transfer, shunting };
struct SwitchSetting { SwitchId sw; bool minus; };
struct RouteEnd { enum Kind : std::uint8_t { signal, track_stop, no_switch_section,
                  dead_end, siding, clear_out } kind; SignalId signal{}; SectionId section{}; };
struct Route {
    RouteId id; RouteKey key; std::string name;  // "Н-3П", "Ч1-ЧД"
    RouteKind kind; RouteClass cls;
    SignalId start; RouteEnd end;
    std::vector<SectionId> sections;            // in order
    std::vector<SwitchSetting> switches;
    std::vector<VariantId> buttons, via;        // the variant buttons it passes, in order; those that name it
    std::vector<SwitchSetting> flank;           // derived (the Zusi rule), editable
    std::vector<SectionId> approach;
    std::vector<SectionId> out_of_gauge;        // must be free, not locked
    SpeedClass speed; std::uint32_t length_m;
    bool variant{}, wrong_track{}, through_allowed{}, auto_working_allowed{},
         invitation_allowed{};
    char indicator{};                           // the route indicator's sign
};

struct Station  { StationId id; std::string name; std::string esr;
                  std::vector<SignalId> border; std::vector<Track> tracks;
                  std::vector<ParkId> parks; };
struct Track    { std::string number; std::vector<SectionId> sections;
                  std::uint32_t useful_m; ParkId park{}; };
struct Park     { ParkId id; StationId station; std::string name; };
struct District { DistrictId id; std::string name; std::vector<StationId> stations;
                  /* plus explicit sections/switches for split stations */ };
enum class Block : std::uint8_t { ab3, ab4, pab, also, none };
struct Stretch  { StretchId id; StationId a, b; std::vector<StretchTrack> tracks; };
struct StretchTrack { Block block; bool two_way; std::vector<SectionId> blocks;
                      std::vector<SignalId> signals_ab, signals_ba; };

struct Infrastructure {
    std::vector<Joint> joints; std::vector<Section> sections; std::vector<Switch> switches;
    std::vector<SignalPoint> signals; std::vector<Route> routes;
    std::vector<Station> stations; std::vector<Park> parks;
    std::vector<District> districts; std::vector<Stretch> stretches;
    Csr<RouteId, RouteId> conflicts;            // shared section, switch against, opposing
    Csr<SectionId, RouteId> routes_by_section;
    Csr<SwitchId, RouteId> routes_by_switch;
    Csr<NodeId, SectionId> sections_by_node;    // occupancy lookup
    Dependencies depends;                       // object -> dependent signals (the engine)
    std::uint64_t hash;                         // of everything above; checked at login
};
}
```

### The run-time state

`include/openrts/signalling/state.hpp`; owned by `World`, written only in
its phase:

```cpp
enum class RouteInstanceId : std::uint64_t { none = 0 };
enum class Occupancy : std::uint8_t { free, occupied, unknown };
struct SectionState {
    std::uint32_t rev;                          // grows with every change of it
    Occupancy occupancy; RouteInstanceId locked_by{}; bool lock_forward{};
    float release_left_s{};                     // timed release running
    bool blocked{}, closed{}, false_occupancy_mark{};
};
enum class Position : std::uint8_t { plus, minus, moving, lost };
struct SwitchState {
    std::uint32_t rev;
    Position position; bool target_minus{}; float moving_left_s{};
    RouteInstanceId locked_by{}; bool blocked{}, local{}, run_through{};
};
enum class Phase : std::uint8_t { requested, waiting, locked_preliminary, locked_full,
    throwing, open, closed_by_train, releasing, cancelling, ended, refused };
struct RouteInstance {
    RouteInstanceId instance; RouteId route; RouteInstanceId series{};
    std::uint32_t rev;
    Phase phase; Reason why; Actor by; std::uint64_t command;
    float timer_s{}; bool auto_working{}; TrainId train{};
};
struct SignalState { std::uint32_t rev; Indication shown; std::uint16_t row;
                     double recheck_at{}; bool unsettled{}; bool rule_failed{}; };
struct StretchState { std::uint32_t rev; bool forward; bool changing{}; std::uint8_t consent{}; }; // per stretch track
struct State {
    std::uint64_t epoch;                        // this world's build and start (replication)
    std::uint64_t seq;                          // the tick's number, +1 per published tick
    std::vector<SectionState> sections; std::vector<SwitchState> switches;
    std::vector<SignalState> signals; std::vector<StretchState> stretches;
    std::vector<RouteInstance> routes;          // the live instances, sorted by instance id
    Counters responsible;                       // per station and kind
};
```

`rev` grows with every change of its object: the confirmation tokens and the
journal name the revisions they saw. `false_occupancy_mark` is a field in
reserve (faults later). "No data" is the client's state, never the
server's.

**Unknown occupancy is occupied, and more.** A section is `unknown` when
the server cannot say: a player's train whose position has not come for
longer than the extrapolation allows (5 s today), a train's extent off the
graph, the first tick after a world loads before the trains are placed. An
`unknown` section counts as occupied for every check (no route locks
through it, no signal protecting it permits, no ALS code is sent over it);
it never frees a route's sections by sectional release (the release waits
for a known free); a timed release over it does not run out. It turns
`free` only on a fresh extent that does not cover it.

## Interfaces

### Commands and replies

`include/openrts/signalling/commands.hpp`. One API for the ДСП, the ДНЦ, the
automation, the text console, the editor's MCP and the tests:

```cpp
struct Actor { std::uint32_t user; std::uint64_t session; Role role;
               std::vector<DistrictId> districts; };
enum class Role : std::uint8_t { dsp, dnc, admin, automation, server };

struct SetRoute    { SignalId start; RouteEnd end; std::vector<VariantPointId> via;
                     RouteKind kind; bool queue_if_waiting = true;
                     bool compound = false; std::vector<RouteId> chain; }; // "Compound routes" below
struct CancelRoute { RouteInstanceId instance; };
struct ArtificialRelease { std::vector<SectionId> sections; };      // responsible
struct ThrowSwitch { SwitchId sw; bool minus; bool auxiliary = false; }; // aux: responsible
struct Block       { ObjectRef object; bool on; };                   // signal, switch, section
struct Invitation  { SignalId signal; SignalId end; bool held; };   // «ПС», responsible; lit while held: the client repeats it, a missed beat puts it out
struct ChangeDirection { StretchId stretch; std::uint8_t track; bool auxiliary = false; }; // the sending ДСП
struct GiveConsent { StretchId stretch; std::uint8_t track; bool on; };        // the receiving ДСП
struct CloseTrack  { SectionId section; bool closed; };              // opening: responsible
struct SetAutoWorking { RouteInstanceId instance; bool on; };   // off: its whole series
struct SetAutomation  { DistrictId district; bool odd; bool automatic; }; // jp only: AUTO/MANUAL
struct GiveToAutomation { StationId station; std::vector<TrainId> trains; bool all; bool take_back; }; // cis, «разрешена»
struct Handover    { DistrictId district; std::uint32_t to_user; Role to_role; bool when_free; };
struct RequestControl { DistrictId district; };             // the ДСП's «Запрос управления» to the ДНЦ
struct AcceptControl  { DistrictId district; bool accept; }; // the ДСП's «Принять» after the ДНЦ's directive (a Handover)
struct Reopen      { SignalId signal; };

using CommandBody = std::variant<SetRoute, CancelRoute, ArtificialRelease, ThrowSwitch,
    Block, Invitation, ChangeDirection, GiveConsent, CloseTrack, SetAutoWorking, SetAutomation,
    GiveToAutomation, Handover, RequestControl, AcceptControl, Reopen>;
struct Command {
    std::uint64_t id; Actor actor; CommandBody body;
    std::string reason;                          // required for responsible ones
    std::uint64_t confirm{};                     // the token of the first confirmation
    std::uint64_t seen_seq{};                    // the state the sender saw (for the journal)
};

enum class Outcome : std::uint8_t { done, queued, waiting, refused, needs_confirmation };
struct Reason { ReasonCode code; ObjectRef subject; ObjectRef by; float eta_s = -1; };
struct Reply  { std::uint64_t command; Outcome outcome; std::vector<Reason> reasons;
                std::uint64_t confirm_token{}; RouteInstanceId instance{}; };
```

`ReasonCode` is one dictionary (`signalling/reasons.hpp`), each code a
Russian `tr()` string with its objects: «враждебный маршрут %s через %s»,
«стрелка %s замкнута маршрутом %s», «секция %s занята (поезд %s)», «ждёт
направления перегона %s», «пропускает поезд %s», «нет пути из %s в %s»,
«не ваш район: %s (управляет %s)», … The consoles, the journal and the
tests show the same words.

**Late commands.** A command names the instance it acts on, never "the
route from this signal". A cancel (or an auto working off) for an instance
that has ended is refused «маршрут уже закончился» and the reply names the
live instance of the same series, if auto working made one, so the console
offers to cancel that one: a cancel late by a tick never cancels the route
set after it. Turning auto working off acts on the whole series. Commands
are applied in the tick they arrive, in a stable order (the tick received,
then the command id).

**Responsible commands** go in two steps. The first `Command` (no token)
changes nothing: the server checks it as if to execute it, and replies
`needs_confirmation` with what will happen and a token. The token is a
random 64-bit number held **on the server** in a table with:
- the user and his login session (`Actor::user`, `Actor::session`);
- the command: its kind and a hash of all its arguments;
- the infrastructure's hash and the revisions (`rev`) of every object the
  command touches, as the check saw them;
- an expiry (30 s) and "used".

The second `Command` carries the token and the reason. It is executed only
if the token exists, is unused, not expired, was given to the same user in
the same session for a command with the same kind and arguments, and the
infrastructure's hash is the same; then **every condition is checked again
on the current state**, and the actor's role and district too. If a
touched object's revision changed since the token (a section occupied, a
route set over it), the server does not execute: it replies
`needs_confirmation` again with a new token and the new consequences
(«состояние изменилось — подтвердите заново»). A token is single use and
dies with its session. The counter grows and the journal records (actor,
reason, the revisions seen, the outcome) only on execution.

### The interlocking

`include/openrts/signalling/interlocking.hpp`:

```cpp
struct Settings {
    float switch_throw_s = 1.0f;     // (default) the user, 2026-12-13; "realistic": 3 / 6 paired
    float cancel_free_s = 4.0f, cancel_train_s = 180.0f, cancel_shunting_s = 60.0f;
    float invitation_beat_s = 0.5f;  // the client's hold repeats; none for that long: out
    float manual_set_timeout_s = 0;  // 0: the manual queue keeps requests (default); 40: real
    bool  sectional_release = true;  // the two-stage criterion
    std::uint16_t max_routes_per_signal = 64;
};

struct Preview { std::vector<Route> candidates; std::vector<Reason> blocking; };

class Interlocking {
public:
    Interlocking(const Infrastructure&, const Settings&);
    Preview preview(const SetRoute&, const State&) const;          // no change; any thread
    void apply(std::span<const Command>, const OccupancySnapshot&,
               State&, ChangeLog&, std::vector<Reply>&);           // serial phase
    void step(double dt_game, const OccupancySnapshot&, State&, ChangeLog&); // timers
};
```

A route's life, each step a function with its test:
1. **Request** (`SetRoute`): the route of the table by start and end, the
   main one of several; a way picked by variant buttons comes as the
   route itself (`SetRoute::route`, "Variant routes" below). No way over
   the buttons pressed: the console refuses in words and sends nothing
   (what an МПЦ does then is asked; refusing with the reason is the
   assumption).
2. **Check** (`check_route`): sections free of other routes and in the
   direction; switches free or right and not blocked; flank switches
   settable; out-of-gauge sections free; no conflicting route set; the
   stretch's direction; occupancy by kind (train: free to the end;
   shunting: may be occupied beyond the first section, or the first two
   where the first has no switch; invitation: the
   receiving track may be occupied). Something will free: `waiting` with
   the reasons and an estimate; never possible: `refused`.
3. **Lock** (`lock_route`), all resources at once or none: `preliminary` if
   the approach is free, `full` if occupied.
4. **Throw** each switch not in place, in its time; paired groups in turn;
   while moving the switch is `moving` (no control). The route waits.
5. **Open**: the start signal permitted. Losing a condition (a section
   ahead occupied on a train route, a switch losing control) closes it; the
   route stays locked. A closed signal does not open again by itself
   (except under auto working); `Reopen` opens it.
6. **Closed by the train**: a train route's signal closes as the head
   passes; a shunting signal as the tail passes (research A §2.5).
7. **Sectional release**, two-stage: a section frees once the train has
   occupied it **and** the next one, and then left it; in the route's order;
   a flickering section does not free early. **A shunting move that turns
   back on its way** (rules 16; testers, 2026-12-26: from М24 past М6,
   which faces it, and back by М6) never comes to the rest of its route:
   the rest is released by itself once every section the move came to is
   free again and it has left by a route from a signal of those sections
   that faces the other way, its whole length past that signal; the
   protocol says so. Gone back with no such route (by a hand signal), or
   with cars left standing there, the route stays locked as before, for
   the artificial release. Where a shunting route ends is not changed by
   this: at the next signal facing the move, on a track or at a buffer.
   **The signal is free before the route is** (rules 17; testers,
   2026-12-26): a route its train has used holds the sections and switches
   it still has locked and no longer its signal, so another route from the
   same signal is set as soon as what it runs over is free (before: refused
   as already set until the last section was released, and a train standing
   short of its track's end kept the entry signal shut for the other
   tracks). Of the two the signal shows the new one, and `Reopen` and a
   cancel by the signal are its. A route asked while one from its signal is
   being cancelled is refused, or waits in the queue, for its sections.
8. **Ended** when the last section frees. Under auto working the route locks
   again at once as a **new instance** of the same series; the old
   instance's id is never reused.

**Cancel** (`CancelRoute`): approach free → after `cancel_free_s`; approach
occupied → `cancel_train_s` / `cancel_shunting_s`; **interrupted** if the
section beyond the signal becomes occupied (the train passed the signal);
across districts, each district's part by its own controller.
**Artificial release** of sections: prepared, then executed as a group,
timed as a cancel. A signal is open only while every section of its route
ahead of the train is locked by it: one open over them closes as the
release begins, with a line in the protocol, and does not open again
without them (rules 15; before, it stayed open over an unlocked section).
So too before a shunting move that stands at its signal: a section let go
by hand is not one the move has left behind. The rest of such a route is
cancelled as any other no train has come onto.
On the console (the dispatcher, 2026-12-14): a cancelled route's band stays until
its time delay ends, its signal closed at once; the sections of an
artificial release flash until they are released. A route that a train has
used and whose track is released so is no longer hostile to a route onto
that track from the other end (rules 15, below).

### Compound routes (2026-12-25)

`include/openrts/signalling/chain.hpp`. A train route from a signal past
the station's own train signals to a far one is set by one command: the
table's routes one after another, each ending where the next one's signal
stands (entry → route signal → track → exit signal → stretch). It is a
station's setting, off by default (`StationState::compound`); off,
nothing asks for one and nothing below happens.

**The way.** `find_chains` gives the ways by two routes or more (eight at
most), the best first: the fewest switches on the minus, then the
shortest, then the routes' order in the table, the same on every machine.
Routes that cannot stand together (a section of both, a switch both ways,
the two ways over a diamond crossing) make no way. The interlocking takes
the best way with nothing against any of its routes; where there is none,
the best way of all, and says what stands against it. An end one route
leads to is set by that route, as before. Krasnodar-1 of Kuban
(`openrts.content.signalling_route`): the far ends of every one of its 56
train signals with such ends are those a plain walk through the table
finds, and each of its 134 far tracks is set and taken off.

**All or nothing.** `SetRoute` with `compound` is one command: every route
of the way is checked, and all are locked in one tick or none is. A
refusal names the route it is about: «маршрут НМ1 → IАП: секция IАП
занята» (`Reason::route`). `SetRoute::chain` is the way the console
showed; the interlocking sets that way or refuses, and never another one.
Without it, it chooses. In the state the pieces are ordinary routes, each
with the next one's number (`RouteInstance::next`); they are used by the
train and released behind it one by one, as routes set one by one are.

**The order of opening.** The aspects of a tick are worked out after every
signal of that tick has opened, each from the signal ahead of it, so the
start signal shows the right aspect at once if the signal ahead opens no
later than in the same tick. The routes are locked from the far one to
the near one in one tick, but their switches may come over in different
ticks: a signal therefore waits while a later route of its way still has
a switch moving. A switch that has lost control is not waited for: the
near signal opens then, and warns of the closed one, as with routes set
one by one.

**Cancel.** A cancel of a route of the way cancels it and those after it
which no train has come onto; the ones before it stay. Each has the time
delay its own approach calls for, as when cancelled alone: with a train
before the start signal the first route lets go after the long delay and
the rest after the short one. With half of the way run through, a cancel
of the route ahead of the train takes the rest.

**The queue.** A route the server asked waits whole (all its pieces are
`waiting`, with the same reason) and is locked whole. A console's is
refused, not queued, as any other (rules 11).

**What it does not do.** Shunting routes, auto working, the invitation
and the reception from the wrong track are as they were; auto working or
shunting asked together with `compound` is refused. Another way than the
interlocking's is picked by its variant buttons ("Variant routes" below);
the console then sends it as `chain`. The setting lives while the server or the trainer runs,
as `signalling auto` does, and is off again after a restart; a trainer's
scenario may have it on (`compound: ["Берёзово"]`).

The rules' version is 16 as before: a command without `compound` does
what it did.

### Variant routes

The table keeps every way between the same two ends that takes at most four
switches on the minus more than the best one (two crossovers;
`RouteSearch::variant_slack`), the main one first. (Until 2026-12-27 the best
three with one crossover more: a dispatcher among the testers found buttons on
the diagram that led nowhere, В6 from Краснодар-1's НМ5БП by switches 122 and
100, and no way from Ведмидивка's Н5 by 30, 24, 22 and 20.) The others are taken by
**variant buttons**: small white dots «В1», «В2»… beside the tracks of the
station's diagram (`include/openrts/signalling/variants.hpp`).

**Where they stand.** `place_variants` works them out of the route table
alone, in `Infrastructure::finish()` after the hash. A server and its
consoles build the same table, so they have the same buttons under the
same names: nothing is sent, and neither the hash, the routes' keys nor the
recordings change. A button stands on a piece of track that a way runs over
and a better way between the same ends does not, never on the track where a
route ends. One button serves every way over it: the station gets as few as
tell every way from the better ones between its ends. They are numbered
along the station. An author does not move or rename them.

**The pick.** Left click the start, then a button (or several, in any
order), then the end; the right button confirms, as always. After the start
the buttons that give another way are framed, after a button only the ends
it leads to are lit; the way is shown before it is set. A button pressed
after the end changes the way to the same end; a second click on a button
releases it; Esc drops the pick. Whoever presses no button works as before.

**How they are drawn** (the testers, 2026-12-26, with a photo of a real
console: on the line by a switch the dot read as a signal's lens). The dot
is about as wide as the track's line and stands beside it, over its own
piece of track; its name is over the dot. Neither lies on a track, a
switch, a signal, a name, a joint or the place of a train's plate: where
that room is taken the button moves along its piece, a little farther off,
under the line (the name then under the dot) or, when the piece is a few
pixels between two switches, just past its end along the same straight
line. The dot is nearer to its own track than to any other; where no such
place is left, a thin line joins the two. Of the buttons of seven
installed routes one in eighteen needs that line, and none lies over anything
(`openrts.content.variant_buttons` counts it on every station). The place
to click is larger than the drawing: a few pixels round the dot and the
name are the button's too, but not where a signal, a switch, a train or a
lit end's track is under the mouse. A button that cannot be pressed takes
no click.

**Where they work.** Train and shunting routes, the queue, auto working
(the next route goes by the same way), the reasons shown beforehand and
compound routes, for which the console sends the whole way as `chain`. An
**invitation** goes by the main way only: its command names no route, and
the console says so. The map of the server's window offers main ways only.

**A way round.** The console does not choose for the dispatcher. When the
way picked cannot be set and another one between the same ends can, the
refusal, the reason shown beforehand and a waiting row of the queue add one
line: «есть путь через В2». Whether it can is the interlocking's own check
(`World::preview`).

**Names.** «Н → 3П через В2» in the queue, the protocol and the hints; the
main way keeps the plain name. The keys stay «… в2», «… в3», the way's
number in the table, not the button's.

**Measured** (`openrts-signalling --route "*" --variants`, the nine routes
of the test installation): 143 stations have other ways, 7 757 of them; 573
buttons serve them all. Krasnodar-1 has 24, the most is 27 (Междуреченск of
Novokuznetsk); the most ways between two ends is 36 (Нижневолжск of
Chernyshevsk). So there is no setting that hides them. Берёзово has no two
ways between the same ends and so no button. `--missed` lists the buttons a
way with still more crossovers runs over and the table has none by: none on
Kuban and Stepy, 25 and 82 on Pavlovsk's and Kievskij's routes; `--ways <signal>
<end signal>` lists the ways between two signals with their switches.

### Group signals (built 2026-12-31)

A **group signal** (групповой светофор) is one mast in a throat for several
tracks that have no signal of their own that way. The dispatcher says which
track the train leaves. The switches between that track and the mast are then
set, checked and locked with the route and let go behind the train.

**Which masts are** (`signalling/group_signals.hpp`, `Infrastructure::groups`).
A walk back from the mast against its trains, over the switches, until a
track of the station, the border, a dead end or a signal of the same sort for
the same way. Two tracks and more with no such signal make a group signal: any
signal a shunting route starts from counts for shunting ones, an exit or a
route signal for train ones. This finds 199 masts on the eleven installed maps
(`openrts-signalling --groups`). Most of them are the way out of a depot, a
works or a port whose tracks have no signals at all, and the map does not tell
those from a real group signal. So **the rule switches nothing on by itself**:
the map's file names the masts and the rule finds their tracks and ways.

```json5
// packs/signalling/<RouteID>.json5
group_signals: {
  "Успенская": ["М32", "М34", "М38", "МГ1", "МГ2"], // all the tracks the rule finds
  "Другая": { "М5": ["28", "30"] },          // these of them
}
```

The map's author says the same of one mast in `signalling.json5`
([signalling-file.md](signalling-file.md), `group`): the Inspector's «Групповой»
and the tracks beside it. That goes over openRTS's file.

**The pick.** Left click the signal, then the track (on the diagram, where the
signal's tracks are lit, or its button in the strip), then the end. Where one
of the tracks alone is occupied it is picked already, and is seen in the strip
and on the diagram. The end may be clicked first; then the track is asked
last. «Без пути» gives the route as from any signal.

**The route** (`SetRoute::from`, `RouteInstance::from` and `lead`). The way
from the track to the signal is a part of the route:
- its switches, their pairs and guard ones are thrown and locked, its sections
  are locked;
- hostile routes, joints that do not clear, diamond and level crossings, bans
  on a section or a switch are asked for it as for the route's own sections;
- **the train that leaves does not stand in the way of its own signal**: the
  one on the picked track or, with that track free, the only one on the way,
  all of it there. Any other train on the way, or an occupied section whose
  train is not known, holds the signal closed;
- it is let go behind the train section by section, by the same rule as the
  rest; a cancel and the artificial release take it too; a train on the picked
  track or on the way counts as one before the signal (the time delay);
- auto working sets the next route from the same track; of a compound route
  the first one has the track.

A route with no track picked is what it was: the switches before the signal
are not looked at. That is what the automation, the timetable, the map of the
server's window and an older console ask for. The invitation and «Выезд за
входной» take no track.

**What is seen.** The route's name has the track: «М38 → 23П с пути 33». While
the signal is open the track's number is green beside it on the station's
diagram and on the hump's. «Почему так?» has a line of the way from the track.
On the mast itself nothing is lit: the three group signals named so far have no
route indicator beside them. Six others of the 199 masts have one, and its heads
are bound to the ways ahead: it shows where a train goes, not where it comes from.

**The wire.** `groups` is written into the line's description only where there
are any, outside the hash; a route's `from` and `lead` and the command's `from`
only where a track is picked. All of it is of level 14. A console before that
sets the routes as it did, and a server before that names no group signals, so
the console asks for no track. `rules_version` is the same.

Checks: `openrts.signalling_group` (a made-up yard and station) and, with a
game folder, `openrts.content.signalling_group`: every track of Успенская's
three masts by every route, its train run over it.

### Occupancy

`include/openrts/signalling/occupancy.hpp`:

```cpp
struct TrainExtent { TrainId train; std::vector<Interval> intervals;
                     bool certain = true; };    // false: its sections become unknown
class OccupancyBuilder {
public:
    explicit OccupancyBuilder(const Infrastructure&);
    // From the trains' extents as they stood at the end of the trains' phase.
    void build(std::span<const TrainExtent>, State&, ChangeLog&) const;
};
```

It replaces `SignalSystem`'s private occupancy and `GameServer::Impl::extent`.
The trains' phase writes nothing global: it produces `TrainExtent`s (and
junction passes as commands, below).

### The rules and the engine

`include/openrts/signalling/rules.hpp`:

```cpp
// In openrts_signalling_api (the readers need them):
enum class Permission : std::uint8_t { stop, stop_permissive, on_sight, proceed };
struct Speed { std::uint16_t kmh = 0xFFFF; std::uint8_t cls = 0; };  // 0xFFFF: no limit
struct SpeedRange { Speed low, high; };
// A display beside the lamps: a route indicator, a digital board, a speed
// indicator, an arrow, a text. Kinds grow without changing the struct.
enum class DisplayKind : std::uint8_t { route_letter, route_number, speed_digits,
                                        arrow, text /* more later */ };
struct Display { std::uint8_t slot; DisplayKind kind; bool flashing;
                 std::uint32_t number; std::string text; };
// Cab signalling: the system (ALSN today; others later), its code and carrier.
struct CabCode { std::uint16_t system; std::uint16_t code; std::uint16_t carrier; };
// Data for onboard systems that the lamps do not carry (a target speed and
// distance, a gradient, a track condition, a telegram): typed items under
// keys a system registers. CIS uses none in the first version.
struct DataItem { std::uint16_t key; std::variant<std::int64_t, double, std::string,
                  std::vector<std::byte>> value; };

// In openrts_signalling (rules.hpp):
struct NextSignal { Permission permission; Speed speed; SpeedRange range;
                    float distance_m; bool failed, diverging; };
struct Situation {
    std::uint16_t contract = 1;         // the version of this struct a rule was written for
    std::uint16_t functions;
    std::optional<RouteView> route;     // kind, class, permitted, diverging, wrong track,
                                        // speed and its length, indicators, end
    bool approach_occupied;
    std::uint8_t free_blocks;           // capped: 2 on AB-3, 3 on AB-4
    NextSignal next_main, next_any;
    bool stretch_forward; bool invitation; std::uint32_t lamp_faults;
    std::span<const DataItem> extra;    // inputs of other systems (none for CIS now)
};
struct Indication {
    Permission permission; Speed speed_here; SpeedRange next_range;
    std::uint32_t lit, flashing;        // bit per lens
    small_vector<Display, 2> displays;  // route indicators, digital boards
    small_vector<CabCode, 1> cab;       // the codes for the sections before it
    small_vector<DataItem, 0> data;     // for onboard systems (none for CIS now)
    std::uint8_t rts_aspect;            // SIGASP for the DLLs and the ЭК, derived
    std::uint16_t row;                  // the row that matched, for "why"
    double recheck_at = 0;              // a timer (flashing phase, an invitation's hold beat)
};
class Rules { public: virtual ~Rules() = default;
    virtual Indication evaluate(const SignalPoint&, const Situation&) const = 0; };
std::unique_ptr<Rules> cis_rules(const RuleTables&);           // rows: first match wins
```

*Why so:* route indicators (letters, numbers), digital boards, speed
indicators, other cab systems and data to onboard equipment are new
`DisplayKind`s, `CabCode` systems and `DataItem` keys, not new fields; a
rule declares what it reads and writes, the contract version tells old
rules from new. ETCS, ATC and other systems are **not** built now; the
first version fills `displays` with CIS route indicators, `cab` with ALSN
codes and leaves `data` and `extra` empty.

The CIS tables are rows `condition → lenses, meaning, speed, ALS code`, per
template: `cis.entry`, `cis.exit`, `cis.route`, `cis.block.ab3`,
`cis.block.ab4`, `cis.shunting`, `cis.repeater`, `cis.barrier`, with ALSO
and strip variants. A mast without a lens a row needs falls back by ИСИ and
reports it. The RTS aspect is derived from (meaning, ALS code); a row that
disagrees is a diagnostic. A ДСП's command is an input of a rule
(`invitation`, blocked), never an overwrite of the output (Open Rails's
"force stop" broke its neighbours).

`include/openrts/signalling/engine.hpp`:

```cpp
class SignalEngine {
public:
    SignalEngine(const Infrastructure&, const Rules&);
    void mark(const ChangeLog&);        // the reverse index: changes -> dirty signals
    // Rounds over an unchanging snapshot: dirty signals evaluated (in parallel
    // when a pool is given), applied in ascending id; at most max_rounds.
    void run(const State& snapshot, State&, ChangeLog&, JobPool* = nullptr);
};
```

Wake-ups only on a change of state (section free ↔ occupied, locked ↔
released, a switch's position, a route's phase, a neighbour's summary that
the signal reads, a timer from a min-heap of `(tick, id)`), never on
geometry.

**Failing safe.** The rule for every failure: a signal never keeps or
shows a permissive indication that a completed, successful evaluation did
not give in this tick's final round. So:
- **No convergence:** the signals still dirty after `max_rounds` show their
  most restrictive indication (`stop`, lamps by the rules' stop row, no
  cab code, RTS aspect STOP), marked `unsettled`; they are evaluated again
  next tick; the neighbours that read them see `stop` (which may settle
  them); a diagnostic «светофор колеблется» once a minute per signal.
- **A rule fails** (a C++ table reaching no row, a Luau error or
  exception): that signal shows `stop` as above, marked `rule_failed`, with
  the error in the journal; after 3 failures in a minute its rules are
  switched off until the file is reloaded (it stays at `stop`; the
  interlocking still works and an invitation stays possible).
- **A rule over its budget** (Luau: instructions and time per evaluation):
  stopped, treated as a failure. The engine itself has no tick budget for
  safety: every dirty signal is evaluated every tick (C++ tables are cheap);
  the work limit per tick (stage 1) applies to commands, never to
  recomputing signals.
- **Unknown occupancy:** as occupied (above), so the rules see a closed
  section ahead.

### The aspect table (built 2026-12-31)

What a signal shows is read from a table, `signalling/data/cis/aspects.json5`,
and not written in the interlocking's code. The rules moved as they were: no
signal shows anything else than before, `rules_version` stays 26, the state,
its hash and what is sent keep their bytes. What stands above ("The rules and
the engine") is the plan of the whole; of it this table, its reading and its
answers are built, the engine (dirty signals, rounds), the indicators and a
route's own rules are not.

**Three steps**, each a list of the file:
- `rules`: a situation → its **meaning**. The first rule whose conditions hold.
  `{signal}` in a name makes one rule of it for each signal it is written for:
  `entry.diverging.next_closed`, `exit.…`, `route.…`.
- `meanings`: a meaning → what it lets past (`permit`), a train's speed past the
  signal and the word about the next one, the **aspect** on a mast with every
  lens, the code of the rails (ALSN).
- `masts`: an aspect → another one, by the **lenses** the mast has (rules 19).
  No replacement: the aspect as it is. Lenses not written count as none, and
  nothing is replaced by a guess.

A table goes from the condition to the lights only through the meaning, so the
code of the rails, the comparison and, later, the RTS aspect for the DLLs read
the same line as the lamps.

**The conditions** are facts the interlocking works out by itself
(`signalling/rules/situation.cpp`; their words are at the top of
`aspect_table.cpp`):

| Of | Facts |
|---|---|
| any signal | `signal`: entry, exit, route, shunt, block, depot (a green and red mast onto a depot's track); `lamp_out`: none, permissive, red |
| a block signal | `border`: ends, through, no_stretch; `direction`: set, against, changing; `block`: free, occupied, unknown |
| a station's signal | `invitation`; `route`: closed, shunting, train (its signal opened by the interlocking); `move` (a depot's) |
| its train route | `way`: reception, departure; `part` (up to the signal that divides a track); `cab` (onto the wrong track by the cab signal); `diverging`; `side_track` |
| the next signal | `next`: none, closed, open; `next_reduced` (its lights ask for a reduced speed); `next_red_out` |
| a four-aspect block's signal | `four_aspect` (its mast is one, "The four-aspect block" below); `next_last` (the next one says that the one after it is closed) |
| the mast (`masts` alone) | `yellow`: none, one, more; `green`, `blue`, `white` |

Whether a signal may open (`to_open`) is the interlocking's, and comes to the
table as the fact `route`. A table cannot open what the interlocking keeps
closed: such a rule is an error.

**The names last.** A rule is called by its name in the comparison's journal
(server.md, "The two signallings compared") and by whoever asks
`World::indication(signal)`: the indication is worked out when asked, with the
rule, the mast's replacement, the meaning and the code. It is not in the state,
the snapshots or the messages. The names of the first table are kept in
`tests/signalling_aspects_test.cpp`.

**The checks.** The table is read strictly, and every error is told with the
rule's name and line, in the interface's language: an unknown condition, word,
meaning, aspect or key; a condition of another kind of signal; a name taken; a
situation with no rule (which); a rule nothing comes to (what takes its place);
an aspect of two codes or two speeds; a rule or a replacement that opens a
signal the interlocking has not opened; a replacement nothing comes to; lights
for a reduced speed that hang on the next signal's reduced speed (an answer
that would go round a ring of signals). The checks go through all the
situations by a tree of questions made of the rules; the interlocking then runs
the tree, and asks a signal only for the facts that matter. At a tick all the
signals are asked together (`signalling/rules/aspect_round.hpp`): what never
changes is answered once, the routes are put by their signals first. A tick on
Kievskij hod (2 989 signals), before and after: 26 and 28 µs with no trains,
175 and 78 µs with 66 trains and 92 routes set.
`openrts-signalling --aspects [file]` checks a table and lists its rules; with
`--root <game> --route <name|"*">` it tells which of them a route's routes come
to, and with a file, where it shows other lights than the built-in one.

**Built in, and how another is put in its place.** The file is built into the
programs (`cmake/embed_file.cmake`): the server, the consoles, a recording
played in a test and the tools always have the same one and never start without
it. `AspectTable::read` takes any text and `World` takes a table. No program
gives it another one yet: a recording, a snapshot and a console do not know by
which table the signals went, and a server with its own would part from them
without a word. The table's identity in them comes first (stage 7).

**Compared with the code before it.** `openrts.signalling_aspects` keeps that
code word for word (`tests/signalling_aspects_before.hpp`) and puts the two
side by side: on all 43 632 situations (two free blocks of a four-aspect block
were a green there), on a small line made for each; on the
eight recordings, every signal at every tick; under routes, cancels, trains,
burnt-out lamps and turned stretches given by a seed. With the game's folder
(`openrts.content.signalling_aspects`) on every installed route: every route
set and open, with every state of the next signal, whole and burnt-out lamps
and 72 kinds of mast, 46.9 million pictures, none different.

### Why a signal shows what it shows (built 2026-12-31)

`World::explain(signal)` and `explain(infrastructure, state, signal)`
(`openrts/signalling/explain.hpp`) say why a signal shows what it shows: the
conditions it opens by, each met or not, with its object and the train or the
route on it, the rule of the aspect table that chose the lights, what the next
signal shows and a conclusion in one phrase. They are for people: the
interlocking does not ask them anything.

**One code decides and explains.** The conditions are written once, as walks
(`signalling/src/conditions.hpp`; a block signal's in
`signalling/rules/block_signal.hpp`): `to_lock` (may the route be locked),
`to_open` (may its signal open, and stay open), `past_block_signal`,
`by_line_block`, `by_roads`, `by_crossing_train`, `goes_before`,
`waits_for_reopening`, `invitation_held`. A walk tells each condition to whoever
asked, and goes on or stops at his word:
- the tick (`FirstUnmet`) stops at the first one not met and writes no list and
  no text;
- a command's reply and a waiting route (`EveryUnmet`) take those not met, in
  the same order as ever;
- the explanation (`EveryOne`) takes them all.

So an explanation cannot say one thing while the signal does another, and a new
condition is explained from the day it is written.

**What a console does not have is said so.** A console works the explanation out
from the state it has: nothing is asked of the server, and a server of any age
will do. The state has whole sections and no trains' places, so of two things it
may not know enough: a train on the very crossing of two tracks (its section is
occupied, perhaps not there) and a road crossing a train is already on. Such a
condition is neither met nor unmet but `unseen`, in words. In the server and in
a case played again nothing is unseen.

**The route's own signals** (`explain(GameSignal)`): their lights are chosen by
the route's script, and why is not known. What it went by is told: its mode, does
the way past it lead on, is its block free, what the next signal shows.

**Where it is seen.** «Почему так?» in a signal's card at the ДСП's and ДНЦ's
consoles; the block signals of the stretch's track the ДНЦ chose; the review of
a case («Правило» and the conditions at the moment shown, and what the script
went by); the signal's menu on the server's map; `signalling why <station>
<signal>` and `signal <item|name> why` at the server's console. In the first
three a condition clicked marks its object on the station's diagram.

**The checks.** `openrts.signalling_why`: for each reason a route is refused,
waits or keeps its signal closed by, and for each a block signal is closed by,
that the right one is named with the right object, in the World and on a console,
and that a waiting route's list is the reply the same command would get. On
every tick, for every signal: all the conditions are met if and only if the
signal is open. So it is on the eight recordings (13 million questions) and, by
hand, under ten minutes of trains on Kuban, Novokuznetsk, Pavlovsk (with
semi-automatic blocks) and Kievskij hod (45 million); a short run on Kuban is in
`openrts.content.signalling_why`. An explanation takes 0.3 µs
without its words and 3 µs with them. A tick of Kievskij hod, before and after:
28 µs with no trains and 73 µs with 66 trains and 92 routes set, the same.

### The world and its phase

`include/openrts/signalling/world.hpp`, the one object the server holds:

```cpp
class World {
public:
    static std::unique_ptr<World> build(const BuildInput&, Report&);  // derive + edits
    const Infrastructure& infrastructure() const;
    const State& state() const;                     // the published snapshot
    void submit(Command);                           // queued; applied next tick
    Preview preview(const SetRoute&) const;
    // The serial phase of the tick, after the trains' phase (below).
    void tick(double dt_game, std::span<const TrainExtent>, TickOutput&);
};
struct TickOutput { ChangeLog changes; std::vector<Reply> replies;
                    std::vector<JournalEntry> journal; };
```

`World::tick` runs after the trains have moved in this tick, in this
order:
1. **Occupancy** from this tick's `TrainExtent`s (`OccupancyBuilder`): the
   newest positions.
2. **Progress**: what the trains and the time did to the set routes, on
   that occupancy: signals closed behind heads (and tails), sectional
   release, switches moving, the timers (cancel, release), an invitation
   whose hold stopped.
3. **Commands**, in the stable order, each checked and applied on the state
   after 1 and 2: a route's check sees the occupancy the trains have just
   made and the sections just released; commands that arrived during the
   tick wait for this point.
4. **Signals** in rounds (the engine), on the state after 3.
5. **Derived**: ALS codes by section, point devices.
6. **Publish**: the snapshot (double-buffered) with `seq + 1` and the sorted
   change list.

The trains of the next tick read the snapshot published here: a train
never sees a half-made state, and a signal that closes in step 2 or 4 is
seen closed by every train the next tick. The change list is sorted by
(kind, id) and is both the engine's dirty input and protocol v2's
replication.

### The read side

The plan of the whole; what of it is built, and how, is in "Reading a signal"
below. `include/openrts/signalling/view.hpp`, the one interface every reader
uses:

```cpp
class SignallingView {
public:
    virtual ~SignallingView() = default;
    virtual void ahead(TrainId train, float max_m, std::vector<SignalAhead>&) const = 0;
    virtual CabReading cab(TrainId train) const = 0;          // CabCode, data items, why none
    virtual void lights(WorldKey, LitLights&) const = 0;      // what to draw on a mast
    virtual void events(TrainId train, std::vector<PointEvent>&) const = 0;
};
std::unique_ptr<SignallingView> rts_view(const simulation::SignalSystem&);
std::unique_ptr<SignallingView> native_view(const World&);
```

`SignalAhead` carries distance, permission, speed, displays, the RTS aspect
and the signal's id; a signal marked `unsettled` or `rule_failed` reads as
`stop`. Readers moved onto it: `SignalSystem::ahead/positions` users
(look-ahead, SPAD), `trainplugin/dll_world.cpp`, `simulation/klub.cpp`,
`electronic_map`, `traffic`, `viewer/signal_view.cpp`, `trackmap`, the 0x460C
sender. In RTS mode `CabReading` comes from the aspect as КЛУБ does now
(from stage 2a the code of the section the train is on); the train logic
decides what it does with it (the user's craft).

### Reading a signal (built 2026-12-31)

What a signal shows is read in one place, `simulation/signal_reading.hpp` and
what `SignalSystem` gives by it. Nothing looks or behaves otherwise than
before: every reader's own formula was moved there as it stood.

**One table answers.** Each head has its state (the aspect in RTS's numbers),
its draw state and its speed (`SignalHead`). They are written by whoever
answers for the head and only read by the others, so a reading costs the same
whoever answers: a look into memory, no virtual call for each head and step.

| Who reads | What | By |
|---|---|---|
| the lamps in the world | the draw state's lights, which of them burn now | `head_picture`, `lamp_burns` |
| F4 and the limits panel | the lights of the head the train obeys, else the aspect's colour | `SignalSystem::ahead`, `head_lights`, `lamp_burns` |
| the profile strip | the aspect of the NORMAL heads, dark or not | `positions`, `StrongestHead`, `head_dark` |
| the game's map, the consoles' and the server's | a mark's aspect, dark or not; a head's draw state, speed | `StrongestHead`, `head_dark`, `reading_of`, `head_picture` |
| «A wrong signal» | the lights of the whole mast | `head_lights` |
| the DLLs' ALSN, the КЛУБ, the САУТ, a cab without Brakes.dll | the strongest aspect of each function, ahead and behind, the speed | `positions`, `ahead` |
| the electronic map | the places alone, no aspect | `heads()` |
| the tapes, the brake log, the САВПЭ, a cab without a DLL | the aspect ahead, the distance | `ahead`, `cab_aspect`, `cab_light` |
| TRAFFIC trains, the automatic driver | the aspect (a stop or not), the speed, the distance | `ahead` |
| the network, the console's `heads` | the numbers as they are | `reading_of` |
| the comparison of the two signallings | the draw states, a unit's aspect and its next one's | `reading_of`, `unit_aspect`, `unit_next` |
| Luau's signals | a head's aspect in words | `SignalHead::aspect` |
| the map's scripts of the signals before it | the strongest and the weakest state of a mast | `highest_state`, `lowest_state` |

**Who answers** is said for each head (`SignalHead::answerer`): the map (its
script, an override or the dispatcher's held aspect) or openRTS's signalling.
`SignalSystem::set_answerer` gives a head over, `SignalSystem::answer` says its
aspect, draw state and speed. From then on its script does not run, and an
override or `hold_aspect` does not change it; a train, a neighbour's script
and every reader see it as any other head, and its unit's aspect on the server
follows at once. The server gives the heads of a zone to openRTS so
(signalling-file.md; without its file none). A player's game takes the
server's answers for every head as it did (overrides), whoever gave them there.

A map's script knows nothing more of a neighbour than its strongest and its
weakest state by function (`next_sig_lr`, `next_sig_mr`, `dist_multi_sig_mr`,
`this_sig_lr`, `this_sig_mr`), so this is all that crosses the border between
the two signallings.

**Where the readers part.** They were moved as they were, their differences
too, and these stay to be decided on:
- F4 shows the lights of the one head the train obeys; «A wrong signal» those
  of the whole mast.
- The aspect "of the signal" is one thing for a train (the heads it obeys, with
  the speed of the head that gives it), another for ALSN's arrays (the
  strongest of each function), for a map (the strongest NORMAL head of one way)
  and for a unit (the strongest of its lowest function).
- `hold_aspect` darkens a mast's other heads and leaves their state: a dark
  head still counts for ALSN's arrays.
- A head whose draw state's number is written twice in its type: the lamps take
  the last such draw state, `head_dark` the first. No installed route has one.
- Of the aspects past 7: the КЛУБ's screen lights its red at 8, the cab signal
  of F4 is out, a map's mark is grey, the numbers go to the DLLs as they are.

**Checks.** `openrts.signal_reading`: made-up heads; a head given to openRTS's
signalling, in the game's way and in the server's; the sources, where nobody
but these files takes a head's fields by itself. With the game's folder
(`openrts.content.signal_reading`) every head and every signal of Kuban and
Novokuznetsk, with trains and a dispatcher's orders, by the new reading and by
each reader's formula of before (`tests/signal_reading_before.hpp`).

### Codes in the rails (built 2026-12-31)

Where openRTS lights the signals (a zone, signalling-file.md), a train's cab
gets the code of the **section** its end stands on, not one guessed from the
next signal. It changes as the end crosses a joint, or as what lies ahead
changes. Outside a zone, and without one, nothing is read otherwise.

**A function, nothing kept** (`signalling/coding/`,
`include/openrts/signalling/coding.hpp`): the infrastructure, the state and a
table in, `SectionCode` out: the code (З, Ж, КЖ or none), why, the signal ahead.
The server asks it for the sections under the trains' ends, a console for those
it draws; both get the same.

1. *Is the section coded, and which way.* The first line that fits:

| Section | Coded |
|---|---|
| a stretch's block | the way the direction is set; none against it and while it turns |
| a stretch with the semi-automatic block | not given: the cab reads the signals |
| of a train route | along the route once its signal has opened, and under the train that took it |
| of a shunting route | none |
| of a route set by the invitation signal | none (`invitation`) |
| of a route onto a track that is not coded | none, the whole way in |
| of the throat of a route off the straight way, a crossover to another main track or out off a side track too | none (`diverging`); the track or the stretch it leads to is coded. Over gentle switches alone (a side branch of 600 m radius and more, `simulation::switch_speed`) the throat is coded too |
| a station's main track | towards the signal at its end |
| another track of a station | none (`side_tracks`, `coded`) |
| switches with no route over them | none |
| nothing known at the end, or no train route over it at all | not given |

   A main track has a Roman number; at a station that numbers none so, it is
   one with a straight way in and a straight way out. A section taken between
   the train and the signal takes the code: none.

2. *By what code.* `signalling/data/cis/coding.json5`, a table apart from the
   aspects: what the end of the coded piece lets past, the speed there, the word
   of the signal after it. The end is a signal or a block's border with no mast,
   so a line run by the cab signal alone is coded by the same rules. Where the
   end has a mast whose lights say less (no green lens), or the map lights it and
   says less, the stricter code is sent.

What depends on the road is `CodingSettings`, with careful answers in the table
and the author's own in `signalling.json5`.

**Who reads it.** `simulation/rail_code.hpp` carries it: the code and, before a
border without a mast, the metres to it.

| Reader | In a zone |
|---|---|
| openRTS's КЛУБ | the code in place of the next signal's aspect; the distance is the signal's, or the border's when that is nearer; nothing is guessed from shunting signals or a КЖ not passed yet |
| openRTS's speed recorder | the code |
| a cab with no DLL of its own for it (`TrainView::signal_aspect`) | the code; none is Б, К after КЖ (`CabCodeLight`) |
| the locomotives' DLLs, Brakes.dll's КЛУБ | the signals ahead, as before |

How long the light takes to change, Б and К after КЖ stay the locomotive's.

**Over the network.** The server works the codes out and tells players of
revision 8 (`rail_codes`, 80: net.md). An older player reads the signals' own
aspects. A console is told which sections are openRTS's to code and by what
settings (`coding` in the text of the line's trains: when it joins and when it
changes) and works the codes out by its own state; an older console passes the
word over. No new level, no new rules version.

**On the console.** «Коды» over the diagram (off at the start) draws a strip
under each coded piece of track, in the code's colour; of a switch section only
the way its route runs. The section's card has the row «Код» and why it is so.
On the server: `signalling codes [<station>]`.

**Where it differs from the reading by signals** (Kuban, Novokuznetsk and
Kievskij hod, every station a zone, 30 minutes of traffic each):

| Where | Rails | By the signal ahead | Why |
|---|---|---|---|
| a side track, the way onto it and out up to the exit signal | none | the exit signal's | not coded |
| the throat of a route off the straight way | none | the next signal's | not coded: white past the signal (a dispatcher among the testers, 2026-12-31) |
| a shunting route, and a track locked in one | none | КЖ | not coded |
| a block's border without a mast, free ahead | З | Ж | the map's aspect of such a border is `APPROACH_3` in a zone |
| an entry mast with no green lens | Ж | З | the stricter of the lights and the rule |
| a joint | the new section's | the old one's | up to a metre: the end is on the section before the signal is passed |

**Checks.** `openrts.signalling_coding`: the table, each line above on the
training line, the words. `openrts.content.signalling_coding` (the installed
Kuban): a train section by section onto the main track, a side track, through,
out onto the right and the wrong track and behind another train; the code told is
the function's at every step. By hand: `openrts_signalling_coding_test <game
folder> print`, `apart <route> <minutes> <seed> <trains>` (the differences
above), `inputs <route> <minutes> <seed> <trains>` (what the DLLs read, one
number: the same before and after).

### The derivation

`include/openrts/signalling/derive.hpp`, a pipeline of pure steps, each with
its report lines:

1. prints of the sources (TDB, world, sigcfg, `.rtsdb`, labels);
2. masts from the world's Signal objects: lenses from **all** the shape's
   SIGNAL_HEADs merged by place (3 cm in x and y, 12 cm in z), named
   Y1, Y2, W1…; multi-colour lenses; strips; indicators from attached
   objects with `T_Head_Route_*` fonts; invitation posts joined to the mast;
   logical heads (Always, Stop, `_Back`, `T_Route`) dropped; ALSO boards as
   block points without lights; type names' alphabets normalised;
3. links of heads to TDB items and directions;
4. stations, tracks, parks from the track labels (a per-route pattern with
   groups station, track, park), `.rtsdb`, an alias table; «%…» (САУТ) and
   «о.п.» are not stations;
5. stretches between stations' entry signals; block kind from the signals
   (masts with a red lens → an automatic block, boards → ALSO, only masts
   with no red lens → semi-automatic, "The semi-automatic block" below; no
   masts at all → as an automatic one of a single block);
6. functions in order of trust: lens colours → `.rtsdb` `UnitFlags`
   **values** (1 entry, 4 automatic, 5 entry under auto working; the first
   plan read them as bits; 4 is only the mode a signal starts in: one with
   a red lens named as a station's own, НМ1, ЧМ2А, Н1, is its route or exit
   signal, 2026-12-27, before that a block signal with no routes from it; one
   named «М…» with no lens for trains is a shunting signal, 2026-12-28,
   Немцово's М5, the only such mast of the installed routes)
   → sub-object descriptions → topology → `.rtsdb`
   routes → the name as a check; names generated by the CIS rules for
   nameless signals, marked; an entry at the station's border facing
   against its track's normal direction is an entry from the wrong track
   (`wrong_track`; НД, ЧД by the CIS rule when nameless);
7. joints and sections (signals, fouling points, stretch borders);
8. routes in two levels: elementary from each signal along its facing to
   every end of its kind (bounded by length and switches, a limit per
   signal), then variant and compound; flank switches by the Zusi rule;
   conflicts; every `.rtsdb` station route must be found (a check);
9. rule rows from the templates by function and lenses;
10. checks and doubts.

Golden numbers for the tests (research V): Kuban 56 entry, 76 block, 341
shunting signals, functions agreeing for 698 of 746; Uspensk 836 of 878.

### The map's author (built 2026-12-31)

Where the derivation cannot know, the map's author says. The part that needs
no window is here (`signalling/author.hpp`, `signal_trial.hpp`,
`signalling_file.hpp`); the editor's window over it, `editor.md`,
"Signalling: the author's level".

- **His edits** (`AuthorEdits`): a signal's functions, a stretch's block and
  whether its tracks are one way, questions set aside; each `{ set, was }`,
  read from and written into the map's `signalling.json5`
  (signalling-file.md), the file's other words left as they stand. They go
  into the derivation (`LineExtras::author`) before the stations are looked
  for, over openRTS's own corrections (`packs/signalling`). `was` no longer
  what is derived: the edit is not taken, and that is said.
- **Who takes them**: the server's line, the console's simulator, the editor
  and `openrts-signalling`. Without the file nothing is another: the line is
  the same to the byte.
- **Questions** (`questions`, `trackless_stations`): what the derivation
  could not tell, each with its key (the same on every build of the same
  map), its place and its answers, the proposed one first. An answer is an
  edit (`take_answer`) or the map's own data (a letter, a track's number).
- **Where a value comes from** (`signal_nature`, `StretchNature`): found by
  the map, by default, by hand; with what is found under an edit.
- **A line made again** (`LineExtras::drawn`): a diagram is drawn again only
  where its station's slice is another one; `draw = false` draws none, for a
  caller that looks at one station. A drawing under way can be given up
  (`diagram::BuildOptions::cancel`).
- **A signal tried out** (`SignalTrial`): a world of the line, a route set in
  it as a console sets it, a train N free blocks past its end; what the
  signals show and why is the engine's own.
- **The author's rules** (`author_rules.hpp`, `Infrastructure::author`): a route
  switched off or slower, its flank switches, whom a track is for, the bans.
  They are put on the line once it is derived, by the names of routes, tracks
  and switches; what they name and the map has not is left out and said
  (`AuthorReport::problems`). They travel to the consoles with the line, as a
  member of its text that is there only when there are any, so a line without
  the file is the same to the byte, its hash with it.
  - A route switched off keeps its number in the table, no picker offers it,
    and a command for it is refused: `route_off`.
  - A flank switch of the author's is one more guard of the route, or one
    guard less; the way it is asked for and released is the guards' own.
  - A speed only lowers what the cab is told past the open signal in a zone
    of the lights; the aspects are not another thing.
  - **A ban** is one more condition of the walk that opens a signal
    (`conditions.hpp`), beside the interlocking's own and never instead of
    one: while all of its `when` is so the signal does not open, with
    `banned` and the author's words as the reason. It is not asked of an open
    signal, of the invitation, of a block signal. `openrts.signalling_own_rules`
    walks two worlds, with the bans and without, 4000 random steps: no signal
    is open in the first that is closed in the second.

### The hump (built 2026-12-31)

A hump yard's own console and the humping of cars on the server. Only a
station that openRTS's file of the map names has one (`humps`, below); any
other station, map, console and server is as it was.

**What a hump is** (`signalling/hump_data.hpp`, `Infrastructure::humps`) is
found on the graph by one rule:
- the *hump signals*: the station's shunting signals named «Г» with a number
  whose mast has a yellow and a green lens. The track before each is an
  *approach track* (путь надвига);
- the *head switch*: the first one all of them lead to that the most tracks
  lie behind. Those are the yard's tracks, the switches down to them the
  hump's;
- the *gate*: the section before the head switch. A cut on it has gone;
- the *retarders' positions*: the map's retarders (`track.md`) on these ways.
  Those one after another with no switch between are one position; the ones in
  a track's far half are one of their own, where the cuts come to rest
  (`Hump::Brake::rest`; the 4th position on Uspensk).

`packs/signalling/<RouteID>.json5` names the station; what the rule does not
find, it says:

```json5
humps: {
  "Успенская": {},             // all by the rule
  "Другая": {
    signals: ["Г1", "Г2"], head: "3", gate: "1СП", tracks: ["1", "2"],
    pull_up: { "10": "НМПГ1" },      // the signal before the hump, by the approach track
    force: 80,                       // % of the retarders' own; or { "1": 80, "2": 100 } by position
    held: true,                      // raised while the button is held; false: by a press
    exit: { "1": 23, "2": 12 },      // km/h a cut leaves a position at: its norm (the automatic braking)
    join: { most: 3, limit: 5 },     // km/h it comes to the cars on its track at: aimed at; over this it is told of
    push: { slow: 3, normal: 5, fast: 7 }, // km/h the server's train is pushed at, by the light; even: true: evenly
    interval: 3,                     // s between two cuts at a switch or a retarder both need
    air: { starts: 6.5, full: 7.5, closes: 5.0, lift: 0.06, refill: 0.02 }, // kg/cm²
  },
}
```

**The hump signal** (`LightHump`, `SignalState::hump`): slow, normal, fast,
back and stop, those its mast has. Not a route's signal: the ДСПГ lights it.
One approach track is lit at a time. In the game its head shows the same
lights, whichever of its type's pictures its own script would choose. «Назад»
lights the white one, on the track's other signals too.

*How fast a train is pushed* (`push`; `Hump::push`): a TRAFFIC train keeps to the
speed of the light by itself, 3, 5 and 7 km/h on Uspensk; the buttons have it
beside their names. The owner's `traffic <train> speed` is stronger. A player is
not held to it. «Стоп» stops a TRAFFIC train at once: the signal stands some 40 m
past the crest, and up to it the train would push out two or three cars more.
Such a train is not pushed evenly: behind each cut let go it waits till that is
10 m away, as it stops short of any cars, so at 5 km/h a single car goes every
18.5 s and not every 10.5 s. `even: true` has it pushed evenly. It starts again
gently, at 0.2 m/s² and no more (slowing down at 0.3), as a long train does: at the
0.4 and 0.5 it has on the line 37 cuts instead of 6 went astray at 7 km/h. The
owner's `traffic <train> speed` with rates of its own is stronger here too, and
«Стоп» stops it with its own braking.

**The hump's switches** are thrown in 0.6 s and are not locked in a route.
One with no control of its position a second after the throw goes back by
itself, and is tried once more for the same cut. Every other switch is as it
was. An occupied one is never thrown.

**The program** (`HumpControl`, `signalling/hump.hpp`; one for each hump,
stepped after the `World`): a queue of up to 24 tracks. A cut whose first car
comes onto the gate takes the first; «00» is shown for half a second and the
next moves up. Its switches are thrown as soon as the cuts before are past
them. A cut that catches up with the one ahead (нагон) follows it, and that is
told; so is one that has stopped on the switches or gone with no track.
- **«М» and «П»**: one cut or the program. **«Замена»**: a track typed while it
  is held takes the place of the first one's (in its row of the sorting list
  too); with nothing typed the first is taken out; pressed while «00» is
  shown, the track goes in before the first.
- **The sorting list**: the cuts with their tracks and cars. Its rows go into
  the program from any one on.
- **Uncoupling**: by the shunter in the game, or by the server when a cut's
  last car is over the crest, by the list.
- The rest of the train is a cut too while it has cars; a locomotive alone is
  none.

**The retarders**: raised or let go, nothing between, each position by its own
button. A raised one brakes with the position's `force`. A held button is
repeated every 0.3 s and lets go a second after the last (a lost connection
lets the cars go); one can be left raised.

**Automatic braking** («Торможение: вручную / автоматически», one switch a
hump, by hand at the start; every console of the hump sees it, and it stays as
set when the ДСПГ leaves). The server then
raises and lets go the retarders itself (`HumpControl::automation`), by the
cuts' speeds and places in its own world. It reckons how each cut will roll
(`signalling/hump_run.hpp`): over the way's own slopes and curves, metre by
metre, each car where it is, against its own running resistance, the very one
the game's cars have. So it knows how fast the cut may leave a retarder to be
where it should, as fast as it should, and when it is at every switch.
- *To the cars on the track.* `join`: a cut leaves the last position of its way
  as fast as it takes to come to the cars that stand there at 3 km/h. It aims a
  little under that, over a long way more. Over 5 km/h is told of, with the
  track and the speed; every other joining goes into the journal. If a cut ahead
  still rolls on that track, the place is where that one will stop. It may be
  caught up with on the way, an empty car behind a slow loaded one as a rule:
  then too the cut comes to it no more than 3 km/h faster than it rolls.
- *Onto a free track*: to the far retarder, and it comes to rest there: the
  first car on the retarder, short of the track's end by 10 m or more. A track
  with no far retarder: to 25 m before its end and a twentieth of the way more.
- *The norm* of the last position is that of the one before it (12 km/h on
  Uspensk) where it has no `exit` of its own. The speed of the joining and the
  place come before the norms (a hump's dispatcher among the testers,
  2027-01-01): a cut that would stop short, empty or loaded, is let go faster, up
  to 25 km/h, by as much as it takes. One line a cut in the journal, no warning.
  An `exit` the file gives the last position holds for every cut.
- *The other positions*: at their `exit`, or as fast as the next one can still
  bring the cut to its own speed, a third of the force kept in hand.
- *The interval*: where a cut would come to the switch its way parts from that
  of the one ahead at, or to a retarder both need, sooner than `interval` after
  that one has left, the one ahead is let go faster than its norm first,
  up to 25 km/h, as far as the next position can still take it, and is braked
  there the harder (a loaded one on the 3rd). Then the one behind is let go
  slower, the 1st position first; never under 6 km/h, nor so slow that the next
  one comes nearer to it than it is to the one ahead. The second one ahead is
  looked at too. With nobody close behind the norms hold.
- A position is raised when a cut is over it, as late as half its force allows,
  with a quarter, a half, three quarters or all of its force. So a long cut runs
  over it and is braked by its last cars. It is let go before the speed is
  there.
- A cut is not brought to a stop on the hump's own positions: it is let go at two
  thirds of its speed whatever is said (4 km/h under it for the fast ones). With
  two cuts over one position that holds for each of them.
- *Told of* besides: a cut that has left faster than it may (the air is low, the
  cut heavy or too fast), one that has stopped on a retarder, one that will not
  stop on its track.
- *The ДСПГ stops the humping, not the server.* The next two cuts, still pushed,
  are reckoned with the rest. Where the interval cannot be kept (under half of
  it) the journal has both cuts and the place, and over the diagram of either
  look a plate says what to do (`HumpView::warning`): yellow «Остановите после
  отцепа 4», while the one ahead is still pushed too; red and flashing
  «Остановите роспуск», with a frame round «СТОП»; with the signal closed
  «Подождите с роспуском», till the next one may go; «Нагон», where it is too
  late. Under it «отцеп 5 догонит отцеп 4, стрелка 184». How long ahead: the
  time to the next cut but one or so, 9 to 30 s on Uspensk with single cars at
  7 km/h. There is no plate with «Торможение: вручную»: nothing is reckoned.
- *The hand comes first.* A held button, an arrow or a key raises, as ever. A
  click on one the automation has raised lowers it until that cut has left; a
  click on that gives it back. One left raised stays so. The lever has «рук» on
  it meanwhile.
- What a locomotive pushes is not braked, nor cars that stand on their track.
- *The console* has the exit speeds in one line: what is reckoned for the cut
  that comes to a position next, the norm beside it where it is let go faster;
  with none coming the norm, or «по сцепке».

**The far retarders** work by themselves, with «Торможение: вручную» too: they
stop the cut that comes to its place on them and hold the cars that stand there.
They lie while a cut comes over them to the cars that stand there, and stop one
past its place no harder than that takes. With a locomotive on those cars, at
whichever end, they are let go before it moves them. They have no button, no
key and no lever; both views show whether they are raised. Their share of the air is on top of the others'.

**The switches between cuts.** The server throws no switch with a train within
5 m or 4 s of it (`server.md`). For the hump's switches only a cut on the
switch counts (`GameServer::set_junction`, `between_cuts`): with 1 to 4 s
between cuts the switch would not be thrown and the second one would follow the
first.

*On Uspensk* (twelve humpings, 135 cuts of 1 to 6 cars, empty and loaded, pushed
by the server's train; before these rules and with them):

| | 3 km/h | 5 km/h | 7 km/h |
|---|---|---|---|
| the fastest joining, km/h | 2.5 → 1.6 | 2.4 → 1.8 | 2.3 → 1.9 |
| gone to a track not theirs | 0 → 0 | 21 → 2 | 46 → 6 |
| pairs under 1 s apart | 2 → 0 | 31 → 3 | 66 → 11 |
| stopped on the 4th position | 64 → 107 | 54 → 103 | 44 → 101 |

With a ДСПГ who closes the signal 3 s after the plate none goes astray at
5 or at 7 km/h. Pushed evenly, as a driver would, 3 go astray at 3 km/h, 44 at
5 and 64 at 7, and one of these runs into the one it follows at 12 km/h on the 3rd
position; with the plate heeded none at 5 and none at 7. So single cars want
3 km/h, 5 and 7 are for groups. The section of the head switch is 86 m long and
has the 1st and the 2nd position on it: a switch is not thrown while the one
ahead is on it. A stronger 1st position does not help there: with 130, 150 and 200 % of the map's force 8 cuts go astray at 7 km/h
instead of 6, so it is as the map has it: 2 × 30 kN, some 0.85 m of energy height
a retarder for a car of 92 t. The real ones take 1.25 m (КНП-5) and 1.0 m (КВ-3)
from such a car (ВСН 56-78, table 7). At 5.0 kg/cm² one to three loaded cars
leave the 2nd position faster than they may.

**The air**: one main, 6.5 to 7.5 kg/cm² by the compressor. Each retarder
raised takes its share, all but the far ones at once about 1 kg/cm². Under 6.5
they brake less in proportion. Under 5.0 the hump signal closes by itself.

**Pulling up** (подтягивание) while another track is humped: only where the
approach track has a signal before the hump. With the button up the ДСП's
route to that signal is not set.

**The ДСПГ's seat** (`Role::hump`) is beside the ДСП's, not in place of it.
His are the hump signals, the hump's switches and the shunting routes between
the approach tracks and the first signals past the yard; while he sits, the
ДСП cannot throw those switches, and the ДСП's route onto an approach track
needs his consent («Согласие надвига»). With nobody at the hump the ДСП has the
switches and the routes, as before, and the hump signal stays closed: when the
ДСПГ leaves, it closes.

**His console** (`dispatch/hump_desk.hpp`; `--seat hump:<station>`, or the
seat's list): the hump's diagram worked out from the graph
(`dispatch/hump_layout.hpp`), the approach tracks in the middle, the bunches
over and under them, the cuts and the retarders on it; on a track of the yard
where its cars stand (a pale band; a yellow one, while they roll), over it how
many they are and how long, in metres (`HumpView::lying`, `metres`: to 5 m, so
that a cut that rolls does not send a message every tick); the window «Роспуск»;
the tab «Сортировочный лист». The list is made from the train's cars by a
button: a cut for each run of cars to one place. A car whose tare the server
does not know has no weight, and its cut «—».

**The block look** of the same console («Вид: схема / блочный» over the
diagram; remembered, the diagram by default) stands for a console built of
equal cells (`dispatch/hump_blocks.hpp`): the diagram's own places put on whole
cells by one rule, each switch and each signal in a cell of its own. Only the
drawing and the windows' places are others: the clicks, the commands and what
the server is told are the diagram's.
- *The field* (`dispatch/src/hump_block_desk.cpp`): a free track is a thin
  line; an occupied piece is red; the way of a cut that has gone is white as far
  as the switches lie for it; a switch that is being thrown or has lost its
  control flashes. On a switch's point is its handle with the lamp of its
  position; on a track of the yard the cells its cars stand on are red, over it
  «17 (238)», the cars and their metres.
- *The shelf* under it: the hump signals, «Маршрут» (the displays, the digits,
  «М» and «П»), the cuts, the retarders as levers in a row by their positions,
  the air. In a small window it scrolls, nothing covers anything.

**The keys** are one table for both looks (`hump_hotkeys`), and the buttons'
names take the key from it. They work whichever window is in front, not while a
text is typed; ImGui moves no list by them (`own_hotkeys`).

| Key | What it does |
|---|---|
| 0–9, Enter, Backspace or Esc | a track is typed, taken, erased |
| Num * held | «Замена» |
| End | «Стоп»: closes the hump signal that is open |
| ←, ↓, → held | the 1st, the 2nd, the 3rd position brakes |
| F9, F10, F11, F12 held | one retarder before the tracks, in their order |

An arrow works the retarder of its position that a cut is over, both where a
cut is over each; with none there, the one the nearest cut comes to. While it
is held the choice is made anew as the cuts go by; with no cut nothing is
raised. The retarder it would work now has the arrow by it. The server tells
which that is (`HumpView::under`, `next`; `hump_aim`): it knows how far each
retarder is from the cars (`signalling/hump_ground.hpp`), and a cut's way by its
task, else as the switches lie. Cars a locomotive still pushes are no cut here,
nor are those that have come to their place on a track.

**The list on paper** (`dispatch/hump_sheets.hpp`): two buttons on the list's
tab, the «сортировочный листок» (a row a cut) and the «натурно-сортировочный
лист» (a row a car), upright A4, the sums of the tracks at the end.
- The cars of the list and its train (`HumpCar`, `HumpTrain`, `HumpPaper` of
  `signalling/hump.hpp`) lie at the server with the cuts, so every console of
  the hump sees the same and what one corrects. A list made by hand has no
  cars; its sheet has blank cells in their place.
- *What is not known is left blank*, to be written in by hand: the day, the
  train's index, the park, the mark of a group consignment, a weight, the
  consignee where what is written is not a code. The station's and the
  destinations' ЕСР codes are the map author's. A destination that does not go
  into its column gives way to its code, else its name is cut off.
- *The marks* (`car_marks`) are only those the car's kind and its cargo's
  ЕТСНГ code leave no doubt of: ПАС, СЖ, МЕТ, ЛВ, ЖИВ, КТС, and ОП where the
  game or a dispatcher calls it dangerous and no more is known. The letters of
  the column of the humping follow from them (`humping_letters`). The ДСПГ
  corrects the marks, the letters and the note of each car («По вагонам») and
  the mark of a cut («По отцепам»); what is written by hand goes with a cut
  into another when they are merged.
- *The layout* is a list of lines and texts in millimetres, with no ImGui and
  no Windows in it. The widths are of one system font (Arial, else another
  with Russian letters), the same file for the preview, the PDF and the
  printer. A cut is not parted between two pages where one has the room, the
  table's head is on every page, the sums are whole on one.
- *Out*: a button of the tab opens the sheet as it will be; there are
  «Напечатать...» (Windows: its printing window, the pages drawn with GDI, in a
  thread of their own) and «Сохранить PDF» (any system, into `sheets` of the
  user's openRTS folder).

**The wire**: the lights and the consents are the interlocking's commands. The
program, the retarders and the list go inside the message 79 (`HumpAsk`,
`HumpView`), to the hump's console only. Level 14.

Checks: `openrts.signalling_hump` (a made-up yard), `openrts.dispatch_hump`
(its diagram, the list), `openrts.dispatch_hump_sheets` (both sheets with
made-up cars, the PDF, the printer's way on a picture), and with a game folder
`openrts.content.signalling_hump`: a train of 31 cars rolled over a real hump,
every cut on its own track, then cuts braked by the automation, onto free tracks
and to standing cars (with `table "3x24:28 1x92:36" first=23 stand=36:5x24@300`
in the end the test prints each cut's speeds, its place and the time between the
cuts).

### The diagram

`include/openrts/diagram/layout.hpp`:

```cpp
namespace openrts::diagram {
struct Slice;                        // a station or park cut at its entry signals
struct Edit { Key object; EditKind kind; int amount; };   // up/down, shift, hide, label, exit
struct Layout {                      // a grid: rows for tracks, columns along
    std::vector<TrackLine> tracks; std::vector<SwitchGlyph> switches;
    std::vector<SignalGlyph> signals; std::vector<Label> labels;
    std::vector<Stub> stubs;         // exits to stretches and collapsed parks
    int columns, rows; std::uint64_t hash;
};
Slice slice(const signalling::Infrastructure&, StationId, std::optional<ParkId>);
Layout build(const Slice&, std::span<const Edit>, Report&);
}
```

The builder (research G): kilometrage by topology; rows by the CIS rules
(a local test, a DAG and the longest path, the main tracks I/II drawn to the
middle); columns by difference constraints (shortest paths, SPFA); one pass
cutting crossings in the throats; ties broken by (s, id); never the global
coordinates for the order across (wrong on a curved station). No solver: the
constraints are differences, the longest path suffices. Edits are
constraints, not coordinates; an edit whose object is gone is reported. A
park's view is a cut of the station's layout with stubs to the collapsed
parks. The layout is computed on the client (deterministic; not sent).

`include/openrts/diagram/draw.hpp` (`openrts_diagram_ui`):

```cpp
struct LiveState;                    // sections, switches, signals, routes, trains by id
enum class Style : std::uint8_t { arm, relay };
struct Interaction { std::optional<Pick> hover, clicked, right_clicked; };
void draw(ImDrawList*, const Layout&, const LiveState&, Style, const DrawOptions&, Interaction&);
```

The colours of the `arm` style (a dispatcher among the testers,
2026-12-13): a train route set green, a shunting route yellow, a track or
section occupied red, free grey; a track's or section's occupancy is
shown within its signals (the same dispatcher): each signal stands at an
insulated joint, the end of a track circuit, so the diagram's sections end
at the signals. A joint is a short white stroke across the track (on a
crossover or a branch it is turned with the track, square to it, not
upright: the same dispatcher, 2026-12-14), an
out-of-gauge one (негабаритный) red («Да, красный — негабаритный»). The
sample station has one switch per switch section, a joint mid-way on the
diagonal between two switches (5СП and 7СП, not 5-7СП): a section of two
switches lit three tracks at once («надо добавить изостыков. А то у тебя
сразу на три пути участок горит», the same dispatcher, 2026-12-14). An
occupied switch section, truly or falsely, lights red only the way its
switch stands: the stem and the set branch; the other branch stays grey
with its gap («Стрелка при занятости или ложной занятости горит только в
том направлении, в котором переведена!», the same dispatcher). Both
branches red means occupied with the switch's control lost (or trailed);
a switch without control on a free section has a red circle with a red
«!» in it («Только в кружке должен быть еще нарисован красный
восклицательный знак», the same dispatcher). A real
МПЦ console's photo (the same dispatcher) shows the
same: a shunting route yellow, its occupied sections red. The screens'
images are drawn in these colours (redrawn 2026-12-13; a shunting route is
one yellow line, no longer a double white one). A train route runs green
through its switches and through a route signal inside the station
(маршрутный, as НМ1 on track IП on a МПЦ photo; `Function::route` in the
data), the route signal lit green like any; it is drawn as any train
signal on its track.

The switches (the same dispatcher, on screen 01): a switch's number stands
close to it, not across the track or away by the next one; every switch
has a normal (plus) and a reverse (minus) position (plus on the straight
or the switch's own normal branch, as the signalling file gives it, minus
on the other). The branch the switch is set to joins its point, the other
has a gap: that is the position's indication. The normal position has a
mark of its own, a short stroke parallel to the track at the switch along
the plus branch; it is constant and does not move when the switch is
thrown («черточки нормального положения стрелок статичны», the dispatcher,
2026-12-14). While the switch moves both branches have a gap (the
dispatcher: «Переводится — нет черты в обоих направлениях»), as when it
has lost control; what tells them apart: while it moves nothing else
(no flashing, no yellow square: «При переводе разрывы в обе стороны! Не
нужен „мигает“ и жёлтый квадратик», the dispatcher, 2026-12-14; the gaps
wide enough to see, «Разрывы чуть побольше»), without control a red circle stands on its point with a red «!» in it,
the number as usual («Только кружок», a real МПЦ console's photo; the «!»
added by the same dispatcher, 2026-12-14; state 17). A
switch locked individually by the ДСП (the directive «ИЗ»): its position
drawn as usual (the gap on the way not set) and a red frame over its
point, the number as usual, no lock sign (a real МПЦ console's photo; «у
заблокированных стрелок директивой «ИЗ» их положение рисуется», the same
dispatcher, 2026-12-14; the first mock-ups drew an empty square). The number has no mark of its own: a bar
over or under it, drawn on the first mock-ups, was taken out («черточки
под цифрами зачем?», the dispatcher, 2026-12-14). A switch locked
by a route has no sign of its own: the route's band runs over it. A switch
with a movable frog (its own drive) is labelled «N/NС», as «11/11С» on the
photos (С: «оборудован переводным сердечником крестовины»); optional, only
where the signalling file marks it (`movable_frog`, set by the author: no
RTS data says so, the builder never guesses it). The
number stands at the normal position's stroke, over or under it on the
stroke's side away from the track («номера стрелок у черты должен быть.
Либо над ней, либо под ней, в зависимости от схемы», the dispatcher,
2026-12-14), and the stroke with its number stands right at the switch
(«Номера стрелок с чертой нормального положения должны быть прямо над ней
(рядом)», the same dispatcher); only where two numbers facing each other
across the gap between two tracks would overlap on a small view (5 and 9,
6 and 10 on Берёзово) does the later stroke slide further along its
branch, by the drawing, not by the data; stage 1a's label count checks
every number touches its stroke. A trailed switch has the same sign as
lost control, the red circle with «!» («Взрез имеет такое же обозначение
как и потеря контроля»); which of the two it is, the protocol and the
object panel say.

The signals (the same dispatcher, 2026-12-14: «Розжиг настоящий»): a
micro-signal has every lens of its signal, top to bottom as on site, the
bottom one at the mast; the lit lenses in their colours, a flashing one
ringed, the dark ones dark with a trace of their colour, so the diagram
shows the aspect as the driver sees it (two yellows are the upper and the
lower yellow lens, not one dot). The mast stands at the joint, the head
points the way its trains go, as on the panels the dispatchers know, and
the name stands behind the mast («поверни как было», the same
dispatcher). Where a head would reach a switch the signal is moved, not
turned («подвинь их»): on Берёзово the exits stand two units back from
the throats, and the names of the sections under the entries' heads sit
one row further out. A builder from a route (stage 1a) keeps the same
rule: the head must fit between the joint and the next switch or label.
`SignalGlyph` carries the lens letters (`SignalPoint::lenses`),
`LiveState` the lit and flashing bits (`SignalView::lit, flashing`); in
RTS mode the lit lenses are those the RTS aspect lights. The object
panel's «Огни на месте» stays, larger. The screens are drawn so
(2026-12-14).

The tracks with no overhead wire (a tester, 2026-12-27: a console must
mark them, «на всей протяжённости пути или участка штриховка синего
цвета»): short blue strokes aslant along the track's line, over the whole
of it that has no wire, beside the line and all on its lower side
(«рядом, а не поверх»; the tracks' numbers stand over the lines), so that
its own colour (occupied, a route, locked) and the lamps read as ever. A
switch's gap stays a gap. Where the wire ends half-way along a
track the strokes end there, by the drawn piece, not by the section. The
wire is the game's: the route's `.electrodb`, its `Catenary` pieces, the
same an engine has over it (docs/electrification.md);
`signalling/route_wire.hpp` reads it when the line is built. Its scraps
are smoothed over the switches (`shortest_bare`, 60 m): a gap shorter than
that is no track without a wire, unless it is a whole spur; a wire's end
of that length at the switch of a bare track is not drawn either. A wire
in no electrosection (section 0) is a neutral insert between two fed wires;
where a fed one touches it at one place only, the route's author ends the
wire so, and it is hatched (a dispatcher among the testers, 2026-12-30:
Немцово's track past М6 has its wire up to switch 8). A route
electrified with no `.electrodb` has its wire everywhere and nothing is
hatched. On a route with no wire at all every line would be hatched, which
tells nothing: none is, and the legend under the diagram says it once,
«вся линия неэлектрифицирована». Elsewhere the legend names the hatching,
«неэлектрифицированный путь», on the stations that have some.

The consoles get it with the line's texts, from the server and in the
trainer alike: a station's layout has `wire` («whole», «parts» or «none»)
and `bare`, the lines to hatch. A console older than this passes over the
two keys and draws as before, and one whose server is older has no
hatching and says nothing of the wire, so `console_level` is as it was. A
layout written by hand may have them too. The graph (ГИД) and its
mini-diagram have no hatching.

Measured (`openrts-signalling --route <name> --wire`, with `--list` every
track): Kuban 72 km of 610 with no wire, Pavlovsk 230 of 955, Novokuznetsk
260 of 1 073; they are depots, yards, industrial sidings and dead ends,
and no main track is among them.

The level crossings (a tester, 2026-12-28: a crossing in Немцово's throat
was not on its console), as a console on site has them: a road across the
tracks, two thin lines of a free track's colour, the tracks over it; a
green bar across the road on either side of each track, the road's ends
splayed; the word «ПЕРЕЕЗД» once, over it, under it or beside it, where
there is room. Its state is told by red dashed bars past the ends: none, it
is open; flashing with the console's other flashing, it is closing; steady,
closed. The legend names the sign on the stations that have some. The road
is not drawn over a track's line, so that its colour is read as ever; an end
with a signal or a name in its way is short. The road off its tracks and
the word are the crossing under the mouse; on a track's line the track is.
It has its card and, a station's one, the directives ЗП and ОП ("Level
crossings in the interlocking" below).

Where they are: the track database's `LevelCrItem` gives a track and the
metres along it, no name and no link to the other tracks; the world's
`LevelCr` objects tie the items together (docs/world-objects.md), so
`signalling/route_crossings.hpp` takes both. Objects whose items are within
12 m (`crossing_reach`: the two sides of a road, a barrier with a model of
its own) are one crossing. The routes make a depot's gates and a retarder of
the same object: those are told by the model's file (`crossing_model`:
«vorota», «zamedl») and are not drawn.

On the diagram the road meets a track between the same signals and switches
as on site, and is one straight line over all its tracks (the same tester
on the first picture, Немцово's crossing over 1А, 2А, 3А and the track to
the military unit in four pieces far apart: «Переезд должен быть в одну
линию»). For that the builder knows the roads (`Slice::roads`,
`crossing_roads`): on the finished drawing's columns it solves once more
with a column for each road (`assign_columns`, `road_rule`), what stands
before the road on each of its tracks drawn before that column and what
stands past it after, the labels and the other lines between kept off it.
Road by road it is kept only where no other constraint is dropped for it and
the drawing has no more extra crossings, bad switches, overlaps, turns of a
main line and labels over one another, over lamps or over a line; else
without the labels' room; else for the most of its tracks beside one
another. `Report::roads` counts them: over the installed routes 59 of the 63
crossings over two tracks and more are one line, for 82 columns more in all;
the other four are Нижневолжск's. A joint is passed over where the road needs
that: drawn in the middle of a piece it says nothing of the place. The line
goes on however far apart its tracks are drawn, over a slant too, broken only
where a name, a signal, a platform or a track it does not cross is in its way.

A road with no such column stays in pieces: tracks up to three rows apart
take one column where their stretches between the joints, signals and
switches have one in common, and the road goes on from one to the next; up to
a column and a half apart it goes on aslant (`diagram::LevelCrossing::
goes_on`); farther, or with something between, each track has its own piece
of the road, and the word is still one.

**Signals abreast** (2026-12-29; a dispatcher among the testers, Немцово:
"М1 in one row with М3, М5 and М7, the entries Н and НД too"). The signals
that stand side by side on the ground before a throat (`abreast_signals`:
the entries, or the shunting ones, facing the station on its ways in
before the first switch, one a way, within 75 m along them) stood in the
columns their own lines gave them: М1 seven columns off the three beside
it. Now a console's drawing puts each group in one column, on the same
terms as a road and with no road bent for it; else the most of them on
rows next to one another (`Report::abreast`). Over the installed routes
436 of the 451 groups are in one column (146 before), one station wider,
by two columns.

**The station's axis** for the switches' numbers (odd before it, even
after) is amid its switches. Where nine in ten of them are then on one
side and that axis lies past an end of the longest main track, it is
amid that track: Немцово's two dead ends 700 m past its even throat made
both throats odd with the army's sidings off its console. Only Немцово
(its even throat keeps its numbers, the other one is 1–19) and
Миргород-Головний change by it.

The state is the interlocking's (rules 22, below), the same in the trainer.
A crossing with no place on its graph (none on the installed routes) stays
the game's: the server asks its rule (`signalling::CrossingWatch`, over
`simulation::CrossingSystem`) every 0.2 s of game time.

The consoles get both as they get the hatching. A station's layout has
`level_crossings`, a list of `{id: 4, at: [[x, y], ...], text: "..."}`
(`text` a name, none in the routes' files), only where there are some; the
message of the line's trains has `crossings: [[id, 1 or 2], ...]` (1 closing,
2 closed), only while some are not open, and a change goes out with the next
tick: the consoles below level 9 take the states from there, the others
from the interlocking's state. A console that knows neither key passes over
them, a server that knows neither sends none, and a newer console then draws
none of its crossings.

Counted over the installed routes' files by a script (2026-12-28;
`openrts-signalling --route <name> --crossings`, with `--list` every one,
tells the same from the program): about 270 crossings, of them about 150 on
the consoles of 88 stations, over 250 tracks; the rest lie on the
stretches. `--layout <station> --console --closed --png <file>` draws a
station with its crossings closed.

The stretches (the same dispatcher): a ДСП's console shows no block
signals; each track of an adjacent stretch shows its approach and
departure sections only, two of them (the block sections nearest the
station, occupied red, free grey, with the stretch's direction), each
drawn as a chain of small arrows pointing the way trains run, not as a
plain line («Белые стрелки это участки приближения (серые свободны,
красные заняты)», a real МПЦ console's photo): one arrow per section
(«Три стрелки это участки приближения»), departure sections the same,
pointing away from the station, with no names on them («Не надо их
подписывать»); НП (ЧП) is the station's section from the entry signal to
the first joint («НП это участок от входного до первого изостыка»), drawn
as track, part of a route from that signal. The scheme is not to scale
here (2026-12-14, the same dispatcher: «Участки приближения ближе друг к
другу. Участок от входного до первого изостыка удлини, а то каша»): the
approach and departure arrows stand close together next to the entry,
and НП (ЧП) is drawn long enough for the entry's head, its name and the
section's name side by side, wherever the joint really is. The screens' images show them so, without block signals
(redrawn 2026-12-13); the author's views (editor, topology) keep the block
signals. The whole stretch, block by block, stays the
ДНЦ's view (stage 9's graph and the line).

On two-way automatic block each stretch track has at the station an entry
signal from the wrong track as well («Почему тогда нет входных светофоров с
неправильных путей!?», the dispatcher, 2026-12-14): НД and ЧД on Берёзово,
by the right track's entry (Н, Ч), on the left of the way their trains
run, each with its own section to the first joint (НДП, ЧДП). They work as
the right track's entries (the dispatcher: «Входные с неправильных путей
работают так же, как и по правильному»): the same reception routes onto
the station's tracks (НД → IIП, 4П, 6П; ЧД → IП, 3П, 5П), the same commands
(set, cancel, invitation, blocking) and the same display; a reception from
the wrong track needs that track's direction set towards the station (the
cells below). In the data they are `Function::entry` with `wrong_track`,
found by the derivation (step 6); the infrastructure's report lists them
with their routes (each `Route::wrong_track`); the builder draws them on
their side. The screens show them (2026-12-14).

Per track of each adjacent stretch (the same dispatcher, 2026-12-11 and
2026-12-13), next to the two sections, the console has its cells: the
stretch's control lamp, one arrow a track, pointing the way the track
runs now: green when it is free and the station is set to send, yellow
when it is free and the station is set to receive, red with a train on
any of its block sections whichever way it runs, flashing while the
direction changes or the change waits for consent (another dispatcher
among the testers, 2026-12-25; before that the lamp was a circle and the
direction two more arrows). The same arrow stands on the diagram over the
track's farther block. It points off the station where that sends and to
it where it receives, also where the diagram lies against the line's
direction (Ильичёвск-I towards Березовский and Ильичёвск-II; a tester,
2026-12-29: a green arrow pointed to the station, and a departure seemed to
be set against the direction). Then the «Смена направления»
button (the ДСП of the station that wants to send and is set to receive
now) and the «Дача согласия» button (the ДСП of the station that sends
now, lit while a change waits for it). Where nobody controls that station,
or the same person does, the consent is given by itself. The first press
chooses the command and the button reads «Подтвердить»; a second press,
«Подтвердить» under the diagram or RMB on it sends it. The order is the same
on single- and double-track stretches and for turning back: change, then
consent, then the block signals of the opposing direction go dark and
those of the set one light (two-way automatic block); refused while the
track is occupied or a route is set onto it. From the consent to the
switch-over the change takes 5–7 s (the same dispatcher, 2026-12-15:
«5-7 секунд»): 6 s by default, a stretch's own time in the route's data;
the control's arrow keeps flashing until the switch-over («Мигают»). The auxiliary change is for a
faulty automatic block only (the same dispatcher): while the model has no
block faults it is not built (`ChangeDirection::auxiliary` stays false);
the dispatcher describes it when faults are taken up. Screen 01 draws the
cells of both stretches under the diagram (2026-12-14).

## The tick on the server

`GameServer::tick` becomes phases (`net-protocol-v2.md`, "State
ownership"):

1. **Inputs**: network events, console text, the automation's requests →
   `World::submit` and the trains' inputs.
2. **Trains**: `step_own_trains` and the players' trains (their extents),
   writing nothing global; junction run-throughs and "wanted switches"
   become commands to the interlocking.
3. **Infrastructure**: `World::tick(dt × speed, extents, out)` with this
   tick's extents (its order above: occupancy, progress, commands, signals,
   derived, publish). Game time, not real time (today's signal step runs on
   real `dt`).
4. **Outputs**: replies, the change list to the clients (v2), the journal,
   the bell.

In RTS mode, the same phase runs the extracted interlocking around the RTS
`SignalSystem` (which stays the owner of its heads).

## Network

Protocol v2 message types 48–79 (built 2026-12-18; the plan said 32–47,
the script mods took 25–35 meanwhile). `include/openrts/signalling/wire.hpp`
names them and writes their texts; `include/openrts/net/v2/signalling.hpp`
only carries a text in field 1 of a v2 message. A side that does not know a
number leaves the message, so they needed no new protocol revision. The
texts are the session's canonical JSON5 on one line (the codec the
recordings and the state hash already use): about 0.4 kB/s to a ДСП's
console on the trainer line; a binary form can replace them behind the same
numbers if a big line asks for it.

| Type | Message | Direction | What |
|---|---|---|---|
| 48 | `sig_line` | s→c | the line's files (its diagrams), the infrastructure's hash, the console's user number and name, whether the trainer's menu is open to it |
| 49 | `sig_people` | s→c | who is on the line and at which seat |
| 50 | `sig_seated` | s→c | the seat given (the session's hello: role, station or sections, the rules, the clock's start) or why not |
| 51 | `sig_snapshot` | s→c | the whole state |
| 52 | `sig_changes` | s→c | the tick's sorted change list (epoch, `prev`, seq) |
| 53 | `sig_digest` | s→c | every 5 s: the tick and the state's hash |
| 54 | `sig_reply` | s→c | a `Reply` with reasons and the confirmation token, under the console's own number of the command |
| 55 | `sig_journal` | s→c | a journal entry (commands, responsible ones, refusals, alarms) |
| 56 | `sig_clock` | s→c | the tick, the speed, paused or not (sent when it changes); the clock at tick 0 when it was moved (`start_s`; an older console passes it by) |
| 57 | `sig_preview` | s→c | candidates and what blocks them |
| 58 | `sig_graph` | s→c | a train graph (ГИД) event |
| 59 | `sig_voice` | s→c | the selector's lines as this console sees them (calls, who speaks; no audio) |
| 60 | `sig_voice_note` | s→c | a line of the selector's journal |
| 61 | `sig_document` | s→c | a document to a driver and its state |
| 62 | `sig_trainer` | s→c | a trainer line's faults switched on, its trains with their cars and the scenario's tasks (faults and tasks at once, trains once a second) |
| 63 | `sig_saved` | s→c | a recording or a snapshot asked for |
| 64 | `sig_join` | c→s | "send me the line", and the level of the wire's words the console understands (`level`) |
| 65 | `sig_seat` | c→s | a seat asked for (a station's ДСП, the ДНЦ of some sections) or left |
| 66 | `sig_command` | c→s | a `Command` (actor filled by the server from the seat), with the seq the sender saw |
| 67 | `sig_preview_ask` | c→s | a `SetRoute` to preview |
| 68 | `sig_resync` | c→s | "send me a snapshot" |
| 69 | `sig_voice_action` | c→s | the selector: call, answer, drop, join the channel, the talk button |
| 70 | `sig_send_document` | c→s | a document to a driver |
| 71 | `sig_act` | c→s | a trainer's action (a fault, a train, the rules, a bot) |
| 72 | `sig_set_clock` | c→s | the trainer's time: speed, pause, single steps |
| 73 | `sig_save` | c→s | a recording or a snapshot asked of the server |
| 74 | `sig_trains` | s→c | a real route's line: its trains, whose they are and where; then what each is made of (length, mass, vehicles, axles, locomotive: for the train's card), where its cars go to be loaded and unloaded, and its place along the line |
| 75 | `sig_train_number` | c→s | a ДНЦ's console: a train's number |
| 76 | `sig_mark` | s→c | a mark of the train graph: new, changed or taken off |
| 77 | `sig_mark_ask` | c→s | a mark to put (id 0), to end now (its id) or to take off (its id, `removed`) |
| 78 | `sig_destinations` | c→s, s→c | where a train's cars go to be loaded and unloaded (`cargo.md`, "Destinations"): the places that suit them asked, or an order, from a seat; the answer: those places, why an order was not carried out |
| 79 | `sig_papers` | c→s, s→c | the cars of a train, one by one, or its locomotives with their runs, for the windows of its card: asked while such a window is open (with the revision the console has, answered in short where nothing has changed), or written by a dispatcher, from a seat |

A console of an older build leaves the messages it does not know (76
here), a server of an older build leaves 77 to 79 with a line in its journal.

**A console's level.** A new message is skipped by a console that does
not know it; a new word inside a message it knows is not: the state's
text would not read there, and the console would ask for the state
again without end. So `sig_join` carries `level`, the level of the
wire's words the console understands (`console_level` in
`include/openrts/signalling/session.hpp`; `wire::join_text`), and a
console that says nothing (the builds before rules 7 sent `{}`) is of
level 1. Level 1: the first nine aspects and the reasons up to
`stretch_one_way`. Level 2 (rules 7): the yellow flashing, the aspects
with the lunar white, the reason `invitation_wrong_track`. Level 3
(rules 8): the reason `invitation_no_block`. Level 4 (rules 11): a
route instance's `source`, who asked a route that waits in the queue.
Level 5: the graph's marks of the ДНЦ (possessions, warnings) and a
train's marks by hand; a console of an older level is not sent them and
its graph is without them, the journal's lines about them come to it as
any other. Level 6 (rules 16): the reasons `invitation_no_light` and
`sends_already` (an older console gets `not_your_station` for it), and
the compound routes: a station's `compound`, a route instance's `next`,
a reason's `route` and the reason `compound_off`. An older console has
the pieces of a compound route each by itself and cancels them as it
always did. Level 7 (rules 18): the three yellows of a reception up to a
dividing signal; an older console has two yellows there. Level 8: the
message 79; nothing in the messages before it has changed, and a console
asks it only of a server of that level. Level 9 (rules 22): the level
crossings' states in the state and its changes (`road_crossings`), the
command `crossing` and the reasons `crossing_…`. Level 10 (rules 25): when a
trap switch goes back by itself (`return_at`). Level 11: the cases of
wrong signals (`signalling/case_file.hpp`), asked and answered inside the
message 79 by a `what` that begins with `case_`; nothing in the state has
changed. Level 12 (rules 28): the reasons `flank_…` and `tight_occupied` and
the aspect `yellow_green`. Level 13 (the rules stay 28): the reasons of the
map's author, `route_off` and `banned` (an older console has the first as
«здесь это невозможно», the second as a signal blocked). Level 14 (the
rules stay 28): the hump yards ("The hump"): the ДСПГ's seat, a hump signal's
lights, the consents and the reasons `hump_…` (an older console has the hump
signal closed and the ДСПГ's routes as the ДСП's). The
server says its own level in `sig_seated` (`level`; a
server that does not say it is of level 4), and a console offers its
dispatcher nothing an older server has no words for.
The state's words are of level 14 at most (`state_level`), so a console
of an older level gets the state as it is but for the words above its
level: the routes without their source (2, 3), the stations and routes
without the compound routes' words (2 to 5), two yellows for three (2 to
6), no crossings and no reason why a signal waits for one (2 to 8), no
trap switch's time (2 to 9), a guard's reason as the one of any other switch
(2 to 11). To a console
of an older level the server writes the nearest of what that console
knows (`for_level`): one yellow and the lunar white as one yellow, the
green and the lunar white as the green, two yellows and the white as two
yellows (the upper one flashing where it was), the yellow flashing as
the green that rules 1 to 6 showed there; the new reason as «здесь это
невозможно». The snapshot, the changes and the hash of `sig_digest` are
all made of that state, so the older console's copy agrees with what it
is checked against, and it works as it did, without the new aspects. An
open signal stays open and a closed one closed in every level. A new
word of the wire raises `console_level` and gets its line in
`for_level`. A server of an older build does not read the join's text:
this program's console there gets what that server has.

Not built yet: the interest by districts (a
console gets the whole line today), the notices to drivers and their
acknowledgements. The numbers 48–79 are all taken: the text of 79 begins
with what is asked, so what comes next can go by it. The rules below are the plan's and name them; what
`sig_world` was to carry (the infrastructure's hash) comes in `sig_line`.

**Numbering, gaps and resynchronisation.**
- Every published tick has `seq` (+1 per tick, 64-bit) within an `epoch`
  (a random 64-bit number given when the world is built: a server start, a
  reload of the signalling file, a new route). The infrastructure's hash
  goes with the epoch in `sig_world`.
- `sig_snapshot` carries (epoch, seq) and the whole state of the districts
  it covers (all of the client's interest, or the districts just added).
- `sig_changes` carries (epoch, `prev`, seq) and the changes of the ticks
  since `prev`, filtered by the client's interest. `prev` is the seq of the
  last message the server sent **to this client** (snapshot or changes),
  so ticks with nothing for him are skipped without a gap.
- The client applies a message only if its epoch is his and `prev` equals
  the seq he last applied. Otherwise (a gap, another epoch, a message he
  failed to decode) he stops applying, shows «нет данных» on the affected
  districts and sends `sig_resync`; the server answers with a snapshot at
  its current seq; the client drops any changes with seq ≤ the snapshot's.
  TCP keeps the order, so nothing has to be buffered.
- `sig_digest` every 5 s: the client hashes his copy of each district the
  same way (sorted by id, each object's fields and `rev`); a mismatch is a
  resync. A digest older than the client's seq is ignored.
- An interest change: the server sends a snapshot of the added districts
  (flagged partial, same epoch and current seq) and stops sending the
  dropped ones.
- A new epoch: the client derives the infrastructure again (or refuses if
  his files' hash differs) and takes a full snapshot.
- Commands carry the seq the sender saw (`seen_seq`), for the journal only:
  they are always checked on the server's current state.

The client derives the infrastructure itself from the same files (the
derivation is deterministic) and checks the hash at login; a different
hash: the console refuses with the reason and offers the server's file
(later). Interest: a ДСП his districts in full, a ДНЦ his area summarised
and a station opened in full, a driver the signals near him (the
`SignallingView` side).

## The user's side

Every screen, menu, dialog and state, drawn on the synthetic station
Берёзово and the line Сосновка — Берёзово — Липовая — Кедровая. Russian is
the interface's language; the pictures show it. Rules for all of them:
- a control's meaning is in its label or state text, never only in a
  tooltip; no text past a window's edge (wrapped or scrolled);
- everything that changes the interlocking is a command; its answer
  (done, waiting and why, refused and why) shows at the element and in the
  journal;
- responsible commands confirmed twice, with a reason and the counter;
- a legend is always on screen; shunting routes always look different from
  train routes;
- one selected train for every view (diagram, graph, queue, lists, 3D
  camera, the driver's window).

The windows live in the library `dispatch/` (`openrts_dispatch`; the
editors in the editor), as dockable ImGui windows, and two programs host
them: the АРМ program and the game client ("A program of its own"):

| File | Window |
|---|---|
| `dispatch_client.hpp/.cpp` | the console's mirror of the state (from v2 messages), the selected train, commands out, replies in |
| `station_window.cpp` | АРМ ДСП: the diagram, the command bar, park tabs, the object panel |
| `route_queue_window.cpp` | the queue as cards |
| `switches_window.cpp` | the station's switches |
| `responsible_dialog.cpp` | the two-step confirmation |
| `journal_window.cpp` | the journal with filters |
| `line_window.cpp` | АРМ ДНЦ: the line |
| `train_graph_window.cpp` | ГИД |
| `train_card_window.cpp` | a train's card |
| `automation_window.cpp` | auto working, the trains given to the automation (CIS) or AUTO/MANUAL (Japan), its rules and preview |
| `why_window.cpp` | "why closed / why waiting / why occupied" trees |
| `inspector_window.cpp` | the interlocking inspector (admin, author) |
| `editor/src/signal_editor.cpp` | the signal editor |
| `editor/src/topology_editor.cpp` | sections, stations, parks, layout edits, routes, stretches |
| `editor/src/signalling_check.cpp` | the authoring diagnostics |

### A program of its own (decided 2026-12-13)

The АРМ is a program of its own, `openrts-arm.exe`: a dispatcher need not
start the game to work the consoles (the testers: the game is in the way,
its loading of the cars and the world took longer than the work). A
dispatcher who wants the 3D world too still logs in through the game client
as a dispatcher, as now (`--mp-console`): the same windows, the same server
login, nothing differs for the server.

- **What it is.** The UI only: no world, no terrain, no models, no trains
  simulated, no sound but the voice and the console's sounds. It starts in
  seconds and takes little memory, beside the game or on a second computer.
- **Drawn by OpenGL, no WebGPU** (the user, 2026-12-13): there is no heavy
  graphics in it, so it should start on a potato. OpenGL 3.3 core, down to
  3.0 (ImGui's own `imgui_impl_opengl3`, with GLFW); it never links the
  renderer or loads `wgpu_native.dll`. It runs on old integrated video, in
  a remote desktop and in a virtual machine; as the last resort Mesa's
  software `opengl32.dll` put beside it. For that ImGui's target is split:
  `openrts_imgui` (ImGui and its GLFW side, no renderer), `openrts_imgui_wgpu`
  (the game, the server's window, the editor), `openrts_imgui_gl` (the
  АРМ). `dispatch/`, `ui/` and `trackmap/` never include a renderer's
  backend: a picture they show (an icon) comes as an ImGui texture id from
  the program hosting them. A gain besides: ImGui's OpenGL side has the
  multi-viewport, so the АРМ's OS windows come with it.
- **One program for every role.** The ДСП, the ДНЦ (the line, ГИД, orders)
  and the admin's inspector are one program, not three: one login, one
  mirror of the state, one selected train for every view, and a ДНЦ often
  needs a station's window too (a station under central control is his). The
  server's role and districts decide what opens and what is allowed (a ДСП:
  his stations and the ГИД of the whole line with the ДНЦ's tools, the
  dispatcher among the testers 2026-12-13: «так же, как и для ДНЦ» (open
  choice 15); a
  ДНЦ: his line, its graph and its stations' windows, the commands where a
  station is his; an admin: the inspector too). Each role has its layout
  ("Раскладка ДСП", "Раскладка ДНЦ"), kept per server.
- **The game master's tab («Распорядитель»).** The technical part of
  today's Track control, what no real ДСП or ДНЦ does, goes to a tab of its
  own in the same program, apart from the railway work: placing a consist
  on the map, moving, lifting off and removing trains, their number, name
  and notes, owners (which player drives), traffic (AI) trains, chocks,
  paths; the game's time, pause and weather; placements saved and loaded;
  players (messages, kick, admit). The same commands as the server's
  window (`server.md`, "The window"), so nothing new on the server's side.
  - *Who sees it:* a right of its own from the server. By default the
    dispatcher's password gives both, the console and the game master, as
    today: a game's convention, accepted (the user, 2026-12-13); a server
    may split them (an event: the organiser places the
    trains, the ДСП only work the stations). The professional view hides
    the tab unless the person has the right.
  - *Without the route installed:* the server sends the list of consists
    (name, cars, length, kinds) and the paths; the place is picked on the
    map from the server's track lines. A consist's 3D preview only with the
    route's content installed.
  - *The game client keeps it* (the same library); only the 3D things stay
    the client's alone: the cameras, teleport, "jump to" in the world, and
    Track control in single player.
- **What it holds.** The windows of `dispatch/` and nothing else:
  - today's console in RTS mode (Track control with the station routes,
    junctions and signals; the console panel with its notices and the
    approach bell; players; chat, voice, the radio call), moved out of
    `viewer/src/` as they are;
  - from stage 4 the native windows (screens 01–37); the editors stay in
    the editor.
- **Login.** Protocol v2 as a console (`Role::console`) with the dispatcher's
  password, the server address and the nick, as `--mp-console`; the start
  form remembers them. A server speaking only RTS's protocol: refused with
  a Russian reason (the АРМ needs v2).
- **The ДНЦ's sections** (a proposal, 2026-12-18, waits for the user; a
  tester asked: «выбор участка ДНЦ — он будет один на всей карте или можно
  выбрать участок? У меня огромная карта с разными маршрутами, в один пульт
  ДНЦ не впихнуть»). A route's `signalling.json5` lists dispatch sections
  (диспетчерские участки), as many as its lines need: each a name and its
  stations in order, the stretches between them its own; a junction
  station belongs to one section and borders the others. Each section has
  its ДНЦ, its line view and its ГИД. After login the АРМ asks the role and
  the place: a ДСП picks a station (it becomes his by the section ДНЦ's
  directive, sheet 23, or by the server where the section has none); a ДНЦ
  picks a free section from the list, one ДНЦ a section; with few people
  one ДНЦ takes several (the line view and the ГИД as a tab each). The
  server's admin may give or take a section. The roles' districts
  (`Actor::districts`) are the stations of the sections held.
- **No route installed needed.** What the consoles draw comes from the
  server: the stations, sections, routes and their state, the diagram
  layouts (stage 4), and for Track control the track's lines (a v2 message
  sent once at login, compressed; the server has the network). A route
  found in the local install is used instead of the lines, the same
  content hash checked.
- **The game client keeps it.** `viewer` links `openrts_dispatch`; its
  console mode is the same code docked beside the 3D view; a player is never
  given the consoles (roles are the server's).
- **Shipped** in the same zip; the launcher gets an «АРМ ДСП / ДНЦ» button
  beside «Играть».

**A server's line (built 2026-12-18).** The first network step of the АРМ:
several people at their consoles on one line kept by the server.
- **What the server keeps.** `openrts-server --signalling-line <file>` (the
  window's server too) loads a line's file of the interlocking's library and
  keeps it for the consoles that log in as dispatchers
  (`server/src/signalling_host.cpp`). Today it is a **trainer's line**: a
  file of station diagrams with its own trains (`arm-demo/sim-line.json5`
  is one), not the route's track, so players' trains do not run on it; the
  route's own stations come with their derivation from the track database
  (stages 1, 1a, 3). The interlocking, the seats and the session are the
  ones that stay. The line's time stands while no console is on it.
- **The same library on both sides.** The server's line is a `sim::Room`
  (`signalling/sim/room.hpp`): one simulator and, for every seated console,
  the same `LocalSession` the АРМ keeps for its one person; its messages
  go out as texts (`signalling/wire.hpp`). The console's end is
  `sim::RemoteLink` (`remote.hpp`): the same `signalling::Session` with a
  wire in between, so the windows of `dispatch/` do not know the difference.
  The console builds the line from the files the server sends and checks
  the infrastructure's hash; a gap in the changes or a wrong digest asks
  for a snapshot again.
- **The seats.** One ДСП a station; one ДНЦ a dispatch section, and a
  person may hold several (the line's file lists `sections: [{name,
  stations}]`; without it the whole line is one section). A ДСП's seat
  gives the station's window and nothing more: the station becomes his the
  game's way, «Запросить управление» and the directive of the section's
  ДНЦ (the server's own where nobody sits as one). A bot ДСП leaves a
  station when a person sits there; a person who leaves gives his station
  and his sections' stations to the automation. A request or a directive
  does not outlive the console it is about: what is addressed to somebody
  who is no longer at the station's seat is void (a directive back to
  central control passes instead), and a request whose section has no ДНЦ
  left to answer it gets the server's own directive; the room does it by
  ordinary commands, so a recording replays them.
- **Powers by sections.** A seat's actor names the stations it answers
  for (`Actor::districts`: a ДСП's own station, a ДНЦ's the stations of
  his sections; the server fills it from the seat, never the console), and
  the interlocking takes a ДСП's or a ДНЦ's command for these only. The
  ДНЦ of one section gives no directive for a station of another, does not
  decline its request, call it back to central control or set its routes
  under central control: «станция … — другого диспетчерского участка».
  One person on two sections may do all of it in both. For which stations
  a ДНЦ answers is each station's own state (`StationState::dnc`, where
  the line had one flag): a request in a section without a ДНЦ gets the
  server's own directive at once, though another section has its ДНЦ. A
  simulator's single dispatcher, a bot and a recording made before the
  sections name no stations and answer for the whole line; a line with no
  ДНЦ at all is written to the canonical text as before, so the hashes of
  those recordings are the same. On the ДНЦ's line window the stations of
  another section are marked «чужой участок», open by a double click, and
  their requests are not his to answer.
- **The АРМ.** «Файл» › «Подключиться к серверу…» (address, name, the
  dispatcher's password; the address and the name are remembered) or
  `openrts-arm --connect host:port --nick <name> [--password …] [--seat
  <station>|dnc|dnc:<section>,<section>]`. The login is protocol v2 as a console
  (`arm/src/server_link.cpp`); until the server's line has come, the
  simulator of the program runs on. Then «Место на линии»: the stations
  with who sits at each, the sections to tick for the ДНЦ, who is on the
  line; a refusal names who holds the seat. «Тренажёр» shows the server's
  faults and trains and runs its time when the server lets the consoles
  (`--signalling-no-trainer`: the server's alone); a recording or a
  snapshot is written by the server and saved on the console's computer.
  A lost connection keeps the last state on the screen and offers
  «Подключиться снова» (the seat is asked for again) or «Вернуться к
  тренажёру».
- **The selector between people.** A call rings at the other person's
  console, he answers or drops it, the ДНЦ's channel lists who is in it,
  the talk button shows who speaks, and the words are carried (built
  2026-12-18, "The selector's voice" below; with the server's voice off,
  calls only); a bot still answers by itself.
- **The server's console.** `signalling` (who sits where, the time, the
  traffic), `signalling pause|go|speed <n>|restart`. Its journal has a line
  for every console that comes, sits, leaves, is refused, and for every
  trainer's action with the name of who did it.
- **Checked.** `openrts.signalling_net`: a room and consoles over a fake
  wire that loses, repeats, swaps and spoils messages; the mirrors equal
  the server's state; seats and refusals; control by a human ДНЦ's
  directive and by the server's own; a route by its ДСП and refused to
  another; a change of direction waiting for the human neighbour; calls
  between people; two sections with a ДНЦ each (one's directive, decline
  and central-control command for the other's station refused; a request
  in a section without a ДНЦ answered by the server) and one person holding
  both, who may do it in both; consoles that leave with a request or a
  directive on the way; texts a console must not send (unreadable, nested
  without end, names the line has not, numbers out of any range, every
  command naming nothing): the room leaves or refuses them in words and
  goes on; a recording asked of the server replays to the same state.
  Live: a server on the test route with `openrts-arm --connect` consoles
  (a ДНЦ and two ДСП; on a line of two sections a ДНЦ for each and two
  ДСП).
- **The console mode in the game** (2026-12-18). A game started as a
  dispatcher (`--mp-console`, the menu's dispatcher login) on a server
  with a line has the button «АРМ ДСП / ДНЦ: открыть окно» in its small
  window «Централизация (АРМ ДСП / ДНЦ)». It opens the same workplace as
  `openrts-arm --connect`, in one window of the game with the АРМ's
  windows docked inside it: the seat on the line, the station or the ДНЦ's
  line, the queue, the messages, the object, the selector, «Тренажёр». The
  workplace is one code for both programs (`dispatch/workplace.hpp`,
  `dispatch::Workplace`); the game gives it the connection it already has
  (`viewer/src/arm_console.cpp` over `NetSession`: messages 48–79 are
  kept for a console and handed over), so there is no second login, and
  the console joins the line when the window is first opened. The game's
  own console (the map, the players, the chat, the voice) stays as it
  was. The АРМ's keys (F1–F9, Space, Esc) act only while one of its
  windows has the keyboard; Esc goes to the game's menu unless the АРМ has
  something to drop. Its windows are docked with Shift held, so the game's
  own windows are never docked by accident. A server without a line: the
  window says so, with the server's option to start one.
- **A console's flow** (`signalling/sim/room.hpp`). The room takes about
  20 messages a second from one console, 40 at once (a join, a resync and
  a recording asked for cost ten each; the count follows the line's
  speed, as an invitation's hold beats by the line's time). A command
  over the limit is refused with its reason («слишком много команд
  подряд…», `too_many_commands`), other messages over it are left; the
  connection stays, the other consoles see nothing of it. The server's
  journal gets one line when it starts and one a few seconds later with
  the count, never a line a command.
- **Checked.** The same test: a console that sends 1000 commands in a
  tick — 40 taken, 960 refused in words, two lines in the journal, the
  console keeps its seat, both mirrors equal the server's state, another
  console's command is taken meanwhile, 15 commands a second for 10 s
  pass whole. Live: a server with the trainer's line, the game as a
  console and `openrts-arm --connect` on one line: a route set in the game
  is seen in the program and the other way, the ДНЦ's directive given in
  the game is accepted in the program.
- **Not built.** Today's console moved out of `viewer/`; voice in the
  selector; the route's own stations; the АРМ's layout in the game kept
  between starts (it is the usual one every time).

**In a browser (later).** The same АРМ built for the web (Emscripten,
WebGL 2 through the same `imgui_impl_opengl3`): a dispatcher on any
computer, a Mac, Linux or a tablet, nothing installed, the page served as
static files (openrts.dev, or the server's own). What it needs that the
desktop does not:
- **WebSocket:** a browser has no TCP or UDP; protocol v2's frames go as
  binary WebSocket messages, over TLS (`wss://`, the page being HTTPS):
  the server takes them on a port of its own, or the relay in front of it
  ends the TLS and passes them on (the VPS in front of the community's
  server);
- **voice** through the browser's audio and microphone (WebAudio,
  `getUserMedia`), after the text chat and the radio call's sound;
- **no OS windows:** another monitor is another browser window with its
  own view under the same login (the server lets one user hold several
  console sessions);
- touch for a tablet (ImGui's basic touch input).

Laid down now, while it costs little: the console's network session over a
transport interface (TCP now, WebSocket later); no Win32 calls in
`dispatch/` (files, clipboard, sound through `platform/` and `audio/`); the
UI never waits on a thread (the network on its own thread natively, the
browser's event loop on the web); settings through one store (a file
natively, the browser's local storage on the web). The web build itself is
stage 4b, after 4a stands and if dispatchers ask for it.

**Windows of the OS.** Any console window drags out of the main window into
a window of its own, a real Windows window: its own title («openRTS АРМ —
ГИД участка Сосновка — Кедровая»), its own taskbar entry, maximised or
borderless full screen on its monitor (a ДНЦ: the graph on one monitor, the
line on another, a station on a third; real АРМ ДНЦ work on two to four).
Dragged back, it docks again. Laid down in the architecture from the start,
because retrofitting it means finding every place that assumed one screen:
- **ImGui's multi-viewport** (the docking branch, `v1.91.9b-docking`,
  already built in): the GLFW side makes the OS windows; in the АРМ the
  OpenGL side draws them, ImGui's own. The game client's WebGPU side does
  not have it in that version: a console window dragged out of the game
  needs ours, each OS window in its own surface and swap chain
  (`ui/src/viewports_wgpu.cpp`), later and not needed for the АРМ.
- **Windows are instances, not singletons:** a window is a kind plus a key
  (station, district, line, time window), so two stations or two graphs
  are open at once, each in its own OS window if wanted.
- **Nothing assumes one screen:** sizes and positions from the window, not
  the display; the mouse in the window's own coordinates; a menu, dialog
  or toast opens over the window that raised it, on its monitor.
- **The layout** (which windows, docked or out, on which monitor, their
  keys) is kept per role and server; a window whose monitor is gone comes
  back into the main window.
- **Drawing only what changed:** an OS window redraws on a state change, a
  timer it shows or input, otherwise it waits; vsync per window must not
  make several windows wait on each other (presented only when drawn).
- **In the game client too:** the dispatcher with the 3D world drags the
  graph onto a second monitor; the game's exclusive full screen turns it
  off (borderless keeps it).

### Ergonomics (2026-12-13)

- **Interface scale and font size.** Two settings, «Масштаб интерфейса»
  (75–200 %) and «Размер шрифта», the default from each monitor's Windows
  scale (a 4K monitor beside a 1080p one: each window at its own). Apart
  from them, Ctrl + wheel zooms the diagram or the graph itself. For all of
  openRTS's interface, not only the consoles (today one 15 px font). How:
  ImGui 1.91 bakes its fonts at one size, so a change rebuilds the atlas
  and its texture, or openRTS moves to ImGui 1.92, whose fonts take any
  size per monitor (decided in stage 4a by a try of both). Rule for every
  window: sizes in font units, never fixed pixels; every screen checked at
  100 % and 150 % with no text past an edge (`ui/layout`'s wrap or scroll).
- **The graph, the diagram and the journal on other monitors:** "Windows of
  the OS" above; layouts ready for it: «Один монитор», «Два монитора: схема
  | ГИД и журнал», «Три монитора: участок | ГИД | станция».
- **Details hidden until asked.** A ДСП's screen by default: the diagram,
  the command bar, the queue, the journal. The "why" trees, the object
  panel's details, the history open by a «Почему?» button or a click and
  close again; every panel folds or closes (its place goes to the diagram);
  each detailed panel has «Подробности: показать / скрыть». Ids, revisions,
  ticks and the inspector only for the admin, the author or "for
  developers". A «Компактный» layout keeps only the diagram and the bar.
- **The game's mode and the professional mode: two separate things.**
  - *The rules* are the server's, the same for every dispatcher on it
    (fair play): «Игровые» (switch 1 s, the manual queue — dropped by
    rules 11, 2026-12-19 —, a responsible
    command confirmed with a reason; the default) or «Профессиональные»
    (switch 3 s, paired 6 s; a route set as really, about 40 s; responsible
    commands in two steps with the counter and, by the setting, the ДНЦ's
    permission). Open choices 1, 3 and 4 are these presets.
  - *The view* is each person's own: «Игровой вид» (hints on the diagram:
    the possible ends lit, what to click next, a refusal with «Показать
    мешающее», bigger marks, the legend always shown) or «Профессиональный
    вид» (as a real АРМ: no hints, dense, the real symbols only, commands
    from the keyboard too: «Н 3П» typed and Enter, as a ДСП's command line).
- **Large stations with dozens of tracks.** The pictures show the small
  Берёзово; Краснодар-1 has dozens of tracks, so:
  - park and throat tabs (screen 10), the whole station when it fits;
  - labels by zoom: track numbers and signal letters always, section
    names and switch numbers from a size on, never shrunk below 13 px
    (hidden instead; shown for the selected object and in its panel);
  - the layout builder places the labels so they do not overlap and counts
    any that still do (stage 1a);
  - an overview strip with the frame of what is shown, dragged to move;
  - search (Ctrl+F): a signal, track, switch, section or train by its
    name, centred and flashing;
  - a picture of Краснодар-1's console drawn before stage 4 (screen 46),
    whole and by parks, to check the density.

![46](images/signalling/46-dsp-big-station.png)
![47](images/signalling/47-dsp-views.png)

### АРМ ДСП

![01](images/signalling/01-dsp-main.png)
1. **Main screen** (01): the station's diagram; the command bar (Поездной
   маршрут, Маневровый, Отмена, Пригласительный, Стрелки, Искусственное
   размыкание, Закрыть путь, Смена направления, Автодействие); tabs for the
   station, its parks and stretches; the object panel; the queue and the
   journal below; the status bar (link and ping, role and nick, who
   controls, game time). The block signals drawn on its stretches go:
   only the approach and departure sections are shown, with each stretch
   track's cells under the diagram; the signals are micro-signals with all
   their lenses, the entries from the wrong track (НД, ЧД) among them
   (above).

![02](images/signalling/02-dsp-route-start.png)
2. **Setting a route** (02): the start signal chosen; the possible ends lit;
   the path under the cursor previewed with its switches' positions and
   speed; the hint line names the keys. An МПЦ's АРМ hints the possible
   ends with a dashed light-blue frame at each end signal (the dispatcher
   among the testers, 2026-12-14); he finds the hint unneeded and leaves it
   to the developer, so it is a view setting «Подсказывать концы маршрута»,
   on in «Игровой вид» and off in «Профессиональный вид» (the user's
   decision, 2026-12-14), drawn as on the МПЦ. As on an МПЦ (the dispatcher among
   the testers): left click the start, left click the end (the route's end
   signal: Ч onto track I ends at НI), then confirm by the right button in a
   free place or on the end signal; only the confirmation sends the
   command, Esc drops the choice. The same in both views; in
   «Профессиональный вид» Enter confirms a typed route. The hint line
   becomes «ЛКМ — начало, ЛКМ — конец, ПКМ — подтвердить; Esc — отмена»
   (screens 01–02 show the older one). Every command goes the same way
   (the dispatcher: «Любое действие требует подтверждения ПКМ»): its
   directive on the command bar by the left button (a train route is the
   bar's default and needs none, a shunting route its «Маневровый»
   directive, as the dispatcher confirmed), its object(s) by the
   left button, the right button to confirm; Esc drops it. A left click on
   the diagram's empty ground takes the choice of an object off (2026-12-25),
   not a command begun. The right
   button only confirms («Правая кнопка только для подтверждения!!!», the
   same dispatcher, 2026-12-14). An object's menu opens by the middle button
   (the wheel pressed) over a signal, a switch, a track or a stretch; an
   item there picks the directive and the object at once, still confirmed
   by the right button; the object panel has the same actions. A
   responsible command then opens a window of its own (07).

   **The messages window (протокол)**: every refusal, command, answer and
   event of the station is a line in it, «дата и время» and «сообщение»
   (the dispatcher: «Окно сообщений (протокол): дата и время. Сообщение»;
   «Отказы пишутся в окне сообщений»). Two columns, no "who": a message from
   someone else than this ДСП or the interlocking names him at its start
   («ДНЦ: …»). Nothing pops up at the signal. The filter and the search
   above it are openRTS's.

   **A route to a far signal** (2026-12-25, "Compound routes"): with
   «Набор маршрута до дальнего светофора» on for the station (the window
   «Моё место»; on a real line the server's console sets it) the ends past
   the first train signal are lit as the near ones are. A click on one
   asks the interlocking for the way; the whole of it is shown through
   every signal on it, and one ПКМ sets it. A near end works as before.

![03](images/signalling/03-dsp-route-variant.png)
3. **A variant route** (03): as on an МПЦ (the dispatcher among the
   testers, 2026-12-14): left click the start, then the variant button
   («В<n>», a small white dot by the track, its name over it), several if needed,
   then the end, the right button to confirm; the buttons pressed are
   framed, the path through them is shown beforehand ("Variant routes"
   above). The image still shows the older "through" point with the
   variants listed.

![04](images/signalling/04-dsp-route-refused.png)
4. **Refused** (04): a line in the messages window with the reasons from
   the dictionary, nothing at the signal; the signal's panel lists the
   reasons with "queue it" and "show what blocks"; the blocking objects
   outlined.

![05](images/signalling/05-dsp-signal-menu.png)
5. **A signal's menu** (05), by the middle button: route from it, shunting route, cancel,
   invitation (responsible), reopen, block, why closed, show in 3D,
   properties; unavailable items grey with the reason.

![06](images/signalling/06-dsp-section-menu.png)
6. **A section's menu** (06), by the middle button: artificial release
   (responsible), close the track, train number, why occupied, properties.
   Artificial release as on an МПЦ (the dispatcher, 2026-12-14): the
   directive ИР, the route's sections to release (left clicks), ПКМ, the
   responsible window, «Подтвердить», the counter goes up; the band's
   sections flash until the release ends. The menu's item starts the same
   with this section picked.

![07](images/signalling/07-dsp-responsible-confirm.png)
7. **A responsible command** (07): after ПКМ, a window of its own (the
   dispatcher: «Ответственная команда подтверждается в отдельном
   всплывающем окне после ввода директивы»): what will happen, the reason,
   the counter, «Подтвердить». The server checked the command at ПКМ and
   holds the confirmation; a state changed since asks to confirm again.

![08](images/signalling/08-dsp-cancel-timer.png)
8. **A cancel with the approach occupied** (08): the start signal closes,
   the route's band stays as it was until the time delay ends (the
   dispatcher: «При отмене маршрута полоса останется, светофор
   перекрывается с выдержкой времени»); the time left in the route's panel
   and the queue's card "cancelling". The delay with the approach occupied:
   3 min for a train route, 1 min for a shunting one, as today's server
   (confirmed by the dispatcher, 2026-12-14).

![09](images/signalling/09-dsp-invitation.png)
9. **Invitation** (09): red and flashing moon-white while the ДСП holds
   ПКМ (how long, no timer, no extending), when the train's head reaches
   the signal (held till then), the journal's responsible entry; let go, it goes out at once,
   as on a lost connection. The order (the dispatcher, 2026-12-14): the
   directive «ПС», the start signal, the end signal, ПКМ, the responsible
   window, «Подтвердить», then ПКМ held until the train's head passes the
   signal. After «Подтвердить» the route stands as a yellow band and the
   invitation flashes while ПКМ is held (the dispatcher); a section occupied
   by a faulty circuit stays red in the band.

![10](images/signalling/10-dsp-park-view.png)
10. **A park** (10): one park open, the others collapsed into stubs naming
    their controllers.

![11](images/signalling/11-dsp-handover.png)
11. **Two controllers, a handover** (11): the other district dimmed with its
    controller; handing a throat over; the shared switch's owner.

![12](images/signalling/12-dsp-offline.png)
12. **No link** (12): the last known state greyed in "no data", commands
    disabled, reconnecting.

**The bells** (built 2026-12-18; testers: «the АРМ is silent»). The
program rings five bells (`dispatch/sounds.hpp`: when each rings and
what it sounds like; `arm/src/sound.cpp`: the device, through
`openrts_audio`, which is miniaudio and nothing of the renderer):

- *the approach bell* of the ДСП's own station: one burst of a second
  and a half for each train, at the moment it comes onto the approach
  to an entry signal (a train of the signal's direction). It does not
  ring on while the train is there (testers, 2026-12-18): the «Звонок
  приближения» lamp of the console stays lit for that. A second train
  on the same section has its own bell; a train already there when the
  console sits has none. A ДНЦ's console and another station's ДСП
  hear none. An electric bell with a hammer;
- *the bell at the signal in front* (2026-12-26, asked by the testers on
  2026-12-09): that train has passed the signal in front of the entry signal
  and is on the section right before it. Another sound: three short, lower
  rings, once for a train too. An approach of one section has this one
  alone;
- *a neighbour's call* on the selector: while the call rings and is not
  answered. A telephone's two gongs, a second of ringing and a pause;
- *the ДНЦ's call* of one station: the same while it rings. The
  selector's tone call, two tones twice;
- *the ДНЦ's circular* (his call of every ДСП at once): three rising
  tones, each longer than a call's, while it rings. The console is told
  that the call is the circular (`VoiceChannel::circular`).

All of them are synthesized by the program: there are no recordings in
them. «Вид» has «Звук: включён / выключен» (the state is in the line
itself) and «Громкость звонков: N %» under it; the setting is kept in
the user's folder (`arm/sound.txt`). A paused trainer is silent.
Without a sound device the console works silently and the menu says
so; `--no-sound` switches the sound off for a run, and a capture opens
no device. The test `openrts.signalling_sound` holds when each bell
rings, the bells' samples (a loop that begins and ends in silence), and
the player's mix without a device.

**The selector's voice** (built 2026-12-18; the dispatcher among the
testers: «туда же и селекторная связь»). On a server that carries
voice the words on the selector go by the game's own voice path, not a
new one: the microphone, Opus at 48 kHz in 20 ms frames
(`audio/voice.hpp`), the package `openrts_voice` (`0x45DE`, net.md) by
UDP when the connection has it (a console's since 2026-12-27; lost frames
brought back and the reserve on a poor link: net.md, "Voice at a poor
link"), a leveller at the listener.

- *Who hears whom* is the selector's model's to say, not the radio's:
  `LocalSession::listeners()` (the button held in the ДНЦ's channel:
  everybody else in that channel; held on a neighbour's line that is
  up: the person at its other end; no button, a call that only rings,
  a ДСП outside the channel: nobody). A console marks its frames as the
  selector's (`VoiceFrame::selector`, bit 4 of the flags); the server
  (`GameServer::relay_selector_voice`) asks the consoles' room
  (`Room::hears`) and relays the frame to those consoles alone: no
  radio zone, no distance, no player ever. A talk's last words (the
  console sends on for 0.2 s after the button) reach those who heard
  it, for half a second. A console's talk on the radio is as before.
- *The console* (`arm/src/sound.cpp`, `DeviceSound`): the microphone
  opens at the first talk and is read only while a talk button is held;
  the others' talks play through the bells' mixer, at most five at
  once. While one's own button is held the others are not heard (a
  selector's loudspeaker is off under the pedal; no howl from one's own
  speakers either). A talk whose frames stop plays out in half a second
  and ends by itself in two (2026-12-27: a stalled link's talk goes on).
- *«Вид»*, beside the sound's lines: «Громкость голосов селектора: N %»
  (0 to 200), «Микрофон: …» with the microphones found and «тот, что
  выбран в системе», «Громкость микрофона: N %» (0 to 300), «Найти
  микрофоны заново». Kept in `arm/sound.txt`.
- *Without a microphone* the console hears and cannot speak, and says
  so in three places: the menu's line, the selector's title («голос:
  слушать можно, говорить нельзя») with a banner, and the talk buttons
  themselves («Говорить в канал: нет микрофона», disabled). With a
  microphone the window shows its level while the button is held.
- *Where no voice is carried*: the server's voice is off (`--no-voice`,
  `voice off`): calls only, as before, and the window says so; the
  trainer: the other side is a bot; the console in the game's window:
  it has no sound of its own yet, its selector says «на этом пульте
  голоса нет» (the game's chat window does not play the selector's
  frames as radio). The selector is not recorded by the server's voice
  recorder (its users are not told of a recording); the server's log
  has one line for a talk, without its words.
- *Checked*: `openrts.signalling_net` (who hears whom through calls,
  the channel, leaving it; the circular's mark), `openrts.server` (the
  relay: only the named consoles, the tail after the button, nothing
  without a room, nothing from a player, the radio untouched),
  `openrts.signalling_sound` (a talk from one console's microphone to
  another's mixer without devices; silence under one's own button; a
  talk's end), `openrts.net` (the frame's bit); and a run of a server
  with three consoles of openrts-arm, a tone in place of the microphone
  (`sim.voice:tone:on`, `sim.voice:talk:<station>|dnc`,
  `sim.voice:release:…` in a script).

### The route queue

![13](images/signalling/13-queue-panel.png)
13. **The queue** (13): cards in every state (setting, waiting and why,
    set, cancelling, refused, held), who asked (ДСП, ДНЦ, automation, plan),
    priority, hold, cancel; filters. The queue is openRTS's own: the
    dispatcher's МПЦ has none («У меня накопления нет», 2026-12-14); it
    comes with the «Игровые» rules (open choice 13). Since rules 11
    (2026-12-19) a console's route is never queued: the list shows the
    routes that are set and the ones the server, the automation and auto
    working wait with, and who put each there. A compound route is one row,
    «Н → 3П через НМ1», until a train or a cancel makes its pieces differ.

![14](images/signalling/14-queue-why.png)
14. **Why it waits** (14): the route's conditions as a tree with ✓/✗ and
    the estimate.

![15](images/signalling/15-queue-schedule.png)
15. **The trains given to the automation** (15): with the server's
    «разрешена», the cards of the trains the ДСП gave it, their times,
    «Поднять», «Забрать у автоматики» (CIS profile).

### Switches

![16](images/signalling/16-switch-menu.png)
16. **A switch's menu** (16): throw to + / −, block, auxiliary throw
    (responsible), local control, show in 3D, why it does not throw.

![17](images/signalling/17-switch-states.png)
17. **A switch's states** (17): plus, minus, moving (a gap on both
    branches and nothing else; the normal position's stroke stays), lost control, locked by a route, blocked, occupied,
    local control, run through; a legend: a short name and the one sign
    that tells each, no paragraphs (the dispatcher, 2026-12-14: «просто
    стрелка прямо»). A guide to the console comes when it is in the game.
    The mock-ups keep their explanations; the console in the game shows
    the main information only, its legend and explanations in a window of
    their own (Help › Legend), not on the console's screen (the same
    dispatcher, 2026-12-14).

![18](images/signalling/18-switch-table.png)
18. **The station's switches** (18): a table, a filter for the troubled,
    group commands.

![19](images/signalling/19-switch-aux.png)
19. **Auxiliary throw** (19): under an occupied section; responsible.

### АРМ ДНЦ

![20](images/signalling/20-dnc-line.png)
20. **The line** (20): stations as boxes with their control (ДЦ, a ДСП
    on autonomous control, empty: nobody by default) and mode, stretches
    with block sections and direction, trains with delays, alarms.

![21](images/signalling/21-dnc-station-open.png)
21. **A station opened** (21): the diagram under central control:
    «Передать ДСП…», «Местное управление…», auto working on the main
    track; the ДНЦ sets the routes, no automation at a station under ДЦ.

![22](images/signalling/22-dnc-direction.png)
22. **Changing a stretch's direction** (22): its conditions, the neighbour's
    consent, normal or auxiliary (the auxiliary one only with block faults,
    not built until then).

![23](images/signalling/23-dnc-control-request.png)
23. **A control request** (23): a ДСП asks for a station, empty or under
    ДЦ: it goes to him, on autonomous control, only by the ДНЦ's directive,
    and back to ДЦ the same way; a ДСП never takes a station himself (the
    dispatcher among the testers, 2026-12-15: «Передача ДСП и прием только
    с соответствующей директивы ДНЦ. Сам не может»). In life the ДСП asks
    by telephone or radio; in the game, as the same dispatcher proposed
    (2026-12-15: «Давай сделаем кнопку», «Давай сделаем так»): the ДСП's
    АРМ has a «Запрос управления» button, the request shows on the ДНЦ's
    screen, the ДНЦ gives the directive, and the station passes only when
    the ДСП presses «Принять» on his АРМ (sheet 23: the ДНЦ's «Дать
    директиву», «Отказать…», «Позже», and what the ДСП then sees: the
    directive with «Принять» and «Отказаться…»; until he accepts, the
    station stays empty). With no ДНЦ on the server the
    server grants the request itself, in the journal **(default)**. With
    «только пустые станции» the automation leaves the station.

![24](images/signalling/24-dnc-order.png)
24. **An order to a driver** (24): template, text, sent, delivered, accepted.

**The selector** (sheets 52, 53). The dispatcher among the testers
(2026-12-18): «в пульте ДСП/ДНЦ должна быть предусмотрена селекторная
связь с соседними ДСП и с ДНЦ. Выглядеть должно как отдельное окно. У ДНЦ
должны быть все его станции с ДСП». A window «Селектор» of its own, in
both consoles, draggable out like any:
- the ДСП's: a line to each neighbouring station by its stretches (its
  ДСП by name, or «ДЦ — ДНЦ», or «пустая: никто») with a call button,
  and the ДНЦ's channel with «В канал ДНЦ» / «Выйти из канала»;
- the ДНЦ's: every station of his section, each with who holds it (the
  ДСП, ДЦ, empty) and whether its ДСП is in the channel, a call button
  per line, «Циркуляр» calling all of them, and one talk button into his
  channel.

How a talk goes, the dispatcher's answers (2026-12-18): «ДСП вызывает, у
соседа звонок. Говорить можно только когда ответит. ДНЦ может говорить как
с отдельной станцией, так и со всеми. ДСП подключается к каналу ДНЦ
нажатием кнопки и попадает в канал связи ДНЦ. Говорить только при нажатой
кнопке. Если подключились к каналу, то могут просто слушать.» So:
- a ДСП's call to a neighbour rings there (a sound and the line
  flashing), and the two talk only after he answers; until either hangs
  up the line is theirs alone;
- the ДНЦ's channel is one line: a ДСП joins it with a button
  («В канал ДНЦ») and from then hears everything said on it, the ДНЦ's
  words to all and the other stations' answers; he leaves with the same
  button; the ДНЦ's window shows who is in the channel;
- the ДНЦ has one talk button and always speaks into his one channel,
  heard by every ДСП in it (the dispatcher: «Разговор слышно тем ДСП, кто
  подключен к каналу ДНЦ»; «У ДНЦ для разговора только одна кнопка. Он
  говорит в один свой канал. Кнопки вызова ДСП отдельно для каждой
  станции»); a call button per station rings at its ДСП, and «Циркуляр»
  rings at every ДСП of the section at once («Добавьте кнопку «циркуляр» —
  это вызвать всех ДСП»); answering does not put a ДСП in the channel, he
  presses «В канал ДНЦ» himself («Должен нажать»); a talk between two
  neighbours is theirs alone;
- every talk is push to talk, the button held, as the radio call;
- the journal has who called whom, who joined and left the channel, when
  and for how long (the words are not recorded).

![52](images/signalling/52-dsp-selector.png)
52. **The ДСП's selector** (52): in the ДНЦ's channel (who is in it, who
    speaks, «Говорить в канал — держите», «Выйти из канала»); the
    neighbours by the stretches with who holds each, Липовая calling
    («Ответить», «Сбросить»); the selector's journal.

![53](images/signalling/53-dnc-selector.png)
53. **The ДНЦ's selector** (53): his channel (2 of 3 ДСП in it, who is
    not), his one button «Говорить в канал — держите» and «Циркуляр —
    вызвать всех ДСП»; every station of the
    section with who holds it and whether he is in the channel, a call to
    Кедровая ringing («Отменить вызов»); the journal. It rides on today's voice (`openrts_voice`, Opus, the server
relays) as a channel of its own, not the train radio ("The selector's
voice" above, built 2026-12-18); with the server's voice off the window
says so and the calls only ring. The window came with stage 4a. In the
АРМ's simulator a call to a bot's station gets a line «тренажёр:
собеседник — бот».

**The selector's wishes** (testers, 2026-12-18; later, not planned
yet): sounds as on a real selector — the tone signals of a circular and a
sound before a station's call, cut from testers' own recordings (they go
into the game only with their consent, and only as files they send;
until then the calls and the circular are synthesized tones); and a
telephone model in the console's free space on the right, its handset
lifted to answer and to call.

**Forms** (no sheet yet, later). The same dispatcher (2026-12-18):
«предусмотреть в дальнейшем отдельную вкладку либо окно с бланками
документов. Учесть возможность их заполнения ДСП/ДНЦ и необходимость их
прямой передачи машинисту всплывающим окном». The testers named the forms
ДУ-46, ДУ-52, ДУ-54, ДУ-55, ДУ-56 and the ДУ-58 book; the dispatcher has
them all and offered to send them. First, his answer (2026-12-18): «Нужнее
бланк предупреждения формы ДУ-61 и путевая записка формы ДУ-50.
Достаточно прочитать и подтвердить кнопкой о восприятии.» So ДУ-61 and
ДУ-50 come first, and the driver only reads a form and confirms it with
one button; he fills nothing back. A tab «Бланки» in both consoles: pick a
form, fill its fields (the station, the train, the track or signal, the
time, the reason; the form's number from the journal; the ДСП's or ДНЦ's
name as the signature), the required ones checked before it goes; sent to
a train, it opens at its driver as a pop-up in the cab, the form as on
paper, until he presses its one button that he has read it; the console
sees sent, delivered, confirmed, as the orders of sheet 24, and the journal keeps the whole form.
A form is a document of its own (RmlUi's RML and RCSS, the user's choice
for windows from the server, 2026-12-05; RmlUi draws with OpenGL 3 too, so
it fits the АРМ), its fields as data, so the set grows without code. Which
forms after these two and who issues each: the dispatcher's answers
decide; nothing is drawn before his photos of ДУ-61 and ДУ-50 come.

### ГИД, the train graph

![25](images/signalling/25-gid-main.png)
25. **The graph** (25): plan thin, actual thick, forecast dashed, now; a
    station opened into its tracks; the selected train on every view. The
    plan colourless, the actual (and its forecast) coloured by the train:
    passenger and suburban red, freight by its kind (transit, сборный,
    вывозной, участковый), the dispatcher among the testers 2026-12-13;
    each kind's colour and stroke by the numbering table's sections, which
    he gave 2026-12-15 ("Train numbers" below; sheets 25-29 drawn by it
    the same day: 24xx through freight light blue, 68xx suburban red, 3402
    a pick-up light blue dashed, 4401 a light engine blue dashed). The forecast dashed, in the train's colour (the
    dispatcher: «Прогноз пунктиром, а цвет в соответствии с типом
    поезда»).

    The marks on it, as the dispatcher among the testers described a real
    ГИД (2026-12-15, with a photo of its screen):
    - a stop is a horizontal piece of the line along its track in the
      opened station; no track number by it (the station's opened grid
      shows the track);
    - no minutes late or early on the line: they are in the train's card
      (29) and the timetable's card only;
    - the time grid is ticks on each station's axis (the dispatcher:
      «Линии должны быть не сплошными, а засечками на осях станций»): a
      dot each minute, a short tick each 5 minutes, a long one each half
      hour; only the hours are solid lines through the graph, numbered on
      top (his second photo);
    - a train's number is written along its line, turned to its slant,
      not on a level label (the dispatcher: «Номера поездов должны быть
      параллельно их ниткам»);
    - a possession («окно») on a line between stations is a dashed
      parallelogram over its time, its sides slanting left for the odd
      track, right for the even one (his words, «угол влево» and «угол
      вправо»), that is «\» for the odd track and «/» for the even one,
      as he checked on sheet 25 (2026-12-15); in an opened station a
      rectangle over the track or the tracks of the works, on a folded one
      a horizontal bar along its axis, yellow and white as on the photo
      (the dispatcher, 2026-12-16: «Обозначение окна на раскрытой станции
      должно быть прямоугольником по тому пути или нескольким путям, где
      производятся работы. На нераскрытых — как у тебя»); sheet 25 has
      both: Берёзово's track 6, its tracks 3 and 5 together, a track of the
      folded Сосновка;
    - the photo's track labels by the possessions and small triangles at
      the stations are not drawn: the dispatcher, «Метки и треугольники
      нам с тобой не нужны»;
    - the graph moves up and down and left and right (the dispatcher,
      2026-12-16: «Участок должен двигаться вверх/вниз и влево/вправо»):
      the wheel scrolls the stations, Shift+wheel the time, Ctrl+wheel
      changes the height; scroll bars on the right (where on the section)
      and under the graph (where in the day); the time ruler and «сейчас»
      stay on top (sheets 25 and 51);
    - a whole section fits by height: «Высота: все станции по окну» is the
      default and keeps 15 stations, opened ones included, on one screen at
      1920×1080 without scrolling (the dispatcher, 2026-12-16: «если у
      диспетчера будет 15 станций, они должны помещаться»; sheet 50); a
      folded station takes one line with its name and who sets its routes
      beside it;
    - the rule for many stations (testers, 2026-12-20, Uspensk's 27
      stations: «сжат лист, справа блок-участки слились в кашу»): two
      stations' lines are never nearer than 18 px (a line of the names'
      font with a little room), at every height. A section that needs more
      than the window at that gap is not squeezed: it scrolls at «по окну»
      too (the wheel and the bar on the right), and above the names the
      graph says how much is seen, «Видно станций: 21 из 27; прокрутка
      колесом»;
    - the line's mini-diagram is a window of its own, «Мини-схема
      участка» (the dispatcher among the testers, 2026-12-27; "Windows that
      close" below). At the graph's right, its place of the layout, it
      stands on the graph's own rows: each station's plate on its line, scrolled with it, in
      every height mode (the wheel over it scrolls the graph). Between two
      plates a stretch's block sections are drawn as the room allows: each
      section with its joints and the directions' arrows; with less room
      the two tracks with the number of sections between them; with less
      still the tracks alone; else nothing. The header over the plates
      names the tracks (II up, I down) and says when sections are drawn
      simpler or hidden («Где мало места, блок-участки скрыты»; ×2 and up
      shows them). A train on a stretch with no room for its badge has it
      beyond the plates, with a leader to its track; badges never lie on
      one another or on a plate. A name too long for its plate is cut with
      «…»; a click on the plate puts the station in the «Объект» panel:
      its name in full, its km, who sets its routes, the block sections to
      its neighbours (`graph.select:station:<name>`). Checks:
      `tests/dispatch_graph_layout_test.cpp`.

    **The graph's marks** (built 2026-12-18; `signalling::GraphMark` in
    `session.hpp`, `signalling/sim/graph_watch.cpp`, the windows in
    `dispatch/src/line_desk.cpp`). Three kinds:
    - **a dispatcher's words.** «Правка мышью» in the tools' row switches
      the mouse to it: a click on the graph (a station's line, a place of
      a stretch, a train's thread) asks for the words in a small window,
      which says the point in words («08:14 · Берёзово — Липовая · поезд
      2402»); beside the pointer the same words follow the mouse. The mark
      is a pin at the point with the words in a box. A ДСП and a ДНЦ both
      put them. The server keeps the mark and every console of the line
      shows it, also one that comes later; a click on it opens its card:
      the words, who wrote it («ДСП Берёзово (Иванов)», «ДНЦ», «вы») and
      when, and «Снять пометку» for its author and for a ДНЦ (the server
      checks the same: another ДСП is refused with a line in his
      messages). 200 characters of words, one line; 500 text marks on a line
      at most;
    - **a train held before a closed entry signal**, written by itself: a
      train stands in the section before an entry signal that shows red,
      for ten seconds. A red bar over its thread runs from the moment it
      stopped until the signal opens or the train's head is past that
      section («у Н · 5 мин»; while it waits the bar runs to «сейчас»; a
      train that pulls up to the signal and stands again waits on, it is
      one mark). No one asks for it and
      only a ДНЦ takes it off;
    - **a running time over its norm**, written by itself: the time
      between a train's events at two neighbouring stations (passing or
      departure there, passing or arrival here) against the stretch's norm
      for the train's kind and way; from a whole minute over it an amber
      «+3 мин» stands at the arrival, and its card says «перегон Берёзово
      — Липовая: 11 мин при норме 8 мин». The norms are the line's data,
      `running` of a stretch in the line's file (`sim::Line::running`):
      `running: {passenger: 300, freight: [420, 450], suburban: {run: 330,
      start: 60, stop: 30}}`, seconds from one station's axis to the
      next, both ways or the odd and the even one, with the time added for
      starting from a stop and for stopping. **Where the line gives no
      norm for the kind there is no such mark**: nothing is made up. The
      trainer's line has its own (what its trains take at their speeds
      with nothing in their way, rounded up to a minute); a real route's
      line has none yet, so only the first two kinds are written there. A
      train's planned thread as the norm's source waits for the plan on
      the graph.
    The marks are no part of the interlocking's state: a recording
    replays without them and the two written by themselves appear again
    as it runs; the dispatchers' words are not in a recording nor in a
    snapshot (they live as long as the server's line does). The legend
    has the three signs.

    **Possessions («окна») and warnings** (built 2026-12-25; the same
    `GraphMark`, kinds `possession` and `warning`; who may and what is
    refused: `signalling/graph_marks.hpp`; the form, the list and the
    cards: `dispatch/src/graph_forms.cpp`). A ДНЦ puts them for his part
    of the line, the ДСП see them:
    - **a possession** is on a track of a stretch or on a station's tracks
      (one, several, none named: the whole station), from a time to a
      time, with his words. It is drawn as the dispatcher among the
      testers settled it (sheet 25, above): a dashed parallelogram on a
      stretch, «\» for the odd track and «/» for the even one (the
      parity is its name's, I, III and II, IV; of another name, the way it
      runs), a rectangle over the works' tracks of an opened station
      (tracks side by side under one), a bar along a folded one's axis;
    - **a warning** of a speed restriction («предупреждение») is on the
      same places: from a kilometre and picket to another, the speed, from
      a time to a time or until it is ended («до отмены»), the reason. On
      the graph it is a blue line at its place, from the time it begins to
      the time it ends (a dispatcher among the testers, 2026-12-25), with
      a pale band over its kilometres where they are taller than the line
      and a plate of its track and speed («I · 40») where it begins on the
      screen; on a station, along the axis or over the tracks it names.
      The kilometres are the
      line's own, counted along it from its first station, as the
      station's plate says them: not a route's kilometre posts;
    - **putting one.** «„Окна“, предупреждения» in the tools' row opens
      their list, those that go on and are to come first, each with its
      state («идёт, ещё 25 мин»); there a ДНЦ has «Новое „окно“…» and
      «Новое предупреждение…», and «Закончить» and «Снять» in each row.
      With «Правка мышью» on a click on the graph offers them at that
      point beside the words of a mark: the form opens with the place, the
      track and the time filled in. The form takes a time as it is typed
      («12:40», «1240»), the nearest such moment to «сейчас», an end past
      midnight as the next day's; it says what is missing and puts nothing
      the server would refuse. Two tracks of a stretch ticked are two marks;
    - **the card** (a click on it): the place, the time and the state, the
      words, who put it and when. A ДНЦ ends one that goes on
      («Закончить сейчас»: it ends at this moment, the card keeps the end
      it had) or takes it off the graph;
    - **a train's card** says the warnings on its way: those of the
      stretch it is on that its tail has not passed, then those of the
      stations and of the tracks that run its way now, as far as its
      plan goes. The nearest is a line over the card's buttons, all of them
      open by the button «Предупреждения: N»; in the «Объект» panel each has a
      row. Nothing is sent to the driver in the game (messages 41 and 42
      are their own stage);
    - **who may**: a ДНЦ at a station of his sections and on a stretch one
      end of which is his (as his consents on a stretch); the same ДНЦ
      ends them and takes them off. A ДСП's ask is refused with a line in
      his messages. Each goes into the journal of every console: put,
      ended, taken off, by whom;
    - **they are the graph's alone**: a possession closes no track for
      routes and a warning changes nothing in the interlocking; no
      recording and no snapshot has them, a recording replays the same.

    **A train's marks by hand** (built 2026-12-25; kind `hand`). Where the
    automaton did not mark a train's arrival, departure or passing at a
    station (a train the trackers lost, one that stood there before the
    server began), the station's ДСП or the ДНЦ marks it: «Отметка
    поезда…» in the tools' row, or a click with «Правка мышью» on. The
    form asks for the train, what it was, the station, the track (it may
    be left out) and the time, not later than «сейчас». The server refuses
    where the automatic mark of the same visit is there already, an
    arrival after the departure, a shunting unit, another's station. The
    train's thread goes through the mark, a ring stands on it (a train
    lost on a stretch goes on from there to the mark); its card
    says who put it and when. In the train's card the last operation's
    source is «автомат» or «вручную (ДСП станции Берёзово (Иванов), 12:44)»; its
    schedule has it among the notes: who and when. **Put again, the last one stands**
    («Изменить…» in its card), both edits are in the journal with who made
    them. When the automatic mark of that visit comes after all, it takes
    the place of the one by hand and the journal says so. Nothing in the
    interlocking knows of these marks: a recording has none of them.

    **Late consoles.** The server keeps what the trains did (up to 60 000
    events) and the marks that stand: a console that takes its seat later,
    or again after a break, gets them and draws the same graph as the
    others.

    **A train's card** (testers, 2026-12-18: «why does the ГИД show
    nothing of a train under the pointer — its length, its weight»). The
    pointer over a thread or over a train's number shows the train's card
    beside it; a click chooses the train, and the same card is in the
    «Объект» panel, where it stays (`dispatch::train_card`,
    `dispatch/src/train_card.cpp`: one card for both places). Its rows:
    the kind and the direction, the length in metres and in conventional
    cars (14 m each, rounded up), the mass in tonnes, the vehicles (and
    how many of them are locomotives), the axles, the leading
    locomotive's name as its file writes it, who drives (a player's name,
    the server, nobody, the trainer), what it does now, and where it is
    (neither its speed nor the stretch's track: a dispatcher does not look
    for them in the card). A row is there only when its value is known: a
    trainer's train has a length and no mass, axles or locomotive (the
    scenario gives none), and nothing is made up for it; a train's delay
    against its plan is in the «Расписание» block below. A thread of a train that has left the line says only what it
    was. The figures of a real line's trains are the game's own: the
    server puts the length, the mass, the vehicles, the axles (counted as
    the brakes count them) and the locomotive after the nine values of
    each row of message 74; the trainer puts `length` into each train of
    message 62. A console of an earlier build reads the values it knows
    and leaves the rest; a new console on an earlier server shows the
    card without those rows. A script: `graph.select:train:<number>`,
    `graph.hover:<number>` (the card as if the pointer were on the
    thread, for a capture).

    **The card's window** (testers 2026-12-22, after a photo of a real
    ГИД's card: «по ЛКМ открывается карточка», none under the pointer).
    A click on a thread or its number opens the train's card in a window
    of its own (`dispatch::train_sheet`, `GraphDesk::draw_sheet`); the
    pointer over a thread only shows the hand, a script's pointer
    (`graph.hover`) still shows the small card. Its head, as the real
    one's: the number, the stations of formation and destination (in place
    of the signs and the index: the dispatcher among the testers,
    2026-12-27), as the train's timetable has them; the latest operation
    with its station, time and track, in red, shortened as there: П
    (arrival), О (departure), С (passing), СФ and РФ (formed, broken up)
    where the train came onto the line at its station of formation or left
    it at its destination; the
    normative graph's time of it and the deviation, the source (the
    plan's first station → where the train is → the plan's last), in
    green; the mass, the length in conventional cars, the cars without
    locomotives, the length in metres, its state, the passenger cars, the
    axles, tonnes per axle (the mass is with the cargo; the state is
    «гружёный», «порожний» or «гружёных N, порожних M» by each car's cargo,
    with «неизвестно K» of those not known; a passenger train and the trainer
    have «—»);
    the locomotive, the vehicles with traction, the driver (the speed and
    the stretch's track were taken out: the dispatcher needs neither
    there). Below it are buttons, each of which opens its part
    in a window of its own (the dispatcher among the testers 2026-12-25:
    not tabs scrolled in the card): «Расписание» (the block below),
    «Локомотив», «Назначение вагонов», «Натурный лист», «Груз». A window is
    as large as what it holds; where the screen has no room for that, its
    table scrolls, sideways too, under its titles (`SheetTable`,
    `dispatch/src/sheet_table.cpp`), and nothing is cut. It stays with the
    train it was opened for when the card goes on to another, whose button
    turns it to that train. The title's strip and the border of
    these windows, of the graph's forms and of the console's dialogs have
    colours of their own, brighter in the one with the focus
    (`begin_floating`).
    What the server does not tell is «—»: the park, and everything below
    that the game does not know. A script: `graph.card:<number>`, then
    `graph.page:<schedule, warnings, locomotive, destinations, consist or
    cargo>`; for a real train's `graph.paper.mark:<from>-<to>`,
    `graph.paper.<destination, consignee, oversize, dangerous, note or
    cargo>:<words>` (a cargo's code too), `graph.paper.find:<words>` (a
    cargo typed and not yet written), `graph.paper.ends:<from>|<to>`,
    `graph.paper.depot:<words>`.

    **The cars' windows** (2026-12-27; what they hold and in what order is
    the same dispatcher's; `dispatch/src/train_papers.cpp`,
    `signalling/train_papers.hpp`, on the server `TrainSheets`,
    `server/train_sheets.hpp`). They are a real route's: the server is
    asked (message 79) while such a window is open, every 3 s. A trainer's
    trains have no cars, a server of an older level does not tell them,
    and the windows say so.
    - «Натурный лист»: a row a car from the head: its number in the train,
      «Номер вагона», «Род вагона», «Вес груза, т», «Тара, т», «Станция
      назначения», «Код», «Груз», «Получатель», «Негабаритность», «Опасный
      груз», «Примечание»; a locomotive has no number in the train and is named in
      the number's place. The number is the eight figures in the car's
      file or name, where there are any. The kind: a vehicle's own type,
      then for a freight car the word in its file (hopper, gondola,
      boxcar, tanker, flatcar, dumpcar, isothermic, mail), its model
      (`13-401`) or its number's first figure. The tare and the load come
      from the pair of files, empty and loaded, or from what the industries
      loaded; a freight car without either has «—», not a guess. The
      destination is the place its cargo is worked at (`cargo.md`,
      «Destinations»), and the note says for what and on which tracks. A
      cargo is dangerous by itself only where its name leaves no doubt
      (oil, its products, gas, spirit, methanol, ammonia). «Код» is the
      cargo's code in the ЕТСНГ classifier (`cargo.md`, "The ЕТСНГ codes"),
      beside the game's name of it.
    - What the game does not know a ДСП or a ДНЦ writes: the cars are
      marked by clicks (Ctrl and Shift as in any list), a column is chosen,
      the words are typed (a station also from the list) and «Записать»
      puts them to all the marked ones, over the game's; empty words are
      taken off, and the game's are back. A cargo the game knows ("Coal",
      "Gravel") is not words on the loaded cars it suits: it becomes their
      cargo for everybody (`cargo.md`, "The loaded file's own cargo"); "not
      named" takes it off. For «Груз» the beginning of a code or words of a
      name are typed, and under them is the list of the classifier's cargoes
      with their groups, the likeliest first: a click writes the code to the
      marked cars, and the name is the classifier's. A code of a kind the
      game has is that kind for the cars that take it. A whole code typed is
      written as one (without the zero before it too), any other words are
      the dispatcher's own and have no code. The train's stations of
      formation and destination are written above the table. What is
      written is the server's, all the consoles see it, it goes with the
      car into another train, and it lasts as long as the session, as the
      graph's marks do; a car away from the track for 10 minutes loses it.
      The journal has a line of each.
    - Over the network a cargo's code goes beside the words, the sixteenth
      thing of a car's row and `code` in what is written, and the console
      takes the name (up to 150 characters) from the classifier in itself;
      the words are the name's first 60 characters. Programs of 0.80.1 and
      older read and write the words as they did, with no code, so the
      console's level is the same (8). A code typed there as words is one to
      a newer server.
    - «Назначение вагонов» and «Груз» add the same cars up: by station, by
      cargo (the empty ones apart), how many, the cargo's weight and the
      weight with the tare. The cargoes stand by the classifier's groups,
      each with its sum, under their codes; those of no code are the group
      «без кода», a car with cargoes of two groups is under «прочие».
      Locomotives are not counted. Where some of the
      weights are not known the sum says «более».
    - «Локомотив»: the vehicles with traction, the driver;
      then each locomotive with its home depot (written there) and what it
      has run in the session; then its runs, the latest first: the train,
      from where, when it set out, to where, when it came, km (the last
      station it has come to; «—» while it has come to none). A run is one
      train under one number. The server has seen it all itself, by its
      track and by the graph's events; nothing is kept past the session,
      because a locomotive has no lasting name between two sessions, and a
      run under 100 m is not shown.
    Checks: `tests/train_sheets_test.cpp`, `tests/etsng_test.cpp`,
    `tests/dispatch_graph_layout_test.cpp`, `test_papers` in
    `tests/signalling_net_test.cpp`, `tests/signalling_server_test.cpp`
    (on the installation's Kuban).

    **The card's «Расписание» block** (2026-12-19; the columns are the
    dispatchers' among the testers, in their order and under their
    titles; `signalling/schedule.hpp`, `schedule_rows`;
    `dispatch::train_schedule`, `draw_train_schedule`). Under the card's
    rows, beside the pointer and in the «Объект» panel alike, a table
    with a row for each station the train was at or is planned at, and
    nine columns: «Станция»; «Путь и парк» (the track's number; the
    lines have no parks yet, so there is none to write); «Время
    прибытия»; «Отклонение от расписания по прибытию»; «Время
    отправления или проследование сходу» (a passing without a stop is
    the time with «сходу»); «Отклонение от расписания по отправлению
    или проследованию»; «Нормативный график — прибытие»; «Нормативный
    график — отправление»; «Примечание». The times that were are the
    train graph's events (arrived, departed, passed at a station), to
    the minute. A deviation is in whole minutes with its sign, «+» late
    and «−» early: the difference of the two times' minutes as the table
    shows them. A train that stopped where its plan has a passing (before
    a closed exit signal) has one row, an arrival, and that arrival is
    held against the planned passing. The notes are the graph's marks of
    that train at that station: the stand before its closed entry
    signal, the stretch's running time over the norm at the arrival, a
    dispatcher's text mark put at the station. The table is wide: its
    titles wrap inside their columns, and where its place is narrower
    than the nine columns (the «Объект» panel) it scrolls sideways;
    beside the pointer it takes the window's width at most. A shunting
    unit has no such block.
    The normative graph is where the line has one. A trainer's line: it
    is computed for each train of the scenario or of the «Тренажёр»
    window (`sim::planned_times`) from the moment the train appears, the
    line's running times of its kind (`running` in the line's file, with
    their additions for a start and a stop) and its stops' times; from
    the line's end to its first station the train is taken to run as the
    simulator's trains do. It ends where a stretch has no running time
    for the kind. The simulator keeps the plans it was given
    (`Simulator::plans`, no part of its state); a console of a trainer
    on a server takes them from the scenario of the line's file. A real
    route has no timetable for its trains yet, so the two columns and
    the deviations are empty there, and the rows are the stations the
    train has been at: a timetable of the server's own trains is the
    next thing to send (a train's rows of message 74 have no room for
    it). Checks: `test_schedule` in `tests/signalling_graph_test.cpp`.

![50](images/signalling/50-gid-15-stations.png)
50. **A section of 15 stations** (50): all 15 by the window's height,
    Липовая and Дубки opened into their tracks, 10:00–14:00; the time
    scroll bar under the graph.

![51](images/signalling/51-gid-scroll.png)
51. **Scrolling the section** (51): the height ×2, Рябиновая to Вязовка
    shown, the bar on the right says where on the section; the time ruler
    and «сейчас» stay in place.

![26](images/signalling/26-gid-edit-order.png)
26. **Changing the order** (26): one train's line dragged before another's;
    the effect shown before "apply".

![27](images/signalling/27-gid-edit-track.png)
27. **Changing the receiving track** (27): a stop dragged to another track.

![28](images/signalling/28-gid-conflict.png)
28. **A forecast conflict** (28): the alarm on the lines, two proposals,
    accept or reject.

![29](images/signalling/29-gid-train-card.png)
29. **A train's card** (29): plan and actual by station, consist, driver,
    route, actions, each actual mark's source («автомат» / «вручную»). A
    single click on a train's line opens it and selects the train (the
    dispatcher among the testers: «Клик должен быть одинарным»); a drag
    edits (26, 27). Its fields follow a real ГИД's train card the
    dispatcher sent (2026-12-13), the fields and not the look: the last
    operation with its one-letter code beside the name (П arrival, О
    departure, С passing, as there; the dispatcher), its time, track and
    park, and its source (СЦБ, that is
    automatic, or by hand) with the stations it was read between; the norm
    graph's time and the deviation (+0:02); the mass, the length in
    conventional wagons with and without the locomotive, the axles (52 × 4)
    and tonnes per axle; the head and tail wagons' numbers; the wagons by
    kind and the special ones (out of gauge, dangerous goods, livestock);
    the locomotive's series and number; the crew's report time and hours
    at work (for a player, since taking the train); the line track the
    train leaves by; the train index (formation station, number,
    destination) where the stations have ЕСР codes.

### Train numbers (the CIS profile)

The dispatcher among the testers sent the numbering table the ГИД works by
(2026-12-15, three photos of the Russian railways' table): a train's number
says its kind. The CIS profile keeps it as data; the ГИД colours a train by
the kind its number gives (passenger and suburban red, freight by its kind,
25), the train card shows the kind (29), the server warns (does not forbid)
when a number given to a train is outside its kind's ranges, and the
traffic generator takes numbers from the right range. The sheets' numbers
fit it: 2403, 2406 and 2408 through freight, 6812 and 6814 suburban.

The lines' colours by its sections (the dispatcher, 2026-12-15); a dashed
kind's forecast is dashed all the same, told by its colour and by being
past the line of now:

| sections | trains | line |
|---|---|---|
| 1.1, 1.2 | passenger, suburban | red |
| 1.3 | technical | yellow |
| 1.4 | specialised freight | brown, thick |
| 1.5.1–1.5.3 | joined, empty 350–520 axles, heavy | blue, thick |
| 1.5.4 | through | light blue |
| 1.5.5 | district | yellow |
| 1.5.6, 1.5.7 | pick-up, pick-up district | light blue, dashed |
| 1.5.8–1.5.12 | trip, transfer, dispatcher's locomotives, work-train wagons, wagons by documents | brown |
| 1.6 | locomotives | blue, dashed |
| 1.7.1–1.7.3 | recovery, fire, snow | green |
| 1.7.4 | track machines | brown |
| 1.7.5 | track recording, flaw detection | green |
| 1.7.6–1.7.11 | motor trolleys and the rest to the low-power dispatcher's locomotives and contracts | yellow |
| 1.7.12–1.7.17 | to and from repair, running-in, test runs, unfit wagons | brown |

| kind | numbers |
|---|---|
| **Passenger, long distance and local** | |
| fast (скорые), all year | 1–150 |
| fast, seasonal and one-off | 151–298 |
| passenger, all year | 301–450, 601–698 |
| passenger, seasonal, one-off and children's | 451–598 |
| high-speed (скоростные) | 701–750 |
| very high-speed (высокоскоростные) | 751–788 |
| fast multiple units (not the two above) | 801–898 |
| service (special) | 901–920 |
| tourist (commercial) | 921–940 |
| людские (people on duty) | 941–960 |
| cargo-passenger | 961–970 |
| mail and luggage | 971–998 |
| **Suburban** | |
| suburban, cross-border suburban (regional) | 6001–6998 |
| fast suburban with reserved seats | 7001–7098 |
| fast suburban and city | 7101–7598 |
| service (special) | 7601–7628 |
| **Technical, no passengers** | |
| passenger cars: from the stations to formation, turnround, lay-over and back | 5001–5398 |
| passenger cars: lay-over between operations | 5401–5498 |
| passenger cars: to and from car works | 5501–5598 |
| passenger cars: new cars to their depot, sets sent for passengers, from one depot to another | 5601–5798 |
| passenger cars: to and from the lay-over bases | 5801–5998 |
| multiple units: to the depot, to lay-over, to other stations | 7631–7898 |
| multiple units to works, new ones, sent sets: suburban | 7901–7988 |
| the same, long distance | 7989–7998 |
| **Specialised freight** | |
| refrigerated | 1001–1020 |
| container | 1021–1420 |
| piggyback (контрейлеры) | 1421–1440 |
| specialised, in ordinary cars | 1441–1450 |
| livestock | 1451–1460 |
| coal, ore, fertiliser in circuits | 1461–1810 |
| liquids in circuits and technological routes | 1811–1998 |
| **Freight** | |
| joined (соединённые) over one dispatcher's district | 9201–9248 |
| joined over two | 9251–9298 |
| empty cars, 350–520 axles, one locomotive at the head | 9301–9498 |
| heavy (тяжеловесные); of them 8000 t 9701–9750, 9000 t and more 9751–9798 | 9501–9798 |
| through (сквозные) | 2001–2998 |
| district (участковые) | 3001–3398 |
| pick-up (сборные) | 3401–3468 |
| pick-up district (сборно-участковые) | 3471–3498 |
| trip (вывозные): to intermediate stations and sidings | 3501–3598 |
| transfer (передаточные): from one station to another | 3601–3798 |
| dispatcher's locomotives: wagons to and from intermediate stations | 3801–3898 |
| work-train wagons to the stretch for an «окно» | 3901–3978 |
| wagons by transport documents to junctions on the stretch, within stations, to sidings | 3981–3998 |
| **Locomotives** | |
| bankers to push: freight 4001–4148, passenger 4151–4188, works trains 4191–4198 | 4001–4198 |
| light engines, or with at most 10 wagons: from banking freight 4201–4228, trip and transfer 4231–4258, works trains 4261–4298 | 4201–4298 |
| to or from passenger, людские, mail and cargo-passenger trains | 4301–4388 |
| to or from suburban trains | 4391–4398 |
| to or from accelerated, joined, through, district, pick-up trains | 4401–4698 |
| to or from works | 4701–4778 |
| rail lubricators | 4779–4798 |
| to or from trip and transfer trains | 4801–4878 |
| to or from shunting | 4881–4898 |
| light engines coupled (сплотки): freight 4901–4960, passenger 4961–4990, works 4991–4994, shunting 4995–4998 | 4901–4998 |
| **Works trains (хозяйственные)** | |
| recovery (восстановительные) | 8001–8048 |
| fire | 8051–8098 |
| snow ploughs and snow clearing | 8101–8198 |
| track machines: ballast cleaners 8201–8248, tamping and lining 8251–8298, track laying and lifting 8301–8348, hopper ballasters 8351–8398, rail carriers 8401–8448, rail grinders 8451–8498, the rest 8501–8548 | 8201–8548 |
| track recording, flaw detection, laboratory cars | 8551–8598 |
| motor trolleys, motor locos, special self-propelled stock | 8601–8698 |
| water by works documents | 8701–8748 |
| staff to and from work: in multiple units or self-propelled stock | 8751–8798 |
| the same, in loco-hauled cars | 8801–8848 |
| low-power dispatcher's locomotives on the stretch | 8851–8868 |
| by contracts with railway transport companies | 8871–8898 |
| locomotives, coupled ones, multiple units to and from repair by freight documents | 8901–8918 |
| wagons to and from repair by freight documents (never passenger sets) | 8921–8928 |
| running-in of locomotives and wagons | 8931–8948 |
| running-in of empty passenger and multiple-unit sets | 8951–8988 |
| test runs | 8991–8998 |
| empty wagons unfit for loading, to works and depots by special documents | 9001–9098 |

On the third photo the works trains' numbers stand half a row above their
names (8001–8048 beside the section's title); counted against the rows, as
above, every name has its range and the section's title none, as 1.7.4's.

### Automatic routes

![30](images/signalling/30-auto-station.png)
30. **A station's automation** (30): auto working routes and, with the
    server's «разрешена», the trains given to the automation and how early
    it sets theirs; no AUTO/MANUAL by direction (that is the Japanese
    profile's form).

![31](images/signalling/31-auto-rules.png)
31. **The rules** (31): condition → route, priority, "only if free"; for
    the trains given to the automation and for empty stations.

![32](images/signalling/32-auto-rule-dialog.png)
32. **A rule** (32): its dialog and its overlap check.

![33](images/signalling/33-auto-preview.png)
33. **What the automation will do** (33): the next 15 minutes' actions
    for the trains given to it, skip, do now, take a train back.

![48](images/signalling/48-server-profile.png)
48. **The server's profile and automation** (48): the route's profile
    (read-only), the rules, «Автоматика маршрутов» with its three values,
    who holds each station, what a profile decides (СНГ against Япония).

### Diagnostics

![34](images/signalling/34-diag-author.png)
34. **The author's check** (34): errors, warnings, notes; go to, fix
    automatically, hide.

![35](images/signalling/35-diag-why-closed.png)
35. **Why a signal is closed** (35): the conditions' tree. Built 2026-12-31
    ("Why a signal shows what it shows").

![36](images/signalling/36-diag-inspector.png)
36. **The interlocking inspector** (36): resources, routes, the last
    commands with their phase and result.

![37](images/signalling/37-diag-log.png)
37. **The journal** (37): filters by station, kind, actor; responsible
    entries with reason and counter.

### The signal editor

![38](images/signalling/38-sig-editor.png)
38. **A signal** (38): name, station, functions, lenses, indicators, ALS;
    the live preview with a situation (route, free blocks, the next signal,
    invitation) and the resulting indication.

![39](images/signalling/39-sig-table.png)
39. **The aspect table** (39): rows in order, the template, an unreachable
    row marked, back to the template.

![40](images/signalling/40-sig-lenses.png)
40. **Lenses of an RTS model** (40): the model's lens marks ↔ letters and
    colours.

### The topology editor

![41](images/signalling/41-topo-sections.png)
41. **Sections and joints** (41): over the diagram, add or remove a joint.

![42](images/signalling/42-topo-station.png)
42. **A station and its parks** (42): name, ESR code, border, tracks with
    useful lengths, parks.

![43](images/signalling/43-topo-layout.png)
43. **Correcting the layout** (43): handles, the edits' list, rebuild keeping
    them, lost edits.

![44](images/signalling/44-topo-routes.png)
44. **The route table** (44): generated routes, switches, flank, speed, auto
    working, found in `.rtsdb`, conflicts of the selected one.

![45](images/signalling/45-topo-stretch.png)
45. **A stretch** (45): tracks, block kind, two-way, block sections, ALS.

![00](images/signalling/00-kit-sample.png)
The legend of every element and state: 00.

## Stages

Each stage: what it builds, where, and when it is done. Nothing is done
until its "Done when" holds. The order follows `native-signalling.md`; 1a is
new (independent of the server), 9 gathers the automation and the graph
after multiplayer. The testers' advice stands: nothing that changes play
comes before the multiplayer is stable; stage 1 goes with protocol v2 step 3
(both are the state's ownership), 1a, 2 and 3 can go before it (they change
no play). 2a, the ALS codes by section over the RTS database (a dispatcher
among the testers), changes the КЛУБ's codes and goes after stage 2. 4a, the АРМ as a program of its own, needs none of the native work
and can go first of all; 4b, the same АРМ in a browser, after it if asked for.

### Stage 1: the interlocking out of `game_server.cpp`

**Builds.** `signalling/` with `infrastructure`, `state`, `commands`,
`reasons`, `occupancy`, `interlocking`, `world` (RTS mode only: no native
signals, no rules). The sections at signals and fouling points (with lock
direction), diamonds as both tracks' spans excluding each other, the switches with a
throw time, the route state machine (steps 1–8), approach locking as today
(the 2026-12-06/12-10 rules) and the new rules behind flags (preliminary and
full locking, the interrupted cancel, the shunting signal closed by the tail,
two-stage sectional release), the queue with reasons, `Command` with
`Actor` and the responsible form, the change list, input checks and a work
limit per tick.

**Moves.** From `game_server.cpp`: `HeldRoute`, `routes`, `locked`,
`leg_blocked`, `fit_to_occupancy`, `release_route`, `releasing`,
`waiting_routes`, `step_segments`' locking part, `open_signals` /
`close_signals` (kept as the RTS adapter: permission → a manual unit open),
the free-route id offset (gone: routes have their own ids). The RTS hand
route 0x4619, `.rtsdb` segments, the console's `route`/`junction` commands
and the map's requests all become `Command`s. `TrackTraveller::leave` and
`Train::step` stop writing `JunctionState::occupied`/`clearance`: the
occupancy comes from `OccupancyBuilder`; run-throughs and wanted switches
become commands. The signal step runs on game time.

**Files.** New: `include/openrts/core/ids.hpp` (the ids moved from
`net/v2/ids.hpp`, which keeps aliases; target `openrts_ids`),
`include/openrts/signalling/api/{view,extent,values}.hpp` (target
`openrts_signalling_api`), `include/openrts/signalling/{infrastructure,state,
commands,reasons,occupancy,interlocking,world,change_log,confirmations}.hpp`,
`signalling/src/*.cpp`, `signalling/CMakeLists.txt`, `tests/interlocking_test.cpp`,
`tests/deps_check.cmake` (`openrts.deps`).
Changed: `server/src/game_server.cpp` (−3 000 lines or so),
`include/openrts/server/game_server.hpp`, `server/src/console.cpp`,
`simulation/src/track_traveller.cpp`, `simulation/src/train.cpp` (junction
writes only), `simulation/src/track_network.cpp`,
`include/openrts/simulation/track_network.hpp`, `simulation/src/signals.cpp`
(occupancy from the builder), `ui/src/text_server.cpp` (reasons).

**Done when:**
- `server_test`, `content.server_kuban`, `signal_test`, `path_test`,
  `track_test` pass unchanged, with the same numbers (RTS mode keeps its
  behaviour; the new rules' flags off in RTS mode);
- `interlocking_test` on synthetic graphs (the `throat_track` fixture and
  three new ones: a through station, a junction station with a diamond
  (built as `signalling_route_test`'s `test_diamond`), a two-way stretch): a refused set changes nothing; each conflict kind;
  flank protection; preliminary vs full locking; the cancel times and the
  interrupted cancel; sectional release order with a flickering section;
  the queue's order and reasons; every reason code's text exists in Russian;
- no write to `JunctionState` from the trains' step (a test steps two trains
  in both orders and gets the same state, bit for bit: "State ownership" 4
  and 6);
- the signal step on game time: at ×4 speed approach locking takes 45 s of
  real time for 180 s of game time;
- a live run on Kuban: routes set and cancelled from a console and by the
  `.rtsdb` segments as before;
- instances: setting a route twice gives two instance ids; a cancel of an
  ended instance is refused with the series' live instance named and does
  not touch it; auto working's next lock is a new instance of the series;
  no instance id is reused across a save and load;
- the tick's order: a route asked in the same tick as a train enters its
  first section is checked against that occupancy (refused or waiting, never
  locked onto the train);
- unknown occupancy: a player's train silent past the extrapolation makes
  its sections unknown; no route locks through them, their signals stop,
  sectional release waits, and all of it recovers on a fresh position;
- confirmation tokens: refused for another user, another session, other
  arguments, an expired or used token, another infrastructure hash; a
  changed revision of a touched object gives a new confirmation instead of
  executing; the counter grows only on execution;
- `openrts.deps` passes: no cycle; `openrts_simulation`,
  `openrts_trainplugin`, `openrts_net` do not link `openrts_signalling`;
- every interface that names a train takes `TrainId` (64-bit).

**State (2026-12-18), part 1 of four: the real route as `Infrastructure`.**
Built, not yet released. The server does not use it yet (part 2), so the
game and the consoles behave as before.

- *What there is.* `signalling/src/routes.cpp` (`find_routes`): the route
  search taken out of the station plans' builder into a function over a
  finished graph. The drawn lines of the simulator and the real stations
  get their route tables from it, with one set of rules; the demo line's
  hash did not change, so its recordings play as before.
  `signalling/src/route_infrastructure.cpp` (`build_route`): the graph from
  a route's track and its derived stations.
  `signalling/route/` (`openrts_signalling_route`, `build_route_line`): the
  track, the derivation, every station's diagram and the infrastructure in
  one call; it is the library that links the simulation and the diagrams,
  `openrts_signalling` still links neither.
  `Infrastructure::routes_from` (the table by start signal) and
  `Infrastructure::find_route`, which the interlocking and the consoles
  both call (the two copies they had are gone).
  `tests/signalling_route_test.cpp` (`openrts.signalling_route`,
  `openrts.content.signalling_route`); its `--report <game> [route]
  [--slack N] [--variants N] [station…]` prints a route's numbers and a
  station's sections, signals and routes.
- *Directions.* The pieces of track are tied at every switch (the stem runs
  against both branches) and each tied part takes the way its «Н» and «Ч»
  signals say; odd is +1. Where a wye or a loop makes that impossible, one
  diverging way is left untied (a twist): on it the odd way turns, and the
  routes run over that place (below, "Where the odd way turns"). Kuban: one,
  at switch 42 of Староминская-Тимашевская. The cut first falls where the ties close the
  loop, by their order alone; then, loop by loop, it moves to the tie round
  the same loop that leaves the most «Н» and «Ч» signals agreeing (entry
  and exit signals weigh 3, the rest 1), where that cuts no more ties, gains
  at least 6, makes no station's signals agree less, and leaves no entry
  signal without a way onto a station's track and no exit signal without a
  way out onto a stretch that had one (`twists_by_names` in the report).
  Dispatchers found the first cut wrong at Pavlovsk's Ильичёвск-I
  (2026-12-24): a triangle of the two throats and the park В, track 1Б from
  the Бараново throat to the park, 2Б from the park back to the far throat.
  The cut fell on switch 9's minus, 1Б's way to Бараново: Ч1Б took the odd
  way and had no departure, the park and the lines past it ran against
  their names. The names put the turn at switches 55/57 (ЧМ2Б and ЧМ2В face
  each other), so the cut is now on switch 55's plus, 2Б's way into the
  park. On Novokuznetsk cuts move at Новокузнецк-Восточный and from
  Новокузнецк-Сортировочный to one at Заводская-Сортировочная; Kuban,
  Uspensk, Kievskij hod and Chernyshevsk keep theirs.
- *Where the odd way turns* (rules 23, 2026-12-29; a dispatcher among the
  testers: no route from ЧМ2Б of Ильичёвск-I). Up to rules 22 no route
  passed a twist, so one side of the switch beside it was shut to all of
  them: 51 sides on seven maps (Kievskij hod 19, Novokuznetsk 11, Pavlovsk
  6, Chernyshevsk 5, Uspensk 5, Stepy 4, Kuban 1), and at Березовский no
  train route joined tracks I, 3, 5 with II, 4, 6, 8. No choice of the cut
  helps: a wye has one wherever it is put.
  Now the twist is a point of the graph with two edges on one side and none
  on the other (`Node::turns`, found by `Infrastructure::find_turns`, not
  written and not hashed), and the interlocking runs over it.
  `Infrastructure::ways(node, dir, came)` gives the edges on from a node and
  turns `dir` there; `Route::turns` holds the places of a route's path past
  which it turned, `Route::dir_at(i)` its way over the path's edge i,
  `Route::end_dir()` its way at the end. `Route::dir` is the way at its
  signal. Everything that runs along a route reads these: the search, the
  signals ahead, the blocks, the stretch's direction, the level crossings,
  a move turned back, the variants, the trainer's trains, the server's trains
  and the consoles' bands.
  The point never stands at a joint: the builder cuts the turned piece in
  its middle, so a signal and a station's border keep their one way.
  After a turn a route does not come back over an edge or a section it has
  left, nor into the section behind its signal. Where a signal could lead
  onto a track from both its ends, the farther one round the loop is dropped
  (`round_the_loop`; Берёзка of Chernyshevsk: 4.8 km round its loop back to
  the tracks right behind the entry signal).
  Of the 51 sides 41 are in routes now; nine stand in depots with no signal
  to begin a route, and the last, Хутор-Михайловский's 7, has none on it for
  the same reason. No station's diagram changed, no route a train had is
  gone. Three shunting signals had routes that ran backwards from them
  through such a point (Бекасово-1 М17, Брянск-Орловский М102, Свень М4):
  those are gone. Outside the stations a chain of stretches still ends at a
  turn. Checks: `test_wye`, `test_wye_by_names` and `triangles_on_route` in
  `tests/signalling_route_test.cpp` (the last drives a train from ЧМ2Б onto
  track 2В and from Березовский's Н onto track 4 in the trainer); its
  `--report` lists the switches' sides no route passes.
- *Joints.* At every named signal with a function (signals within 3 m are
  one joint), at a station's border, and 50 m from a switch's point where
  nothing nearer says (a quarter of the piece between two switches, half of
  a short one): the files have no insulated joints and no fouling points.
  So on a track with a label. On a long piece of a throat with none the
  joints are at the fouling points, by the track's shape (2026-12-28; the
  item "Cars past the fouling point hold no switch" below).
  Unnamed signals (logical heads, markers) and repeaters inside a station
  («ПНI») end no section. A repeater is known by its lights: a mast for
  trains with no red and no blue lens stops nobody, whatever its name
  (2026-12-27: Ведмидивка's «НЧ1»…«НЧ6» cut its six tracks in two sections
  each, «6П» and «6П(2)», and «ПЧ4», «ПН8» on Stepy's stations were read as
  exit signals, with routes from them and up to them: Калачи's track 4). Where two stations' areas lie over
  one another, the end of one inside the other is no joint either.
  `openrts-signalling --split` lists the joints inside one track with what
  stands at each: those left are route and shunting signals.
- *Sections.* A switch has its own, «nСП»; a track's part between its
  signals is «NП» (a second part of the same track is «NП(2)»); the piece
  between an entry signal and the throat is «<entry>П»; the rest «К<tdb>»,
  a throat's part with no switch among them.
  These are the diagram builder's name patterns, but the borders are the
  interlocking's (signals and fouling points), not the drawing's, so a
  diagram's pieces take their sections from the infrastructure through
  `RouteBinding` (part 3) and not the other way. The author's `section:`
  edits rename them; several under one name become one section.
- *Switches.* Numbered by the diagrams (the files hold no numbers);
  crossovers are found as pairs by their diverging ways meeting (no longer
  than 150 m together).
- *Stretches.* The track outside every station's area, between two stations
  or a station and the line's end, cut into blocks at its signals. Tracks
  «I» (odd by default: by its block signals, else by the entry signal it
  leads to), «II», «III»… The two blocks next to a station are named as its
  diagram draws them («Н-1», «Н-2») and a block both diagrams draw answers
  to both names (`Section::also`). Where the files have a block signal one
  way only, the border the other way is made here (`als_only`).
- *The search.* Unchanged rules (rules 5 among them: a shunting move toward
  a stretch ends behind a shunting signal of the throat's border and there
  is no route where none stands). New: between the same two ends the ways
  are sorted by switches on the minus, then by length; the first is the
  main one and keeps the plain name, the next are named by their variant
  buttons, «через В2» ("Variant routes" above). A walk is dropped as soon as
  it has taken more switches on the minus than the best way to the same place
  plus `variant_slack` (4 since 2026-12-27: two more crossovers; 2 before);
  `RouteSearch::max_variants` (64; 3 before) is only a guard.
- *Tracks with no signal for trains at the far end* (`RouteSearch::open_ends`,
  since 2026-12-27). A reception ended only at an exit or route signal of
  its own direction. A yard or a terminus has tracks trains leave the way
  they came: a dispatcher among the testers found no train route from
  Околицы's НМ32, which leads onto tracks 14 to 26 alone. Now a track with a
  signal for trains at its near end (ЧМ14, facing the arriving train) and
  none at its far one is received onto as well, up to
  - the first shunting signal with a red light, which is how the real ones
    mark the end of a track trains arrive on; or a buffer;
  - otherwise (a blue shunting signal, or nothing) the track's end, but only
    where the route's own database has that route: «НМ32 => 14 путь», the
    signal and the track's exact number (`StationTrack::received_from`,
    `Infrastructure::open_tracks`; «3» is not taken for «3ч» when another
    part of the track has a signal for trains).

  Since 2026-12-30 the near signal may stand before the switches of several
  such tracks (a dispatcher among the testers: no route from Боровицкая's ЧМ2
  and ЧМ12, whose tracks 4, 2А and 8 lie past НМ8 and the others). Which of
  those tracks trains leave by it the track does not show, so there only the
  database's own route counts: 52 receptions more on the installed maps
  (Pavlovsk 27, Kievskij_hod 11, Chernyshevsk 8, Novokuznetsk 3, Kuban 2,
  Uspensk 1).

  The track must have a number, and must not lead straight out of the
  station. Such a route has no signal to go on by: the one it starts from
  shows one yellow, or two over a switch's minus, never the green. Checked
  against the routes' own databases (main ways, the stations they list):
  they have 167 of the 220 such receptions to a red light and 119 of the 194
  to a buffer; of those to a blue light or to nothing they have less than a
  quarter, so there the database decides. The report
  is `openrts-signalling --route "*" --idle [--list]`: the signals for
  trains no train route starts from (Pavlovsk 40 → 35, Kievskij_hod 24 → 17,
  Chernyshevsk 11 → 6; the rest are mostly depots' exits) and the new
  receptions with what stands at their ends. A closed shunting signal with
  no blue lens is drawn with its red one lit.
- *Kuban, measured.* 610 km of track; 14 stations, 16 stretches with 30
  tracks; 2 224 nodes, 2 415 edges, 1 305 sections (467 of tracks, 555 of
  switches, 281 blocks), 555 switches (123 crossovers), 1 135 signals (886
  from the files, 249 made as borders for the other direction), 2 437
  routes. Times: the track 1.2 s, the derivation 0.5 s, the 14 diagrams
  0.24 s, the infrastructure with its routes 14 ms. A tick of the `World`:
  6 µs with nothing on the line, 17 µs with 39 trains and 25 routes set. A
  snapshot of the whole line: 67 kB fresh, 98 kB with those.

  | Station | Switches | Signals | Receptions | Departures | Shunting | Variants among them |
  |---|---|---|---|---|---|---|
  | Краснодар-1 | 146 | 139 | 249 | 11 | 416 | 104 |
  | Краснодар-2 | 43 | 62 | 40 | 24 | 105 | 4 |
  | Витаминкомбинат | 10 | 20 | 14 | 14 | 34 | 0 |
  | Титаровка | 29 | 28 | 24 | 24 | 58 | 0 |
  | Ведмидивка | 27 | 36 | 26 | 26 | 65 | 6 |
  | Тимашевский обход | 66 | 60 | 38 | 38 | 142 | 6 |
  | Тимашевская-1 | 23 | 34 | 28 | 28 | 76 | 0 |
  | Брюховецкая | 13 | 21 | 16 | 16 | 34 | 0 |
  | Новоминская | 11 | 17 | 12 | 12 | 26 | 0 |
  | Придорожная | 21 | 37 | 52 | 4 | 76 | 0 |
  | Каневская | 34 | 37 | 20 | 20 | 66 | 0 |
  | Деревянковка | 16 | 28 | 20 | 20 | 43 | 0 |
  | Албаши | 29 | 52 | 38 | 14 | 85 | 0 |
  | Староминская-Тимашевская | 87 | 62 | 68 | 63 | 252 | 48 |

  A train route from one route signal to the next counts as a reception,
  so a long station with route signals (Придорожная, Краснодар-1) has few
  departures. The table above is of the limits before 2026-12-27. With every
  way kept Краснодар-1 has 998 routes, 426 of them variants, up to 13 ways
  between two ends, and the whole line 3 002: 26 ms to build with the
  infrastructure, a tick of the `World` 7 µs idle and 24 µs with 39 trains.
  The route signals keep the table small.
- *Known gaps.*
  - Diamonds: closed 2026-12-20, two routes over one exclude each other
    («State (2026-12-20): diamond crossings», below).
  - Краснодар-1 — Краснодар-2: the files put the odd track up to an
    outlying switch into Краснодар-2's area, past its own entry signal. So
    that track is station sections («К750»…) and the stretch has one track;
    a departure from Краснодар-1 by it ends at the neighbour's border with
    no direction to check. An area that merely overshoots its entry signal
    is cut at the signal.
  - A track «2С» and switch 2 both ask for «2СП»: the longer keeps it, the
    other is «2СП(2)» until the author renames one.
  - `Station::left`/`right` hold one stretch each way (the one with the
    most tracks); a junction station's other stretches exist but the
    consoles' lists do not show them yet.
  - `Node::x`/`y` (the diagram's grid) are not filled: part 3 takes them
    from the layouts.
- *Left of stage 1:* part 3, the consoles on real stations; part 4, one
  route system (the moves and the «Done when» list above).

**State (2026-12-18), part 2 of four: the server runs it on the real
route.** Off by default: `openrts-server --signalling-route`. Without the
option nothing of the server changes (its messages, its saves, its tick).

- *What there is.* `server/src/signalling_route_host.cpp`
  (`SignallingRouteHost`): at the start the route's line is built
  (`build_route_line`, on the track the server has loaded already) and a
  `World` runs on it beside the game. `signalling/src/occupancy.cpp`
  (`OccupancyBuilder`): a train's place on the game's track (TDB vector
  nodes and metres, `GameServer::train_places`) becomes the edges under it,
  the head's first. A route that gives no line (no station with a track)
  leaves a line in the journal and the server runs without the
  interlocking.
- *A step of the server*, after the game's tick:
  1. the field: every train's extent; a player's train last told on the
     move whose place has not come for 5 s (as long as the server carries
     a train on) is uncertain, its sections «unknown»; the game's switches
     against the interlocking's (below);
  2. the `World`'s ticks, ten a second of the server's **game time**: the
     game's speed and its pause are the line's, no console runs this
     clock; at most 20 ticks a step, a long stop of the server is not run
     after. The clock on the consoles is the server's game time: it counts
     by the ticks from `start_s`, and when the two part by a second (the
     time set by a command, the console's slider or a mod; a speed the
     ticks do not keep up with) `start_s` is moved and the consoles are
     told (`sig_clock`). The timers go by the ticks and are not touched. The
     marks already on the graph and the journal's lines are counted from the
     same `start_s`, so after the time is set they show other times, with
     the same spans between them. Until 2026-12-26 `start_s` stayed what it
     was at the server's start;
  3. the game follows (the RTS adapter, below); the journal's lines go to
     the server's journal («централизация, Брюховецкая: …»).
- *Switches.* The world starts with each switch where the game has it
  (`World::set_switch`). A switch the interlocking throws is set on the
  server's track when it arrives (`GameServer::set_junction`, told to the
  players as any). A switch it holds (locked in a route, blocked) is
  locked in the game, so the players' throws and the server's own trains
  leave it. A switch the game has other than the interlocking:
  - a train is on it, on the way it now leads to: a **run-through**
    (`Field::run_through` and `Field::thrown`: the alarm, no control, the
    points where the wheels left them; the control is back when the train
    is off the switch's section);
  - a train is on it otherwise (the game setting a switch back to its rest
    behind a tail): the game's switch is put back;
  - it is free: a **`ThrowSwitch` command** by the server's actor, checked
    as any (the game's switch stays thrown meanwhile; refused, it is put
    back and the journal says why). (Until part 4 the server's older
    routes threw switches so too; now they ask the interlocking, below.)
  Where the game does not take the interlocking's position (an older
  route's hold), the switch has no control until it does.
- *Signals.* The RTS signals stay their units' (`SignalSystem`). A
  station's signal the interlocking opens is opened the RTS way if its
  unit is manual and the dispatcher has not pinned an aspect: a train
  route's becomes `open` (its own scripts light it until a train passes
  it), the shunting white holds RESTRICTING (on a head with a white lens
  when the mast has one: `server.md`), the invitation
  STOP_AND_PROCEED. Closed by the interlocking, the unit goes back to
  manual. The automatic block's signals and units the route database
  leaves automatic are not touched. So what the console shows and what
  the mast shows may differ in the aspect (the interlocking's own, the
  RTS script's) until stage 5; open and closed agree.
  *Train signals without a name on a route's way* (2026-12-26): the
  derivation leaves a nameless signal out, and on Kuban such a one, the
  cab signal's board (`T_Head_ALSO`, no lamps, manual), stands at the
  border of a station where a stretch run by the cab signal begins. A
  departure from the console opened the exit signal alone, and the block
  behind it had the code of a closed signal, КЖ (testers:
  Староминская-Тимашевская to Албаши). A train route now opens the
  manual ones on its locked edges, facing its way, with its own signal
  (`find_unnamed`, `open_along`): units with a train head, a type that
  has APPROACH_1 or better, not within 10 m of a signal the interlocking
  has. Such a unit closes at the train's head, as any open one, or with
  the route's cancel; the exit signal closing before it leaves it open.
  Seven on Kuban, three on Pavlovsk's ИВЦЖТ, none on Uspensk and
  Novokuznetsk. The invitation and the shunting white do not open them.
- *Trains.* Number and kind from the server's train list: the kind by the
  number the CIS way (1–998 passenger, 6001–6998 and 7001–7998 suburban,
  1001–3998 freight), else by the train's subtype.
- *The server's console*: `signalling` (the state and the step's time),
  `stations`, `trains`, `routes <station> [<signal>]`, `route <station>
  <signal> <end> [shunt] [В1 …]` (the variant buttons of another way),
  `cancel <station> <signal>`, `switch <station>
  <number> plus|minus`, `snapshot` (the world's state as canonical JSON5
  into `<data>/signalling/`). The commands go in as `Command`s of the
  server's role, their replies to the journal.
- *Kuban, measured.* The line builds in 0.76–0.78 s at the start (the
  derivation, the diagrams, the graph; the track is the server's own). All
  555 switches are bound to the game's junctions, 626 of the stations'
  signals to their units (every one manual by the route database's
  defaults: closed until a route). A step of the interlocking takes
  0.02 ms on average (0.14 ms the longest) with a train on the line.
- *Checks.* `openrts.signalling_route` (the occupancy from places, a
  switch thrown in the field, the start positions);
  `openrts.content.signalling_server` on Kuban: the line at the start; a
  reception asked at the console (Брюховецкая, «Ч → IIП») opens the unit
  and locks the route's switches in the game; a TRAFFIC train the server
  drives, put 1.2 km before the signal, runs in by it; the signal closes
  behind its head; the route is used and released, its switches unlocked;
  a free switch thrown in the game is followed, a held one put back; the
  snapshot. A live run of `openrts-server --signalling-route` with console
  lines.
- *Not yet.* The world's state is not saved with the server's placements
  (a restart starts it anew: the switches from the game, no routes). A
  switch locked in a route and trailed by a train is not seen as run
  through (the game does not move a locked switch). The Краснодар-1 —
  Краснодар-2 track is as in part 1's gaps (diamonds: 2026-12-20, below). The consoles
  (part 3) and the server's older routes (part 4) came next, below.

**State (2026-12-18), part 3 of four: the consoles on the real stations.**
Built, not yet released. Only with `openrts-server --signalling-route`.

- *The line's files.* `console_files()` (`signalling/route_line.hpp`)
  writes the route's line as a trainer's line is written: `line.json5`
  (the stations, the stretches, each station's layout file and its
  `shapes` — every edge's polyline on the diagram, by which a route's band
  is drawn: a real line's nodes have no grid place of their own),
  `infrastructure.json5` (the graph as text, `signalling/src/infra_text.cpp`;
  a console builds the same `Infrastructure` from it, the same hash) and a
  layout a station. Kuban: 16 texts, 782 kB, sent once when a console
  joins; written in 17 ms, read in 28 ms.
- *The room.* `SignallingRouteHost` keeps a `sim::Room` with
  `Options::outside`: the simulator's field is the host's (the occupancy,
  the switches and the signals come from the game), the time is the
  server's, there is no recording and no restart: a real line gives a
  snapshot and the journal. The consoles' messages are the trainer line's
  (`wire::Type`); a console of an older build is refused with a line that
  says why.
- *Seats and control, the game's way.* One ДСП a station, one ДНЦ a
  section (the ДНЦ's seat with the server's dispatcher password). A
  station nobody holds keeps what was set: no automation sets routes
  there (`signalling auto <station>|all on|off` at the server's console).
  A ДСП asks for his station, the ДНЦ or the server gives it, he takes it.
  A seat waits 60 s for a console that lost its link, and a console back
  on its link keeps the station it holds (`Room::take_seat` does not
  unseat the same seat asked again); `signalling seats`, `signalling free
  <name>`.
- *Trains.* The host's list to every console (number, who drives, where
  and what it does): the window «Линия» shows it. «Задать номер поезда»
  is the ДНЦ's and changes the number alone.
- *The console.* The same desk as the trainer's; «Линия» in place of
  «Тренажёр» (the server's time, the trains, the faults that happened in
  the game, the seats). The server's map console has «Централизация: …»
  lines on a station's signals and switches (`SignallingRouteHost`'s
  `map_signal`, `map_route`, `map_cancel`, `map_switch`, `map_throw`): the
  same `Command`s as a console sends.
- *The diagram's spacing.* A station's layout for a console is built with
  `diagram::console_spacing` (`BuildOptions`, "Stage 1a" below): columns
  1.5 and rows 2.2 units apart, every label with its room, the neighbours'
  names over their stubs. The station window draws by the layout's own
  `scale`; «по окну» does not go under 0.9 of the unit the labels have
  their room at (20 px): a larger station scrolls and opens at the rows of
  its stretches' ends. The testers' first real station was «a mash of
  switches and signals» at 19 px a column; it takes the window's width now
  with no label over another (Брюховецкая at 28.8 px a unit in the diagram
  part of a 1920 px screen).
- *A move out beyond the station's border* («Выезд за входной», the
  dispatchers among the testers: by the kind of the stretch).
  `beyond_kind()` (`commands.hpp`):
  - the right track of a double-track stretch — the ДСП's word: one step,
    no reason asked, the journal says «устное разрешение ДСП» (of the ДНЦ
    where he holds the station). The stretch's track is closed for
    departures until the move is back behind the entry signal; then the
    permission ends by itself;
  - a single track, and the wrong track of a double-track stretch with a
    two-way block — the stretch's key-staff: a responsible command (two
    steps, a reason, the counter). The key is a row of the stretch's cell
    on the console («в аппарате» with «Изъять ключ-жезл…», «изъят …, у
    машиниста состава от …» with «Вставить ключ-жезл»). While it is out
    the stretch is locked from both ends: no departure onto it, no change
    of direction; put back, the stretch is free;
  - the wrong track with a one-way block — the telephone and form ДУ-50,
    not built: the command is refused with a line that says so (the forms
    tab will have it). `StretchTrack::one_way` (a line's stretch:
    `one_way: true`) marks such a track; its direction is not changed
    (`ReasonCode::stretch_one_way`). A real route's stretches have no such
    mark: every track is taken as two-way. For Kuban_RTS this is what
    the line has (confirmed by the dispatchers among the testers,
    2026-12-18: no one-way block there, every double-track stretch is
    two-way).
  In every case two consents are asked first: the neighbouring station's
  ДСП (where the stretch leads) and the ДНЦ. A seat nobody sits at: the
  server consents, with a line in the journal; a bot ДСП or ДНЦ of the
  trainer answers by itself. Until the last consent nothing is locked
  (`RouteInstance::consent_missing`; `ConsentBeyond`). `Settings::
  beyond_consent` (on by default; a scenario's `beyond_consent: false`
  turns the asking off for a lesson). The ways out
  (`Route::beyond_entry`) are found at every entry signal a shunting move
  reaches, a shunting signal at the border or not; they stand after the
  route table and are not in the hash, so the trainer line's recordings
  play as before. Kuban: 241 ways past 54 of its 57 entry signals.
- *Checks.* `openrts.signalling` (`test_beyond_entry`: the three kinds,
  both consents, a refusal, the server's consents in the journal, the key
  put back, the state's round trip); `openrts.signalling_replay` (the six
  recordings: the trainer line's hash and rules as before);
  `openrts.signalling_net` (a real line's room); `openrts.content.
  signalling_route` (the consoles' files read back, the bands: all 28 963
  station edges of the routes have a place, 2 437 of 2 437 routes drawn
  whole); `openrts.content.signalling_server` (a console's seat, a seat
  asked again, the map console's calls); `openrts.diagram_builder` and
  its content test (a console's layout: no label over another at its
  unit, Брюховецкая within 1 480 px, the whole route within 6 overlapping
  pairs: 4 of 1 548 labels now). Live: `openrts-server --signalling-route`
  on Kuban with `openrts-arm --connect` at Брюховецкая and Каневская — a
  route set from the console opens the game's signal, the server's train
  runs in by it, the route is released; the captures are the program's
  own.
- *The train graph (ГИД).* A real line's trains are the players' and the
  server's: the simulator moves none of them, so the graph's events are
  found from the interlocking's state after each tick, from the sections
  each train occupies (`signalling/sim/graph_watch.cpp`). A train seen
  for the first time has appeared; one that stands for three seconds has
  arrived — at the station whose track it stands on, else at a place of
  the stretch — and departs when it moves; a station run through without
  a stop is passed (at the middle of the time its head was at the
  station); a block signal passed on a stretch is a point of the stretch;
  a train that is no more on the line's track has left (at the station
  its head was at), and one that comes back begins a new thread. Where a
  thing is along the line is the graph's own potential (the stations' and
  the nodes' `at_mm`). The marks are the trainer's: the dispatchers'
  words, and a train held before a closed entry signal; a running time
  over its norm is marked where the line's file has `running` for the
  stretch, and a real route's file has none yet. Stations that lie close
  along the line (a junction's two yards, a bypass) keep a least gap
  between their lines on the graph and in the mini-diagram beside it, so
  their names do not lie on one another. Live on Kuban: the server's
  train stands before Брюховецкая's closed Ч, the mark «у Ч» grows over
  its thread, the route set from the console ends it and the thread runs
  to the station's line; a console seated later at another station draws
  the same graph. Not kept over a restart of the server.
- *Not yet.* The ДНЦ's
  line view draws the stations in one row (a branching line needs its
  own). A console from another computer needs the dispatcher's password
  for a ДСП's seat too. The map console of a remote dispatcher has the
  text words only. Flank switches are not locked (asked of the testers).

**State (2026-12-19), part 4 of four: one route system.** Built, not yet
released. Only with `openrts-server --signalling-route`; without the
option the server's routes are their own as before, and that code is
untouched (it goes when the default is switched, which is the user's
decision).

- *What changed.* With the interlocking running, the server's own routes
  are no second set of locks beside it. Each of them is a **way** on the
  track (vector nodes and metres: a `RouteLeg`), and the interlocking is
  asked for it (`GameServer::RouteSystem`, which the host implements;
  `signalling/way.hpp`, `way_over`):
  - the way's pieces become the graph's edges in the order run;
  - at every station's signal the way passes, the route of the table
    that lies along the way from that signal is found by its path, and
    asked by its own number (`SetRoute::route`: a way may be the second
    of the several between the same two ends). A way that ends inside a
    route asks the whole route;
  - a way asked for a train that is already past the signal of a route
    set for it begins with the rest of that route (2026-12-26): it is
    kept, and the signals along it start no other. Before, the first
    shunting signal of the throat made the whole way a shunting one, and
    the exit signal onto the stretch opened with the lunar white alone;
  - a switch no route covers (before the first signal, past the last
    route) is thrown by itself (`ThrowSwitch`): set, not locked, as a
    move with no route is in life;
  - a departure whose stretch runs the other way has the direction asked
    (`ChangeDirection`), when the stretch's track is free and nothing
    leaves onto it from the other end; the route waits for it in the
    interlocking's queue and the asking is repeated while it waits.
  The commands go in as the server's, their answers to the journal
  («централизация: поезд 2001, маршрут Ч → IIП: выполнено»).
- *What goes through it.* Everything that held a leg: the console's
  `route <train> <signal…>` and `route from` (a route without a train),
  the map's «Задать маршрут» and «маршрут сюда» of the server's window
  and of a remote dispatcher, a train's hand route (0x4619), the Luau
  mods' `track.route`, and the `.rtsdb` segments (`segment`). A segment
  is laid by its own branches (`lay_route_along`), the interlocking
  throws them; the route database names no kind, so a segment whose way
  the table has as shunting routes only is asked as a shunting order. Its
  shortest way to the segment may not be the one set ahead of the train:
  refused for that, it is laid along the routes that stand
  (`RouteSystem::standing_ahead`), if they pass the segment's own
  switches the same way.
  `junction <node> <branch>` (the console's, the map's, a mod's) asks
  the interlocking for its switch: refused with the reason where a
  route holds it, its section is occupied or it is blocked; else thrown
  there, and the game's junction follows when the switch has arrived.
- *What the server keeps.* The way itself: the distance left told to the
  players (0x4619), the current by the route at a station of two kinds
  of current, the segments' order and their states, the route's line on
  the map. It throws, holds and opens nothing the interlocking has: no
  junction bound to a switch, no unit bound to a signal. Track outside
  the graph (a junction with no switch, a signal with no unit of the
  interlocking) is held and opened the older way, in the same route.
- *The end of a way.* Run to its end: nothing is cancelled, the train's
  passing frees the routes behind it. Given up (`route <train> cancel`,
  a segment cancelled, the train deleted): its routes are cancelled the
  interlocking's way, with the time delay when a train is on the
  approach (3 min a train route, 1 min a shunting one); the older hold
  of the junctions «N s more» is not made. A way asked again keeps the
  routes it has and asks only what is new; one that changed cancels what
  the new way does not keep. A segment cancelled back to the previous
  one's end keeps that part's routes.
- *What it answers.* A way is refused, with the interlocking's words,
  where a station's signal on it has no route of the table along it
  («у централизации нет маршрута от светофора Ч (Брюховецкая) по этому
  пути следования; от него есть: …»), where a route's check has a
  reason that does not pass (a hostile route, a blocked section), where
  a switch outside the routes is locked, blocked or under a train. A
  reason that passes (a section occupied, the stretch's direction) puts
  the route into the interlocking's queue and the answer says so; the
  server's own waiting list is used only for what its older check
  finds. The map's preview says the same before the click.
- *A reception by the invitation signal* through these commands is
  refused: in the interlocking it is a responsible command (a reason,
  two steps, the button held), given at a dispatcher's console.
- *Kuban, measured.* The 828 station routes of the route database give
  1 656 ways (both directions): 1 523 lie along the table's train
  routes, 102 along its shunting routes only (from shunting signals),
  31 pass a signal no route leaves along the way (Краснодар-1 «ЧМII»
  12 and «ЧМI» 1, Тимашевский обход «Н» 8 and «Нд» 8, Ведмидивка «Ч» 1
  and «ЧД» 1): those segments wait with the reason. None is off the
  graph.
- *Checks.* `openrts.signalling_route` (`test_way`: the way from the
  stretch onto a track, through a station to the next one, from a
  signal with no train, from the throat with a switch alone, the even
  way, a shunting order past an entry signal, off the graph; the routes
  asked by their numbers; the command's text keeps the number).
  `openrts.content.signalling_server` on Kuban: the console's route of
  a train is asked of the interlocking and stands from the entry
  signal, the unit open, the route's switches locked in the game, none
  of them held by the server; asked twice it stands once; cancelled, the
  signal closes at once and the route is released in the interlocking's
  3 min; set again, a train the server drives runs in and the route is
  released behind it; a route without a train from the signal and its
  cancel; a shunting order past the entry signal refused; the station
  paths' numbers above (at least 95 of 100 with routes); the console's
  throw of a switch locked in a route refused with the route's name. A
  live run of the server: `route 1 <signal>`, its cancel, `segment 1
  2034` («Ч => 2 путь»), its cancel, the next segment waiting for the
  cancel's 3 min and then set by itself with its switches thrown.
- *The stage's «Done when» list.* Without the option the server's tests
  pass with the same numbers (`server_test`, `content.server_kuban`,
  `signal_test`, `path_test`, `track_test`); the interlocking's own
  tests, the game time, the instances, the tick's order, the unknown
  occupancy, the confirmations and the dependencies are parts 1 to 3;
  the live run on Kuban with routes from a console and by segments is
  above. Not done: `TrackTraveller::leave` and `Train::step` still write
  the junctions' `occupied` and `clearance` (the trains' code is its
  author's; the interlocking takes its occupancy from the trains'
  places and does not read those flags), and `game_server.cpp` keeps
  its older routes for the server without the option.
- *Not yet.* The interlocking's state in the server's saves. The
  segments' line still counts the interlocking's switches as thrown
  («переведено стрелок: 5 из 5») while their route waits. A player's
  own throw of a switch from the cab is as in part 2 (followed where
  the switch is free, stopped by the game's lock where a route holds
  it). The server's commands are above every seat: a route asked at the
  server's console is set at a station a ДСП holds too, and the journal
  names the server.

**State (2026-12-20): diamond crossings.** Built, not yet released. A
tester on the server saw two opposing routes over a diamond (глухое
пересечение) at Новокузнецк-Восточный set at once, both signals open.
The rule now, for every route and every mode: over a diamond only one
way at a time.

- *Found by the geometry* (`simulation/diamonds.hpp`, `find_diamonds`,
  once per `TrackNetwork`: `network.diamonds()`): two TDB vector nodes
  whose centre lines cross in plan, with no junction between them, at
  the same height (within 1.5 m: a flyover or a bridge over a track is
  not a diamond; the lowest flyover on the installed routes is 5.7 m
  apart, every diamond ±0.00 m). Left out: crossings under 1°; two
  nodes that leave one junction and meet nearer it than they foul each
  other (a switch's legs, its own section's business: one at Lviv at
  1.5°); the tracks of a turntable (a node joined to end nodes only: its
  diameters cross at the centre, no route runs over them). Where a route
  has CrossoverItems, each pair is a diamond too; a pair whose lines do
  not cross in the geometry (double slips drawn so) is kept, the author
  marked it.
- *Its span* on each track: as far as the other track's axis is nearer
  than 4.1 m (the turnouts' fouling rule, two vehicles of the 3.4 m CIS
  gauge on axes 4.1 m apart keep 0.7 m between them). For straight
  tracks at an angle θ that is 4.1 / sin θ either way of the crossing
  point: 37 m for a 1/9 diamond (6.3°), 20.7 m at 11.5°, 4.1 m for a
  square one; at most 150 m, never past the node's ends; the other
  track's neighbouring nodes count (a span over a node's end goes on).
- *The interlocking* (`--signalling-route`). The builder cuts the
  track's edges at each span's ends and keeps the two spans' edges as a
  **crossing** (`Infrastructure::crossings`, each route's passes in
  `crossings_of`). The sections stay as they were: making both spans
  one section was tried and dropped, on Novokuznetsk it joined chains
  of slips into sections of 13 and 16 switches and one section across
  two stations. A route is not set while a route holds a section of the
  other side's span («враждебный маршрут Н → 3П») or a train stands on
  that span («секция 3П занята (поезд 2002)»): as for a section held or
  occupied on its own way, a console's ask is refused with the reason,
  the server's own waits in the queue. A route set before a train came
  onto the other side does not open its signal till the train is gone. The infrastructure's text carries `crossings`, and
  the hash changes with them: **the consoles have to be updated with the
  server** (one built before reads «built by another version»).
  `RouteBuildOptions::diamonds` off builds without them (for comparing).
- *The server's older routes* (without `--signalling-route`): a way over
  a diamond is refused while another train's route or a route without a
  train holds the other track's span (from its train's rear on; a route
  given up keeps it while it is held after, 3 min with its train before
  it), or a train stands on it: «маршрут поезда %s пересекает этот путь
  на глухом пересечении», «маршрут %s (без поезда) пересекает…», «поезд
  %s стоит на глухом пересечении этого пути»; the map's preview shows it
  with the plate of a hostile route or of a train. This is in
  `leg_blocked`, so it holds for every way held through it: the
  console's routes, the map's, segments, routes without a train, the
  mods'. RTS's plain hand route by length (0x4619 with no route system)
  checks no other route at all, as before. With the interlocking the
  check is the interlocking's.
- *The paths' reservations* (`simulation::Dispatcher`): a path's
  authority stops short of a diamond's span while another path's
  reservation (from its tail to its authority) or a train covers the
  other track's span; the junctions reserved past it are let go, and
  `blocked_by` names the train.
- *A trainer's line* (`--signalling-line`) is a made-up line with no
  track geometry: it has no diamonds unless its author puts one in
  (`RouteTrack::diamonds`).
- *The installed routes* (`openrts-signalling --root <game> --route <r>
  --diamonds`, read only; `--no-crossings` builds the interlocking
  without them, `--items a,b,…` takes the TDB items of signals and
  checks their routes in pairs). «Checked»: diamonds with a pair of
  routes, one over each track, that share no section and want no switch
  the other way, so only the diamond stands between them; set in a fresh
  interlocking, the first standing, the second asked:

  | Route | Diamonds | of them CrossoverItems | items only | flyovers left out | turntables left out | checked | both stood before | after |
  |---|---|---|---|---|---|---|---|---|
  | Chernyshevsk_RTS | 37 | 32 | 0 | 4 | 0 | 34 | 33 | 0 |
  | DZHD | 0 | 0 | 0 | 0 | 0 | 0 | | |
  | Kievskij_hod_RTS | 119 | 69 | 49 | 17 | 178 | 70 | 62 | 0 |
  | Kuban_RTS | 7 | 7 | 0 | 0 | 0 | 7 | 6 | 0 |
  | Lviv | 82 | 25 | 0 | 20 | 1 | no interlocking (no stations in its files) | | |
  | Malohitovka | 0 | 0 | 0 | 2 | 153 | 0 | | |
  | Novokuznetsk | 36 | 36 | 0 | 8 | 0 | 35 | 35 | 0 |
  | Pavlovsk_RTS | 15 | 11 | 3 | 13 | 0 | 11 | 9 | 0 |
  | Stepy_Priazovya | 14 | 9 | 0 | 0 | 0 | 14 | 14 | 0 |
  | TestRoute_RTS | 4 | 3 | 0 | 0 | 0 | 0 (no routes over them) | | |
  | Uspensk_RTS | 34 | 23 | 0 | 3 | 460 | 34 | 33 | 0 |

  The rest of each route's diamonds have no such pair: every pair over
  them shares a section or wants a switch the other way (a double slip
  whose ways are all in one switch section: Kiev 44, Pavlovsk 3), or a
  side has no route. Every diamond lies inside the interlocking's graph.
  The geometric-only diamonds looked at are the centres of double slips
  (21.1 m nodes at 6.3°) and scissors crossovers (75 m at 12.6°), each
  between four junctions, and a few long tracks crossing at grade.
- *Новокузнецк-Восточный.* The tester's place is diamonds 4 and 5 of
  the route's list, the double slips in sections 9СП (TDB nodes 482 and
  486) and 31СП (513 and 515), 6.3°, spans of 21.1 m (the slips'
  whole centre pieces). Their signals' routes over the two tracks of one
  of them, in pairs: 289; the first stood alone in 195; the second stood
  too in 153 before (НТ → 6ГП with Н → 4БП, НТ with ЧБ4 or ЧБ5 → 14П(2),
  ЧБ1–ЧБ3, ЧГ1, ЧГ2, ЧГ4, ЧГ5 → за М31 with Н or ЧБ4/ЧБ5, Н → 1ГП with НТ
  → 6ГП or ЧГ4/ЧГ5 → за М31, ЧГ1 → К474 with НТ, Н, ЧГ4, ЧГ5), in none
  now. The tester's T_Always_W and route-indicator heads are no signals
  of the interlocking.
- *Checks.* `openrts.path` (`test_diamonds`: two tracks crossing at
  0.2 rad found as one diamond, spans 20.7 m either way; at +6 m a
  flyover, no diamond; the Dispatcher: the second path held short of the
  span while the first's reservation or a train covers the other track,
  let on after). `openrts.signalling_route` (`test_diamond`: the
  one-station line with its tracks 3 and II crossing; the sections as
  without it; the crossing read back from the text with the same hash;
  НД → IIП refused while Н → 3П stands, set once it is cancelled; a
  train on track 3's span closes НД; the server's route waits under it
  and is set when it is gone). `openrts.server` (`diamond_routes`: the
  map's routes over a diamond refused while the other track's route
  stands or is held after being given up, and while a train stands
  there; in Russian too; set after).
- *Not yet.* The diagram does not draw a plain diamond as such (its two
  tracks' lines cross as they lie); a double slip it draws as one symbol
  since 2026-12-20 (stage 1a, «double slips»). A train passing a red
  signal onto a diamond is seen only by the occupancy.

### Stage 1a: the station diagram builder

**Builds.** `diagram/` layout (`slice`, `build`, edits as constraints),
the stations, tracks and parks from labels and `.rtsdb` (derivation step 4,
in `signalling/derive_stations.cpp`), `openrts-signalling --layout <station>
--png` for checking.

**Files.** New: `include/openrts/diagram/layout.hpp`,
`diagram/src/{slice,rows,columns,crossings,edits}.cpp`,
`diagram/CMakeLists.txt`, `tools/signalling-check/`, `tests/diagram_test.cpp`.

**Done when:**
- synthetic stations (through, junction, terminal, with a hump) laid out
  with no crossing that the topology does not force, I/II in the middle;
- Краснодар-1 on Kuban laid out with no hand edits: every switch and track
  placed, both real crossings kept, at most 8 extra crossings (the
  prototype's) — then fewer as the crossing pass improves; within
  151 × 33 cells; under 200 ms;
- an edit (track up, switch along) survives a rebuild; an edit on a removed
  object is reported;
- the park's cut has stubs to its neighbours;
- every station of Kuban and Uspensk lays out without an error (counted);
- labels: on Краснодар-1 whole at 1920 × 1080 and on each of its parks, no
  two labels overlap (the builder's count), track numbers and signal
  letters at 13 px or more at 100 % scale.

**State (2026-12-18).** Built, not yet released.

- *What there is.* `signalling/derive_stations.cpp` (its own target
  `openrts_signalling_derive`, so that `openrts_signalling` does not link
  simulation and formats): the stations, their tracks, platforms and parks
  from the track labels, the platforms and the `.rtsdb` tracks; a Roman
  main track joins its Arabic twin (I = 1 where they share 60 % of the
  shorter). `diagram/src/{slice,rows,columns,crossings,labels,edits,build,
  write}.cpp` with `include/openrts/diagram/builder.hpp`;
  `openrts-signalling` (`--stations`, `--layout`, `--all`, `--png`,
  `--png-folder`, `--parks`, `--json`, `--edits`); the tests in
  `tests/diagram_builder_test.cpp` (`openrts.diagram_builder`,
  `openrts.content.diagram_builder`).
- *The whole station is an overview.* Its labels hide by the zoom, as the
  АРМ's sheet 46 does; a park's view shows them all. The labels' room is
  kept only where a park's view takes them (a park's tracks and the throats
  next to it, at the park's scale: half the reference room), and everywhere
  at a station with no parks. A track's number always fits its own piece.
- *A console's own layout* (`BuildOptions`, `console_spacing`; since part
  3 of stage 1). The overview packs a station for a picture; on a console
  its lamps and texts were pressed into one another. With a unit given the
  builder lays the station for a console: the columns `xscale` and the
  rows `yscale` units apart (1.5 and 2.2), so a lamp and a letter are small
  beside the track's intervals, as on a console drawn by hand; every label
  (a signal's head and name, a switch's number, a track's) has its room at
  that unit and at any larger one; a band between two rows holds the
  labels of the row over it and of the row under it one above the other;
  a neighbour's name stands over its stub from the stub's end inward and
  takes no width. The layout carries `scale: [xscale, yscale, unit]`;
  `diagram::draw` takes `DrawOptions::xscale` (the unit sizes the glyphs,
  the columns are `xscale` units apart; a switch's gap keeps its size on
  the screen). `openrts-signalling --console` shows it. Found on the way:
  a row's order that contradicted a piece (two ways into one switch on
  its row) was dropped only after the labels' room between that piece's
  ends; it is not asked now.
- *Rows.* The stations' axis is solved with every piece a spring as stiff as
  it is short, so where a loop's lengths disagree (a wye, a bypass) the long
  pieces stretch and no short one turns against its way. The units a
  switch's two branches lead to lie on different rows; a slip's four
  switches take two rows on each side, so its lines cross as an X (a
  double slip: one symbol since 2026-12-20, below); a switch's branch
  that leaves it level keeps a column level.
- *Done when, point by point:*
  - synthetic stations (through, junction, terminal, a hump's ladder, two
    parks): no extra crossing, no bad switch, no label overlap, I below II
    in the middle — holds;
  - Краснодар-1 with no hand edits: 146/146 switches, 78/78 tracks,
    143/143 signals, both real crossings kept, no bad switch, 80 ms — holds;
    12 extra crossings (aim 8) and 161 × 34 cells (aim 151 × 33) — not
    met. All 12 are in one throat where the parks meet: connectors across
    8–15 rows;
  - an edit survives a rebuild (track 3 a row down, a switch two columns
    along, the station grown by a siding); an edit of a removed object is
    reported and changes nothing — holds;
  - a park's cut has stubs to its neighbours, named outward — holds;
  - every station of Kuban (14) and Uspensk (24 laid out, 14 places with no
    track of their own: block posts, borders) lays out with no error, the
    slowest under 120 ms — holds. Kuban has no bad switch at any station;
    Uspensk has 8 left (from 51): four switches whose branches both go on
    along their row while the rows beside are taken, two tracks that leave
    their switch at once on a diagonal toward another row, a slip of three
    switches, a dropped pure diagonal;
  - labels: each of Краснодар-1's four parks with no overlap, none on a
    lamp, no neighbour's name across a track; fonts 14.3/13.4 px — holds.
    The whole station at 1920 × 1080 is an overview now (this aim is
    dropped).
- *Успенская.* 267 × 32, 20 real crossings of which 4 kept, 72 extra: the
  same cause as Краснодар-1's throat. 69 of the 72 involve a connector across
  two rows or more, 62 of them one of 20–60 m across 7–14 rows: the
  switches of one throat sit on the rows of the tracks their stems lead to,
  far apart. The station's own 20 real crossings make it worse: a track
  above the yard at one end and below it at the other has one row. Next:
  split a unit where it crosses others on site, or let a ladder's switches
  take the rows between.
- *The edits file* (`signalling.json5` of the route or the dispatcher's
  own; by name, never coordinates):
  - `track:N` with `row` (± rows) or `label` (its text);
  - `switch:N` with `column` (± columns), and `place: "tile_x,tile_z,uid"`
    to find it after its number changed;
  - `signal:NAME` with `hide`;
  - `exit:BEYOND` with `label` (the neighbour's text);
  - `section:NAME` with `label`: the builder's section renamed (several to
    one name make one section, «37-43СП»). The builder's names: «NП» a
    track, «nСП» a switch, «<entry>П» the piece at an exit, «К<tdb>» the
    rest. The routes take the names the diagram has; there is no list of
    their own.
- *What stage 1 needs to show these diagrams with the players' trains.*
  The interlocking's sections join the diagram's pieces by
  `LayoutSource.pieces` (the TDB node and its from–to); the same key gives
  the occupancy (a train's TDB node and offset → a piece). Switches by
  `LayoutSource.switches` (junction and place), signals by their TDB items;
  `write_layout` writes all of it into the JSON5. One source of names: the
  builder's patterns, renamed by the edits file; stage 1 keeps the patterns
  and cuts the sections at signals and fouling points, so the diagram's
  pieces take their sections from the interlocking (its state, part 1).
  Where to build: on the server when a line starts (0.1 s for Краснодар-1)
  and sent to the consoles, or ahead as files. The author's edits file per
  route.
- *Planned (the user, 2026-12-22; no date):* the console writes the
  diagram it built for each station into a file of its own, to look over
  one station apart and correct it by hand (through the edits file above,
  so the builder's later fixes still reach it). The general algorithm
  comes first: a station's layout is fixed there, not by hand.

**State (2026-12-20): double slips, lines kept whole.** From the testers'
pictures of Uspensk: at Усть-Богородск a double slip (switch 11 at М9)
drawn as two strokes at once, a short track at 27 hanging joined to
nothing, tracks 13–26–34 and the line to М12/22 crossing with no switch;
at Успенская-Новая two double slips not read, their lines crossing all
over the throat.

- *Causes.* (1) A line ended where a piece a little shorter than a body
  (140 m) stood between a double slip and a switch whose minus it is
  (Усть-Богородск: 139 m from the slip to switch 11, 133 m on the way to
  М12): the walk that joins the bodies in line stops at 160 m, and the
  slip's 21 m and the piece came to 160.4 m. With no row of its own the
  piece took the row the geometry found nearest, over tracks 15 and 19;
  switch 11 took the upper line's row, so both its branches went down at
  once — the two strokes — and the piece at the slip looked unjoined; the
  line to М12 was walked onto track 20А's row, and its long diagonal
  crossed track 13. (2) A body that curves away further on (toward a
  stretch) was not joined to the line it begins in line with: its offset
  was measured at its far end only; the line of tracks 7 and 9 fell into
  three rows and the second slip's two lines swapped their parts. (3) A
  slip's four switches were moved by a pass whose result hung on the
  order it met them.
- *Fix (general, no station named).* A run of 40 m or more that stays
  within 2.5 m of a body's line all along joins its unit, and the walks
  go on from it; a body joins the line it begins in line with if its
  first 60 m stay within 3 m of it. A double slip is found by the
  geometry: four switches whose branches (pieces up to 45 m) lead to the
  two across, two opposite pieces crossing on site, and those two going
  straight on from the stems at all four switches (a scissors
  crossover's crossing pieces turn off: it is no double slip). Its level
  line is the through piece along the tracks around it, and must be one
  unit through the slip; otherwise (and for any other slip) its switches
  go by the geometry, the two on each side on different rows. The
  symbol: the level line's two switches on its unit's row, the crossing
  line's a row over it at the end it comes from above and a row under at
  the other, each end's two switches in one column, the ends two columns
  apart; the crossing line's X passes the level row with no order kept
  there. A unit beside a slip keeps a free row between it and the level
  line (the rows' order with a gap of 2), so slips in a chain (one
  diagonal through two slips, Успенская-Новая) have their linking
  switches on the row between.
- *Handedness.* The builder never used a switch's handedness: rows and
  sides come from the geometry, the way the tracks lie. No station needed
  it.
- *Counts* (every installed route, each station as its console gets it;
  extra: drawn crossings that are no diamond or slip centre; overlaps:
  pieces over one another; bad: switches whose ways do not part):

  | Route | extra before | after | overlaps before | after | bad before | after |
  |---|---|---|---|---|---|---|
  | Chernyshevsk_RTS | 83 | 23 | 81 | 20 | 4 | 5 |
  | DZHD | 0 | 0 | 0 | 0 | 0 | 0 |
  | Kievskij_hod_RTS | 280 | 85 | 150 | 57 | 9 | 5 |
  | Kuban_RTS | 24 | 5 | 1 | 1 | 0 | 0 |
  | Lviv, Malohitovka | 0 | 0 | 0 | 0 | 0 | 0 |
  | Novokuznetsk | 79 | 28 | 104 | 29 | 7 | 1 |
  | Pavlovsk_RTS | 65 | 36 | 65 | 37 | 5 | 1 |
  | Stepy_Priazovya | 30 | 4 | 16 | 12 | 1 | 0 |
  | TestRoute_RTS | 0 | 0 | 6 | 6 | 0 | 0 |
  | Uspensk_RTS | 108 | 5 | 57 | 11 | 8 | 1 |
  | all | 669 | 186 | 480 | 173 | 34 | 13 |

  Усть-Богородск: extra 1 → 0, overlaps 11 → 1, bad 2 → 0;
  Успенская-Новая 8 → 0, 2 → 0; Успенская 70 → 3; Новокузнецк-Восточный
  26 → 11; Краснодар-1 13 → 0 (for 44 rows, were 34). 68 stations
  better, 11 worse in one count or more, most by one to three; the most:
  Pavlovsk's ИВЦЖТ (extra 7 → 16, a yard of long connecting lines where
  ladder leads of 40–100 m now join their tracks' lines).
- *Not changed.* The switches' numbers (by their place along the
  station), the sections' names and so the routes: the infrastructure's
  hash is the same, and servers and consoles need not be updated
  together. A console draws the layouts its server sends, so a station
  looks new once its server is.
- *Checks.* `openrts.diagram_builder`: a synthetic double slip laid as
  an author builds one (four switches, four pieces of about 21 m, the
  level line on past a piece of 129.5 m to the switch whose minus it is)
  drawn as one symbol, in the overview and in a console's layout: the
  level switches on one row, the crossing line's a row under and over,
  each end's two in one column; the piece behind it level and joined at
  both its ends; its centre the one crossing; nothing over anything
  (without the slip pass it fails: two extra crossings, an overlap).
  `openrts.content.diagram_builder`: Краснодар-1 within 4 extra
  crossings (was 14), 46 rows (was 35), 150 columns (was 170).
- *Places that are no stations* (the derivation, from a tester's
  Chernyshevsk: «Снятая К/С Лопухи», a mark the author put on a stretch,
  became a station with two stretches of its own). A place with tracks
  but no switch in its area is no station: a stop or a mark on a stretch;
  its areas are laid again without it, so its neighbours meet. Gone:
  Chernyshevsk «Снятая К/С Лопухи» (72 → 71 places), Pavlovsk
  «Ильичёвск-I (парк Авиагородок)» and «Ильичёвск-II (парк Взлётная)»
  (44 → 42), Stepy_Priazovya the 21 «З.П.» stops and «Лугова[1520]»
  (73 → 51); the other routes' lists are as they were. These three
  routes' infrastructure changes with it (its hash too): their servers and
  consoles are updated together. `openrts.content.diagram_builder` checks
  Chernyshevsk: no «Снятая К/С Лопухи», every place with tracks has a
  switch.
- *Left.* A plain diamond is still drawn as its lines lie. On Власово a
  crossover's short stroke between I and II lies over the shunting
  signal М4's head (labels keep clear of labels and lamps, not of
  pieces). Names that are one station's parks and sidings
  («Нижневолжск (Порт)», «… ППЖТ.2», «… ЭЧ», «… ППЖТ1» beside
  «Нижневолжск»; their areas meet with no entry signal between) are
  still places of their own: as parks of one station their tracks'
  numbers clash (ЭЧ's 1 and 2, the port's 40–49), which the sections'
  names need settled first. (Block posts: see the next block.)

**State (2026-12-20, later): block posts, stretches, the station window.**
From the testers' requests 2026-12-20-4 and -5 and a newer Uspensk a
tester sent (his track database only, checked in a scratch copy, never
shipped).

- *Block posts* (блокпосты). A place named «… пост N км» («Путевой пост
  1009 км» on a platform or a label; «ПОСТ 1009 КМ» in the route database
  is the same post, one place under both spellings) with no track of its
  own is a block post. Its area begins at the switches within 250 m of
  its mark (the mark often stands on a stub of its own, or past the
  post's signal) and ends each way at the first train signal of any kind:
  its own signals. It splits its stretch in two, each with its own tracks
  and block; it is a place of the line like a station (the places list, a
  ДСП's seat, automation). A post with no switch in its area is no place.
  Uspensk: before, 1 («ПОСТ 912 КМ», from the route database, no
  switch); now 6 — Путевой пост 1024, 1009, 955, 947, 912 and 890 км,
  each with its switch and 3 signals. «Усть-Богородск — Красная Горка» is
  now «Усть-Богородск — Путевой пост 1009 км» (I, II) and «Путевой пост
  1009 км — Красная Горка» (I); the stretches from a station back to
  itself (Усть-Богородск, Красная Горка, Курганниково, Разъезд Луково,
  Лесногорск, Песчаная Балка) are gone: each of those stations gave up
  exactly one switch, the post's junction out on the line, none of its
  own. The other routes have no such names. The timetable model and the
  trainer's remarks take a post as passed, not called at: no «no track
  with a number» (it was the one serious remark on Uspensk), no «no
  platform», no «no train calls at it».
- *Stretch tracks' names.* A double track's I and II come from its block
  signals' way, else from the entries at its ends; an end where every
  track's entry faces the same way (a block post's IН and IIН) says
  nothing while the other end tells them apart; else the track's number
  in its signals' names («IН», «IIЧ», «8-II»: odd runs the odd way). Two
  stretches named I and III became I and II: Uspensk «Путевой пост 955 —
  947 км» (was «Курганниково — Разъезд Луково») and Chernyshevsk
  «Бахметьево-2 — Совхозная».
- *A yard of no station is no stretch* (2026-12-20-4, «Перегон
  Успенская — Успенская»; reproduced on the tester's track: a new yard
  6–11 km past Успенская's last track, no label and no route-database
  track names it; its 23 switches went to the nearest station and its
  tracks between them became a stretch of 33 «tracks» that the console
  chose as the station's own). A run of blocks with no train signal of
  its own from a switch outside every area back to that switch's station,
  or to another such switch, is no stretch (a run on to another station
  or to the line's end stays: a line with a junction out on it). And a
  station's two stretches on its console are, each way, one to another
  place before one to the line's end; then the most tracks. On the
  tester's track Успенская shows «Успенская-II —
  Успенская» and «Успенская — Путевой пост 1024 км»; ours shows
  Успенская-II on the left too (was the line's end), Калуга-2,
  Березовский, Козелкино, Брянск-Льговский, Синезёрки and others on
  Kievskij their neighbours (were stretches back to themselves),
  Междуреченск «Карай», Нижневолжск «Агрогородок» and «Лошкарёв».
- *No stretch from a place back to itself*, by any rule (found in the block
  posts' results: Kievskij's new «Сухиничи-Главные — Сухиничи-Главные»).
  Kievskij had 24 such, Chernyshevsk 3, Novokuznetsk 2, Pavlovsk 1: each
  a run of blocks from a station's track to switches outside every area (a
  crossover out on a double track, a junction the route names no place
  for) that were given to that same station. Three rules: such a switch
  goes to the station whose area is nearest along the track (it went to
  the first station with any part of a piece next to it: a 15 km piece
  with Синезёрки's area at its far end named a switch at its near end
  after Синезёрки); a run into such switches goes on through them the
  straight way where it or the run past them would lead back to the
  station they were given to, both with train signals of their own
  («Ямполь — Ямполь», 3 blocks to a crossover 3.6 km out, and «Неплюево
  — Ямполь», 4 more, are «Неплюево — Ямполь» of 7 a track; 34 runs
  joined on Kievskij, 3 on Chernyshevsk); and a run still back to its
  place by such switches at one end leads there to the line's end on the
  consoles, one so at both ends or at neither is no stretch (2 on
  Kievskij, 1 on Pavlovsk: ИВЦЖТ). Kievskij's double-track line is now
  whole from station to station (Навля — Холмечи 18 blocks a track,
  Холмечи — Суземка 13, Зернове — Хутор-Михайловский 19 and 18, Березовский
  — Козелкино 16, Брянск-Льговский — Синезёрки 12), its right side of
  Брянск-Орловский «Брянск-Льговский» (was «Полпинская»), of
  Брянск-Льговский «Синезёрки» (was «Свень»); Chernyshevsk's Лесной
  Посёлок — Агрогородок — Нижневолжск whole; Novokuznetsk's Мыски and
  Кийзак runs lead to the line's end.
- *An entry missing from the route's data* (the tester's Разъезд 997 км
  picture: his track database has no «Ч», «Н2», «Н3» there; the area ran
  on over the stretch to Преображенская's «Н», which faces away, and the
  stretch «Разъезд 997 км — Преображенская» was gone). An area also ends
  at a block signal facing into the station when the next entry or block
  signal on, facing it too, is a block signal (a stretch's) with no
  switch between; one block signal in a throat with the station's entry
  behind it is passed as before. On the tester's track both stretches of
  Разъезд 997 км are back (I, 5 blocks to Преображенская). The switch
  condition came with the block posts' review: without it the rule also
  stopped areas at signals the route's files give a block signal's
  function inside stations and yards (Kievskij's Сухиничи-Главные: an
  unnamed one before its depot, whose switches then went back to the
  station and made «Сухиничи-Главные — Сухиничи-Главные»; Chernyshevsk's
  narrow gauge: unnamed ones before the passing loop between Узкоколейная
  and Озёрное, whose two tracks then were a yard of no station, so
  «[УЖД] Узкоколейная — [УЖД] Озёрное» was gone; repeaters «ПН», «ПЧ» on
  Совхозная, Озёрная, Навля). That stretch is real: the two places'
  tracks and platforms, and between them single track of several km with
  block signals and an unnamed 436 m passing loop (two TDB pieces between
  the same two switches); it is back (I, III: no signal there tells their
  way). With the condition the rule stops only where a plain line runs on;
  Сухиничи-Главные, Узкоколейная, Озёрное and Pavlovsk's Немцово are as
  they were before the rule, and Разъезд 997 км keeps both stretches.
- *His track against ours* (for checking only): his trainer counts 27
  stations, 840 switches, 967 signals; ours with his two files 32 places
  (with the 6 posts), 840 switches, 971 signals, 52 remarks (1 serious).
  His platforms say «Путевой пост 948 км», «911 км», «Разъезд 929 км»
  where ours and our route database say 947, 912, «Разъезд 928 км»: our
  route database against his track leaves «ПОСТ 912 КМ» and «РАЗЪЕЗД 928
  КМ» as places of their own. Only his track database and its index came;
  his world files may differ from ours.
- *The station window* (2026-12-20-4, second half). The stretches' cells
  under the diagram take what they need up to what leaves the diagram 55 %
  of the room (at least 220 px where the window has it); more of them
  scroll in their own box; the two cells stand one under the other where
  they do not fit across (they were drawn over each other), and a cell
  wider than the window scrolls sideways. «Перегоны: свернуть» on the
  toolbar folds them to one line (each stretch's name, each track's
  name and control arrow, and the words while a change waits),
  «Перегоны: развернуть» brings them back; the choice is kept in the
  windows' layout file, and a consent asked of the station unfolds them.
  At 1280×720 folded cells leave the diagram the panel.
- *Infrastructure hash.* Changes on Uspensk (posts, names, sides),
  Chernyshevsk, Kievskij_hod, Novokuznetsk and Pavlovsk (sides, yard runs,
  areas); with the places that are no stations above, also
  Stepy_Priazovya. Kuban, DZHD and TestRoute are as they were. Those
  routes' servers and consoles are updated together. The fixes from the
  block posts' review change Chernyshevsk, Kievskij_hod, Novokuznetsk and
  Pavlovsk again; Uspensk, Stepy, Kuban, DZHD and TestRoute keep that
  build's hash.
- *Checks.* `openrts.content.signalling_route`: Uspensk has its six block
  posts, each with one switch and three train signals and a stretch each
  side; no stretch from a station back to itself; every two-track stretch
  is I and II; «Усть-Богородск — Путевой пост 1009 км» two tracks,
  «Путевой пост 1009 км — Красная Горка» one; and every installed route
  builds with no stretch from a place back to itself. `openrts-signalling
  --stretches` prints a line's places, stretches, hash and how many runs
  were joined or left out, `--near «text»` a mark's switches and signals.

**State (2026-12-20, round 3): throats, the wye, slips, labels, parks.**
From the testers' remarks on Uspensk (Озёрное-I, Лесногорск, Усть-Богородск,
Власово) and the developer's decision on Нижневолжск. Before and after:
every station of every installed route laid out at the console's spacing.

- *Signals by their throats* («маршрутные и выходные съезжают в сторону
  центра»). A track's body takes its spare length in its middle piece;
  its pieces toward its ends are drawn as short as connectors, so an exit
  or a route signal stands next to the switch it guards (Озёрное-I: НI by
  switch 8, Н2 by 12; Лесногорск: ЧI by 11, НМI by 38), not out toward the
  middle of its track. A stretch's exit stays on the row its ladder leads
  to (Озёрное-I's to Озёрное-II leaves on track I).
- *A wye is a triangle* (Озёрное-I, tracks 27, 27А, 27Б, 27В). Where the
  pieces round a loop cannot all agree on their way along the station,
  the loop now breaks where it agrees least: the switches whose stem lies
  along the station's way there are related first, those across it (the
  wye's apex, its tail) last. The apex's two branches then part along the
  station, one each way, and the apex stands between the wye's two
  switches on the line, on a row of its own; its tail leaves level. The
  switches' numbers keep the plain order's way (the pieces in their
  order, as before): with the new order for them too, 1 station on
  Kuban, 3 on Uspensk (Успенская-II 66 of its 71 switches) and several on
  Kievskij_hod (Балабаново all 26) were numbered anew, and those routes'
  hashes changed. Озёрное-I's wye: base switches 11 and 13, apex 15.
- *Double slips drawn along their X* (Усть-Богородск 27/29/31/33,
  17/19/21/23: short bracket-shaped pieces beside track 5). A slip's two
  curves are drawn along its X, meeting at its centre, not as level pieces
  off it with gaps at both ends; their meeting is no overlap.
- *A dead end's length.* A siding that ends at a stop is drawn at least
  its length / 90 m columns long (1 to 5): 37's 228 m siding at
  Усть-Богородск was one column and hung off its switch. The only signal
  of a dead end stands by the switch and the slack goes past it, to the
  stop, wherever the signal is on the ground (a tester, 2026-12-29:
  Ильичёвская ГРЭС's М5, 69 m from switch 13 on a track of 130 m, was
  drawn by the stop). Signals moved at 13 stations of 265.
- *Labels clear of the tracks' lines* (Власово: a signal's head over the
  crossover 2-4). The console's spaced layout gives every diagonal of a
  track room in its band, half a band at a time, as it gives the labels;
  a label stands before or after a diagonal, never on it. That room is
  laid after the rest is solved: a cycle it makes drops one of its own,
  never a track's or a row's constraint. Over all routes: labels over a
  track's line 1959 → 113 (the console's whole-station count at
  1920×1080); since this round's start overlapping labels 39 → 19,
  overlapping pieces 173 → 126; about 8 % more columns. `count_labels` reports the labels
  over a track's line (`on_tracks`), `openrts-signalling` prints it.
- *Parks under a station's name* (the developer's decision, 2026-12-20).
  A place named as another place and a suffix after a space or in
  brackets, whose area meets that place's (or another such park's of it)
  with no entry signal between, is a park of that station: «Нижневолжск
  (Порт)», «Нижневолжск ЭЧ», «Нижневолжск ППЖТ.2» and «Нижневолжск ППЖТ1»
  are Нижневолжск's parks. The park's short name is the suffix out of its
  brackets («Порт», «ЭЧ», «ППЖТ.2»; a first small letter made capital:
  «депо» → «Депо»). Its tracks take that name before their numbers
  («Порт 40», section «Порт 40П»), so the station's own tracks keep their
  plain numbers and no section name clashes. A park's former name still
  finds its station. A hyphen joins a name, not a park: Краснодар-1 and
  Краснодар-2, Москва-Пасс-Киевская and Москва-Сорт-Киевская, Успенская
  and Успенская-II stay stations of their own, and so does a name followed
  by a number alone («Успенская 2»). But a depot's or a track gang's place
  after a hyphen is a park of the station (МВПС, депо, ПМС, ТЧ, ВЧД, ПТОЛ;
  a dispatcher among the testers, 2026-12-30): Сеченово-МВПС,
  Михаиловское-Депо, with their own signals or not. A station of its own
  stays a place with main tracks of its own
  (Pavlovsk's «ИВЦЖТ МТБ» with II and III, Stepy's «Просяна Iм.Приклонського
  В.В.» with I). Names that only differ in spelling are no park but one
  station (below). Whatever its name, a place with no named signal, no main
  track of its own and one neighbour on all its ways out is that station's
  park too (2026-12-27: the testers' «Околицы-ПМС», the works' base behind
  Околицы's М7, was drawn as a stretch to another station with its block
  sections). Nobody could set a route there and no stretch lies between. A
  park not named after its station takes its name without the words both
  begin with («Павловск ВЧДЭ» of Павловск-I: «ВЧДЭ 21»). Seven joined so:
  Околицы-ПМС, Павловск ВЧДЭ (Павловск-I), Зенковская (Зеньково), БЖРК (Берёзка (БЖРК)), ПМС-191 (Червоноград-1),
  ТЧ-2 Миргород (Миргород-Товарний), Музей (Коляды).
  Of the 136 touching pairs 32 places joined by name:
  - Chernyshevsk (66 → 52 places): Нижневолжск (Порт, ЭЧ, ППЖТ.2,
    ППЖТ1), Михаиловское (ППЖТ), Порт-Михаиловское (ПОРТ), Прибрежная and
    Береговая (Элеватор), Староволжский (Депо, Пивзавод), Покровка (ДРСУ),
    Тимасовская (ГРЕС), Зеленогорск (ПМС), Чернышевск (Пищекомбинат).
  - Novokuznetsk (52 → 48): Мыски (Карьер, Склад, Элеватор), Калтан (ГРЭС).
  - Pavlovsk (42 → 33): Павловск-I (ТЧэ, ТЭЦ, ВЧДэ, ЭЧ), Ильичёвск-I
    (ПМС-37), Коромыслово (ДМВ), Околицы (ТЧэ), Новоданилово (В/Ч 65440),
    Немцово (В/Ч 38765). The two В/Ч are places of their own again since
    2026-12-29 (an access track with hand switches only, "An access
    track is no stretch").
  - Stepy_Priazovya (46 → 41): Просяна (Багаття), Успенская
    (Гос.Граница), Зернове (Елеватор), Вишнева (ВРЗ), Iловайськ (РПЧ-21).
  - Kievskij_hod, Kuban, Uspensk, DZHD, TestRoute: none.
  A joined station's diagram is bigger: Нижневолжск 227×45 → 322×61
  grid with 40 extra crossings (15 before), Павловск-I 91×18 → 176×25;
  their parks' own views show each park.
- *One station under two names* (`station_name_core`, 2026-12-25). A route
  may write a station one way on its platforms and another in its database
  or labels: «Водный» and «рзд. Водный», «Каспийск - Курорт» and
  «Каспийск-Курорт». Each spelling made a place, so one station was two
  consoles with half of the tracks each. Two names are one when they are
  equal without the place's kind before the name («рзд.», «разъезд»,
  «ст.», «станция», «о.п.»), without spaces round a hyphen and between a
  number and «км», in any case of letters, a Latin letter in a Cyrillic
  word read as the Cyrillic one («Cибирь»). And the places must be one on
  the track: their areas meet with no entry signal between, or lie over
  each other. The same name past an entry signal stays another station; so
  does a place with no track of its own (Lviv's «ст.Стрий»). The stations
  are then derived again with the spellings as one, so tracks, signals and
  switch numbers come out as if all were written alike; the name shown is
  the first one met (platforms, then the database, then labels), a halt's
  («ОП. …») giving way to the station's; every spelling finds the station,
  and a note names each pair. On the 11 routes of the test root and 12 of
  another installation 9 pairs, no other station changed:
  - Novokuznetsk (54 → 49 stations): Водный, Космический, Абагуровский,
    Атамановский, each with «рзд. …», and Сибирь.
  - Chernyshevsk (57 → 54): Каспийск - Курорт, Каспийск - Грузовой,
    Рзд. 1412Км.
  - Malohitovka_V (32 → 31): Новородниковый and its halt «ОП.
    НОВОРОДНИКОВЫЙ» on its main tracks IА and IIА.
  The routes' infrastructure hashes change, and the switch numbers of the
  joined stations; a timetable or an edit saved with a joined station's
  other spelling is to be made again. Сибирь's diagram has its track 20
  back, with one overlap at switches 20 and 24.
- *The 11 stations an earlier round made worse.* Against the layouts
  before the first round: ИВЦЖТ extra crossings 7 → 6 and overlaps 12 →
  2 (16 and 15 at this round's start); Сухиничи-Главные 59 → 17 and 43 →
  7; Тимасовская 21 → 5 and 19 → 2; Ямполь, Данилово, Промышленная no
  overlap left. Still worse than then: БЖРК - (overlaps 6 → 9),
  Краснодарская (extra 2 → 3), Сеченово-МВПС (extra 0 → 3), Брянск-Восточный
  (extra 0 → 1), and a bad switch (two ways leaving it the same way) at
  Промышленная, Тимасовская, Данилово, Сухиничи-Главные (2). A loop the
  orientation cannot agree on now leaves a bad switch at Успенская-II,
  Бекасово-1 (2), Брянск-Орловский, ИВЦЖТ and Ильичёвск-I, each with
  fewer extra crossings or overlaps than the other order gave.
- *Infrastructure hash.* Changes on Chernyshevsk, Novokuznetsk, Pavlovsk
  and Stepy_Priazovya (the parks); their servers and consoles are updated
  together. Kuban, Kievskij_hod, Uspensk, DZHD and TestRoute keep their
  hashes: the drawing's changes leave names and numbers as they were.
- *Checks.* `openrts.content.diagram_builder`: Озёрное-I's НI and Н2
  within 4 columns of switches 8 and 12, Лесногорск's ЧI and НМI of 11
  and 38; Озёрное-I's wye a triangle (15 between 11 and 13, off their
  row), no extra crossing, no bad switch; Усть-Богородск no extra
  crossing, no bad switch; Власово no label over a track's line or
  another; on Uspensk one label in 50 at most over a track's line.
  `openrts.content.signalling_route`: on every route each station's
  section names and every section key once; Нижневолжск's four parks, the
  port's tracks «Порт N», a section «Порт NП», a park's name finding its
  station; Краснодар-1/2, Москва-Пасс/Сорт-Киевская, Успенская and
  Успенская-II still two stations each.

**State (2026-12-21): Kuban's consoles.** What the testers found on
Kuban's consoles; the drawing only: names, numbers and the infrastructure
hash stay as they were on every route.

- *Ведмидивка: track 12 drawn across 34–28 with no switch.* Switch 28's
  plus runs 120 m to 34's minus with the shunting signal М20 on it; its
  minus runs through 32 to track 12. The signal on that connector stood on
  28's row (the run's nearer end), so 28's plus was drawn level beside its
  minus, which turned at once up to track 12's row, and the plus climbed
  to 34 across that row. Now a signal on a connector that must leave both
  its switches on a diagonal (at each, the other branch keeps the row or
  leads the same way to a nearer row), two rows or more apart, stands on a
  row between (`rows.cpp`, place_free_nodes), and the switches' branches
  past it go by the run's far end (choose_drawing). Ведмидивка: extra
  crossings 1 → 0; no other station on any route changed.
- *Староминская-Тимашевская: 47СП, 49СП, 53СП huge, 11Д–13Д long.* 47, 49
  and 53 stand within 90 m on the line from 1Д; 49's minus is 13Д, 800 m
  to the far side of a wye (11Д, 12Д, 13Д: the triangle the testers see in
  the game). Only 13Д's body ends at 49, so 49 went to 13Д's row twenty
  rows down and the line 47–49–53 was a «V» of two 19-row diagonals. Now a
  switch on its minus's track's row whose stem and plus both lead to
  switches on one row two rows or more away stands on their line
  (`rows.cpp`); 13Д is one long diagonal (it is the outermost track on
  site, the wye's far side). On the other routes the same rule narrowed
  some stations (Прокопьевск 106 → 89, Новокузнецк-Пассажирский 120 → 112
  columns) and widened two by a column; no count worse. The testers then
  saw 2Д crossing the branches of 49 and 53 with no diamond there: 2Д is
  47's other branch, leaving the line the same way, and on site it parts
  first and lies beside the line, the branches of 49 and 53 beyond it; with
  the line on 47's row 2Д's row lay between the line and those branches.
  Now, where the switch on the stem's side (47) leaves the line by its
  other branch the same way to a row between, that switch goes onto its
  track's row (2Д's, the track level from it), and the line past it: on
  the row of the plus's side switch's nearer branch when that is within
  two rows (53's to 59, so one of its branches leaves it level), else on
  the next row; the plus's side switch (53) with it, when its branches
  lead on past that row. The station: 148 → 111 columns, overlaps 4 → 0,
  extra crossings 2 → 0. No other station on any route changed by this.
- *Short tracks: Титаровка's 4, Староминская-Тимашевская's 9 and 10.* The
  columns keep the order along the station only within a row; a track
  alone on its row (Титаровка's 4 over II), or one whose first switch is
  pushed along by the track before it on its row (9А before 9), was pulled
  to its least length, its far switch before the other tracks' throats
  (Титаровка's 8 in column 20, 22 in 25; on site 8 is 185 m past 22). Now
  the final solution (with the labels' room) is followed by a pass over
  the station's tracks for trains (numbered, between two switches, an
  exit or route signal at each end): a switch at such a track's end that
  lies well inside (30 m) another such track's switches, on another row,
  is kept between them, and the columns are solved again; then a track
  drawn between its signals at under 0.6 of the station's median columns
  per metre is drawn at 0.6 of it, and solved again. Both are the weakest
  constraints; the new drawing is kept unless its extra crossings, bad
  switches and overlaps score worse than the first's, scored as
  `build.cpp` scores its two ways of drawing (`columns.cpp`). Титаровка:
  track 4 (11–8) 9 → 15 columns beside I's 16, switch 8 past 22;
  Староминская-Тимашевская: 9П and 10П 3 → 5 columns beside 8П's 8.
  On all routes the counts stay but at Хутор-Михайловский (extra crossings
  26 → 25, overlaps 11 → 12: a better score); the stations are about 2 %
  wider (Kuban 941 → 958 columns), most Брянск-Льговский 148 → 174 and
  Данилово 70 → 86, whose tracks 6, 8, 10 now take their length. The two
  more solutions and the crossings counted twice more make a station's
  build slower, up to about twice for the biggest.
- *Platforms.* The builder drew none: `Layout::platforms` came only from
  an author's layout file, and no route has one, so no route's console
  showed a platform (Uspensk and Novokuznetsk neither). Now the slice
  carries the station's platforms (a platform mark «<станция> п.<путь>»
  whose stretch made one of the station's tracks; «о.п.» stops are no
  tracks), and the builder draws each along the level line of its track it
  covers. The TDB does not say on which side of the track a platform
  stands (PlatformTrItemData's flags mark only its two ends): two
  platforms on next rows that overlap along the station are taken for one
  island and drawn once in the band between the rows; any other beside its
  line, on the side where no other line passes along its length, the
  outer side when both or neither are free. Kuban: 14 stations with
  platforms on their consoles; Uspensk's, Novokuznetsk's and
  Chernyshevsk's show theirs too.
- *Platforms as a console's bars* (testers on the first look: «платформа
  для карликов» for Тимашевская-1's п.5, the «п.6, п.4» texts «дичь»).
  A platform is a bar seen at once: a lighter fill than the band
  (`platform`) and a light outline (`platform_edge`), apart from the
  track's grey and the routes' and occupancy's colours; an island fills
  0.2 to 0.8 of the band between its rows, a side platform 0.12 to 0.36 of
  the band beside its line. A bar never covers a text, a signal or a
  line (testers again: the bars covered the numbers of tracks I, 4 and 9
  and ran into М13): the labels stay where they are, at the unit the
  console's labels have their room at, and the bar gives way. A side bar
  with no line along either side goes on the side where more of it
  stays; an island may narrow to 0.3 of the band past a number by its
  line to keep its length; what is still covered is cut out, pieces under
  12 px dropped (`clear_platforms`, the boxes from `count_labels`).
  No «п.N» texts: a name that only says the
  station and the track («Тимашевская-1 п.5») gets none, the track's
  number stands by the line; a name of its own is drawn inside the bar
  where it fits. Its length was right: п.5 is 310 m of 5П's 1062 m, drawn
  1.17 of 5П's 4 columns, on the track's own scale. It looks small because
  track 5 itself is drawn short (265 m a column, IП 76 m: the fan of 3, 5,
  7 and 9 between I's switches); that is the tracks' lengths, not the
  platform's. One drawing for all: `diagram::draw` in the tool's pictures,
  the АРМ and the game's console. The bars are built with the layout, so
  the server builds them for its consoles: a new server for the new bars,
  new clients for their colours.
- *Краснодар-2: tracks I, 3, 5 shorter than II (a wish).* Not done: the
  wish (ЧМIС under ЧМ2С, the throats of one park's parallel tracks in one
  column) as a rule would move the end switches of every station's
  parallel tracks for the look of it. An author's edit does it here:
  `{object: "switch:48", kind: "column", amount: 2}` puts 48, НМI and
  ЧМIС in the columns of 50, НМII and ЧМ2С (checked with
  `openrts-signalling --edits`). But the server builds the diagrams with
  no edits: a route's `signalling.json5` has none of a diagram's
  (signalling-file.md), so such an edit reaches only the tool.
- *Server.* The server builds the consoles' layouts
  (`signalling/route/route_line.cpp`) and sends them; a console draws what
  it gets. The new drawings and the platforms reach the consoles once the
  server runs this build.
- *Checks.* `openrts.content.diagram_builder` (kuban_consoles): at
  Ведмидивка switch 28's minus leads to 32 and its plus to 34, no extra
  crossing, no bad switch; at Староминская-Тимашевская 49 and 53 on one
  row, 47 within 2 rows of them, all within 8 columns, no piece of 2Д
  crossing another line, 9П and 10П at least 0.4 of 8П, no overlap, no
  bad switch, no extra crossing, within 120 columns; at Титаровка track
  4 (11–8) at least 0.8 of I (9–12), switch 8 past 22, a clean drawing;
  a platform's bar beside tracks I, II, 4, 5, 7, 9 at Тимашевская-1, I,
  II, 3 at Деревянковка, I, II, IV, 3, 5 at Староминская-Тимашевская
  (read back from the layout's file), each at least 0.2 of a row, none
  with a «п.N» text; Тимашевская-1's п.5 its length on 5П's scale;
  platforms on 8 Kuban stations' consoles or more, and on each of them no
  text, signal or line under a bar.

**State (2026-12-21): a park's junction out on a stretch.** Testers: on
Kuban's console the stretch Краснодар-1 — Краснодар-2 had track II only;
the line has I and II. A yard of tracks 31–35, Краснодар-2's by its
labels, joins main track I 756 m past Краснодар-1's «ЧД» and 2.2 km
before Краснодар-2's «Н» (testers: a junction on the stretch; a
dispatcher may refine it later). Walking out from the yard, Краснодар-2's
area took main track I both ways from the junction, to that «ЧД» and to
its own «Н» with block signal «1», so track I made no stretch.

- *Where an area stops* (`derive_stations`). A walk that comes to a
  switch by a branch stops there when the switch's stem and its other
  branch both run (on through trailing switches, at most 30 km) to an
  entry signal facing away from the switch, into a station past it. That
  way through is the line between two stations' entries: a stretch's
  track. The area keeps the switch and its park, and the switch goes into
  the station's `line_junctions`. The rule does not ask whose park it is.
  A block post's area (its switches on the line) is not cut so.
- *The stretch* (`build_route`). A switch whose stem and one branch lie
  outside every area, its other branch in a station's, is a junction out
  on the line. It stays its park's station's switch, and runs of blocks
  are joined through it the straight way, as through a switch outside
  every area. A part shorter than the fouling length (50 m) between a
  signal and such a switch is the switch's section: Краснодар-2's
  shunting signal «МС», 7 m before the switch, keeps its routes into the
  yard.
- *The drawing* (`diagram/src/slice.cpp`). Without main track I the park
  is a component of the station's diagram of its own. Side by side in the
  pieces' order it stood past the far end, and every switch of
  Краснодар-2 took another number. A component with a junction out on the
  line is now placed where the track puts it: the metres along one TDB
  piece between its cut and the station's (else the world's distance
  along the station's way), at least 300 m clear of the rest. Other
  components are placed as before, so no other station's numbers move;
  Краснодар-2's 43 switches keep theirs.
- *Kuban.* «Краснодар-1 — Краснодар-2: I (odd, 3 blocks) II (even, 2
  blocks)»; track I's blocks are «ЧД» to the junction, the junction to
  «1», «1» to «Н». Краснодар-2: 61 signals (25 train: «1» is the
  stretch's now), 94 sections, 4 cuts (the two toward Краснодар-1 on main
  track I are gone); Краснодар-1: 254 sections (track I's two nearest
  blocks). The infrastructure hash changes (`4a8d4ec4…` → `60d64d57…`):
  servers and consoles need this build. No other route changes: Chernyshevsk,
  DZHD, Kievskij, Novokuznetsk, Pavlovsk, Stepy, TestRoute and Uspensk
  keep their output and hashes (Lviv and Malohitovka build no line).
- *Checks.* `openrts.signalling_route` (`test_park_on_stretch`): stations
  А and Б on a double track, a park of Б joining track I between А's «ЧД»
  and Б's «Н», block signal «1» on it, shunting signal «МС» 7 m before the
  junction. Б's area has its park and no main track past its «Н»; the
  junction is Б's one in `line_junctions`; Б keeps its 4 switches, track
  31 and «МС» with a route into 31; one run is joined through the
  junction; «А — Б» has I (3 blocks) and II (2 blocks). Without the rule
  the area check and both stretch checks fail.

**State (2026-12-24): tracks at the station's scale.** Built, not yet
released. Dispatchers on Kuban's ДСП console of Краснодар-1: the sorting
tracks 19–24, 800–900 m on site, were drawn as if 10–100 m long, while the
arrival and departure parks looked right. Their wish for every console:
«Чтобы не было каши. Лучше пусть станция не влезает, чем будет каша и
какие-то несуществующие пересечения путей». The drawing only: names,
numbers and the infrastructure hash stay as they were.

- *Why short.* The columns give each piece its least length (its
  diagonals and a level column or so), and the descent pulls every piece
  to it. A track was longer only by the labels' room along it and by two
  rules: a dead end at least its length / 90 m columns (1 to 5), and a
  track for trains (an exit or route signal at each end) at 0.75 of the
  station's median columns per metre between its signals. Tracks 19–24
  have no train signal (a sorting park between two ladders): 1–2.5
  columns for 325–710 m, 0.15–0.38 columns per 100 m, beside 9–16's
  1.3–1.65 and the main tracks' 2.1–2.3. The dead-end fans 25–32 and
  41–43 stopped at 5 columns; Тимашевская-1's 5, 7 and 9 (1140–1230 m)
  had 5 columns beside 3's 10; Брюховецкая's I 3 columns for 1160 m.
- *The rule* (`columns.cpp`, after the tracks for trains). Every
  numbered track between two switches, or a switch and an end (not a
  piece to a stretch's cut), is along its level line (its ends' columns
  apart, less its diagonals and a bend's lead there) at least
  round(scale × metres) columns: metres its length on the ground (its
  pieces' metres, since the third try; along the station's s a track at
  an angle to the station or curving away is shorter: measured so,
  Успенская's quartile came out at 3.3 columns per 100 m, its yard's
  tracks about 0.6–0.8 of their length in s, and the station 368 columns
  wide, 247 before),
  scale the upper quartile of the columns per metre of the station's
  tracks of 200 m and more as drawn so far (the station's typical
  scale), never under a column to 120 m (0.75 of the dead ends' 90 m).
  The first try took 0.75 of that quartile, rounded down: Краснодар-1's
  19–24 came out at 0.92–1.5 columns per 100 m beside 9–16's 1.33–1.65,
  and the dispatchers asked «можно чуть длиннее». An access track whose far end lies past a cut stays by
  its switch (Краснодар-2's 17–27 past «ЧД», as decided on 2026-12-22).
  The constraints are of the weakest kind; all are kept unless the
  drawing then has more extra crossings, more bad switches or more
  overlaps than before, any one of them, or one of them contradicts
  another constraint; else each half is tried on its own, six tries at
  most. The tracks for trains' step, when taken back, takes its
  constraints with it, so no later solution (an edit's, the rule's)
  brings them back.
  *Third try* (all routes against v0.77.0, extra crossings / overlaps /
  bad switches 154/117/17 → 154/114/19; worse: Сухиничи-Главные,
  Новокузнецк-Восточный, ИВЦЖТ, Успенская). The rule ran in every
  solution, the quick tries included, so the branches' drawing, the
  labels' order along the rows and the blocks' choice were made on other
  drawings than v0.77.0's, and what those steps added was outside the
  rule's own test (comparing its steps in order did not help:
  Сухиничи-Главные's rows were the same, its new crossing came from the
  later steps). Now the rule runs only in the finished drawing's last
  solution (`length_rule`, set by `build.cpp`), with the same order along
  the rows: everything before it is v0.77.0's drawing, and the rule takes
  back whatever adds a fault of any kind, so no station has more extra
  crossings, bad switches or overlaps than with v0.77.0 (the second way
  of the rows is kept only where no worse than the first, see below). The
  tracks for trains' step is accepted on v0.77.0's weighted score again
  (extra crossings 4, bad switches 3, overlaps 1).
- *What it asks for* (from the v0.77.0 consoles, before the solution, at
  the first try's 0.75):
  Краснодар-1's 19–24 3–7 columns (were 1–2.5), 25–32 and 28, 29 6–7
  (4.5), 51 and 58 7 (5); Тимашевская-1's 5, 7, 9 9–10 (5);
  Брюховецкая's I, II, 3, 4 8–12 (3–6); Витаминкомбинат's 3 and 4 9 and
  11 (5 and 7); Титаровка's 5 and 7 8 (5); Староминская-Тимашевская's 9
  and 10 9–10 (6), IV 12 (9). At the full scale (estimated from the first
  try's console, quartile 1.5 columns per 100 m): Краснодар-1's 19–24
  5–11 columns, 1.4–1.55 per 100 m; 25–32 9–10; 41–43 6; 1 and 2 20.
  The stations are wider: they scroll, the consoles pan them. Up to six
  more solutions in the last pass make a big station's build slower.
- *The spacing between rows* (the same dispatchers, «Что происходит с
  междупутьем?»: on Краснодар-1's right throat 2 → 1 one row, 1 → 4 three,
  4 → 28 four; after the first try «с междупутьем не заметил изменений»).
  A line of tracks (a unit) kept one row across the whole station, so a
  group of short tracks at one end held its rows over the whole width: 42
  and 43 (off switch 12, at the east end) between 1 and 4, 25–27 (the fan
  past switches 18 and 14) between 4 and 28; elsewhere those rows were
  empty. Now the rows are found two ways (`rows.cpp`, `build.cpp`). The
  first as before. In the second a line is not joined through a dead
  end's tail (a body that ends at a stop) or a piece that curves away
  (in line over its first 60 m only: its far end off the line, seen from
  either side), nor at a double slip's switches. The tail or the curve is
  a unit of its own, pulled to its line's row (weight 2, against
  1/(1 + d/6)² for a neighbour d metres across) where its own neighbours
  allow; the line no longer takes the tail's neighbours and may step a
  row at that switch. These rows are seeded from the bottom and from the
  top (a group under a line then hangs from it instead of holding it up),
  the one with less energy kept where it is no taller. The second way is
  laid out only where its rows have less energy than the first's in at
  most one row more; it is kept only where its finished drawing has no
  more extra crossings, no more bad switches and no more overlaps than
  the first. Where it is tried a station's build takes up to twice as
  long.
  *Second try.* The rows did not change (Краснодар-1: 2, 1, 4 and 28 on
  rows 28, 27, 24, 20). The guards could not be seen from outside, and two
  were wrong for this case. The measure was linear (the empty rows ×
  1/(1 + d/6)²): rows spread evenly and one wide gap score the same, so
  the second way could not win where the station's height is fixed by its
  tallest stack (here the yard of 25–32 and 41–43, eleven tracks beside
  four lines in the throat). And a line could step at most 4 rows, while
  the line of 5 has to step past the fan 25–27 to reach 28. The descent
  also moves one unit at a time: a line held by a group that stands on
  the floor under it stays where it is. Now:
  - *Energy*, as the descent weighs the rows (`row_energy`): over the
    relations, (the empty rows between the two)² × 1/(1 + d/6)². It is
    used to pick the seed and to choose between the two ways.
  - *Blocks* (`rows.cpp`, second way only): a unit and every unit tight
    over it (moving up) or under it (moving down) move one row together
    where the descent's measure falls. The measure is the relations'
    (rows apart − 1)², the main tracks' distance from the middle², and a
    tail's or a curve's distance from its line's row² (the line itself is
    not drawn toward it). Then the descent runs again, at most 4 times;
    each pass is at most 8 rounds over every unit and both ways.
  - *Steps*: a tail or curve whose line steps more than 6 rows is joined
    to its line again and the rows are found again (twice at most), so
    one far step no longer throws the whole second way out.
  - *Height*: one row more than the first way is allowed.
  - *What decided it* is in the report (`Report::soft_rows`): the
    tails and curves left unjoined, those joined again, the largest
    step, both ways' rows and energy, the seed, the block moves, both
    drawings' faults and the result (no tail or curve, taller, rows not
    closer, more faults, kept). The content test prints it for
    Краснодар-1 and for each of Kuban's consoles, with the rows of 2, 1,
    4, 5Б and 28.
  *Third try.* Краснодар-1's second way came out 7 rows lower (40 of 47)
  with less energy, but with one overlap, so it was not kept; most
  stations were «rows not closer». Two changes:
  - *One measure for both ways*: the second way has more units, so more
    relations, each adding its empty rows; the first way's energy over
    its own fewer relations was lower even where its rows were farther
    apart. Both are now measured on the second way's relations, the
    first way's rows taken unit by unit through their runs
    (`row_energy`'s `rows_from`).
  - *Where an overlap is*: the report lists each overlap (at most 8) by
    the two lines' ends and the point where they touch
    (`Report::overlap_places`, and the second way's in
    `Report::soft_rows`); the content test and `openrts-signalling`
    print them. The overlap is to be fixed where it comes from; the
    guard stays as it is.
- *Platforms* («платформа по всей длине пути, а на схеме отображается
  маленькая»; after the first try «платформы короткие»; after the second
  «сделаны криво»). Their extent is
  right: a platform's metres are mapped onto its track's drawn line as
  the sections are (Краснодар-1's 1А: 77–356 m of 74–361 m, 97 % of the
  track). They looked short for two reasons: the track itself drawn short
  (Тимашевская-1's 5, its п.5 with it, now asked for twice the columns),
  and a signal's head and name inside the bar's band at the track's ends,
  where the bar gave way (testers 2026-12-21): Краснодар-1's 2А kept 40 %
  of its line, 3А and 4А 44 %, 1Б 42 %, 5А 63 %. Now a bar is cut only
  where a line crosses it (`build.cpp`, `clear_platforms`: the labels
  still choose its side and strip, an island between two tracks or a bar
  beside one, but no longer cut it), and the console draws the bars
  first, then a backing under each text and signal that lies over a bar
  (the background mixed 25 % with the platform's colour, only where it
  meets the bar), then the texts and signals (`draw.cpp`): the text stays
  readable, the bar keeps its whole length and shows faintly behind it.
  Moving the labels clear was not taken: an exit signal's head stands at
  each end of a track, on the platform's side at one of them whatever is
  done, and moved labels would change every layout. A thinner bar beside
  a label has no room: the names fill 0.18–0.48 of the band, a side bar
  0.12–0.36.
  *Second try.* The bars ran full length but sat crooked: at Краснодар-1
  1А and 1Б lay toward 2 and 4А toward 3, and one island covered 5 and 6,
  which are 5 m apart. They had three thicknesses at three offsets. The
  islands were narrowed between the labels and so lay under НМ2АП and
  НМ5АП. The side came from where lines run, the strip from the labels.
  Now:
  - *The side from the ground* (`rows.cpp`, `platform_sides`). The TDB's
    items do not say it: Kuban's carry the same flags on every one. At
    every 20 m of the platform the builder finds the nearest track to
    its left and to its right: lines within 35° of its own, their
    nearest point within 15 m along it and 2.5–40 m across. A platform
    stands on the side whose median room is 7 m or more while the
    other's is less (an island 4 m wide with its clearances; a side
    platform's edge), or the side roomier by half a metre where both
    have room. Left of the way s grows is above on the diagram, as in
    the rows' relations. At Краснодар-1: 1 on its outer side, 2 and 3
    an island (12.4 m apart), 4 and 5 one (14–15 m), 6 toward 7
    (14.6 m); 1 and 2, 3 and 4, 5 and 6 are 5 m apart.
  - *Cut by lines only* (`clear_platforms`). Labels no longer move,
    narrow or cut a bar. A text over a bar, now the exception, keeps its
    backing.
  *Third try* (worse on the console: at Краснодар-1 the bars of one island, 2А's
  and 3Б's, 4А's, 4Б-5Б's and 5А's, sat at different heights, overlapped
  and floated in empty rows; the kept rows opened a wide band between 4
  and 5; 6А and 6Б floated under 6). The wish: one island one bar line,
  in the middle between its two tracks, its sections' bars on one height
  end to end; a side platform at one fixed offset from its track; no
  empty rows for a bar: in a gap of one row the bar is drawn in it, and
  the labels of those tracks go to their outer sides. Now:
  - *No row kept* for a bar (the relation's gap 2 is gone): the rows are
    v0.77.0's again.
  - *The bars placed after the rows* (`rows.cpp`, `place_platforms`),
    along the platform's track's line (its unit's row). A side not known:
    two such platforms on lines a row apart, overlapping along the
    station, face each other; any other faces the side with no line a row
    off along it, else the outer side. The next line that way: the
    nearest unit overlapping the platform's stretch by 10 m or a third of
    it. An island: platforms facing each other from two lines with no
    line between, together with every platform on those two lines facing
    the other within 30 m of them along the station; all its bars one
    bar filling the gap between the two rows, two rows at most (before
    *Bars by their lines*, below: one line 0.4 of a row thick in the
    middle). Any other platform is a side one, its bar 0.4 of a row
    thick, its near edge `platform_margin` (0.22 of a row) off its line
    (was 0.3).
  - *One bar where they meet* (`build.cpp`, `emit_platforms`). Each
    platform is mapped along its track's line as before; bars with the
    same lower and upper edge (an island's, a track's side) that overlap,
    touch (0.35 of a column) or
    whose platforms lie within 30 m of each other along the station are
    drawn as one bar, end to end.
  - *Labels to the side without a bar* (`labels.cpp`, `label_items`). A
    signal's head and name or a track's number whose side of its line has
    a bar with its middle less than a row off the line (a side bar, an
    island's in a gap of one row; in a gap of two the island's bar fills
    it and the labels keep their side, on its backing), within 60 m of the
    bar's platform along the station, goes to the line's other side where
    that side has none (`SignalGlyph::other_side`, `Label::below`; the
    console and the labels' count draw them so, the layout file keeps them
    as `other_side` and `below`). The finished drawing's last solution is
    made so, with the length rule; it is kept where the drawing has no
    more extra crossings, bad switches or overlaps and no more dropped
    constraints than before; else the labels stay where they were and the
    tracks' lengths alone are applied (a text over a bar then has its
    backing).
  - *Room on the other side* (`labels.cpp`, `label_items`; dispatchers
    2026-12-24: Краснодар-1's tracks 5 and 6 lie one row apart, 5's bar
    over it and 6's under it, and both put their labels into the gap
    between them, the names on one another). A label goes to the other
    side only where the gap there has room: where the next line on that
    side is one row away beside the label (a unit of that row within 60 m
    of it) and would move its own labels into the same gap at that place,
    neither does, and each keeps its labels on its bar's side, on their
    backing.
  - *No overlap added in any view* (`build.cpp`, `keep_label_sides`). The
    finished layout's views (the whole station at its window, each of its
    parks) are counted twice: as drawn, and over the same columns with
    every label on its own side. In a view with more pairs of labels over
    one another as drawn, a moved label in a pair the other drawing has
    not goes back to its bar's side (one label of each such pair), and
    the views are counted again until none has more. The labels' count
    names the labels of each pair for it (`overlapping_labels`: a signal
    by its name and place, a track's number by its section, text and
    row).
  - *Two tracks of one number* (`labels.cpp`, `Work::numbers`;
    2026-12-28). Some stations have a number twice, a yard's track and a
    depot's (Успенская's 43, 44, 48-50). The number stood over the
    longer of them only. On a console each that lies on a line of its
    own, 30 m and longer, and meets the other nowhere now has it. It is
    done on the finished drawing's columns and kept only where the
    drawing gets no worse by it (the crossings' rule above): 124 numbers
    more over the installed routes. The label's section is the one it
    stands over.
  - *A signal's name in a clash in a park's view* (`build.cpp`,
    `park_view`). After the track numbers slide along their lines, a
    signal's name still in a clash goes to the other side of its line
    where the park's view then has fewer overlaps and no more texts over
    lamps. The rows lie closer between neighbours now, and a throat's
    labels the columns give no room (only a park's tracks and the
    throats next to them have it) may meet in a park's view: the failed
    check of Краснодар-1's Парк прибытия was М74 over its line and М56
    under the line one row above, not a label moved off a bar.
  - *A platform's gap two rows at most* (`rows.cpp`,
    `close_platform_gaps`; dispatchers 2026-12-24 on the console's
    pictures: «сделано лучше, но между 2 и 3 путём междупутье всё ещё
    большое»: Краснодар-1's island between 2 and 3 was three rows high,
    its bar in the middle of an empty band). The rows come before the
    labels and do not see them: the gap was the rows'. East of the
    station four lines (1, 43, 42, 41) lie between 2's line and the row
    of 5's, at the station only 3 and 4: two rows to spare there. 3 and
    4, main lines drawn toward the middle, kept low on the station's
    tracks, so the spare rows went into the island's gap, whose lines
    are 12.4 m apart and weigh little in the rows' measure. Now, after
    the rows, a platform's line and the next line on its side (as
    `place_platforms` finds them) more than two rows apart are brought
    together a row at a time: a block of units moved toward the gap's
    other line (the platform's line toward the lines it faces, or they
    toward it), with every unit it pushes the way it moves (no row to
    spare) and every unit it would leave behind badly: a neighbour a
    row off the other way overlapping it along a platform or within
    30 m of one, a neighbour two rows off with a platform between, or
    one this pass already put a row from it. A neighbour a row off
    elsewhere may get one empty row. Of the blocks that keep the lowest
    and the highest row and lower the platforms' rows over two (summed),
    the one leaving the least length of such rows behind is moved, then
    the smallest; again while one does. The way of the rows kept is
    laid out again on its rows so moved, and that drawing kept where it
    has no more extra crossings, bad switches or overlaps, on a console
    no more labels over one another in its window, and a last pass no
    less (`Report::platform_gaps`). At Краснодар-1 3 and 4 go up a row
    together: 2, 3, 4, 5 on rows 25, 23, 22, 20, the bar of each island
    on the empty row between its tracks, and 4's line east of the
    platforms a row above 5's there. An island's labels that do not fit
    its gap stay on its bar with their backing.
  - *Bars by their lines* (dispatchers 2026-12-24 on that round's
    pictures: «на схеме 3, 4 путь без платформ, проверь платформы
    везде!». The platforms are real: the TDB's п.3АП, п.3БП, п.4АП and
    п.4БП and their perrons in 3D, the islands 2/3 and 4/5; a bar 0.4 of
    a row thick alone in the middle of a gap of two rows read as
    nobody's). Now a bar's edge by its track's line is
    `diagram::platform_margin`, 0.22 of a row, off it (at a console's 44
    px a row, 10 px from the line's middle), so it reads as that track's
    everywhere: an island's bar fills its gap to that margin of each line
    (0.56 of a row thick in a gap of one row, 1.56 in a gap of two); a
    side platform's bar is `platform_bar`, 0.4 of a row, thick, its near
    edge that margin off its line; an island's in a gap of more than two
    rows (one `close_platform_gaps` could not close) is a side bar by
    each line, not a block many rows high. Where a level line runs
    between an island's two lines over one of its platforms
    (`emit_platforms`; the columns draw a line longer than its stretch on
    the ground: at Марцево track 3 over the start of 4's platform), each
    of the island's platforms is a side bar by its own line instead. The
    labels' sides are decided as before: the bars near a label are the
    same ones; only an island in a gap over two rows, now two side bars,
    moves its tracks' labels to their other sides where there is room.
    The rows, the lengths and the guards are unchanged. At Краснодар-1
    (rows 1, 2, 3, 4, 5 at 26, 25, 23, 22, 20) the 2/3 bar runs from 23.22
    to 24.78, the 4/5 bar from 20.22 to 21.78, 1's side bars from 26.22 to
    26.62, 6's under it from 18.38 to 18.78.
  - *Every platform checked* (`diagram::check_platforms`;
    `openrts-signalling --root <game> --route <name> --platforms`, with
    `--route "*"` every route in `ROUTES`). For each platform of each
    station's console: its length on its track's level pieces (its
    metres on each piece's own columns per metre), and of that the
    columns a bar covers on the side the ground puts it
    (`LayoutSource::platform_sides`; where the ground does not tell, the
    side it is drawn on): the bar wholly on that side, no level line
    between, its near edge within the margin (and 0.03). Drawn when that
    covers 3/4 of its length; else missing, on the wrong side, off its
    line or short. The tool also listed the stations' platforms in the
    TDB (platform items naming the station, not a stop's «о.п.») that are
    none of their tracks' platforms (now it sorts every platform item by
    where it lies: *A platform where it lies*, below). Over the round-9 drawings of the
    nine routes with stations (485 platforms of stations, counted by a
    script from their layout files), with the old bars' near edge of 0.3
    taken as the margin, 44 were not drawn so: 38 islands in gaps of two
    rows or more, their bars 0.8 to 2.3 rows off; Междуреченск's I and
    II, an island eleven rows high, its bar 5.3 rows off; Одинична's 21
    and Iловайськ's 1Б, a line between in part of a three- and a four-row
    gap; Марцево's 4, 3's line over its start; Березовский's, from the
    data (below). From the route's data, not
    drawable: Березовский's «7 п. (нет плтформ).» names no track; Lviv's
    and Malohitovka's platforms («1», «2») name no track and their
    stations have no track in their area; a stop's platforms («о.п.
    Площадка» by Атамановский) are no station's.
  - *A platform where it lies* (dispatchers 2026-12-24, «проверь
    платформы везде»; `slice.cpp`). The check over every route showed
    Kievskij_hod with three platforms on its consoles of some 290: its
    tracks are named by the route database (4 track labels, 459 database
    tracks), its platforms «Внуково 3 путь», «Москва-Пасс-Киевская 19
    путь», «Ямполь I», and the slice took only a platform whose own text
    «<станция> п.<путь>» had made one of the station's tracks. Now a
    station's platforms are also every other platform item in its area
    for half its length at least, whatever its name or its track's (a
    label's, the database's, none); its track is the station's track it
    overlaps most on their pieces (`Slice::Platform::track`, -1 none;
    `Slice::Platform::mark`, its mark). Its side, bar and check as any
    platform's. Not a stop's (`diagram::stop_platform`: «о.п.», the
    Ukrainian «з.п.», «зп.»), even in a station's area (Краснодар-1's «о.п.
    МЖК» stays off its console); not a mark shorter than 8 m
    (`diagram::shortest_platform`: «Притомская» 2 m, «Путевой пост 912 км
    [нет платформы]» name a place) unless it made a track, as before. A
    text that only says the station and the track shows no text, in these
    spellings too: the station's name (perhaps cut short, with a space for
    a hyphen or a note in brackets) or none, then the track's number,
    «путь» before or after it, a Roman numeral for its digit
    («Брянск-Орловский 1 путь», «Нара (Наро-Фоминск) 9 путь», «Имшана путь
    3б» by 3б, «Живодовка I» by 1), nor the station's name alone
    («Аэропорт» at Аэропорт); another place's name stays
    («Терминал 1» at Аэропорт). The tool's `--platforms` sorts every
    platform item of a route: on consoles (and on two or more), a stop's
    in a station's area or on a stretch, a place's name, at a place with
    no console (a halt on a stretch, or a station none of whose tracks the
    route names: Lviv's «ст.Мшана»), a station's outside its area, in an
    area but on no console; and names a platform drawn at a station other
    than its name says. By a script over the round-10 slices of the 11
    routes: platforms on consoles 489 → about 690 (Kievskij_hod 3 → 184 at
    51 stations, Chernyshevsk 90 → 99, Novokuznetsk 70 → 76, Stepy 106 →
    107–109, TestRoute 4 → 6; Kuban, DZHD, Pavlovsk and Uspensk
    unchanged). Of Kievskij_hod's 312 platform items 18 are stops' on
    stretches and 109 at places with no console (halts: «Матвеевская 1»,
    «Переделкино 2»); one, «Брянск-Восточный», lies 44–120 m outside the
    station's entry signal ЧБО, beyond its area, from the route's data.
    14 platform items were on two consoles, both of one station under two
    names (Chernyshevsk's «Каспийск - Курорт» and «Каспийск-Курорт»,
    Novokuznetsk's «Водный» and «рзд. Водный»); since these are one
    station (above), none is.
  - *Narrow islands* (testers 2026-12-24: «слишком широкие платформы
    получились посередине, сделай их более узкими, это же схематичное
    изображение»; `rows.cpp`, `build.cpp`). An island's bar is one
    thickness whatever its gap, `diagram::island_bar` = 1 − 2 ×
    `platform_margin` = 0.56 of a row, in the middle of the gap: in a gap of
    one row its edges `platform_margin` off each line, in a gap of two 0.72
    off each (it filled the gap before, 1.56 thick). To bring an island's two
    lines a row apart, `close_platform_gaps` takes `island_most`: with 1 an
    island's gap (a platform facing a platform on the line it faces, facing
    back across the same gap within 30 m along the station) may have one row,
    any other platform's two; a neighbour across such a gap counts as one
    the move must not leave a row further off. `build()` makes both moves on
    each way's rows; the two-row one is laid out and kept as before, then the
    one-row one, kept where it leaves fewer islands over one row
    (`wide_islands`) and its drawing has no more faults, no more labels
    over one another and a last pass no less than the drawing kept so far
    (so no worse than the way without a move either);
    `Report::island_gaps` says what decided it (the tool prints it under
    the platforms' gaps). Where the gap stays two rows the bar stands in
    the middle; `check_platforms` counts a bar in the middle between the
    line and the next level line on that side, two rows off at most (within
    0.03), as by its line. Side bars stay 0.4 thick, 0.22 off their line.
    The labels: a centred bar's middle is a row off each line, so the two
    lines' labels keep their sides, now with room between the line and the
    bar. A platform's own name is written inside its bar only where it fits,
    so on a narrow island it is seldom written.
  - *The plan's crossings once a build* (`crossings.cpp`, `build.cpp`).
    The one-row move's extra layout made Краснодар-1's overview 1.9 s,
    over the test's 1.5 s. A sampling profile of the test showed about
    nine tenths of Краснодар-1's time, and four fifths of the other
    stations', in `count_crossings` working out the crossings on site:
    the edges' lines on the ground, many points each, segment against
    segment, again on every count of a drawing (each try of the rows, of
    the columns, of the length rule). Those lines and the edges' ends stay
    as `prepare()` made them, so `build()` now works the pairs out once
    (`real_crossing_edges`, kept in `Work::real_edge_pairs`, shared by the
    work's copies), and every count reads them; the drawn lines are taken
    once a count, not three times. The drawings are the same, only faster.
  - *No empty row between near neighbours* (testers 2026-12-25 on
    Краснодар-1's right throat, tracks 2 and 1 past switches 34 and 38:
    «все нормально сделано, но тут зачем увеличил междупутье?», «проверь
    на всех маршрутах»; `spacing.cpp`, `near_rows.cpp`, `build.cpp`). The
    one-row move of the narrow islands put 1Б, 2Б, 3 and 1 down a row; 2
    past switch 34 is a unit of its own (its tail is not joined to 2Б's
    line) and stayed, and the move allows itself one empty row beside a
    unit it leaves behind: 1336 m of 2 and 1, 5 m apart on site, two rows
    apart. In v0.78.0 40 stations had 30 m or more of such rows over
    v0.77.0 (the cause looked into at Краснодар-1 only), but most such
    rows are older: the energy weighs all neighbours together, and a
    line's unit has one row for its whole length.
    - *The counter* (`diagram::spacing_gaps`, on a finished layout,
      whoever drew it). Along each level piece, every 5 m of its ground
      line, the nearest track across within 2.5–8 m, running the same
      way; where the two are drawn two rows apart or more over those
      columns, with a row between them that no line stands on or crosses
      and no platform's bar there, the metres are counted; stretches of
      30 m or more (`shortest_gap`; a shorter one is a throat's own step)
      are listed with the tracks, the rows, the columns.
    - *The rows* (`close_near_gaps`), after the platforms' two moves, on
      the rows kept. The lines are cut at their switches into pieces, and
      the rows are found for all of them at once, the sum of the pairs'
      costs the least: a metre of near neighbours costs one for each empty
      row; a line may step a row at a switch for `step_cost` (300 metres, a
      main line twice that; never through a double slip's symbol); an
      order between lines, a slip's two rows and a platform's gap as it
      was may not be broken; other neighbours farther apart cost their
      metres, a platform's gap `platform_cost` a row; the lowest and the
      highest row stay. Each cost is convex in the difference of two rows,
      so the minimum is found exactly: a set of pieces moves a row while a
      minimal cut finds one that lowers the sum. Whole numbers only, the
      pieces and the pairs in the order of (s, id). A short piece standing
      over or under both its neighbours (a hump, under 300 m, a main line's
      under 1000 m) is tied to the nearer one and the rows are found again.
    - *Kept or not.* The rows so moved are laid out, and that drawing
      kept where it has no more extra crossings, overlaps or bad switches,
      on a console no more labels over one another, a last pass no less,
      no more islands over one row, and fewer metres counted. Where it
      has a fault the kept drawing has not, the lines there keep the rows
      between them (the second time every line within 30 m of the place)
      and the rows are found again, six drawings at most; a drawing with
      more faults before its last pass is not finished.
      `Report::near_gaps` says how many there were, how many are left and
      what decided it.
    - *Why a row stays* (`BuildOptions::explain`, `near_gap_reasons`: the
      pair forbidden its empty row, the rows found again, what they then
      pay most for). `openrts-signalling --root <game> --route <name>
      --spacing`, with `--route "*"` every route in `ROUTES`, prints each
      with its reason; `--layout` prints them under the station's report.
    - *Over the 404 different stations of two installations*, the
      consoles' layouts, v0.77.0 / v0.78.0 / now: 850 / 811 / 645 places,
      311 / 287 / 153 km; extra crossings 187 / 179 / 170, overlaps
      162 / 155 / 151, bad switches 24 / 24 / 22, labels over one another
      20 / 3 / 2, rows summed 3968 / 3852 / 3720; at no station more of
      any of these than in v0.78.0. Over a line's track stand 172 labels,
      were 164. Краснодар-1: 7630 / 5316 / 1105 m, 2 and 1 a row apart
      from 34 and 38 on. Building all of them, the consoles and the
      overviews, takes 8 % longer (the overviews 18 %, the consoles 2 %):
      the extra drawing is paid for by the ground lines' lengths kept with
      their edges (`Edge::sums`), a quick refusal of segments far apart
      and fewer copies in the columns.
    - *What stays, and why* (the consoles, 153 km): 62 km beside a
      double slip (its symbol's diagonal takes the row over and under its
      line), 27 km where a line would step a row for less than a step is
      worth, 20 km with a line between them elsewhere along the station,
      13 km where the closed row crossed or covered lines, 9 km where the
      whole drawing had more faults (5.5 of them at one station,
      Novokuznetsk's Новокузнецк-Восточный as one of the installations has
      it), 8 km where other neighbours
      would stand farther apart, 8 km a platform's gap; 6 km a throat's
      short ways, which have no row of their own.
  - *The main lines straight over their switches* (a dispatcher among the
    testers, 2026-12-27, on Околицы, where 2БВ–2А turned at switches 94
    and 66 and 1БВ–1А at 96: «Сверху 1 и 2 главные пути изломаны. Да. Это
    нормально… а вот стрелками и по стрелкам ломать нельзя!!!»;
    `main_lines.cpp`, `near_rows.cpp`, `rows.cpp`, `build.cpp`). A main
    line may bend between two switches; at a switch it goes straight and
    the branch turns off.
    - *The lines* (`main_lines`) are found on the graph, a main track
      going under many numbers (II, 2БВ and 2А are one line). From each
      way out on one side the cheapest way to a free one on the other, a
      switch by the minus weighing as much as 3 km and a main track's
      metres half; one such switch at most, over two it goes by a
      crossover; the cheapest line of all first, no two over one run. A
      way out with no other side goes straight on to the rails' end. A
      line has a main track on it (I, IIА…; where the station has none
      numbered so, 1 and 2 with any letter), unless it goes from side to
      side by no minus. So Краснодар-1's IIА goes on over 3 to 1, and its
      IА over 4 to 42: the ways straight over the switches.
    - *The rows* (`straighten_mains`): the near neighbours' rows with one
      more term, a main line's step dearer than any metres, the station
      free to grow by 24 rows («лучше пусть станция не влезает, чем будет
      каша»). All the lines at once, then each by itself, then each place
      it steps at; kept where the drawing has no more extra crossings,
      bad switches or overlaps. The near neighbours' own step comes after
      it, and there a main line's step costs 1500 metres: a stretch longer
      than that is closed by a bend, a shorter one keeps its empty row.
      With 600 the lines stepped 93 rows, not 57, and turned at 20
      switches, not 16, for 14 km of 131 km of empty rows less.
    - *At the switches* (`place_free_nodes`, `choose_drawing`). A switch a
      main line passes stands on the line's row, and where the line changes
      rows there, on the one its branch does not have; the line leaves it
      level, two columns at least before its bend, one by a signal. A
      crossover's switch there stands on the line's row nearer to the
      crossover's other switch, and the line goes to its other row past it
      (Околицы's 63/69 was drawn down across the whole park: «можно левее
      перенести и не делать его таким длинным»). Where a
      second main line turns off the first, the first is the straight one.
    - *Over the 259 stations of 8 routes* (the consoles' layouts): 447
      lines, the rows they step 162 → 57, 16 places where one still turns
      at a switch, at 14 stations: mostly short pieces with no number by
      the station's edge, and switches whose branch has a level piece of
      its own on the line's row (Солнечная's 18; Староминская-Тимашевская's
      66, where IV goes to II and 36 on along IV's row). Against the drawings before: extra
      crossings 144 → 129, overlaps 96 → 82, bad switches 14 → 17, rows
      summed 2570 → 2602, columns 16109 → 16181, empty rows between near
      neighbours 110 → 131 km, in the same time. The «before» is of the
      same day's build without the park of a works' base joined to its
      station (Берёзка's three more bad switches and overlaps are that).
      `openrts-signalling --layout <station> --console` prints the lines by
      their tracks and the switches where one turns; `--all` a line of
      counts for each station.
- *No way climbs higher than it must* (2026-12-28; a dispatcher among the
  testers, on Околицы's way from switch 67 by М33 and М37 to 73, five rows
  over its neighbours with nothing under it: «зачем такое корыто»; another:
  «такое корыто я видел на многих станциях, как и длинный съезд 73/75»;
  `near_rows.cpp`, `close_climbs`). The rows were found from the pairs of
  lines side by side: a line with nothing near it on its lower side stayed
  where an earlier pass had put it. Now each row over one that a way climbs
  between the lines at its ends costs 40 metre-rows, in the same sum as the
  empty rows between near neighbours; a switch with no level line of its own
  goes where its ways are the shortest. The main lines step no more than
  before. It is the last pass over the rows, kept where the drawing has no
  more extra crossings, bad switches, overlaps, labels over one another or
  metres of empty rows. Over the 259 stations of 8 routes 27 changed: the
  rows climbed over one 4748 → 4521, extra crossings 129 → 125, overlaps
  82 → 77, bad switches 17 → 16, rows summed 2602 → 2594, columns 16181 →
  16081, empty rows between near neighbours 131 → 126 km; nothing worse at
  any station; the building's time 9.2 → 11.1 s in all. What stays high has
  lines under it. `Report::climbs`; `--layout` and `--all` print it.
- *A double slip is one symbol, crossings only where the site has them*
  (2026-12-28; a dispatcher among the testers, on Околицы: the way from
  switch 128 to 112 crossed the track by 126, on site nothing crosses there;
  and the way 42–38–34 four rows up over 22 and down again; `build.cpp`,
  `rows.cpp`). A slip whose level line had two different tracks at its sides
  lost its symbol: drawn as a crossover between two level lines, with the
  real crossing beside it, a false one. About 60 of 200 were so. Now the
  station is drawn as before, then up to four times more: a slip's level
  line is one line through it; the other of its two lines is the level one
  where the rows cost less so; two slips whose ways cross on site keep three
  rows between them; lines that cross on site have no order between them on a
  row. A stretch under 300 m that goes over both its neighbours and comes
  back (a *hump*) costs 400 metre-rows a row. Of these drawings the cheapest
  stays, if it has no more extra crossings, bad switches, overlaps, labels
  over one another, or turns and steps of a main line than the first. They
  are made side by side, a worse one is given up early. Over the 259
  stations: extra crossings 125 → 102, overlaps 77 → 49, bad switches 16 →
  14, rows climbed over one 4521 → 4454, main lines' steps 57 as before. A
  route loads longer by it, by 0.5 to 2.1 s of all its stations' time; the
  slowest station takes 2.9 s instead of 1.5. `Report::slips`,
  `Report::Climbs::humps`; `--layout` and `--all` print them. A slip's four
  numbers stand in its two wide angles, each away from the other line's
  switch at the same end (`Layout::number_away_from`): a slip's minus way
  runs along the plus one to its middle, and a rounding error chose the side
  before. Texts over a line on the 259 consoles: 118 → 61.
- *A ladder of switches is one slanting line* (2026-12-28; a tester, on
  Краснодар-1: tracks 13–18 leave one slant, «done perfectly», tracks 7–12
  beside them climbed each by a step of its own; `streets.cpp`,
  `near_rows.cpp`, `straighten_streets`). A switch took the row of the line
  at its stem first. In that throat the links 25–37 (258 m, М25) and 39–45
  (152 m, М37) are long enough to be lines of their own (140 m), so
  switches 37, 39 and 45 stood on one row, and the ways to the fans of 41
  and 43 climbed five rows and three; the links between 47, 49, 51 and 53
  are of 45 m, no lines, and each of those switches stood on its track's
  row. Now a *ladder* is found from the plan: three switches or more (two or
  more since 2026-12-29, below), each
  entered by its stem from the one before it over at most 200 m without a
  number, each sending a track (or a smaller fan) off to the same side, no
  main line and no double slip on the way along it. Each of its switches
  stands on the row of the way it sends off, and the way on is a slant, a
  column to a row; at a signal between two switches there is a level step
  for it. The rows are solved once more with the ladders' tracks one after
  another, all ladders at once, then, where that drawing is worse, one by
  one, the longest first, twelve drawings at most. A drawing is kept where
  it has no more extra crossings, bad switches, overlaps, labels over one
  another or over a signal's lamps, main lines' turns and steps, no wider
  islands, and its rows cost no more. A console's drawing only, not the
  overview's. Over the consoles of 263 stations of 11 routes 108 changed:
  383 ladders found, on one line 43 → 303; rows climbed over one 4535 →
  3768, columns 16125 → 15833, rows summed 2611 → 2601, extra crossings
  104 → 97, overlaps 53 → 51, bad switches 15 → 14, main lines' steps 57
  as before, humps 28 → 31; at no station more faults, the widest growth 4
  columns. The other ladders have no room for their slant beside other
  lines, or it costs a crossing. The slowest station (Успенская) takes
  5.8 s instead of 2.9, a route's stations 0.4 to 3.1 s more in all.
  `Report::streets`; `--layout` prints each ladder, `--all` the counts.
  *Short ladders* (2026-12-29; testers on Березовский, tracks 3 and 5 and
  tracks 10 and 11 past М7, and on Ильичёвская ГРЭС, 11–15–17): a ladder is
  of two switches or more now, and one switch counts as one where both its
  ways lie on the same side of the line it is entered from (the nearer one
  ran on in the line's row and went down to its own only at its end). A way
  with no number from another switch to a ladder's first comes level into
  it, not a row off and back (`hump_cost`). In order: the ladders of three
  switches or more, as before, then the pairs, then the single ones, each
  over the drawing the ones before gave; the later ones are not kept where a
  ladder drawn before loses a switch off its slant. Drawings tried: up to
  12, 8 and 8. In the choice of a drawing with double slips turned, bad
  switches and overlaps count together. Over the consoles of 265 stations:
  ladders 383 → 1011, on one line 303 → 809, rows climbed 3765 → 3469,
  columns 15868 → 15749, bad switches 14 → 11, overlaps 51 → 50, extra
  crossings 97 and main lines' steps 57 as before, humps 31 → 33; at no
  station more extra crossings, bad switches or overlaps, the widest growth
  8 columns (Солнечная). Успенская takes 1.7 s more. A switch's number over a signal's lamps now goes to its switch's other side
  (`ease_label_pairs`): 65 → 4 such texts on all consoles.
- *Crossings as a console on site has them* (2026-12-28; photographs of one
  from the author of the consoles' rules). Where two crossovers cross, their
  switches' sections meet there, and an upright gap parts the two halves
  (`Layout::crossings`): no line over another, no strokes. Inside a double
  slip no joint is drawn, only the level line and the slanting one, which
  runs a step along it in the middle (`slip_step`): a slip, not a crossing. A
  section's joint in a bent part of a line was drawn once on each of its
  stretches; now each stretch has its own metres (`LayoutSource::Piece`).
- *Where a line goes back on the drawing* (2026-12-31; a dispatcher among the
  testers, on Ильичёвск-I: ЧМ2Б stands by switch 55 on the ground and stood at
  the other end of its line on the console). A station whose two throats run
  against each other has a line that turns back amid a track (`slice.cpp`,
  `prepare`, `Node::Kind::turn`). It turned on the longest piece between two
  signals that agreed best with their letters. Now it turns at the middle of
  the whole line from switch to switch, or on the piece nearest to it that
  gains as much in the letters (`min_gain`), so a signal stays by the switch
  it stands at. A main line does not end at such a turn while it has another
  way on (`main_lines.cpp`).
- *A line's own switch and signal by the switch it comes from* (2026-12-31;
  the same dispatcher: 13СС and Ч1Б of Ильичёвск-I, 149 and 163 m from switch
  9, stood ten rows over it, at the end of a long slant). Where a line turns
  off a switch, has a trap switch and a signal within 200 m of it on the
  ground, and its own row is four rows or more past the first free one there,
  the trap switch and the signals stand on that free row and the line climbs
  only past them (`rows.cpp`, `low_throats`; `Report::low_throats`). Kept only
  where the drawing has no more faults, labels over one another or main lines'
  turns, and is no wider. On all consoles four such places, all drawn so:
  Ильичёвск-I one, Павловск-I two, База ПМС one.
- *A line straight on over a switch stays on its row* (2026-12-31; the same
  dispatcher, on Ильичёвск-I's 39 – 29 – 21 to track 16: «если в мире она
  прямая, то лучше сделать прямой»). A lead or a dead end came to a switch
  from the row over it and the way beside it went back there. Where a way
  goes back at a switch (`Report::back_switches`) and the line, no main
  line, runs straight on over that switch on the ground (each way's
  direction 40 m from it, the straight way at least 0.02 radians nearer to
  straight than the other), its runs up to the numbered track are drawn on
  one row, or the two at the switch where all of them have no room, the
  short ways beside it as slants (`near_rows.cpp`, `straight_ways`,
  `level_ways`; `Report::straight_ways`). Kept only where fewer ways go back
  and nothing else is worse: crossings, overlaps, bad switches, labels over
  one another, main lines' turns, the rows' cost as a whole (`rows_cost`; a
  climb more may be in it), empty rows, width and height.
  Three stations of 256: Ильичёвск-I (21), Москва-Пасс-Киевская (127) and
  Хутор-Михайловский. The five others with such a line keep their drawings,
  worse in one of these otherwise; at the rest the line is not straight there
  on the ground. The last part of Ильичёвск-I's lead, from 39 down to 29,
  still changes its row: level all the way it opens 630 m of empty rows for
  475.
- *A loop round, and short* (2026-12-31; the same dispatcher, on
  Ильичёвск-I's 2Б: «Петлю надо скруглить и покороче сделать»). A line's turn
  back amid its track (`Node::Kind::turn`) is an arc from the one row to the
  other, its two bends of two rows' radius at most and upright between them
  (`crossings.cpp`, `turn_arc`, `drawn_edges`). The layout has it as short
  straight pieces of the same track, so a set route, an occupied section, a
  click and the hatching of a track without catenary follow it; the hatching
  keeps its step from piece to piece (`draw.cpp`). An overview (the checking
  tool's, without `--console`) keeps the corner. The pieces up to the first
  switch, signal or joint on either side are as long as what stands on them
  asks, whatever their metres: the length rules leave a loop out
  (`columns.cpp`, `loop`), a track's number keeps its room, a level crossing's
  road a column of its own beside it. The turn then goes on towards its lines
  with all that is tight to it while the pieces get shorter so. Three stations
  have such a turn, columns from it to the first joint, switch or signal on
  either side, before and now: Ильичёвск-I 8.5 and 10 → 2.5 and 7,
  Успенская-II 11 and 33 → 4 and 21, Бекасово-1 12 and 2 → 3 and 4 (its arc
  goes over three rows). No drawing is wider or taller, no count of faults
  larger. So a loop has fewer columns to its metres than the tracks beside it:
  Ильичёвск-I's 2Б 0.7 per 100 m, 1.4 before.
  Two faults found on the way: the last rules of a console's drawing solved
  the columns again with other sides of the labels than the drawing had
  (`Work::sides_after`), so none of theirs was ever kept at some stations; and
  a turn within a switch's own section got a joint that is not there
  (Бекасово-1).
- *A scissors crossover's tracks straight through it* (2026-12-31; a
  dispatcher among the testers, on Успенская's 186, 188, 190 and 192: «это 4
  стрелки и глухое между ними»). Four switches whose two crossovers cross on
  site (`rows.cpp`, `scissors`; at three of them at least the straight way is
  the track's, not the crossover's). The rows take a line on over a switch by
  its plus, and 186's plus goes over the crossing: so 186 stood on a row of its
  own, one below 190 on the same track. A switch off its track's row for that
  reason (`bent_scissors`) is put on it, the pieces between the four belong to
  no line's row, and the line goes on past the switch level and only then off
  to its own row (`Work::on_track`). Its plus, its minus, its stroke and its
  number stay as they are on site. The ones the rows alone keep off are left
  out before any columns are looked for; the rest are drawn so where nothing is
  worse: crossings, overlaps, bad switches, ways going back, labels over one
  another, main lines' turns, empty rows (the row in the middle of such a
  crossing does not count as empty), width. A try keeps the station's scale
  (`Work::scale_most`): moving one switch had made tracks all over the station a
  column longer. Two stations of 256 change: Успенская, no wider, and
  Новокузнецк-Восточный (48 and 54), 271 columns → 256.
  Taking the plus and the minus of such switches the other way round before the
  rows are found was tried and dropped: Нижневолжск went from 39 rows to 60,
  Междуреченск from 30 to 36.
- *A switch's number and its stroke on one side* (2026-12-31; Успенская-II's
  switch 4). A number in the way of another label went to the other side of its
  switch and its stroke stayed («номера стрелок у черты должен быть»). Now the
  two go together, across the plus branch, between it and the minus, as far
  along as the number clears the minus's line (`SwitchGlyph::between`,
  `clear_of_minus`; `build.cpp`, `numbers_by_strokes`). It is done on the
  finished layout, so which drawing is kept does not hang on it, and only where
  the window has no more labels over one another, over lamps or over a line, and
  the number stays by its own branch. Of the 54 numbers away from their strokes
  on all routes' consoles 28 are by them again; the other 26 would lie over
  another label or a line there, or past their own branch, and stay as they
  were. One pair more is gone: Нижневолжск's 27 and «Порт 42».
- *Labels over one another on a console, as a fault* (all routes'
  consoles against v0.77.0, `openrts-signalling --all --console`, the
  window's overlapping labels: 15 → 17; worse Краснодар-1 0 → 1,
  Междуреченск 1 → 3, Павловск-I 0 → 1). On a console's layout the
  window's count of labels over one another (`Report::whole`, as
  `build()` finishes the drawing: emitted, then `keep_label_sides`) is
  taken before the last solution and for each way it tries. The labels
  off the bars with the station's scale are kept only where the count
  does not grow; else the station's scale alone, kept only where it does
  not grow; else the drawing as it was (`Report::last_pass`,
  `labels_before_last`, `labels_last`). *Second try* (that dropped the
  whole length rule for one pair: Краснодар-1's console lost its scale,
  19–24 back at 0.34–1.03 columns per 100 m beside 9–16's 1.40–1.54).
  Now the count is part of the length rule's own search, as its faults
  (`Work::label_pairs`, set for a console's last solution: the drawing
  emitted on the columns as they stand): all its constraints are tried,
  and where the count grows the halves are tried on their own, each kept
  where it adds no pair; on a console up to 24 tries (6 elsewhere), so
  only the tracks by a clash stay short. Where the labels off the bars
  with a solution of their own add a pair, the lengths alone are laid
  first and then the labels moved off the bars on those same columns
  (`keep_label_sides` takes back only those in new pairs); kept where
  the count does not grow. *Third try* (every track of Краснодар-1's
  console at 1.6–2.0 columns per 100 m but 19–24, left at 0.34–1.03: the
  search found them the tracks that brought switch 152's number over Г1's
  name). A pair is now eased before it is counted (`build.cpp`,
  `ease_label_pairs`): a switch's number in a pair goes to the other side
  of its switch (`SwitchGlyph::other_side`, its place mirrored through the
  point, the stroke staying; the layout file keeps it as `other_side`;
  the console and the labels' count draw it so; since 2026-12-31 the
  finished layout then takes it back to its stroke where it can, see
  above), else a signal's name in
  it to the other side of its line, each kept where the window then has
  fewer pairs and no more texts over lamps or over a line. The length
  rule's count, the last pass's and the finished console layout all do
  it, so the rule's try that brings such a pair sees it eased and keeps
  its tracks long. The second way of the rows is
  kept only where its finished drawing has no more of them than the first
  way's (`SoftRows::labels`, `labels_whole`; the result «more labels over
  one another»). An overview is not counted so: its labels hide by the
  zoom, and its parks have views of their own. The pairs were none of
  them a moved label: Краснодар-1's 152 / Г1 on the second way's rows
  (the switch's plus way drawn up a diagonal there), Междуреченск's
  190 / 174, 174 / М125, 170 / 164 and Павловск-I's Ч9Б / 9Б on the first
  way's rows, from the last solution. Where a console's second way has
  more, the console keeps the first way's rows.
- *Checks.* `openrts.diagram_builder`: a throat off a main line, a ladder
  of five switches with a long link and a signal in it, on a console each
  switch on its track's row, the tracks on rows one after another, a column
  to a row between the switches; the hump's bowl, its six tracks
  880–1100 m, each at least floor(0.75 × metres / 90) − 1 columns along
  its level line in the overview and a console's layout, with no extra
  crossing, overlap or bad switch; `openrts.content.diagram_builder`:
  Краснодар-1's 19–24 each at least 0.7 of 9–16's median columns per metre
  (0.17–0.61 of 1.27 before, 0.4 on the first try), the rows of 2, 1, 3,
  4, 5Б and 28 printed with what decided the second way of the rows and its
  overlaps, both ways' labels over one another and the last pass, the
  platforms' gaps over two rows and what became of them, the
  labels moved off the bars printed, and each park's overlapping labels
  printed by name; on
  Kuban's consoles every platform drawn along its track's level pieces
  on its side by its line at least 0.75 of its length
  (`check_platforms`), no line under a bar, every bar a side one's 0.4
  of a row thick or an island's `island_bar`, none
  nearer a line than `platform_margin`; Краснодар-1's platforms on their
  sides on the ground (1, 3, 5 above their lines, 2, 4, 6 below), the
  bars of the islands between 2 and 3 and between 4 and 5 each on one
  line in the middle between the two tracks, `island_bar` thick, those
  tracks at most two rows apart; two mains 5 m apart with a dead end
  between them farther on and an island on the other side: a row apart past
  the switch, the island as narrow, and with no switch there the row kept
  and the dead end named as what keeps it; the counter itself on a layout
  pulled a row apart by hand, and with a platform there; Краснодар-1's
  switches 34 and 38 on rows side by side, the empty rows of Kuban's
  consoles under 2.5 km (7.2 before); Тимашевская-1's п.5 covered by the bars beside track 5 at
  its place and length on 5's own columns per metre. Bounds raised for
  the wider drawing: Краснодар-1's overview within 180 columns (was 150)
  and 1.5 s (1 s), Староминская-Тимашевская's console within 140 columns
  (120); Краснодар-1's overview within 46 rows again (50 while a row was
  kept for the platforms).

### Stage 2: one read interface

**Built 2026-12-31** as "Reading a signal" (above): the readers of what a
signal shows are moved, onto a table and not onto a class with virtual calls;
of `SignallingView` the cab's codes by section and the point events are still
the plan.

**Builds.** `SignallingView` with its four channels; `rts_view` over
`SignalSystem`; every reader moved onto it.

**Files.** New: `include/openrts/signalling/view.hpp`,
`signalling/src/rts_view.cpp`. Changed: `simulation/src/klub.cpp`,
`trainplugin/src/dll_world.cpp`, `simulation/src/electronic_map.cpp`,
`simulation/src/traffic.cpp`, `viewer/src/signal_view.cpp`,
`trackmap/src/track_map.cpp`, the 0x460C sender in `game_server.cpp`.

**Done when:** render checks of signals on Kuban unchanged (zero differing
pixels, TAA/DLSS off); `klub_test`, `electronic_map_test`, traffic tests,
`server_test` unchanged; no reader includes `signals.hpp` except `rts_view`
and the RTS host.

### Stage 2a: ALS codes by section over the RTS database

Built otherwise (2026-12-31): by the interlocking's own sections and only where
openRTS lights the signals, "Codes in the rails" above. What follows is the plan
of before; its `T_Always_W` heads still count for what reads the signals.

A dispatcher among the testers (2026-12-13): no model of the circuit (feed
and relay ends, shunt, faults), but the ALS coding by insulated sections,
as a layer over the RTS database as it is, the sections' ends at first the
signals (their markers on the TDB).

**Builds.** In RTS mode `rts_view`'s `cab()` gives the code of the section
the train's head is on, not one made of the next signal's aspect seen
ahead: the sections run from signal to signal (each signal an insulated
joint, the end of a track circuit), each coded by the signal at its far
end (red: КЖ, yellow: Ж, green: З; the rows as data, the dispatcher's
earlier notes on the codes in them); station tracks coded along a set
train route only, side tracks and shunting routes none. The code changes
where the head crosses a joint, not at a distance before a signal.

What the content already says about uncoded sections (testers,
2026-12-13): most diverging routes are not coded; routes mark them with
`T_Always_W` heads (a script that always gives RESTRICTING) on the
crossovers and turnouts, both ways, so that in RTS a train going straight
gets green, to the side two yellow, and past the signal white on the cab;
whole tracks are uncoded on Uspensk and Chernyshevsk. Stage 2a keeps
these markers working: a section ending at a `T_Always_W` head carries no
code (white). A cab's yellow may stand for yellow or flashing yellow, or
for green and yellow with four-aspect blocks, and КЛУБ-У's commands К280
and К282 (the driver tells it the next signal is not red after a yellow
or a white) exist because the codes do not reach through a signal: the
КЛУБ's side, the train logic's (the user's craft), not the coding's.

**Files.** New: `signalling/src/cab_coding.cpp`, `tests/cab_coding_test.cpp`.
Changed: `signalling/src/rts_view.cpp`; `simulation/src/klub.cpp` reads it
through `cab()` (stage 2). The locomotive DLLs keep their aspects ahead
(they make their ALSN themselves).

**Done when:** a scripted run on Kuban and Uspensk changes the КЛУБ's code
at the joints and only there; a section before a red gives КЖ from its
joint on; a side track gives none; the КЛУБ's code delays (`klub_test`)
hold; the RTS signals' render and `server_test` unchanged.

### Stage 3: the native model, headless

**Builds.** The derivation (steps 1–10), `signalling.json5` and the derived
file with keys and `was`, the rules (`cis_rules`, templates as embedded
data), the engine (reverse index, rounds, timers), the RTS aspect derived,
`native_view`. A preview only: the viewer draws native lenses on one
station of an RTS route as an overlay, nothing in play.

**Files.** New: `include/openrts/signalling/{derive,rules,engine,view,
signalling_file,keys}.hpp`, `signalling/src/derive_*.cpp`,
`signalling/src/cis_rules.cpp`, `signalling/data/cis/*.json5`,
`cmake/embed_data.cmake`, `tests/signalling_derive_test.cpp`,
`tests/cis_rules_test.cpp`, `tests/signal_engine_test.cpp`.

**Done when:**
- Kuban: 56 entry, 76 block, 341 shunting; functions agree for ≥ 698 of 746;
  Uspensk ≥ 836 of 878; every `.rtsdb` station route found among the
  generated ones (or listed with the reason);
- the derived file is byte-identical across runs and machines;
  `signalling.json5` edits survive a rebuild; a changed source under an
  edit gives a conflict, not an overwrite;
- CIS rules: AB-3 and AB-4 sequences behind a train; a diverging route two
  yellow, the upper flashing when the next is open; invitation; shunting
  moon-white and blue; an exit's two greens or indicator by mast; ALS codes
  by section; the RTS aspect agreeing with the meaning;
- the engine: dirty recompute = full recompute on random changes; 1 thread
  and 8 threads give byte-identical states; an oscillating pair shows
  `stop` with `unsettled`, is reported once a minute and settles when its
  input changes; a table reaching no row shows `stop` with `rule_failed`;
  no signal ever permits after a failed or unfinished evaluation;
- `Indication` carries CIS route indicators in `displays` and ALSN in `cab`;
  `data` and `extra` stay empty;
- the preview draws native lenses on Титаровка (default first station) with
  a slider of free blocks.

### Stage 4: the diagram on the consoles

**Builds.** `diagram_ui` drawing (styles АРМ and relay), the console windows
of the ДСП (screens 01–19, 34–37 without editing), `dispatch_client`,
protocol v2 messages 32–40, districts as the model (a station = a district
by default), parks, the journal, the selected train. In RTS mode too (the
stations and sections of stages 1 and 1a).

**Files.** New: `include/openrts/diagram/draw.hpp`, `diagram/src/draw_*.cpp`,
`include/openrts/net/v2/signalling.hpp`, `net/src/v2/signalling.cpp`,
`dispatch/src/*`, `server/src/signalling_host.cpp`. Changed:
`viewer/src/track_control.*` (its route menus call the same commands),
`viewer/src/console_panel.*`, `viewer/src/net_session.*`,
`server/src/game_server.cpp`, `server/src/server_window.cpp` (the diagram
tab), `ui/src/text*.cpp`.

**Done when:**
- every screen 01–19 and 34–37 exists as drawn (or its difference is
  written in this document);
- a route set by clicks on the diagram, its preview and its refusal reasons
  equal the server's (a scripted test through the v2 messages);
- headless bots (`openrts-bots`) on two consoles set and cancel routes on
  one station at once: the replicated state equals the server's after each
  tick; the change list goes within one tick;
- Краснодар-1 opened by parks on Kuban, live; its whole station and each
  park readable at 100 % and 150 % (labels as stage 1a, search finds every
  signal, track and train), as screen 46;
- the game's and the professional view on the same station: the hints
  only in the first, the keyboard command line in the second; the server's
  rules preset the same for both;
- the old map menus still work (they send the same commands);
- replication: a test drops, reorders and corrupts `sig_changes` between
  the server and a bot console; the client notices every gap by `prev`,
  shows «нет данных», resyncs and ends equal to the server; a digest
  mismatch (a change applied twice on purpose) resyncs; a server restart
  (new epoch) makes the client take a full snapshot.

### Stage 4a: the АРМ as a program of its own

Needs no native signalling: it starts with today's console in RTS mode and
can go before stage 1, right after protocol v2 step 1 (built). The native
windows of stage 4 join it as they come.

**Builds.** The library `dispatch/` with today's console moved into it
unchanged (Track control, the console panel, players, chat, voice, the
radio call, the bell, the console's network session; the game master's
tab split from the railway work); `openrts-arm` hosting
it in a window of its own with its start form, drawn by OpenGL (ImGui's
target split, no WebGPU in it); the windows as instances and draggable out
into OS windows (multi-viewport, ImGui's OpenGL side), the layouts per role
and server; the game client hosting the same library; the
track's lines from the server for an АРМ without the route; the launcher's
button.

**Files.** New: `dispatch/CMakeLists.txt`, `include/openrts/dispatch/*.hpp`,
`dispatch/src/*` (moved from `viewer/src/track_control.*`,
`console_panel.*`, `players_panel.*`, `chat_window.*`, `console_bell.*`,
`radio_call.*`, the console part of `net_session.*`), `arm/CMakeLists.txt`,
`arm/src/main.cpp`, `arm/src/arm_window.cpp` (the window, the start form,
the docking, the layouts), `include/openrts/dispatch/transport.hpp` (TCP
now, WebSocket for 4b), `include/openrts/net/v2/track_lines.hpp`,
`net/src/v2/track_lines.cpp`. Changed: `viewer/CMakeLists.txt`,
`viewer/src/viewer_scene.cpp`, `viewer/src/window_viewer.cpp` (host the
library), `server/src/game_server.cpp` (the lines at a console's login),
`CMakeLists.txt` (ImGui's targets split: core, `_wgpu`, `_gl`),
`game/src/launcher.cpp`, `ui/src/text*.cpp`, `docs/server.md`.

**Done when:**
- `openrts-arm` logs in to a Kuban server as a ДСП and does everything the
  console does in the game client today (routes, junctions, signals,
  notices, the bell, chat, voice, the radio call), with no route installed;
- it is ready within 5 s of the login and uses a small fraction of the
  game's memory (measured on Kuban and written here);
- no WebGPU in it: `openrts-arm.exe` does not link `openrts_renderer` nor
  depend on `wgpu_native.dll` (the `openrts.deps` test checks the link,
  `dumpbin /dependents` the file); it runs on OpenGL 3.0 and on Mesa's
  software `opengl32.dll` at a usable speed (measured);
- the game client's console mode works as before, the same windows;
- a console window dragged out becomes an OS window with its own title and
  taskbar entry, works on a second monitor (clicks, menus, dialogs open
  there), docks back; two Track control windows of two stations at once;
  the layout comes back after a restart, and with a monitor unplugged its
  windows come back into the main one;
- an idle АРМ with three OS windows draws only on changes (measured: CPU
  and GPU near idle);
- the game master's tab in the АРМ without the route: a consist placed on
  the map, moved, its owner set, a traffic train started, time and pause;
  with the right split off, a ДСП's АРМ has no tab and the server refuses
  such commands from it with the reason;
- interface scale and font size: every console window at 100 %, 150 % and
  200 % with no text past an edge; a window moved to a monitor of another
  Windows scale takes it; the details panels fold and the «Компактный»
  layout leaves the diagram alone;
- bots: an АРМ and a game-client console on one station at once see the
  same state;
- a server without protocol v2: refused with the reason.

**Built so far (2026-12-14): the screens as real windows.** The plan's
pictures 01 and 17 are drawn by code, not by the Pillow kit (the
developer's question through the testers' channel: can the mock-ups be
ImGui itself):

- ImGui's targets are split: `openrts_imgui` (core + GLFW),
  `openrts_imgui_wgpu` (the game, the server's window, the editor),
  `openrts_imgui_gl` (`openrts-arm`);
- `diagram/`: `openrts_diagram` reads a station's layout from JSON5
  (`arm/demo/berezovo.layout.json5`, Берёзово exported from the kit) and
  `openrts_diagram_ui` draws it with the live state on an `ImDrawList`:
  sections, routes, the queue's dotted line, switches in all their
  states, micro-signals with their lights, joints square to the track,
  train numbers, stretches, platforms, picks for the mouse;
- `dispatch/`: the console's windows from a `Console`: the menu bar, the
  command bar, the station window (toolbar, diagram, stretches' cells,
  legend line), the object panel, the route queue, the journal, the
  status line, the switch's legend; texts in `ui/src/text_dispatch.cpp`;
- `arm/`: `openrts-arm --demo 01` (or `17`) opens a scene from
  `arm-demo/*.json5` beside the program in a window on OpenGL 3.3 (3.0
  where there is no more), docked as in the picture; `--capture out.png
  [--size 1920x1080] [--no-caption]` writes a frame and quits; `--list`
  lists the scenes.

The scenes hold the words a dispatcher reads in Russian, as the server
will send them. The other tabs (park, stretches, the train card,
automation, responsible commands) say which picture shows them until
they are drawn. Today's console is not moved into `dispatch/` yet: that
and the login are what remains of this stage.

**Built so far (2026-12-18): every sheet, and the АРМ as a simulator.**

- Every sheet of the plan, 01–53 (but the kit's sample 00), is a scene
  `arm/demo/NN-*.json5` drawn by real windows: `openrts-arm --demo NN`.
  A window's content is blocks read from JSON5 (`dispatch/blocks.hpp`:
  properties, tables, cards, banners, menus, timers, a diagram with what
  is drawn over it); the ДНЦ's line is `line.hpp`, the ГИД `graph.hpp`.
- The interlocking is a library, `signalling/` (`openrts_signalling`), with
  no window and no network in it: the infrastructure built from station
  layouts (`plan.hpp`), the state, the commands with the reasons of a
  refusal, the tick (`world.hpp`), the canonical text of the state and its
  hash. It is the volume of stages 1 and 3 that Берёзово and the stretches
  of the demo line Сосновка — Кедровая need; the server takes the same
  library in stage 6.
- A console talks to it through `signalling::Session` (`session.hpp`): one
  snapshot, then changes, a digest to check the mirror, the replies, the
  messages window's lines, the ГИД's events, the selector's voice lines,
  documents to a driver. A server gives the same interface over the
  network; connecting to it replaces the transport and nothing else.
- `openrts-arm` with no arguments is the simulator: the session's other
  side is `signalling/sim/` in the same process (the line from
  `arm/demo/sim-line.json5`, trains that run by the signals, the
  automation of stations nobody holds, bot ДСП and ДНЦ, faults). The live
  consoles are `dispatch/desk.hpp` (АРМ ДСП), `line_desk.hpp` (the ДНЦ's
  line, the ГИД that writes itself, the selector) and the workplace that
  holds them with the simulator's own window (`dispatch/workplace.hpp`):
  seats, faults, trains, recordings.
- **The trainer's second line: the district station Кленовая**
  (2026-12-19; asked by the dispatchers among the testers: a station
  «потяжелее», for shunting work). `arm/demo/sim-yard.json5` is the
  made-up section Ольховая — Кленовая — Ивовая; its middle station,
  `arm/demo/klenovaya.layout.json5`, is an участковая станция of 26
  switches: two main tracks with two crossovers in each throat, the
  receiving and departure tracks 3, 4, 5, 6, the sorting and departure
  tracks 7, 9, 11, the headshunt 13 at the odd throat (вытяжка: it serves
  tracks 5, 7, 9, 11 and no others), the locomotive dead end 8 (to tracks
  4 and 6), the goods yard's dead ends 15 and 17 behind the even throat
  (from tracks 5, 7, 9, 11). 172 routes: a reception from either end onto
  each of the nine tracks, a departure from each, the shunting routes. The
  file's morning: freight trains that stop for a quarter of an hour,
  passenger and suburban trains, train 2003 formed on track 9 (it leaves
  when the ДСП opens Н9), and three shunting units, М51 on the headshunt,
  М52 in the goods yard, М53 in the dead end 8 (since step 2 also eight
  cars with no locomotive, В1, on track 17). This is step 1 of the
  heavier station: the units run by the shunting signals as the first
  line's М5 does («Тренажёр» → «Поезда»: turn round, stand), so a move
  from track 7 to track 11 is Ч7 → 13, turn round, М7 → 11. Cars, coupling
  and uncoupling are step 2 (the next point but one); commands to the
  shunter and scenarios with tasks are the next steps. A bot ДСП at Кленовая keeps the
  through routes of the main tracks set and sends nothing from a side
  track (as on the first line): 2003 is the person's train.
  - **Choosing the line.** «Файл» → «Учебная линия» lists the lines beside
    the program: the files `sim-*.json5` of the folder `arm-demo` (not the
    diagrams, `*.layout.json5`) that have `stations` and a `scenario`, each
    by its `name` and its `about` («Ольховая — Ивовая: участковая станция
    Кленовая (парки, вытяжка, тупики)»). The one chosen starts its own
    scenario; its file's name is kept in the layouts' folder
    (`trainer-line.txt`) and the program opens with it the next time
    (`--line` given: that line, nothing remembered is read; a capture
    always starts with the first line). A line of one's own is a file put
    there under such a name.
  - **Recordings.** A recording or a snapshot names its line's track by its
    hash (`infra`), as before: one made on another of the trainer's lines
    is opened with that line, which is found among the listed files by
    that hash. Nothing in the files' format has changed, and the first
    line, its hash (`99444ed0…`) and the testers' recordings are as they
    were.
  - **Tests.** `openrts.signalling` (`test_yard`): the table of Кленовая
    (the routes of the yards, the headshunt, the dead ends, their
    buffers), a unit's move from track 7 to track 11 by the headshunt with
    a reception onto the locked track refused meanwhile, 2003's departure
    by the person's hand, the file's morning with a bot at the station
    (every train leaves the line, the units stay). `openrts.diagram`: the
    three hand-made diagrams (Берёзово, the passing station, Кленовая) in
    the diagram's part of a 1920 × 1080 console have no text over another
    text or over a signal's lamps (`diagram::count_labels`).
- **The trainer on a real route** (2026-12-19, a first cut). «Файл» →
  «Маршрут RTS…» (or `openrts-arm --route <the route's folder>`, or
  `--root <the game's folder> --route <name>`) opens a route of the game
  as the trainer's line with no server and no file between: the program
  reads the route's track database and signals from the game's folder and
  goes the server's way with `--signalling-route` (`build_route_line` →
  `console_files` → `load_line`), in `arm/src/route_source.cpp`. The window
  asks for the game's folder (kept in `rts-root.txt` of the layouts'
  folder), lists its routes (the folders of `ROUTES` with a `.tdb`),
  builds the chosen one off the window's thread and then asks for the
  seat: the station whose ДСП the person will be. The route and the seat
  are kept (`rts-route.txt`), and the program started with no arguments
  opens them again; a trainer's own line chosen in «Учебная линия» takes
  that place back. Nothing is written into the game's folder.
  - **What works.** Each station's diagram as a console on the server
    shows it, the interlocking's table on it (Kuban: 14 stations, 555
    switches, 1135 signals, 2678 routes with the ways out past the entry
    signals), routes set by hand under the same rules, the reasons of a
    refusal, the queue, the stretches' directions, the ГИД. The person sits
    as the ДСП of the station chosen in the window (`--seat <station>` on
    the command line; «Тренажёр» → «Моё место» changes it), the other
    stations are the automation's. The trainer's own trains run on it too: «Тренажёр» →
    «Поезда» puts one at an end of the line or on the chosen section, and
    it goes by the signals.
  - **How long it takes.** Kuban on the testers' build: 2.2 s from the
    click to the diagram (the files' index and the track database 1.3 s,
    the stations 0.5 s, the diagrams 0.3 s, the routes and the consoles'
    texts under 0.1 s). No cache beside the route is needed. A tick of the
    whole route costs about 0.02 ms.
  - **What the program links for it.** `openrts_signalling_route`,
    `openrts_simulation` (the track database), `openrts_core` (the files of
    an installation with its mods), on top of `openrts_formats` it had: no
    renderer; the program is 7.7 MB with them.
  - **Timetable, speeds and grades** (2026-12-19; format 3 of the
    recordings, rules still 12; all of it in `timetables.md`). A route
    opened in the trainer has a timetable now (the file
    `timetables/<route>.timetable.json5` in the АРМ's folder: the route's
    scenarios' trains, the rest made from the running times), its speed
    posts and its heights are read into a `signalling::LineProfile` beside
    the infrastructure, and the session's trains run as trains: each by
    its category's and its consist's strength, under the limits over its
    whole length, with the grades, by the timetable's times. The ГИД has
    the plan, the fact, the forecast and its alarms; the card's
    «Расписание» is filled; «Вид» → «Данные маршрута» lists what the
    route's data lacks. The timetables are a library of their own
    (`openrts_timetables`) that knows nothing of the interlocking: the
    trainer is one consumer of it.
  - **The automation on a whole line** (scenarios with `dynamics` only).
    A route is set for the train that needs it and is not kept; a train
    with a technical stop goes to a side track that leads on, another to
    the main track or, when it is taken, to a side track; route signals
    of a big station are opened; a single track's direction is asked for
    the train before it. A block signal inside a station's borders that
    belongs to no stretch (Краснодар-2, Ведмидивка on Kuban) is never
    lit: such a train runs past it, and «Данные маршрута» names it. A
    scenario without `dynamics` keeps the automation it had.
  - **What it lacks.** The automation does not plan ahead (two long
    trains can lock each other at a small station); trains appear only
    where the line has an open end or on a station's track; a timetable
    is edited in its file, not in the program; a recording made there
    opens only while the same route is open (it is not among the lines of
    «Учебная линия») and, made with `dynamics`, only with the same speeds
    and grades. The line's hash is the one a server builds, so a recording made
    on a server and one made here name the same track. **Before the game
    moves to the new system the user checks the АРМ with the server over
    the network; `--signalling-route` is not the default until then.**
  - **Test.** `openrts.content.signalling_route` (`trainer_on_route`): the
    consoles' line of Kuban handed to the trainer's simulator, the
    automation's routes, the person's own route at Титаровка, a train from
    each end of the line ten minutes on.
- **Cars in the trainer** (2026-12-19; rules 12, format 2 of the
  recordings; step 2 of the heavier station). A trainer's train is made of
  a locomotive and cars, and cars can stand on a track with no locomotive.
  - **What a train is made of.** A train's plan may count its cars
    (`cars: 41`: so many behind the locomotive; `loco: false`: cars with no
    locomotive, put on a section by `where`). A train given as one piece,
    as every train was before, is counted when it is first taken apart: a
    locomotive of 20 m before cars of 14 m; a suburban train and a
    shunting unit given as one piece are not taken apart (a multiple unit,
    a locomotive alone). The engine keeps the count, the cars' length
    together and how many of them are before the locomotive the way the
    train runs (`cars`, `cars_mm`, `ahead` of `sim::Train`): turned round,
    a train that pulled pushes. Cars may be on both sides of the
    locomotive.
  - **Uncoupling.** «Тренажёр» → «Поезда», a train chosen, the part
    «Вагоны»: the consist in words left to right as on the diagram («10
    ваг. — локомотив»), how many cars to leave, «Отцепить N слева» and
    «Отцепить N справа». The train must stand; the cars are taken from
    that end as far as the locomotive (more than there are, or cars from
    the locomotive's own end: a line in the protocol, nothing done). They
    stay where they are as cars with no locomotive named «В1», «В2», …: a
    plate of the shunting colour with no arrow on the diagram, «10 ваг. без
    лок.» in the list. The plates of several trains in one section stand
    side by side, left to right as the trains stand on the track (the
    trainer tells the console where each is; before, they were drawn one
    over another at the section's middle). On a real route's line the server
    tells it (`sig_trains`, `TrainExtent::at_mm`) since 2026-12-26: until
    then the plates stood there in the order of the trains' numbers inside
    the server. The ДНЦ's station tracks list them in that order too. The interlocking sees them as an occupied section
    like any train; the ГИД draws no thread for them, the automation sends
    them nowhere and no command is for them but «Убрать».
  - **A stop before what stands on the way** (rules 12). A train looks for
    another train's body on its way, the way the switches lie, no farther
    than the place it would stand at anyway (a closed signal, the end of
    its shunting route, a buffer), and stands 10 m before it. Under rules
    1 to 11 it ran through: a move sent onto an occupied track (rules 10
    lock such a route) stood inside the cars. A body the head is already
    inside of does not hold it, so two trains of an old snapshot that
    stand one in the other part as they did.
  - **Coupling.** «Прицепка: подъехать и сцепиться» (the button says
    «Прицепка: отменить» while it is on, the list says «прицепка») makes
    that stop the cars themselves: the train runs up to them and the two
    are one train, the cars before the locomotive; the protocol says
    «поезд М51 сцеплен с вагонами В1: в составе теперь 10 ваг.». It may be
    switched on before the route is set: the move then couples as it
    arrives. Only cars with no locomotive are taken: at a train with its
    own locomotive the move stands and the protocol says why. To take the
    cars a train has just left behind it, it is turned round first.
  - **A move with cars.** From then on the cars are the train's length:
    the same shunting routes, the same stop with the tail 3 m behind a
    shunting signal, the same release of the sections behind the tail. The
    test's work on Кленовая: 2003 leaves ten cars on track 9 and departs;
    М51 comes from the headshunt by М7 → 9 (a shunting route onto the
    occupied track), stands 10 m before them, couples, turns round, pulls
    them to the headshunt (Ч9 → 13), turns round, pushes them onto track
    11 (М7 → 11), leaves them there and goes back.
  - **New cars.** «Новый поезд» has «вагоны без локомотива (на выбранной
    секции)»: standing cars put on the section chosen on the diagram.
  - **A new train's length** follows its kind as it is chosen: passenger
    and freight 400 m, suburban 220, shunting 20 (a locomotive alone;
    2026-12-23, testers: a shunting engine left with a freight train's
    400 m stood at the end of a 277 m dead end over its switches).
  - **The files.** A recording has the actions `uncouple` and `couple`, a
    snapshot the trains' cars; a file with neither is byte for byte what
    it was, and the format's number is 2 so that an older program refuses
    a file with cars in words (docs/signalling-recordings.md, "Versions").
    The first line, its hash and the recordings of the tests are as they
    were: the program's seven and an hour of a tester's live work at
    Берёзово (`08-tester-hour.json5`, the twelfth build, rules 11) end in
    the same states under rules 12.
  - **An order to the driver and the shunter's reports** (step 3 of the
    heavier station). «Приказ машинисту» in the same list: «Проехать N ваг.
    и встать» — the train runs so many cars' lengths the way it faces (its
    own cars' length, 14 m for a locomotive alone), as far as the signals
    and what stands on its way let it, and then stands held («задержан
    тренажёром»; «Отпустить» or a new order moves it on). It runs past the
    place it would stand at by itself behind a signal (rules 7) too, under
    rules 15; with nowhere to run at all the order waits, and the protocol
    says so («поезду М51 пока некуда ехать: приказ ждёт»). The list shows
    «приказ: ещё 42 м», the button «Приказ: отменить (осталось 42 м)»
    calls it off. That is «осадить на пять вагонов»: turn the train round,
    set its route, give the order. The protocol carries the reports a ДСП
    hears by radio: «поезд М51 остановился перед вагонами В1: до них 10
    м» (or «перед поездом …») when a train comes to a stand before a body,
    «поезд М51 проехал, сколько было сказано, и стоит» when an order is
    done, and the coupling's line above. An order is the action `order`
    of a recording (a train's number and `cars`; 0 calls it off) and
    `order` of a train in a snapshot.
  - **Scenarios with tasks** (step 4 of the heavier station). A scenario
    may list what the person is asked to do: `tasks` beside `trains`, each
    with its `text` and what must hold for it to be done, all of it at one
    moment: `cars: {on, count}` — so many cars with no locomotive stand
    with all their length on the section; `gone` — the train of that
    number is not on the line and not due to come; `free` — the section
    is free; `train: {number, on}` — the train stands with all its length
    on the section; `by` — the clock it is asked by («08:40»); `after` —
    the task counts only once the task of that number is done («вернуть
    М51 на вытяжку, когда вагоны переставлены»: the unit stands there at
    the start too). The simulator looks at them after each tick and marks
    a task done once, with the tick; the tasks and their ticks are part of
    its state (a snapshot keeps them, a recording's scenario has them),
    left out where there are none. The «Тренажёр» window shows «Задания:
    выполнено 1 из 5» first: each task's text, green when done («выполнено
    в 08:11:25»), yellow when done after its time («позже срока (к
    08:40:00)»), «не выполнено; срок — к 08:40:00» until then; the
    protocol says «Тренажёр: задание 1 выполнено: …». The morning of
    Кленовая has five: send 2003 leaving ten of its cars, move them to
    track 11 by the headshunt by 08:40, bring М51 back to the headshunt,
    take the eight cars of track 17 to track 7, lead every train of the
    morning through. Nothing is scored and nothing ends the session: the
    tasks say what the work is and when it was done.
  - **What it does not do yet.** The orders are the trainer's list, not a
    radio: a train is not told «вытянуть за М7» in one word (its route and
    the rule of the tail 3 m behind the signal do that), and it asks for
    nothing itself. Cars have no numbers, loads or destinations, so a task
    counts cars on a track, not which cars. A task has no mark for a train
    late by its timetable (the ГИД shows that). A train cannot be told to
    take a train with its own locomotive (a second locomotive, a pusher).
  - **Tests.** `openrts.signalling` (`test_cars`): the work above with its
    refusals, the interlocking's view of the cars, a snapshot with cars
    restored to the same hash, the session saved as a recording of format
    2 and played to its hash, a train with its own locomotive not taken,
    an order of five cars run to within 0.3 m and reported, an order
    called off, a snapshot with an order under way, four tasks done in
    the order of the work (one of them late, one waiting for another) and
    carried to a console; the versions' test
    reads a file of format 1 with the note and plays it to its hash.
- **The same route twice** (rules 3, 2026-12-18). A route asked again
  while its instance waits in the queue is refused («маршрут Ч6 →
  Сосновка уже в очереди», `route_already_queued`); one that is set is
  refused as before («маршрут … уже задан от светофора …»). Under rules 1
  and 2 it went into the queue a second time: the train left by the
  first, the second locked at once and opened its signal for nobody,
  holding the throat (found by the testers). The next instance of auto
  working is made by the interlocking itself and is not touched.
- **A shunting move ends where its route does** (rules 4, 2026-12-18;
  `signalling/sim/simulator.cpp`, `shunting_way`). The simulator's
  shunting train enters a section only when it is locked in a shunting
  route or is the track or section that route leads to, and never a
  stretch's section: where a route's end has no signal of its own (Ч5 →
  НП: the section behind the entry signal) it stands 15 m before the
  joint, inside the station. Before, it ran on until a signal that faced
  it: out behind Н onto the stretch, against a train (found by the
  testers). Dead ends and tracks are as they were: at the end, at the
  signal that faces it.
- **Toward a stretch a shunting route ends behind a shunting signal**
  (rules 5, 2026-12-18; `signalling/src/plan.cpp`, `adjoins_stretch`).
  The dispatchers among the testers: a shunting route to the entry
  signal (behind the last shunting signal, to the station's boundary) is
  not set; where НП or ЧП has no shunting signal, one is put; an occupied
  stretch does not refuse the route, the driver keeps inside the station.
  The table is derived by one rule, with no list of exceptions. A
  shunting route's walk that comes to a track section which runs with no
  switch to a block section (the section before the entry signal) makes a
  route only when a signal a shunting route starts from stands at that
  section's inner end, facing into the station: the one that brings the
  move back. Such a route locks the throat, leads onto that section
  (`destination`), is marked `Route::behind_signal`, named by the signal
  («Ч5 → за М3») and asked for by it: a command that names the section as
  its end finds no route («нет маршрута от Ч5 до НП», `no_path`), and the
  console neither lights the section as an end nor takes a click on it
  (the strip says which signal to click). Nothing of the stretch or of
  the approach is checked: the route is set with a train before the
  entry signal, and the move stands 15 m before the boundary (rules 4).
  The trainer's stations got the signals they lacked: Берёзово М3 (НП)
  and М6 (ЧП) beside М1 (НДП) and М2 (ЧДП); the small stations М1 (НДП),
  М3 (НП), М2 (ЧДП), М4 (ЧП). A real station (stage 1) with no shunting
  signal at a throat's boundary gets no shunting route toward that
  stretch.
- **A shunting move stands right behind the signal that brings it back**
  (rules 7, 2026-12-19; `signalling/sim/simulator.cpp`, `back_signal`,
  `clearing`). The testers sent М5 behind М3 and pressed «Стоять» as soon
  as its mark stood on НП: the 40 m move stopped at once with its head
  37 m past the signal and 3 m of its tail still before it, on 1СП.
  «Развернуть» then put its head on 1СП, before М3; the route Ч5 → за М3
  stayed «занят поездом» and no route from М3 could be set. Left alone
  the move would have run on to 15 m before the section's far joint, by
  the entry signal, for some ten seconds more, and nothing told the
  dispatcher that it was not yet behind the signal. Now a shunting move
  whose way ends in a section it came into past a shunting signal facing
  back (not a station track) stands right behind that signal, its tail
  3 m past the joint; a move longer than the section stands as before,
  2 m before the far joint. And «Стоять» pressed while its head is
  already behind that signal and it is not yet at that place does not
  stop it across the joint: the move pulls on to its place and stands
  there, and the journal says so («поезд М5 встанет за светофором М3:
  его хвост ещё перед светофором»). Everywhere else «Стоять» stops a
  train at once, as before. `openrts_signalling_replay --train <number
  or id>` prints where a train's head and tail are each time it stops,
  starts or turns round: the tool this was found with.
- **The second move behind the same signal** (rules 15, 2026-12-25;
  `signalling/sim/simulator.cpp`, `room_behind`). The testers
  (Краснодар-1, М3) sent a shunting engine behind М3 and a second one
  after it. The first stood right behind the signal (rules 7), its tail
  3 m past the joint of a section 200 m long; the second stood 10 m
  before it, on the throat's section, its route still locked and no way
  back by М3. «Проехать 3 ваг. и встать» did not move the first one on
  either: the place behind the signal was as hard a stop to it as a
  closed signal, the order stood in the list («приказ: ещё 42 м») and
  nothing moved. Now the place of rules 7 is where a move stands with no
  word to its driver and nobody after it:
  - as soon as a shunting route is open for another move onto that
    section, the one that stands there runs on by that move's length and
    10 m more, no farther than the section lets it (2 m before its far
    joint, 15 m before a closed signal, 10 m before a dead end); the
    protocol says «поезд ТЭМ2-7014 проезжает дальше, чтобы за ним встал
    ТЭМ2-6061». With a third one coming both move up. The moves coming in
    are found along the track from its tail, over the joints they may
    pass now; one held («Стоять»), turned round or run by the train
    signals makes no room, and nobody makes room for one that is turned
    round or runs by the train signals;
  - a driver's order runs past that place to the way's own end: the
    joint, the closed signal, the dead end, the cars or the train before
    it.
  Alone and with no order a move stands right behind the signal as
  before. In a section too short for both the second stands with its tail
  in the throat, as a move longer than the section does.
  `openrts.signalling` (`test_room_behind`): two units behind М3, the
  second whole behind it and brought back by М3; a held first one; an
  order to a locomotive alone and to one with cars; an order with nowhere
  to run.
- **The aspects follow РУ-56-2018** (rules 7, 2026-12-19;
  since 2026-12-31 `signalling/data/cis/aspects.json5`, "The aspect
  table"). The interlocking's
  aspects were compared with «Руководящие указания по применению
  светофорной сигнализации в ОАО „РЖД“» (the pages below are the
  document's own). What agreed: reception on a main track one yellow,
  passing by it the green, reception on a side track two yellows, passing
  by a side track two yellows with the upper one flashing (p. 13); the
  shunting lunar white and blue, the invitation a flashing lunar white on
  the same lamp (9.3, p. 11). What was changed:
  - a departure onto the wrong track where the train runs by its cab
    signal (no block signals stand for that way) shows the lunar white
    beside its aspect: one yellow and the white with one block free, the
    green and the white with two or more, two yellows (the upper one
    flashing with two blocks free) and the white from a main track over
    a switch's minus (3.2.4, p. 7; drawings pp. 14, 21, 66). Before, it
    showed the aspects of the right track. Where the route has block
    signals for both ways on that track (a two-way automatic block with
    masts, pp. 24, 57) the exit signal keeps the ordinary aspects; the
    route indicators of those pages are not modelled;
  - the exit signal of a side track shows one yellow or the green also
    when its route goes over a switch's minus (pp. 13, 21). Before: two
    yellows. A main track is one whose number is a Roman numeral (I, II,
    IА); the exit signal of a main track over the minus shows two
    yellows as before, the upper one flashing with two blocks free;
  - a signal open by the straight way whose next signal is open with two
    yellows shows one yellow flashing: an entry signal before a main
    track's exit signal open over the minus, and the block signal before
    an entry signal open onto a side track (p. 13). Before: the green;
  - an invitation is not given for a departure onto the wrong track
    (3.2.4, p. 7; 9.2, p. 11; drawing p. 32): the command is refused
    with its reason.

  Left as they are, for the people who know the rules to decide: the
  entry signal before an exit signal open onto the wrong track (the
  document's note to pp. 14 and 21 waits for a change of the rules of
  operation; here it shows what it shows before any other exit signal);
  the older aspects that existing interlockings may keep
  (3.1.4, 3.2.5, p. 7). Where the stretch is one block (p. 33, case 1)
  the exit signal stands right before the next station's entry signal,
  and the same rule gives that page's aspects: one yellow before it
  closed, the yellow flashing before it open with two yellows (the exit
  signal of a side track too: Н3, Н5 there), the green before it open by
  the straight way. The trainer's line has no such stretch (every one
  has five blocks or more), so there an exit signal never shows a
  yellow flashing, and no test sets that case. A signal that can show two yellows is drawn with two yellow
  lenses (`lenses_shown`: a second one below the red where the signal's
  own set has one and some route of it shows two yellows, `two_yellows`;
  p. 13: the exit signals of main tracks Н1 and Н2 have two, a side
  track's Н3 one). Until 2026-12-19 a main-track exit signal was drawn
  with the four lenses of its kind, and its «два жёлтых, верхний
  мигающий» looked like one yellow flashing, an aspect no exit signal
  shows: the dispatchers among the testers reported it as a flashing
  yellow on exit signals. The interlocking's state was right and is
  unchanged (no new rules version). The test sets every departure of the
  trainer's line from a side track onto the right track: the green with
  two blocks free or more, one yellow with one, and the green also with
  the next station's entry signal open onto a side track. In the game the mast shows what the
  route's own signal scripts show: the server opens and closes the
  signal, the aspect above is what the consoles show.
- **Three yellows up to a dividing signal** (rules 18, 2026-12-26;
  testers: Krasnodar-1, three yellows on the mast and two on the
  console). A station's track may be divided in two parts, А and Б, by
  a route signal. A reception onto the near part, up to that signal,
  shows `three_yellow` while it is closed, whether its way lies over a
  switch's minus or straight (rules 1 to 17: two yellows, or one
  straight), and the signal before shows the yellow flashing, as it does
  before two yellows. With the dividing signal open the aspect is what
  it was. The train's speed past the signal and the cab's code are the
  route's own scripts' and stay.
  Which receptions: `Infrastructure::three_yellows`, a list of a signal
  and the part it receives onto; `finish()` sets `Route::three_yellows`
  from it. On a real route the builder fills it
  (`Builder::three_yellows`) where two signs agree:
  - the route database's author marks the way: the name of a station
    route from the one track onto the other says «[три желтых]» or «[три
    жёлтых]» (`RouteStations::three_yellows`, by the tracks' points);
  - the track shows it: the reception ends at a route signal
    (маршрутный) from which another reception leads on.

  No station or signal is named in the program. On the installed routes
  that is Krasnodar-1's ЧМI and ЧМII onto 1БП to 6БП (12 receptions)
  and Павловск-I's НМ1Г, НМ2Г onto 7БП to 10БП and ЧМ1А, ЧМ2А onto 7АП
  to 10АП (16; until 2026-12-27 8: НМ1Г and ЧМ2А, on automatic block from
  the start, were taken for a stretch's signals).
  Where the signs differ the console keeps two yellows: a divided track
  with no mark (Krasnodar-1's parts А from НМI and НМII, tracks 6 and 9
  of Новокузнецк-Пассажирский), a mark on a composite route that begins
  at the stretch. Kuban's script lights three yellows at ЧМI and ЧМII
  before every closed signal, track 18's too: that is the route's error,
  and the console shows two there.
  The list goes to the consoles in the infrastructure's text
  (`three_yellows`, written only where there is one) and is not in its
  hash: a console built before passes the word over, has the same hash
  and takes the line. Its state has two yellows there (level 6 and
  below, "A console's level"). The picture of a signal that can show
  three yellows has three yellow lenses (`lenses_shown`).
  Checks: `test_three_yellows` in `tests/signalling_test.cpp` (the rule,
  the consoles of levels 1, 5, 6 and 7 with their digests), in
  `tests/signalling_net_test.cpp` (a console of level 6 on a server's
  line) and in `tests/signalling_route_test.cpp` (a divided track derived
  from its labels and database); with a game folder the last one checks
  the lists above.
- **The first block as the game has it** (rules 20, 2026-12-28; testers:
  Krasnodar-1, НII red in the game with the route set and the signal open
  on the console). The game's own signal holds red until its whole block
  is clear, and that block runs to the next signal with a normal head.
  The console ended it at the first joint, so it opened НII behind a
  train that was still in the game's block. Now the sections up to that
  signal are one block: a departure waits with the reason "the first
  block section is occupied", and the lamps count blocks the same way.
  Which joints are no end: `Infrastructure::through`, filled by the
  builder from the route's signals and their sigcfg types
  (`mark_block_ends`, `through_signals`; a joint takes the nearest signal
  within 100 m); `find_blocks()` makes `Route::block` and `Signal::block`
  from it. The list goes to the consoles in the infrastructure's text
  (`through`, written only where there is one) and is not in its hash.
  `openrts-signalling --route "*" --blocks [--list]` counts them.
  Checks: `test_blocks` and `blocks_on_route` in
  `tests/signalling_route_test.cpp`; on a server with a train on ЧД-2, on
  ЧД-1, past signal 1, and with none.
- **A reception up to a signal right behind a switch** (rules 21,
  2026-12-28; a dispatcher among the testers, Pavlovsk's Немцово: "no
  route from НД to IIП"). НМ2А stands 4 m behind switch 44, so the last
  section before it is the switch's and not a track's; the search took no
  such reception, and nothing past the signal could be reached from the
  entry. Now the route leads up to the signal (`Route::to_signal`): it is
  asked for by the signal and named by it («НД → НМ2А»), `destination` is
  the station's track before the switch, where most of the train stands,
  or none. The switch's section is let go when the train has left it, not
  when it stands before the signal: its head is on it. Then the route
  from НМ2А onto IIП, or both at once with «Набор маршрута до дальнего
  светофора» on; with it off, a click on IIП names the signal on the way.
  Not made: up to a signal inside a switch's section (the way on would
  run over the same one), with nothing past it, or onto a depot's track
  (the next item). On the installed routes 14 such receptions: Novokuznetsk 10,
  Pavlovsk 3 (Околицы's Н3А and Н4А too), Kievskij 1.
  Checks: `test_signal_behind_a_switch` and
  `requests_of_the_dispatchers` in `tests/signalling_route_test.cpp`.
- **Level crossings in the interlocking** (rules 22, 2026-12-28; a
  dispatcher among the testers: «Директива ЗП и ОП — это принудительное
  закрытие и открытие», the stretches' close by themselves, the stations'
  are half automatic, «выдержка времени в 1 минуту»). A crossing is
  `Infrastructure::road_crossings`: its places on the graph's edges, how far
  before it a train is told of (the game's own approach length,
  `CrossingWatch::notice`: 0.8 to 2.8 km on Pavlovsk), its station, or none
  when all its tracks are a stretch's. It is not in the line's hash; an
  older console passes over the key. The state (`State::road_crossings`) is
  open, closing for 60 s (`Settings::crossing_notice`), closed; it opens 8 s
  after nothing holds it (`crossing_release`). A train on it closes it at
  once.
  A stretch's crossing closes when a train running to it is on the block
  the notice reaches: whole blocks back from it, along the way the switches
  lie, past automatic signals, up to a station's closed signal. A
  station's closes, with a route set over it, when a train is on the
  section before the route's signal or in the route; for a train that comes
  by signals set for it as a stretch's does. A train standing at a station
  with no route set holds none: the road would be shut till it left. A
  route cancelled with the train before its signal holds it till the route
  is released, all the time delay, and ОП is refused till then.
  The signal: a route set for a train that already stands before it waits
  with its signal till the crossing is closed (the reason
  `crossing_closing`, on the console with the time left). Set from a free
  track it opens at once, and the crossing closes as the train comes onto
  the track. The crossing may also lie between the train and the signal, on
  the same track (a road over a park's end): the signal waits for that one
  too. An open signal is never closed by a crossing, and a stretch's
  crossing holds no signal. The automation's and the server's own routes
  wait like a ДСП's.
  The directives (`CloseCrossing`, the station's ДСП): ЗП closes it and
  keeps it so with or without trains, so that a route set after it waits
  for nothing. ОП takes ЗП off and opens the crossing. It is refused, under
  ЗП too, while a train needs it closed: one going by a route over it
  (`crossing_in_route`: «отмените маршрут …»), one on it or running to it
  (`crossing_train`). A stretch's crossing takes no directive
  (`crossing_automatic`). On the console both are in the crossing's menu
  and on its card; ЗП is given at once, ОП is confirmed.
  The players see the same: the server tells their games the states
  (`docs/net-protocol-v2.md`, revision 7), and the gates and lights follow
  them (`docs/world-objects.md`). A pedestrian crossing made of a `LevelCr`
  object is a crossing like the others.
  On the installed routes (`openrts-signalling --route "*" --crossings
  [--list]`) 236 crossings: 146 of stations, 90 of stretches, none off the
  graph.
  Checks: `test_crossings` in `tests/signalling_test.cpp`, `test_commands`
  in `tests/crossings_test.cpp`, `level_crossings` in
  `tests/net_v2_test.cpp` and `tests/car_destinations_test.cpp`.
- **A signal onto a depot's track** (въездной; rules 21, 2026-12-28; a
  dispatcher among the testers, Pavlovsk's Околицы: П9 stays red on a
  route that passes it and opens lunar white by its own, a light it has
  not). An exit signal by the route's data, but its mast has a green and
  a red and no other lens, and past it no train has a way on: no signal
  for trains and no border by any switch, and no train route starts from
  it or comes to it (`Signal::inward`, found with the routes, not sent
  and not in the hash). It shows its green for a shunting route onto the
  track past it, its own or one from before it, till that route's move is
  on the track; a shunting move passes it at green. On a server the
  signal's head is held at `CLEAR_2`. The console calls it «въездной».
  On the installed routes 24: Pavlovsk's П1–П4 and П6–П11 of Околицы, П1
  and П2 of Ильичёвск-II, Д3–Д12 of Сеченово-МВПС; Kuban's Д1 and Д2 of
  Краснодар-1.
  Checks: `test_depot_signals` in `tests/signalling_route_test.cpp`; on a
  server the head's aspect with the route set, cancelled and by its own.
- **An access track is no stretch** (2026-12-28; a dispatcher among the
  testers, Pavlovsk's Немцово and its «п/п Мебельный комбинат»). A
  stretch is where an entry signal stands on at least one side. Where two
  places meet with none (`StationCut::access`), the track is an access
  track: the diagram draws it on plain, with the neighbour's name and
  without arrows, and there is no consent to ask for. The joint also
  moves: the works' area ran on to the station's throat and took the
  signal that brings a move back into the station (М10, on no console).
  A named signal facing into the station, on the plain track before its
  throat and nearer to it than to the other place, is the station's, and
  the two part 50 m past the farthest one, or half-way to the next
  signal. A works with no signal of its own that lies 500 m or more past
  that signal is such a place too, not the station's park («п/п Фанерный
  комбинат», 2 km past Немцово's М7: track 3А ends past М7); a base nearer
  than that stays the park. So does one under the station's own name with
  hand switches only (2026-12-29: «Немцово В/Ч 38765», 1.8 km past М5, its
  switches 1, 3 and 5; and «Новоданилово В/Ч 65440»): the station's diagram
  ends past М5 with «п/п В/Ч 38765». With a switch that is not thrown on
  foot it is the station's park («Мыски карьер»). A works with no numbered
  track of its own is found by the way to it (2026-12-29: «п/п ООО», 1 km past
  Немцово's last switch): 500 m or more of plain track with no signal, and
  past it only switches to dead ends, none of them a numbered track, no named
  signal among them. The station ends 50 m past its own last switch, the name
  is the labels' there («п/п» with none), and the works' switch is on no
  console. Not where both come out by the same throat (one station under
  two names) and not across the other place's track. A shunting route
  leads onto the access track with a signal there to bring it back or
  without. A joint of two places with no signals at all (a narrow gauge
  line) keeps its arrows.
  On a console such a track ends right past its last signal or switch, never
  farther out than the outermost entry signal on that side (unless it is so
  on the ground), and its name
  stands past its end, by its level (2026-12-29, a dispatcher among the
  testers: «ПНП не должны выходить за входные по расстоянию»; before, the
  name lay over the track and pushed it out, Немцово's 3А eight columns past
  «Н»). One that ends amid the drawing, a track of the station farther out on
  its row, keeps its name over it.
  Nor is it among the stretches' tracks under the diagram (2026-12-29: before,
  «Перегон Немцово — конец линии» listed the ways to the two works as tracks
  III and IV, with «Смена направления» and «Дача согласия»): a track with no
  arrows on the diagram that no entry signal leads off at either end has no
  row there. The check walks seven installed routes' consoles
  (`tests/dispatch_graph_layout_test.cpp`, with a game folder).
  A map's author may mark the border: see "The boundary of an access track"
  below.
  `openrts-signalling --route "*" --signals [--list]` lists the named
  signals, those on no console and the access joints.
  Checks: `test_access_track` in `tests/signalling_route_test.cpp`.
- **A works with no signals of its own is no station** (2026-12-29; the
  dispatchers among the testers: «Все эти подъездные пути отходят от станции
  Немцово, значит и руководит ими ДСП Немцово, пусть даже их на схеме у него
  и нет»). A place none of whose named signals is its own and whose every way
  out is an access track to one station (`RouteStations::works`) has no
  console, no seat and no diagram: seven on the installed maps, «п/п
  Мебельный комбинат», «п/п Фанерный комбинат», «Немцово В/Ч 38765» and
  «Новоданилово В/Ч 65440» of Pavlovsk, «Совхоз им.Жегличева» and
  «ВЧ-МД301224» of Chernyshevsk, «Зернове» of Stepy. A place with a
  shunting signal of its own keeps its seat.
  Its switches are none of the interlocking's: every one of them, a
  `ManualJunctionShape` or not, is thrown on foot (`track.md`). Its tracks are
  blocks of no stretch (`Section::access`, the works' name). A train and a
  shunting move go out onto them by a route from the station, as before.
  The station ends before the works' first switch where that one is thrown on
  foot by its shape, or lies 300 m and more past the station's last one by
  every way to it. Немцово past М6: switches 8 and 4 on the console, then two
  tracks (400 and 325 m) to its edge under one name between them, «п/п ООО»;
  switch 2, where they meet, is on foot, as on the real console («Там её
  нет»). Those two tracks are drawn by their length, a dead end beside them
  that a locomotive fits in takes two columns at least, and the numbers of
  the other switches do not move (`StationCut::left_out`).
  `openrts-signalling --route "*" --by-hand [--list]` lists the works and
  their switches. Checks: `test_access_track` and `test_works_by_two_tracks`
  in `tests/signalling_route_test.cpp`.
- **The boundary of an access track** (2026-12-31; asked for by a map's
  author). A siding whose name begins with `%P`, two ends a few metres apart
  on the track to the works:

  ```
  %P граница подъездного пути ООО Фанера
  ```

  The station ends at its nearer end: nothing past it is on the console, the
  dead ends with numbers there neither, and the switches past it are thrown on
  foot. The words after «граница подъездного пути» are the works' name, and
  the console writes «п/п ООО Фанера» at the edge; without them it writes
  «п/п», or the name the labels of the works' own tracks give. No quotation
  marks `"` in it: they end the name in the track database («…» are fine).
  `%П` and `%Р` with a Cyrillic letter are read as well. САУТ says nothing
  there, and КЛУБ does not show it.
  The works' side is the one that leads to nothing but dead ends (and other
  such markers: a works with two ways in has one on each) with no named signal.
  The marker is not taken, with a line in the journal, where neither side is
  such or both are, and where a switch past it is not thrown on foot
  (`ManualJunctionShape`): that one is the interlocking's, and the console
  must have it. The rules above then apply as before.
  No installed map has the marker yet. Check: `test_access_marker` in
  `tests/signalling_route_test.cpp`.
- **Trap switches** (2026-12-29; the dispatchers among the testers: Немцово's
  3 and Березовский's 6). A switch whose one way is a short dead end that
  stops a runaway car before the main track.
  *Which they are* (the dispatchers, 2026-12-30: a dead end with no signal out
  of it is a safety one, on every map by one rule; `find_trap_switches`,
  `route_corrections.hpp`). A switch on a station's console, not thrown on
  foot, one way of which is a dead end of 5 to 150 m with no named signal on
  it, and
  - its label calls it so («предохр.», «улавл.», «сбрасыв.»); or
  - it has no label and is no longer than 30 m: no car stands there; or
  - it has no label, is longer, and the other way joins the branch of another
    switch within 150 m with no signal between.

  Not one of them: a dead end with another label (a shed, a store, a siding);
  one with a signal out of it, a track to draw out onto whatever its label
  (Ильичёвск-II 13 and 14, Коромыслово 25, Лаптево 15, ИВЦЖТ 33 and 34); a
  switch no signal leads over from its stem, since no route could throw it.
  Two that face each other, a dead end by each, are both trap switches, one for
  the trains of either way (a dispatcher among the testers, 2026-12-31, of the
  six pairs on ИВЦЖТ's main tracks: 13 and 17, 8 and 6, 27 and 31, 24 and 20,
  15 and 19, 16 and 12; two more on ИВЦЖТ МТБ, 9 and 13, 11 and 15): they are
  thrown together, and a route over them throws both.
  The maps have 162: Novokuznetsk 69, Chernyshevsk 39, Pavlovsk 31, Uspensk
  12, Kievskij hod 7, Kuban 3, Stepy Priazovya 1. Over four of them no route
  runs, as none did before (Павловск-I 4, Озёрное-2 8, Аглофабрика 23,
  Калачёво 4): the directive throws them.
  *What the rule gets wrong* a file says: `packs/signalling/<route's
  folder>.json5`, `GLOBAL/OPENRTS/SIGNALLING/…` in the pack
  `openrts-signalling.zip`:

  ```json5
  {
    trap_switches: { "Немцово": ["-6159,14840,26"] },   // tile x, tile z, uid of the TDB's junction
    ordinary_switches: { "Нара": ["…"] },               // not a trap one, whatever the rule says
  }
  ```

  A place that is on the map no more, or a trap one whose switch has no dead
  end of 150 m or less with no named signal, is left as it was, with a line in
  the server's log. A map's update may move them.
  *Rules (25).* The normal position is into the dead end: its plus is that
  way, whichever the map's main one is (`Switch::trap`; `straight_minus`, the
  way on runs straight: a route over it shows no two yellows). No route leads
  into the dead end. A route or the directive throws it onto the track, and
  the ones paired with it by the usual rule (6 with 10). A minute
  (`Settings::trap_return`, 600 ticks of the game's time) after it was thrown
  or let go it goes back by itself, with a line in the journal; locked,
  blocked, on local control, with no control, its section or its pair's
  occupied, it stays, and the minute counts anew.
  At a server's start the switches lie as the game has them, and the trap ones
  go to their normal position a minute later.
  *On the console.* The dead end is a short stub, half a row or a column long,
  with no buffer and no track number; the switch's number is red with «СС»:
  «3СС» (`SwitchGlyph::trap`, `trap: true` in the layout file).
  Its card says when it goes back.
  `openrts-signalling` prints the corrections that found no place. Checks:
  `test_trap_switches` in `tests/signalling_route_test.cpp`, and Pavlovsk's
  own with the game's folder; a place found on none of the maps fails it.
- **The semi-automatic block** (ПАБ, rules 27, 2026-12-31; three dispatchers
  among the testers, Pavlovsk's Боровицкая — Новоданилово — Данилово). One
  train between two stations, let out by the neighbour's consent.
  *Which tracks have it*, on every map by one rule
  (`StretchTrack::semi_automatic`, `Builder::semi_automatic`): a stretch's
  track with a station at either end, at least one mast with a yellow or a
  green lens and no red one (the entry signal's distant one, ПН, ПЧ), and no
  red lens nor a cab signal's border where a block ends. The maps have 12:
  Pavlovsk 4 (with Угольная — Карьер — Коромыслово), Novokuznetsk 3,
  Chernyshevsk 2, Stepy Priazovya 2, Uspensk 1. A stretch with no mast at all
  stays as it was. Where the rule is wrong, the file of the trap switches says:

  ```json5
  {
    semi_automatic_block: ["Нара — Бекасово"], // every track of the stretch, the stations in either order
    automatic_block: ["Коляды — Усть-Богородск"],
  }
  ```

  *How it goes* (`signalling/src/line_block.cpp`, `LineBlock` in `state.hpp`,
  the command `SendBlockSignal`):

  | State | Lamp of the sending station | Lamp of the receiving one | Goes on by |
  |---|---|---|---|
  | `neutral` | свободно | свободно | «Дача согласия», asked («Запрос согласия») or not |
  | `consent` | согласие получено | согласие дано | the exit signal's opening; «Отмена согласия» |
  | `sent` | путевое отправление | путевое прибытие | the train on the stretch; no train: «Искусственное прибытие» |
  | `running` | путевое отправление | путевое прибытие | the stretch free |
  | `arrived` | путевое отправление | путевое прибытие, flashing | «Дача прибытия» |

  With no consent an exit signal does not open (`no_consent`), nor before the
  arrival of the train before (`waits_arrival`); by one consent it opens once.
  An exit closed again with no train gone leaves the stretch closed, and only
  the artificial arrival, a responsible command of the receiving station with
  its reason, frees it. The direction is not changed by «Смена направления»
  (`semi_automatic`). The distant signals burn both ways. A reception
  cancelled with a train on its way to the station waits its three minutes
  wherever on the stretch that train is.
  The server gives the consent and the arrival for a station nobody holds, and
  the trainer's bots do for theirs; a request of the automation waits for the
  person who holds the neighbour.
  *Made simpler than the real one:* the desk shows the stretch's sections
  occupied (a real one has no track circuits between the stations); the
  arrival is given with the stretch free at a station with hand-thrown
  switches too, not only with the train whole on its track; a train that has
  come back to the station it left lets the plain arrival be given; the ДНЦ
  sends the signals of the stations he holds himself.
  *On the console.* The stretch's row under the diagram: the lamp in words and
  two buttons by the state; the artificial arrival in a row of its own. A
  consent asked and a train that is in are said over the diagram, with their
  buttons.
  A console below level 11 sees the block as neutral and gets `not_built` for
  its reasons. Checks: `test_semi_automatic` in `tests/signalling_test.cpp`,
  `test_semi_automatic_block` in `tests/signalling_route_test.cpp`.
- **Flank switches** (охранные стрелки, rules 28, 2026-12-31). What keeps
  another move off a route, where a track from outside joins it.
  *How it is looked for* (`flank_walk`, `signalling/flanks.hpp`): from every
  switch a route runs over, out along its way the route does not take, over
  the stems of the switches met, up to the first of a signal facing the route,
  a dead end, the station's border, a switch that can be put away.
  *What is locked*, always and on every map: the crossover's other switch (as
  before, `SwitchSetting::flank`) and a **trap switch**, in its normal
  position, into its dead end. It is thrown there with the route, with the
  switch paired to it, waited for, and held while the section with the route's
  switch it guards is locked (`Infrastructure::guards_of`, `Scene::by_guards`).
  A route that needs it over the track waits or is refused, and says which
  switch: «охранная стрелка 13 — другой маршрут». The directive and the switch's
  menu refuse to throw it («охранная маршрута …»), its card names the route.
  With its section occupied, blocked or without control where it does not lie
  right, the route is not set. For the routes of trains and of shunting alike.
  The guards are worked out from the graph (`Infrastructure::find_guards`) and
  are neither in the hash nor in the text.
  *What is only offered.* Any other switch that would guard a route is not
  locked: it would take away routes that stand together now. `openrts-signalling
  --root … --route "*" --flanks [--list]` lists them, and for each how many
  pairs of routes it would part; the editor will ask the route's author.
  *What the maps have.* 1 559 routes with a trap switch for a guard:
  Novokuznetsk 1 126, Uspensk 232, Chernyshevsk 118, Kievskij hod 53, Kuban 16,
  Pavlovsk 14, DZHD and Stepy Priazovya none. Of 7 794 275 pairs of routes of
  one station that stand together (eleven maps, `--together`) 146 do no more,
  every one by a trap switch named in its reason: Novokuznetsk 132
  (Междуреченск 13, Мыски 10, Новокузнецк-Восточный 96, Чульжан 26 and 28/32),
  Chernyshevsk 14 (Тимасовская 18/22 and 159/165). Offered: 3 769 places with
  nothing lost by them, 567 that would part pairs.
- **Joints that do not clear** (негабаритные участки, rules 28, 2026-12-31).
  Where a joint with a signal stands nearer to a switch than its two ways are
  4.1 m apart (`simulation/diamonds.hpp`), a car just past it is in the way of
  a route over the switch's other way (`Infrastructure::tight`). Such a route
  needs the section past the joint **free** to be set and for its signal to
  open: «негабаритный участок … занят». It is not locked, an open signal is not
  closed by it, and a switch of that section lying away from the joint frees
  the route of it. A shunting route looks at it only beside its first sections;
  an invitation does not.
  *Which joints.* Only those with the author's signal: where the maps have
  none, the joint is openRTS's own guess (50 m from the switch) and says nothing
  of the real one. A station's track past such a joint is only told of, not
  looked at: a train that waits at its exit signal would shut the track beside
  for as long as it stands (`RouteBuildOptions::tight_tracks`).
  `--clearance [--list]`: 233 such joints, 61 looked at (Kievskij hod 39,
  Novokuznetsk 10, Chernyshevsk 6, Stepy Priazovya 3, Pavlovsk 2, DZHD 1), 168
  of the others are stations' tracks.
  Checks of both: `openrts.signalling_flanks` (a station for each case).
  A console below level 12 gets the nearest older reasons.
- **The four-aspect block** (АБ-4, 2026-12-31; built, **off**). A passing signal
  shows one yellow and one green while two blocks past it are free and no more
  (`Aspect::yellow_green`, the rule `block.four_aspect.next_last`).
  *Which tracks have it*, on every map by one rule (`Builder::four_aspects`): a
  stretch's track on which half the passing signals with a red lens or more have
  a picture of a yellow and a green lit together in sigcfg
  (`mark_yellow_green`); each such mast shows it, one that has it not shows its
  green. A passing signal looks at the next one's word, the entry signal's too.
  Only the Kiev line has such blocks: 25 stretches of its 52 with an automatic
  block, 52 tracks, 171 masts, from Moscow to Зикеево and at
  Брянск-Орловский. Where the rule is wrong, the file of the trap switches says:

  ```json5
  {
    four_aspect_block: ["Нара — Бекасово"],
    three_aspect_block: ["Коляды — Усть-Богородск"],
  }
  ```

  *Turned on* by one switch, `RouteBuildOptions::four_aspects`: off, those
  signals show a green there, as they always did, and only
  `openrts-signalling --root … --route "*" --four-aspects [--list]` tells of
  them. To decide first: the aspect itself, the code of the rails (a green now),
  the station's own signals (they show their old aspects). Turned on, it is a
  new version of the rules. A console below level 12 is shown a green.
  Check: `test_four_aspect_block` in `tests/signalling_route_test.cpp`.
- **Cars past the fouling point hold no switch** (2026-12-28; testers,
  Kievskij hod's Сухиничи-Главные: no shunting route over switches 56 and
  36, "occupied" by two cars that stand on neither). Between those two
  switches lie two tracks of 250 m with no signal, and the label of one
  («Депо … путь 17») is not a station track's. With nothing to go by, the
  one joint was assumed in the middle, 125 m from either switch: 33 m of
  cars there stood over it and held both. In life the joints are at the
  fouling posts, and between them is a section with no switch.
  *Where.* A piece of a throat with no label, between two switches, a
  switch and a signal, a switch and a buffer. The joint on a branch stands
  3.5 m past the place where its axis is 4.1 m from the other branch's (the
  rule of the diamond crossings), found on the track's shape and never
  nearer than 50 m; before a switch's points, 50 m from them. What is left
  between is a section of its own when it is 50 m long or more
  (`RouteBuildOptions::plain_m`, 0 for none). A shorter piece, a crossover,
  a piece the branches never part on and one with a wye's twist are as
  before.
  *What it is.* `Section::plain`: the switches' kind with no switch in it,
  «К<tdb>», so a route runs over it to the ends it had, locks it and
  releases it in its turn, and older consoles read it. A shunting route
  that begins on one needs the switch's section behind it free too; a
  signal's approach reaches as far as it did (`Signal::approach` has both);
  a move that turned back over one lets its route go. Two switches' sections
  under one name (the author's `section:`) take the part between them along.
  *The drawing.* Its joints are drawn 0.8 of a column from the switches at
  least, wherever the metres put them, so that a switch keeps its lit
  piece on a long track. The console calls it «бесстрелочный участок».
  *Changed with it.* Every route with such a part has another graph hash,
  so the trainer's recordings on it do not run over. A shunting route to a
  buffer past such a part is named by it, «К<tdb>» and not «nСП». About
  1330 parts at 186 stations by a count on the diagrams made before it
  (`openrts_signalling_route_test --report` prints a route's own number):
  Kievskij 499, Chernyshevsk 256, Novokuznetsk 248, Pavlovsk 116, Stepy 71,
  Uspensk 65, Kuban 64, TestRoute 10.
  *Left.* A labelled track keeps its joint 50 m from the switch, which is
  up to the fouling point and not past it on most branches (the axes are
  4.1 m apart at 50–55 m, on the flat ones at 70 m and more). Labels that
  name no station's track by the pattern stay unread.
  Checks: `test_plain_sections` in `tests/signalling_route_test.cpp`.
- **A reception route by the ПТЭ and the ИДП: checked** (2026-12-19;
  `test_reception_rule`). The dispatchers among the testers gave the
  base rule: for a train's reception route the switches must stand as
  the route wants and have their control, and the receiving track with
  every section of the route must be free. The code was compared with it
  and one thing was changed, in a departure (below). A train route (reception or departure)
  whose receiving track or any section is occupied is not locked and its
  signal is not opened (`World::Impl::check`, `section_occupied`); onto
  an occupied track a train is received by the invitation alone. A
  switch with no control refuses the route under either rules
  (`switch_no_control`, never queued). A locked route's signal opens
  only when every switch of it, the flank ones too, stands in its
  position with control and every section is free (`to_open`), and
  closes when one of them is lost under the open signal. Such a
  route asked from a console is refused under both sets of rules and
  nothing is left of it; the server's own waits in the queue with
  nothing locked and nothing thrown (rules 11, the next item). A
  departure has one condition more, from rules 10: the
  first block section past its exit signal is free (`block_occupied`).
  With it occupied the route is not locked at all (the dispatchers among
  the testers: «не должен замыкаться»): refused from a console, kept in
  the queue when the server asks; before, the route was locked and its signal
  waited closed. An exit signal's invitation is given as it was. The
  tests' six recordings end the same.
- **The queue is for what nobody gives by hand** (rules 11, 2026-12-19;
  the user's decision, after the dispatchers among the testers asked for
  no simplification there). A route asked from a console — a ДСП's or a
  ДНЦ's, in the trainer and on a server — that cannot be locked at once
  is refused with its reason under both sets of rules
  (`World::Impl::handle`, `by_hand`): the occupied section, the route
  that holds it, the stretch's direction, the first block section.
  Nothing is left of it; the dispatcher asks again when the obstacle is
  gone. The queue (`Phase::waiting`) is kept for four things: the
  server's own routes (its trains' ways, a player's from his map, a
  mod's, its console's: the commands of `Role::server`), a station's
  automation (`Role::automation`; the trainer's own asks only what can
  be locked at once), auto working (the next instance of its series is
  made waiting when a train has used the one before) and «Выезд за
  входной» while it waits for its consents. They wait under the
  «Профессиональные» rules too (there the server's route was refused
  before). For a route that waits:
  - it locks no section and no switch, throws no switch and opens no
    signal; it holds nothing at all: another route may be set past it,
    from the same signal too, and then it waits for that one as well
    (the same route asked by the server a second time is refused as
    queued already);
  - before it is locked every condition of a route's preparation is
    checked again, by the same check a command gets (`retry_waiting`,
    `check`): the switches' control and blocks, the receiving track and
    every section free, the hostile routes, the stretch's direction and
    the first block section of a departure; every tick, the routes of
    the queue in the order they were asked;
  - the queue's window says who put it there, in the column «Поставил»:
    «Автодействие», «автоматика станции Берёзово», «сервер: поезд №
    2001», «игрок Иван с карты (поезд № 2001)», «карта сервера»,
    «консоль сервера», «мод … (маршрут № 3 без поезда)», «Выезд за
    входной». The server's words travel with the route:
    `SetRoute::source` becomes `RouteInstance::source` (kept from the
    server's command only; a console's is dropped). The host of a real
    route's line fills it (`way_source`); who asked the server it learns
    from `GameServer::RouteOrigin`, an object that lives around the
    calls that set a route: a player's message from his map, the
    server's own map window and console, a mod's `track.route`. A
    segment the server lays later by itself is the server's;
  - the one who controls the station takes it out («Убрать из очереди»,
    `CancelRoute`): its ДСП, or the ДНЦ where the station is under
    dispatcher control; another station's ДСП and a ДНЦ over a ДСП's
    station are refused (`not_your_station`). The server does not ask
    the same way again by itself; the train's next request does.

  The wire: `source` is a new word of the state, the consoles' level 4
  (`session.hpp`). To a console of an earlier build the server sends the
  routes without it and the hash of that. Such a console on a new server
  gets a refusal where its own preview still says «встал бы в очередь»;
  a new console on an earlier server shows a route queued there as
  before. In the trainer the rules are named «Игровые» (стрелка
  переводится 1 с) and «Профессиональные» (стрелка переводится 3 с): the
  time of a switch is the one difference left. A route's preview on the
  console says «Сейчас был бы отказ» under both. Checks:
  `test_queue_rules`, `test_refusals`, `test_direction`,
  `test_reception_rule` (`tests/signalling_test.cpp`); what changed in
  the tests' recordings is in signalling-recordings.md.
- **A train by the wrong track is received early** (rules 13,
  2026-12-20; request 2026-12-20-2; `Simulator::automation`,
  `coming_by_wrong_track`; `test_wrong_track_reception`). The testers at
  the network event of 2026-12-19 sent a train by the wrong track of a
  double-track stretch (Томусинская — Тальжино, track II, on
  Novokuznetsk) with the next station run by the server's automation:
  at times the train had no green on its cab signal over the free
  stretch, and the dispatcher had to draw it a route by hand up to the
  next station's entry signal. The cause: a stretch's track has block
  signals for its normal way only; the other way is run by the cab
  signal (the borders the line makes where no mast stands), and in the
  game the cab signal reads the next signal facing the train, which on
  the wrong track is the next station's entry signal from the wrong
  track (НД, ЧД) kilometres off. The automation set the reception there
  only for a train in the signal's approach (its last two blocks: the
  rule for a route that is not a through one), so up to those two
  blocks the train saw a closed signal ahead; a way drawn by hand to
  that signal asked the reception at once. «At times»: when someone had
  set the reception already, or the train came to the last two blocks,
  it had its green. Under rules 13 the automation receives at an entry
  signal from the wrong track a train that is on any block of that
  track running its way, and one whose departure onto the track is set
  at the other station (the moment the train is sent); not a shunting
  train, and not while a move is let out past the signal («Выезд за
  входной»). Its own through departure by auto working onto that track
  (set while the track was turned its way), with no train come to it,
  gives way to such a train as it gives way to a change of the
  direction, and it sets no departure onto a track a train comes in by.
  A recording's end changes only where such a reception was set earlier
  (signalling-recordings.md, "Rules 13"). The same testers saw the
  receiving station's automation ask a turned track back about a second
  after the turn, before the sending dispatcher had set his departure,
  the request standing at his console («Дача согласия» flashing) and
  asked again every minute if refused: the developer decided it the
  same day, rules 14 below.
- **A direction is asked for a train only** (rules 14, 2026-12-20; the
  developer's decision; `Simulator::automation`: `may_ask`, `waits`,
  `hand_holds`, `note_hand`; `test_ask_back_for_a_train`,
  `test_single_track_turns`). Under rules 1 to 13 a station's
  automation asked a turned track of its stretches back to its normal
  way as soon as the track was free, whether a train needed it or not.
  Now:
  - it asks for a track's direction only for a train of its own that
    waits to depart onto it: a train (not a shunting one) behind an exit
    signal of the station, running its way, no route set from that
    signal, the signal with a departure onto that track that the
    automation sets itself (onto the right track; in a whole line onto
    a single track too). A moving train counts as soon as it is behind
    the signal. A track nobody needs keeps the direction it was given;
  - never while a request for that track stands or the track is
    turning, and only when no train is on it and no departure is set
    onto it; the change itself is the ordinary `ChangeDirection`, checked
    by the interlocking as any (the consent of the station that sends
    now, by itself where nobody holds it);
  - a person's word stands. After a ДСП, the ДНЦ or the server (a
    player's way) changed a track's direction, the automation asks
    nothing of that track for 5 minutes, or until a train has gone onto
    the track and left it, whichever is first (`hand_hold`). After a
    person refused the automation's request, it asks again 5 minutes
    later at the soonest (`refusal_hold`; rules 11 to 13: a minute), and
    only if its train still waits. A command the interlocking refuses
    holds nothing. A person's route onto the track keeps it busy, so
    nothing is asked while it is set; at a station a person holds the
    automation does nothing at all;
  - with trains waiting on both sides of a track both ways run on (a
    whole line's single track, where both stations are run by the
    automation), the one that has waited longer goes first once the
    track is free: the other side sets no departure onto the track while
    the longer-waiting train is there, and the asking side asks only
    when its train has waited at least as long. On a tie the track's
    normal way goes first. On a double-track stretch the other way's
    trains go by the wrong track, which the automation never sets, so
    there the person at the other station decides by his consent.
  Who waits since when and the holds are the simulator's state (its
  canonical form: `waits`, `hand_holds`), so a recording and a snapshot
  carry them. The trainer's line has double track only; the single
  track of the test is the passing station's layout with track II taken
  off its stretches.
- **A shunting route locks its last section** (rules 9 and 10, 2026-12-19;
  `Route::locks_destination`, `Route::tail` found by
  `Infrastructure::finish`; `World::Impl::lock`, `release`). A shunting
  route used to lock its throat only: the section the move was sent onto
  (a track of the station, a dead end, the place behind a shunting
  signal of the throat's boundary) was never locked and had no band (the
  dispatchers among the testers: it should be locked, in the dead end 7
  of Берёзово and in every shunting route). Now that section is locked
  together with the route's own when it is free, and the band on the
  diagram runs to its far end: to the exit signal of the track, to the
  buffer of a dead end, to the entry signal behind «за М1». It is let go
  with the route's last throat section: when the whole move has left the
  throat for it, or with the route's cancel or artificial release. Onto
  an occupied section the route is set as before (a move is sent onto an
  occupied track), and from rules 10 that section is locked too (the
  dispatchers among the testers: «на занятый путь с замыканием пути»;
  under rules 9 an occupied one was left unlocked): let go the same
  way, the section staying occupied. A route that ends at a
  shunting signal facing the move has that section among its own and
  locked it already. Train routes are as they were, and so are the ways
  out past an entry signal («Выезд за входной»). What follows from it:
  while such a route stands, a reception onto that track and a second
  move onto it from another throat are not set (a hostile route: refused
  from a console, the server's own wait in the queue) until the first move stands on the track; and
  behind the boundary signal the section is the first one of the entry
  signal's receptions, which wait the same way. The infrastructure and
  its hash are as they were (the tail is found from the track, not
  written). The trainer's line: 56 routes onto a track, 54 behind a
  signal, none between shunting signals; Kuban: 1 092, 251 and 135. Of
  the tests' six recordings two set such routes, and their ends differ
  by the sections' change counters alone (rules 9); under rules 10 all
  six end as under rules 9.
- **A route taken apart is no longer hostile** (rules 15, 2026-12-25;
  `World::Impl::check`, `let_track_go` in `signalling/src/commands.cpp`).
  The testers (Краснодар-1 on Kuban): a freight train of 1 500 m, 2501,
  was received Н → IАП and stood with its tail in the throat, so its
  route was not released behind it, and the shunting route ЧМ3АП → IАП
  onto the same track from the other end was refused, «враждебный маршрут
  Н → IАП». That is right and stays so. Then they took the route apart by
  the artificial release, eight sections of the nine, the track among
  them; К1607, a piece of track between 21СП and 29СП, was left locked,
  and under a train a section is red whether it is locked or not. The
  shunting route was refused with the same words: a route onto the same
  track from the other end was hostile for as long as anything of it was
  left. Now a route that a train has used is hostile while it holds the
  track it leads onto. That track released, what is left of the route
  holds its own sections only (nothing is set over them, and it ends when
  its train leaves them), and the shunting route onto the occupied track
  is set, locks the track and opens its signal as onto any occupied one.
  Hostile as before are:
  - a route whose track is still locked in it, whatever of its throat is
    released;
  - a route no train has come by yet, its track released or not: its
    signal may be open, or be opened again. It is cancelled, and so is an
    invitation's route, with a train on it too;
  - a shunting move let out past an entry signal, until it is back.
  `openrts.signalling` (`test_released_route`): a train of 1 500 m on
  track I of Берёзово, its tail on 1СП, and the shunting route М2 → IП.
- **An exit signal's invitation only onto a double-track stretch with
  an automatic block** (rules 8, 2026-12-19; РУ-56-2018, 9.2, p. 11;
  `World::Impl::invitation_out`). An exit signal has an invitation
  where the stretch it leads onto has two tracks or more and an
  automatic block on that track, with masts or by the cab signal alone
  (АЛСО): a block's border stands on it between the stations. Onto a
  single track, and onto a stretch with no block's border between the
  stations, or with a semi-automatic block, the command is refused with its
  reason (`invitation_no_block`: «пригласительный на выходном … не
  подаётся: он бывает только на двухпутном перегоне с автоблокировкой
  (или АЛСО)…»). A stretch that leads out of the line (no station at
  its other end) is judged by its tracks alone: the line does not say
  what its block is. An entry signal's invitation is as it was. The
  trainer's line and Kuban have neither a single-track departure by an
  invitation in their recordings nor a semi-automatic block, so the six
  recordings of the tests end the same under rules 8.
  What the dispatchers among the testers said, kept here as the
  requirements for what comes later:
  - Тимашевская — Староминская on Kuban has no masts, the trains run
    there by the cab signal (АЛСО) and the exit signals add the lunar
    white: the route's data are right, and the interlocking shows it so
    (rules 7);
  - on a semi-automatic block a train leaves by its exit signal with
    the block, as everywhere. A written permission (form ДУ-50) is for a
    fault: the block's consent cannot be had, or the exit signal cannot
    be opened. Then the switches are locked for the departure by a
    shunting route set as far as the entry signal, so that nobody
    throws them. So a shunting route as far as an entry signal is right
    only as a part of that case, together with the forms; it is not
    built, and rules 5 stand (no shunting route toward a stretch where
    no shunting signal brings the move back). When the forms are made:
    the form ДУ-50 for a departure with the exit signal closed, and
    with it the locking of the way out by such a route;
  - the change of item 16 of appendix 3 of the rules of operation (the
    entry signal before an exit signal open onto the wrong track) has
    no answer yet: left as it is.
- **No invitation where the mast has no light for it** (rules 16,
  2026-12-25; `invitation_light` in
  `include/openrts/signalling/infrastructure.hpp`, the `Invitation`
  branch of `conditions` in `signalling/src/commands.cpp`). The testers:
  an additional entry signal, ЧД, with the lenses yellow, red, yellow
  and no white one, was opened by the invitation from the console, which
  wrote «огонь горит». The invitation is a lunar-white light, flashing;
  a mast with no such lens has nothing to show it by. So the command is
  asked only at a signal whose lenses (`Signal::lenses`, the letters the
  diagram draws) have the white: an entry signal's own invitation
  light, the white of an exit or a route signal's shunting indication,
  which flashes for it. At a signal without it the command is refused,
  nothing is locked, and the journal says why (`invitation_no_light`:
  «на светофоре … нет пригласительного огня»); a train is let past such
  a signal by an order, as past any signal that cannot be opened. A
  signal with no lenses written (a line that gives none) is asked as
  before: nothing is refused by a guess. The beat that keeps a lit
  invitation is not asked about the lens. The console does not offer
  the command there: the menu's and the object window's «Пригласительный…»
  is grey with «нет пригласительного огня» beside it, and the directive
  «ПС» answers a click on such a signal with «Нет пригласительного
  огня: у светофора … нет лунно-белой линзы». The lenses are in the
  infrastructure's text a console gets and not in its hash, so both
  sides judge by the same letters.
  On a route the lenses are read from the names of the signal's head
  types (`head_letters` in `signalling/src/derive_stations.cpp`: a `W`
  or an `I` is the white), and a name does not always say the white
  one: `T_Head_YR_Gx_N` has a white lens under its green. So the line's
  builder is given the route's sigcfg (`build_route_line`'s `lamps`: by
  the server and by `openrts-arm --route`) and adds «Б» to a train
  signal's letters where its mast has a white lens by its lamps
  (`add_white_lenses` in `signalling/route/route_line.cpp`,
  `simulation::invitation_lamps`): a white lamp no smaller than half
  the head's largest red, yellow, green or blue one. A route
  indicator's small whitish lamps are no lens (on the test installs a
  white lens is 0.8 of the head's lens or more, an indicator's lamp
  under 0.25), and whether an aspect lights the lens is not asked.
  The lens may stand apart from the mast: on some routes the
  invitation's white is a head of its own (`T_Head_I`: one white lamp,
  function DISTANCE), a signal item 1 to 7 m along the track from the
  mast's items, on the same vector node, facing the same way. So a
  signal of white lamps alone within 10 m of the mast
  (`simulation::invitation_head_reach`), on its piece and facing its
  way, is the mast's lens too (`simulation::white_lens_apart`: no red,
  yellow, green or blue lamp, and a white one no smaller than half the
  mast's largest lens; a route indicator and a shunting signal with
  its blue lamp are none).
  `openrts-signalling --route <name|"*"> --invitation [--list]` counts
  a route's train signals with and without the lens, names the signals
  where the names and the lamps differ or the lens stands apart, and
  says what STOP_AND_PROCEED and RESTRICTING light on the masts that
  have it. The server's own routes (no interlocking) are judged by the
  same lamps,
  [server.md](server.md), "The dispatcher's console (in the game)".
  What the mast shows in the world is not changed by these rules: the
  unit holds STOP_AND_PROCEED (the signals' paragraph above), which the
  routes' signal types draw with their red lamp, the flashing white
  being their RESTRICTING aspect.
  `openrts.signalling` (the trainer's НД with its lenses changed),
  `openrts.signalling_net` (`test_invitation_light`: a console of this
  level and of the programs before), `openrts.signalling_route`
  (`test_white_lenses`), `openrts.signal` (`test_invitation_lamps`).
- **The ДНЦ's way back.** A station's diagram opened from the line by a
  double click has «← Участок (Backspace)» in its toolbar: the button or
  the key shows the line's tab again.
- **A button chooses, the same button confirms.** A command's button in
  the object's window or under the queue only chooses the command; then
  it reads «Подтвердить: Отмена маршрута Ч6 → Сосновка (или ПКМ на
  схеме)» and a second press confirms, as ПКМ on the diagram and the
  strip's «Подтвердить» do. A command given while the time stands says so
  in the strip and in the object's window («команда дана, но время стоит —
  выполнится после «Продолжить»»).
- A fixed tick of 0.1 s with no clock of the machine: pause, ×1–×10, a
  step. Recordings and snapshots, their versions and the recordings as
  tests: [signalling-recordings.md](signalling-recordings.md).

**What the simulator assumes.** Where this plan says nothing the model
follows the usual practice of ЭЦ and МПЦ; each of these is an assumption
to be confirmed by the dispatchers among the testers:

- a route is cancelled in 4 s when its approach is free, in 3 min (a train
  route) or 1 min (a shunting one) when it is occupied; an artificial
  release takes 3 min or 1 min by the kind of the route that locked the
  section;
- an invitation is a responsible command; its light burns while the right
  button is held on the diagram and goes out when the train's head passes
  the signal or the button is let go; the train then runs slowly to the
  next signal;
- a switch takes 1 s («Игровые») or 3 s («Профессиональные», a crossover's
  two in turn); a route from a console that cannot be set at once is
  refused under both (rules 11; the queue is for the server's own
  routes, the automation and auto working);
- a stretch's direction is asked by the station that wants to send; the
  station that sends now gives its consent (by itself when nobody holds
  it); the lamps flash for 6 s. A departure route with auto working that
  no train has come to yet gives way to the change; any other route onto
  the stretch refuses it;
- a station nobody holds is run by the server's automation: the through
  routes of the main tracks with auto working, any other route when a
  train comes to its signal (a reception by the wrong track as soon as
  the train is on that track or sent onto it: rules 13), and a stretch's
  direction asked for a train of its own waiting to depart onto it
  (rules 14: not while a person's change or refusal stands);
- with no ДНЦ on the line a ДСП's request for control is answered by the
  server with a directive at once; the station passes when he accepts it;
- a permissive lamp burnt out: the signal does not open; the red lamp
  burnt out: the closed signal is dark, and the block signal before it
  shows red;
- a switch whose position is not reported, or one that a train has run
  through, lets no route be set over it, and a signal open over it closes;
  a run-through stays until it is «repaired» from the simulator's window;
- a false occupancy closes the signal of the route it lies in; the route
  stays locked and is taken apart by the artificial release;
- a confirmation of a responsible command is valid for 30 s; the counter
  is kept per station and per kind of command;
- trains keep their speed, stop at a closed signal with no overrun, and a
  train in the shunting mode obeys the shunting signals.

**The windows.** The layout is kept between runs in the user's folder
(`arm/layout-1-dsp.ini`, `layout-1-dnc.ini`): the ДСП's seat and the ДНЦ's
have different windows, so each has its own, read when the seat is taken;
«Вид» › «Расставить окна заново» gives the usual one. The invitation's
route stands as a yellow band, the shunting route's colour (the
dispatcher, sheet 09): the legend names both, and under the signal a
label says whether the light burns and for how long ПКМ has been held.
The selector's journal has the columns of sheets 52 and 53: when, who,
what, how long.

**Windows that close** (the dispatcher among the testers, 2026-12-25:
«Протокол участка, поезда на участке и условные обозначения — все эти
окна должны иметь возможность их закрытия»). «Поезда на участке»,
«Протокол участка» and a station's «Протокол» have a cross on the tab,
the legend under the line, the graph and the station's diagram one at its
right. What is closed leaves its room to the others. «Вид» opens them
again and shows which are closed; «Расставить окна заново» opens all.
The console keeps what is closed with the windows' layout
(`dispatch::Panels`, `begin_panel`, `closable_legend`). A script:
`panel:<trains, journal, protocol, legend or mini>:<0 or 1>`.

«Мини-схема участка» is such a window too (2026-12-27; before, a part of
the graph's). It takes its place at the graph's right the first time the
graph is opened, in a layout kept from before as well
(`GraphDesk::draw_mini`); where the graph would be left less than 1000
pixels with it, it stays closed until «Вид» asks for it. It is there while
the graph is, on the graph's rows. Moved elsewhere or floating it is a
window for itself: the stations are spread over its height, and it stays
when another tab lies over the graph.

**Trains by number** (2026-12-26; the testers had asked for it on the game's
own console). «Поезда на участке» goes by number, as numbers: 998 before
2001 (`train_number_before`). A click on the «Поезд» header turns the order
round, one on «Состояние» puts those running and those standing together.
The console keeps the order with the windows' layout.

**Not built yet** (the simulator says so where it matters): the queue's
«Выше / Ниже / Держать», a
station handed back by its ДСП, orders and forms to drivers (the types
and a stub are in `session.hpp`), the plan and the forecast on the ГИД,
voice itself (the selector's other side is a bot) and today's console
moved into `dispatch/`.

### Stage 4b: the АРМ in a browser (later, if asked for)

**Builds.** The АРМ built with Emscripten (WebGL 2), served as static files;
protocol v2 over WebSocket (binary messages, `wss://`), taken by the server
or ended at the relay; the browser's audio for the bell and the radio call,
then voice; several browser windows as several console sessions of one
login; touch.

**Files.** New: `arm/web/` (the page, the Emscripten settings),
`dispatch/src/transport_websocket.cpp`, `server/src/websocket.cpp` (the
handshake and framing on the server's side), `docs/arm-web.md`. Changed:
`arm/CMakeLists.txt`, `audio/` (a web output), `server/src/tcp_server.cpp`.

**Done when:**
- the page on openrts.dev logs in to the community's server through the
  relay as a ДСП and works a station as the desktop АРМ does, in Chrome,
  Firefox and Safari (a Mac and a tablet among them);
- two browser windows of one login, a station and the graph, stay in step;
- the server's WebSocket refuses a frame not protocol v2's, as its TCP
  does.

### Stage 5: native signals in play

**Built 2026-12-28, the first step: the comparison.** Before the
interlocking lights anything by itself, `--signalling-compare` writes down
where the route's signals and its own differ, with the cause and what each
of them saw (server.md, "The two signallings compared"). It only looks. An
hour of game time on three routes with trains, shunting, cancels and
stretches turned (seed 28): of the pictures that stood 2 s the same were
79 % on Kuban, 83 % on Novokuznetsk, 71 % on Kievskij hod. Most of the
rest are the route's block signals lit against the stretch's direction.
Neither side counts as the right one.

**Built 2026-12-31, the second step: zones.** A map's `signalling.json5`
names stations and tracks of stretches, and the server lights their signals
by the interlocking's aspects; the rest of the map keeps its scripts
(signalling-file.md: the file, the borders, the switching). In place of one
mode for a whole route: a zone may be tried on two stations, and an old map
stays as it is.
- *Lamps.* `server/src/signalling_lights.cpp` picks a draw state for every
  head of a mast. The aspects and speeds for the neighbours' scripts and the
  cabs are those the mast's own script has with the same lamps
  (`simulation/src/signal_outcomes.cpp`).
- *Tried on* Kuban, Novokuznetsk, Kievskij hod and Pavlovsk with the whole
  map a zone, ten minutes of game time with trains, shunting and cancels: no
  lamp other than the interlocking's.
- *Not built:* single player. It has no `GameServer`, which the
  interlocking on a route takes its trains, switches and journal from
  (`SignallingRouteHost::start`), and the viewer does not link the server. The
  way there: an interface of those three in place of `GameServer`, then a host
  of it in the viewer, then the lights.

**Builds** (the plan of the whole stage). A route in native mode, signals opened only by the interlocking, AB-3, AB-4,
ALSO, stretches with directions, ALS codes by section, invitation (route and
command), auto working, artificial release, blocks and service commands,
the full route life without flags. Single player first (the same server
core).

**Files.** Changed: `signalling/src/*` (behaviour), `viewer/src/signal_view.cpp`
(lights from `native_view`), `trainplugin/src/dll_world.cpp` (RTS aspects
from the indication), `simulation/src/klub.cpp` (`CabReading`),
`server/src/server_route.cpp` (mode by the file).

**Done when:**
- on the first station's route in native mode: a train runs its path under
  native signals in single player with the КЛУБ reading the codes, the DLL
  locomotives seeing RTS aspects, and no SPAD a correct driver would make;
- every CIS rule test of stage 3 holds in play (a scripted run with
  `openrts-signalling --run`);
- the same route in RTS mode is unchanged (switching the file off).

### Stage 6: multiplayer

**Builds.** Districts as powers (a command outside the actor's district
refused with the controller's name), roles per command, handover (people,
the ДНЦ, the automation; requests of the automation dropped on a take-over;
the automation adopting a leaving person's routes), the station modes
(central, reserve, autonomous; local throats), the neighbour's consent for a
direction change, the journal and counters visible to the ДНЦ and admins,
interest per district, the hash at login; the route's profile shown to
the server and the server's setting «Автоматика маршрутов» (выкл / только
пустые станции / разрешена, the profile's default; screen 48). Needs
protocol v2 steps 1–3.

**Files.** Changed: `server/src/signalling_host.cpp`, `server/src/game_server.cpp`
(logins → actors), `net/v2/signalling.*`, `dispatch/src/*`
(screens 11, 20–24, 48), `docs/server.md`. New: `signalling/include/openrts/signalling/profile.hpp`.

**Done when:**
- bots as two ДСП and a ДНЦ on Kuban: commands outside a district refused
  with the reason; a handover mid-route keeps the route; the automation
  adopts a disconnected ДСП's district by the setting;
- the replicated state of 64 bots by interest equals the server's; the
  bandwidth per console under a set limit (measured);
- a v0.71-style client is refused at the hash with a Russian reason.

### Stage 7: authoring

**Built 2026-12-31: the author's level.** "Build the signalling" in the map
editor, its questions with their answers, the edits in `signalling.json5`, a
signal's purpose and a stretch's block in the Inspector, "Check the lights"
with the diagram and the map's masts, the MCP tools: "The map's author" above
and `editor.md`, "Signalling: the author's level". Of the rest below the routes, flanks,
speeds, the tracks' use and codes and the author's bans are built too, in the
same window (`editor.md`, "Signalling: in detail"); the topology editor (joints,
the layout's edits) is not.

**Builds.** In Track control and then in the editor: the signal editor
(38–40), the topology editor (41–45), the author's check (34), edits with
`was`, the doubts list, the personal layout. The editor's `Signal`
component gets the native kind (`editor.md` stage 5).

**Files.** New: `editor/src/signal_editor.cpp`, `editor/src/topology_editor.cpp`,
`editor/src/signalling_check.cpp`. Changed: `viewer/src/track_control.*`,
`include/openrts/signalling/signalling_file.hpp`.

**Done when:** every screen 34, 38–45 exists as drawn; an author makes a
station on Kuban native from scratch (functions, a joint, a route's flank
switch, a layout edit) and the file round-trips; every diagnostic of the
list has a synthetic case.

### Stage 8: Luau rules

**Builds.** A `Rules` in Luau: the same `Situation`, read only, a pure
function with a budget, one VM per worker thread, a fixed API version;
route checks as "veto + reason" only. Written into `scripting.md`.

**Done when:** the CIS tables re-expressed in Luau give the same
indications over the stage 3 tests; a rule over budget or throwing an error
is stopped, its signal shows `stop` with `rule_failed`, the journal says
why, three failures in a minute switch that rule off until a reload; 1 and
8 threads agree.

### Stage 9: plans, forecast, automation, the graph (after stage 6)

**Builds**, in the order research E gives:
(a) train plans on the server (stops, tracks, times, order, holds; edits as
a difference with a journal; from the timetables the server runs) and the
graph read-only (25, 29) with the executed graph written by itself and
exported; (b) automatic route setting as a module (client of the API) in
the profile's form by the server's setting: CIS — empty stations and the
trains a holder gives it; Japan — AUTO / MANUAL per district and direction
with suggestions in MANUAL; never cancelling a route; a person's route for
a train given to it takes the train back (15, 30–33, 48); (c) graph edits by mouse (26, 27); (d)
forecast alarms with proposals (28); (e) notices to drivers with "accepted"
(24, messages 41–42); (f) the forecast by block sections. The graph opens to
a ДСП as to the ДНЦ, the whole line (open choice 15). The executed graph
marks itself; a mark by hand, by any ДСП or ДНЦ, only as an exception where
the automatic one did not come; each mark keeps its source, «автомат» or
«вручную» (who and when), shown in the train card (29) and the journal
(the marks by hand, the possessions and the warnings are built, see the
ГИД above; a ДСП marks at his own station).

**Files.** New: `signalling/src/automation/*.cpp`, `server/src/train_plans.cpp`,
`dispatch/src/train_graph_window.cpp`, `automation_window.cpp`.

**Done when:** a scripted game where the automation runs a station by the
plan for an hour with no human, no route refused that it asked for twice,
and every line on the graph matching the trains' actual runs; graph edits
change the automation's next actions as previewed.

## Tests and tools, summarised

| Test / tool | Stage | What |
|---|---|---|
| `interlocking_test` | 1 | the route life, conflicts, release, cancel, queue, reasons |
| `server_test`, `content.server_kuban` | 1, 2 | RTS mode unchanged |
| `diagram_test` | 1a | layouts of synthetic stations and Краснодар-1 |
| `signalling_derive_test` | 3 | golden numbers, `.rtsdb` routes found, determinism |
| `cis_rules_test` | 3, 5 | the CIS sequences |
| `signal_engine_test` | 3 | dirty = full; threads agree |
| `signalling_net_test` | 4, 6 | bots on consoles; replication equals the server |
| `server_test` (АРМ login, track lines) | 4a | a console without the route; the lines equal the server's network |
| `signalling_why_test` | 3 | each reason named with its object; all conditions met = the signal open, at every tick |
| `openrts-signalling` | 1a–5 | `--derive --report`, `--layout --png`, `--run <script>` |
| render checks | 2, 5 | RTS signals unchanged; native lenses drawn |

## Open choices (defaults used above)

1. A switch's throw time: **1 s (default)** as the user said; the research's
   real times 2.5–3 s, paired 5–6 s, as a "realistic" preset. The
   dispatcher (2026-12-14): «Время перевода стрелок сделать как в
   реальности» — the «Профессиональные» rules take the real times by the
   drive; «Игровые» keep 1 s unless the user says otherwise. He confirmed
   the times (2026-12-15): about 3 s for a single switch, about 6 s for a
   paired one.
2. The approach: by the CIS rules in native mode **(default)**; "one
   section" stays RTS mode's setting.
3. Responsible commands: confirmation, reason, counter, journal
   **(default)**; the ДНЦ's permission as a setting.
4. The ДСП's manual queue: kept **(default)**; "realistic set, 40 s" as a
   setting. **Decided otherwise 2026-12-19** (rules 11): a console's
   route is refused under both sets of rules; the queue is kept for the
   server's own routes, the automation and auto working.
5. Districts and shared throats: districts are powers; the author gives a
   throat to one district; a route through another district with its
   controller's consent **(default)**.
6. A station without a person: the ДНЦ if he takes it (ДЦ), else empty:
   by the server's setting nobody (the CIS default «выкл»: trains wait at
   its signals) or the server's automation; handovers explicit
   **(default)**. A ДСП gets a station only by the ДНЦ's directive
   (**settled** by the dispatcher among the testers, 2026-12-15; screen 23).
7. The console's style first: АРМ **(default)**, the relay panel second.
8. The ИСИ reference: the Russian text as the base, Ukrainian differences as
   a variant **(default)**.
9. The first station: Титаровка for native signals (then Каневская),
   Краснодар-1 for the diagram **(default)**.
10. Native mode over an RTS route: the whole route at once; stage 3's
    one-station overlay is a preview only **(default)**.
11. Invitation: **settled** by the dispatcher among the testers
    (2026-12-13): as in МПЦ, the route prepared (switches locked), the
    directive given and confirmed with ПКМ (the right mouse button) held
    until the train's head has passed the signal, which then closes behind
    the head as any signal; let go earlier, it goes out; no timer, no
    extending, no simplified mode (holding till the head passes is short).
    ИСИ's red and flashing moon-white. A responsible command with a reason,
    in the journal, the counter of responsible commands a must (the
    dispatcher: «Да, ответственная. Счётчик обязательно»). Confirmed again
    2026-12-15: «ДСП отпускает пкм после проследования светофора головой
    поезда».
12. The ДНЦ's console: CIS first with a graph that writes itself; plans and
    automatic route setting later as the automation's layer **(default)**.
13. The modes: the server's rules «Игровые» and the view chosen by each
    person, «Игровой вид» for a new dispatcher **(default)**.
14. A ДСП's stretch tabs, **settled** by the dispatcher among the testers
    (2026-12-14: «Пускай будут. На некоторых мпц есть такое»): the
    station's diagram shows two approach and departure sections per
    stretch track; a tab with the whole stretch, block by block, stays as
    an extra tab, off the main diagram. Its look, from his console's photo
    (13:16): the tracks thin white lines; a block signal by its mast with
    its number (even on one track, odd on the other), a dot on the track at
    each signal (the joint); under each track a row of four indicators
    «РЦ», «КОД», «КАБ», «ДТ», grey when idle; bridges and crossings marked
    across the tracks with their name («ПЕРЕХОД»). On his console a block
    signal is a white circle; the tab draws it as the station's signals
    are drawn («Проходные пускай будут как и светофоры на станции», the
    same dispatcher): a micro-signal with every lens of its head, the lit
    ones in their colours, and so the stations' entries at the ends; the
    neighbour station's entry is shown without its aspect, every lens
    grey («Входные соседней без показания (серые или белые)», the same
    dispatcher), the station's own entry with it. The indicators (13:38):
    «РЦ» a track circuit fault, «КОД» a coding fault, «КАБ» a cable fault
    and «ДТ» a choke transformer fault; we draw only «РЦ» and «КОД» («Каб
    … (не надо нам)», «Дт … (не надо нам)»), each lit red on its track's
    fault («Рц и код красные», the same dispatcher). Sheet 49.

![49](images/signalling/49-dsp-stretch-tab.png)
15. A ДСП's ГИД, **settled** by the dispatcher among the testers
    (2026-12-13): the same tools as the ДНЦ's («так же, как и для ДНЦ»);
    the whole line; the graph marks itself, and anyone, ДСП or ДНЦ, marks
    by hand only in exceptional cases («если не нарисовалось
    автоматически»); the train card shows each mark's source, «автомат» /
    «вручную». Two hand edits of one mark: the last stands, both in the
    journal **(default)**.
16. The automation in the CIS profile, **settled** by the developer
    (2026-12-14): a server's setting, «выкл» by default;
    «разрешена» there means trains given by the station's holder and
    taken back by him, never AUTO/MANUAL by direction or suggestions
    (confirmed).
    Japan and the other countries are profiles of their own, built with
    their routes.
