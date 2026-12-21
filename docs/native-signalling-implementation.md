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
  free as a whole. Kinds: track, switch, block, diamond.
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
  the other path uses; set as start, then the variant button (several in
  order if needed), then the end (the dispatcher among the testers,
  2026-12-14, an МПЦ console's photo: «В4 — это кнопка вариантного
  маршрута», «начало — вариант — вариант (если надо несколько) — конец»).
  **Compound route** (составной): a chain of routes set as one.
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

- **`signalling.json5`**, in the route's mod (authored): the mode
  (`rts` or `openrts`), the national profile (`cis`), the rules' variant, the sources' prints
  (`base`: sha1 of the TDB, the world files, sigcfg), and **only the
  author's edits**, each with `was` (the derived value it replaced). The
  diagram's edits, the districts, the parks, the stations' names and
  numbers live here too.
- **`signalling.derived.json5`**, written by the derivation into the user's
  cache (never in the mod): every derived value with `from` (which rule or
  data gave it) and `doubts`. The author sees it; the game never needs it
  (it derives again if the prints differ).
- **The rules' templates**, `signalling/data/<profile>/*.json5` (`cis` first), embedded in the
  binary at build time (a `cmake/embed_data.cmake` beside
  `embed_shaders.cmake`) and overridable by a mod file of the same name.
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

enum class SectionKind : std::uint8_t { track, switch_area, block, diamond };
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

struct VariantPoint {                           // a variant button, «В4»: a white dot and its name
    VariantPointId id; std::string name;        // numbered per station
    SectionId section; float at;                // where on the piece; no signal, no joint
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
    std::vector<VariantPointId> variants;       // the variant buttons it passes, in order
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
                     RouteKind kind; bool queue_if_waiting = true; };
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
1. **Request** (`SetRoute`): candidates from the table by start, end and
   the variant buttons pressed, in order (a route passes each of them);
   none: refused «нет пути» (what an МПЦ does when a variant cannot be
   built is asked; refusing with the reason is the assumption). Several:
   the main one unless a variant button picks.
2. **Check** (`check_route`): sections free of other routes and in the
   direction; switches free or right and not blocked; flank switches
   settable; out-of-gauge sections free; no conflicting route set; the
   stretch's direction; occupancy by kind (train: free to the end;
   shunting: may be occupied beyond the first section; invitation: the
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
   a flickering section does not free early.
8. **Ended** when the last section frees. Under auto working the route locks
   again at once as a **new instance** of the same series; the old
   instance's id is never reused.

**Cancel** (`CancelRoute`): approach free → after `cancel_free_s`; approach
occupied → `cancel_train_s` / `cancel_shunting_s`; **interrupted** if the
section beyond the signal becomes occupied (the train passed the signal);
across districts, each district's part by its own controller.
**Artificial release** of sections: prepared, then executed as a group,
timed as a cancel, interrupted by opening a signal over them. On the
console (the dispatcher, 2026-12-14): a cancelled route's band stays until
its time delay ends, its signal closed at once; the sections of an
artificial release flash until they are released.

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

`include/openrts/signalling/view.hpp`, the one interface every reader uses
(eight readers take RTS heads directly today):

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
   (Y/G → AB-4, boards → ALSO, no block signals → PAB or none);
6. functions in order of trust: lens colours → `.rtsdb` `UnitFlags`
   **values** (1 entry, 4 automatic, 5 entry under auto working; the first
   plan read them as bits) → sub-object descriptions → topology → `.rtsdb`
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
stretch control lamp (any block section occupied: red, all free: grey),
two direction lamps (the arrow of the set direction lit, the other dark:
yellow when the station is set to receive on that track, green when it is
set to send; both flashing while the change waits for consent, as the
dispatcher confirmed), the «Смена направления»
button (the sending station's ДСП) and the «Дача согласия» button (the
receiving one's, lit while a change waits for it). The order is the same
on single- and double-track stretches and for turning back: change, then
consent, then the block signals of the opposing direction go dark and
those of the set one light (two-way automatic block); refused while the
track is occupied or a route is set onto it. From the consent to the
switch-over the change takes 5–7 s (the same dispatcher, 2026-12-15:
«5-7 секунд»): 6 s by default, a stretch's own time in the route's data;
the direction lamps keep flashing until the switch-over («Мигают»). The auxiliary change is for a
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
| 56 | `sig_clock` | s→c | the tick, the speed, paused or not (sent when it changes) |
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
| 74 | `sig_trains` | s→c | a real route's line: its trains, whose they are and where; then what each is made of (length, mass, vehicles, axles, locomotive: for the train's card) |
| 75 | `sig_train_number` | c→s | a ДНЦ's console: a train's number |
| 76 | `sig_mark` | s→c | a mark of the train graph: new, changed or taken off |
| 77 | `sig_mark_ask` | c→s | a text mark to put (id 0), or a mark to take off |

A console of an older build leaves the messages it does not know (76
here), a server of an older build leaves 77 with a line in its journal.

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
route instance's `source`, who asked a route that waits in the queue;
the state's words are all of level 4 (`state_level`), so a console of
level 2 or 3 gets the state as it is but for those words: the routes
without their source. To a console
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

Not built yet, numbers 78–79 kept for them: the interest by districts (a
console gets the whole line today), the notices to drivers and their
acknowledgements. The rules below are the plan's and name them; what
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
   left button, the right button to confirm; Esc drops it. The right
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

![03](images/signalling/03-dsp-route-variant.png)
3. **A variant route** (03): as on an МПЦ (the dispatcher among the
   testers, 2026-12-14): left click the start, then the variant button
   («В<n>», a white dot with its name on the track), several in order if
   needed, then the end, the right button to confirm; the buttons pressed
   ringed, the path through them previewed. The station's builder (stage
   1a) places a variant button where two paths join the same start and
   end: on a piece only the other path uses, numbered В1… per station; the
   author moves or renames it. The image still shows the older "through"
   point with the variants listed; Берёзово has no such pair of paths yet,
   the redrawn screen adds a bypass crossover to show one.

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
program rings three bells (`dispatch/sounds.hpp`: when each rings and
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
UDP when the connection has it, a leveller at the listener.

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
  speakers either). A talk whose frames stop ends by itself in half a
  second.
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
    working wait with, and who put each there.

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
      beside it.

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
    the server, nobody, the trainer), what it does now with its speed,
    and where it is. A row is there only when its value is known: a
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
35. **Why a signal is closed** (35): the conditions' tree.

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
direction), diamonds as one section of both tracks, the switches with a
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
  three new ones: a through station, a junction station with a diamond, a
  two-way stretch): a refused set changes nothing; each conflict kind;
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
  diverging way is cut for the routes (a twist: trains on it still occupy
  their section) and the report names the switch. Kuban: one, at switch 42
  of Староминская-Тимашевская.
- *Joints.* At every named signal with a function (signals within 3 m are
  one joint), at a station's border, and 50 m from a switch's point where
  nothing nearer says (a quarter of the piece between two switches, half of
  a short one): the files have no insulated joints and no fouling points.
  Unnamed signals (logical heads, markers) and repeaters inside a station
  («ПНI») end no section.
- *Sections.* A switch has its own, «nСП»; a track's part between its
  signals is «NП» (a second part of the same track is «NП(2)»); the piece
  between an entry signal and the throat is «<entry>П»; the rest «К<tdb>».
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
  main one and keeps the plain name, the next are «(вариант 2)», «(вариант
  3)» (`RouteSearch::max_variants`, 3). A walk is dropped as soon as it has
  taken more switches on the minus than the best way to the same place
  plus `variant_slack` (2: one more crossover).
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
  departures. Краснодар-1: 676 routes; the most ways between two ends is 9
  and 104 ways past the third were dropped. With `variant_slack` 4 it has
  777 routes, with a slack of 8 and 50 ways kept 1 066 (3 099 on the whole line): the
  route signals keep the table small, the limit is there for other routes.
- *Known gaps.*
  - Diamonds are not one section: the route's track has no crossing items,
    so two routes over a diamond do not conflict. The derivation has to
    give them first.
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
     after;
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
  it), the shunting white holds RESTRICTING, the invitation
  STOP_AND_PROCEED. Closed by the interlocking, the unit goes back to
  manual. The automatic block's signals and units the route database
  leaves automatic are not touched. So what the console shows and what
  the mast shows may differ in the aspect (the interlocking's own, the
  RTS script's) until stage 5; open and closed agree.
- *Trains.* Number and kind from the server's train list: the kind by the
  number the CIS way (1–998 passenger, 6001–6998 and 7001–7998 suburban,
  1001–3998 freight), else by the train's subtype.
- *The server's console*: `signalling` (the state and the step's time),
  `stations`, `trains`, `routes <station> [<signal>]`, `route <station>
  <signal> <end> [shunt]`, `cancel <station> <signal>`, `switch <station>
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
  through (the game does not move a locked switch). Diamonds and the
  Краснодар-1 — Краснодар-2 track are as in part 1's gaps. The consoles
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
  the table has as shunting routes only is asked as a shunting order.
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
  switches take two rows on each side, so its lines cross as an X; a
  switch's branch that leaves it level keeps a column level.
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

### Stage 2: one read interface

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
    over another at the section's middle). The interlocking sees them as an occupied section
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
    тренажёром»; «Отпустить» or a new order moves it on); the list shows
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
- **The aspects follow РУ-56-2018** (rules 7, 2026-12-19;
  `signalling/src/world.cpp`, `World::Impl::aspect`). The interlocking's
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
  position with control and every section is free (`may_open`), and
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
- **An exit signal's invitation only onto a double-track stretch with
  an automatic block** (rules 8, 2026-12-19; РУ-56-2018, 9.2, p. 11;
  `World::Impl::invitation_out`). An exit signal has an invitation
  where the stretch it leads onto has two tracks or more and an
  automatic block on that track, with masts or by the cab signal alone
  (АЛСО): a block's border stands on it between the stations. Onto a
  single track, and onto a stretch with no block's border between the
  stations (a semi-automatic block), the command is refused with its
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
  train comes to its signal, and a direction asked back when the stretch
  is free;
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

**Not built yet** (the simulator says so where it matters): variant routes
(«В…»: the demo line has none), the queue's «Выше / Ниже / Держать», a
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

**Builds.** A route in native mode (the whole route: `signalling.json5`
with `mode: openrts`), signals opened only by the interlocking, AB-3, AB-4,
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
«вручную» (who and when), shown in the train card (29) and the journal.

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
