# Who decides in a network game: the audit of 2026-12-13 and the plan

The network part was audited on 2026-12-13 (v0.70.0 and the work after it,
read only: the server, the client's session, the protocol). This document
says where each piece of shared state lives, who changes it and who checks
it. It then plans the move to one authority, the server, step by step. The
protocol itself is described in `net.md`; the event of 2026-11-28 and its
causes in `mp-event-2026-11-28.md`.

Short version: nothing needs to be written again from nothing. The faults
of recent weeks share one root: the same state has several copies (the
owner's client, the server's record, every other client's picture), and
changes travel as one-off events that nobody checks or repeats. The plan
gives the server the last word on shared things, one change at a time,
each checked in a live game.

Decision in force: the network game is openRTS to openRTS only
(2026-11-24). RTS clients and `rts_server.exe` need not be kept working,
so the plan may change RTS packages where it helps.

## 1. Why now

Network fixes per release grew: 10 to 14 lines in each of v0.67.0 to
v0.69.1, about 30 in v0.70.0. Most of them are the same kind of fault:

- both clients saw a coupling on the move and both told the server; the
  first won, and the second player kept a train the server no longer had;
- on a handover a client sent its own picture of the other player's cars,
  which overwrote that engine's real state;
- chocks from the server's old record came back after a reconnect;
- assigning a train again tore its driver out of the cab;
- a remote "ghost" push threw trains along the track;
- a reconnect put a train where it stood minutes before;
- lights and the horn stayed on for ever after a lost "off";
- "who came up is taken in" left an engine turned in another player's
  train (v0.70.0 work: the DLLs were shown the turn the wrong way).

Each fix closed one symptom. The causes below stay.

## 2. Where the truth lives now

### 2.1 A player's train

| State | Kept by | Written by | Checked |
|---|---|---|---|
| Physics, DLLs, air, cab | the owner's client | its own step | — |
| Position (`train_pos` 0x4603, every 1.5 s while moving) | server record `Train::record.pos` | **any client**, for a PLAYER train, if the car count matches | car count only |
| Stands (`train_stands`) | server record | **any client**, any train | none |
| Fast motion (`openrts_train_motion` 0x45EE) | relayed; owner's fields kept | relayed from any sender | only the owner's updates the fields |
| Car list | server record, and a copy on every client | `couple` / `uncouple` from **any client**; the server's own couplings and cuts | none (no owner, no distance) |
| Chocks, hand brake | **three places**: record car flags, the `hand` line in `own_state`, the server's copy | `openrts_car_action` from any client; `own_state` from the owner | none |
| Derail, wake, cargo | server record | any client | none |
| Kept state `own_state` (0x45FB: air, modules, DLL blobs) | server, opaque | the owner every 30 s, F2, on ask | owner only; sent back on every assign and hello, up to 30 s old; not cleared on an owner change |
| Owner, co-owners, helpers | server | the dispatcher, assign, coupling, handover | server |
| The server's copy `Train::run` | server | placed only from 0x4603, extrapolated up to 5 s | — |

The server's copy drives shared decisions: signals, route release, switch
holds under trains, the push check and the "who came up" choice. It lags
the real train by up to 1.5 s plus extrapolation, and freezes for good once
a car count disagrees.

### 2.2 The world

- **Switches** have five writers: a player's run-through (0x460A, written
  at once after the checks), the hand throw (0x460B), the dispatcher,
  routes, and trains the server runs. A client throws a switch its train
  needs before the server answers; the only correction is the round-robin
  re-send of 40 junctions every 0.25 s.
- **Signals, routes, TRAFFIC, time, weather**: the server's own. Signal
  heads go out on change only, with no periodic re-send.
- **Industry** is built from clients' `car_cargo` and the speeds they say.
- **Electrification, retarders, train names and speeds**: set by
  consoles, sent on change only.

### 2.3 Players

A user is found by nick; a login with a nick already held takes that user
and its trains over (no player password). Camera position, grants and
features are taken from the client as sent.

## 3. Arbitration points

| Event | Detected by | Decided by | Gaps |
|---|---|---|---|
| Coupling on the move | **both clients**, each against a copy 0.15–1.75 s old | the first `couple` to arrive; "who came up" by stale speeds | the second is dropped with no answer; the loser rebuilds from `taken_remotes_` (8 entries) or stays wrong; the car-menu "Couple" makes the other client report one too |
| Uncoupling | the owner's client (another player's train: a request to its owner) | applied as sent | no check against the same cut twice; a part waits for its id (0x4610) with no time-out and sends no positions meanwhile |
| Push between trains | the pushing client | relayed to the owner if the server's copies are within 100 m | passes when nothing can be judged; a hard collision changes only the hitting side |
| Handover / owner change | dispatcher, coupling | server | assign has no "already his" guard and re-sends a kept state up to 30 s old |
| Helper control | helper | the engineer's client applies it | drag is a relative delta |
| Switch | client (optimistic) | server | the re-send can undo a throw the server then accepts |
| Lift, place back | dispatcher | server | lifts with whatever `own_state` is kept after 5 s |
| Reconnect | — | server snapshot | position is the last 0x4603 accepted, stale after a count mismatch |

## 4. State that stays wrong after one lost package

Only a new login mends these: they have no version and no periodic whole.

- Car lists: every peer replays couple/uncouple on its own copy; the train
  record (0x4607) is never sent again after the train is made; a coupling or
  cut naming an unknown train is skipped without a word; every later
  position is then dropped for its car count.
- Assign (0x4601), info (0x4605), stands, remove, rename (0x4610).
- Signal heads (0x460C) and the console's signal units (0x4618).
- Electrification, retarders, doors (0x45FC, 0x45FD).
- RTS looks and sounds (0x4617, 0x463C, 0x463D, 0x4639) for peers without
  car views, filtered to 3 km. car_state and sound_values never repeat.
- Per-car packages addressed by (train id, car index) across a coupling or
  a cut: car action, cargo, lights, sounds, car view, cab doors, helper
  input. A 0x45FB in flight across a coupling lands as the new train's
  state, its DLLs keyed by old car indices.

Already whole or versioned: car views (whole every 5 s), helper cab (1 s),
helper cars (2/s), console lists (1 s), junctions (re-send), player
position (5 s), time (300 s), dynamic weather (30 s), kept state (30 s),
fast motion (the sender's clock as a sequence), voice (sequence).

## 5. Identity

- **Train id** is the lowest free number (`free_train_id`), reused at once
  after a coupling, a deletion or a cut. A late couple, position or
  uncouple can hit the new train of that number.
- **Car uid** is `number << 18 | index`; numbers repeat, so the server
  shifts uids to keep them unique, but merges and the push's car check can
  still meet duplicates.
- Almost every per-car package is addressed by car index, which changes at
  every coupling and cut.

## 6. Transport

- TCP, in order per connection; nothing orders packages between different
  senders, or between UDP and TCP.
- No keep-alive and no application ping: a dead link shows only when a read
  or write fails.
- The server's send queues are unbounded (the journal notes 4/16/64/256 MB).
- The client's queue (4 MB) replaces a keyed package **in place**: a newer
  motion, car view or player position overtakes couple/uncouple queued after
  the older one. The server's queue removes and appends instead, on purpose.
- Many decoders reject trailing bytes (`parse_body`): a field appended to
  couple, junction, assign, info, helper and others makes an older reader
  drop the whole package. Consoles never send a hello, so features gated on
  it (routes without a train) never turn on there.

## 7. `server_runs_trains`

Off by default. It acts only when a train with no owner is assigned to an
openRTS player. The server then runs physics and DLLs, players drive as
its helpers, and trains it runs couple on the server. Gaps:

- a coupling with a player's train is still decided by the player's client,
  and the server's train then stops being server-run;
- `train_pos`, `train_stands` and motion for its id are not refused from
  clients;
- its kept state is never saved (0x45FB needs owner == sender), so autosave
  and lift carry a stale or empty one;
- the 5-s extrapolation also runs on these trains after the server's own
  step moved them: PROBABLY twice the distance per tick (not yet checked
  live).

## 8. The structural risks, in order

1. **Any client writes any train's state** (position, stands, motion,
   chocks, derail, wake, cargo, couple, uncouple), server-run trains too.
2. **Train structure is rebuilt from events with no correction**: no
   version, no refusal, no re-sent record; a count mismatch freezes the
   train on other screens until a new login.
3. **Topology is applied before the server agrees, with no rollback**, on
   both clients, against copies up to 1.75 s old.
4. **Ids and car indices are reused at once**; packages in flight land on
   the wrong train or car.
5. **A second copy of truth in the kept state** (air, DLLs, chocks), sent
   back on every assign and hello.
6. **Event-only state never refreshed** (signal heads, assignments, doors,
   RTS looks); the 3-km filter makes misses common.
7. **The server decides shared things from a lagging copy** placed from
   1.5-s positions.

## 9. The plan

A top-down alternative under discussion (leaving RTS's network model for a
protocol of openRTS's own): `net-protocol-v2.md`. The steps below stand
until it replaces them.

Every step keeps the game playable, needs a new client and a server restart
(the community server runs on the user's PC), and is gated by a hello
feature bit where old and new clients would disagree. Each step is checked
in the test suite and in a two-client run before the next.

### Step 0 — guards (small, at once)

- Owner checks on the server: `train_pos`, `train_stands`, motion,
  `derail`, `train_wake`, `car_cargo` and `openrts_car_action` from the
  owner, a co-owner or a seated helper only; couple and uncouple only from
  the owner of one of the trains, and only if the server's copies of both
  are within a few metres (or one is standing cars).
- Refuse clients' positions and motion for trains the server runs.
- Train ids never reused within a session (a counter); cut parts likewise.
- `assign` to the current owner does nothing.
- Client queue: replace by remove-and-append, as the server does.
- An application ping both ways every 2 s; a link silent for 15 s is closed.
- Bound the server's send queue per connection; past the bound drop the
  connection with a journal line instead of growing.
- Check the double move of server-run trains live and fix it.
- Consoles send a hello.

Size: a few days. Fixes risks 1 and 4 and the transport gaps.

### Step 1 — the server owns train structure

- Coupling and cutting become requests: the client sends "I touched train
  B at end E" or "cut here", and does not merge or cut on its own. The
  server decides (proximity by the owners' fresh motion, who takes in whom,
  the turn of each car), applies it, and sends every client the whole new
  train record with a **structure version**.
- Clients apply only the server's record. For feel, the client may stop its
  train at the contact at once (it already does for pushes) and show
  "coupling…" until the record comes, usually within one round trip.
- A refusal says why ("too fast", "not yours", "already coupled").
- Per-car packages carry the train's structure version; a package for an
  older version is dropped, not applied to the wrong car.
- The kept state is cleared and asked again after every structure change;
  a 0x45FB for an older version is dropped.

Size: one to two weeks. Fixes risks 2 and 3 and the "turned engine" class.

### Step 2 — the server keeps each train's whole visible state

- One place for chocks and the hand brake: the server's record. The client
  asks; the server answers to everyone.
- The server keeps each car's view (lights, sound streams, doors, cargo,
  pantographs) as the owner last sent it, and serves joiners and anyone
  coming within range itself, without asking the owner.
- Positions for reconnects from the latest motion, not the 1.5-s record.
- The server's copy placed from motion (10/s), extrapolation capped and
  stopped on a time-out.

Size: about a week. Fixes risks 5 and 7 and the reconnect class.

### Step 3 — state, not events, for the rest

- Signal heads, assignments, train info, electrification, retarders and
  doors get a version and a periodic whole (or a digest the client checks).
- Looped sounds by lease (they stop without a refresh in 2–3 s); one-shot
  sounds as numbered events.
- RTS look packages dropped between openRTS peers (car views carry all).
- Decoders take trailing fields everywhere, so fields can be added.

Size: about a week. Fixes risk 6.

### Step 4 — who computes physics (a decision for later)

Two ways, not exclusive:

- the server runs every train (DLLs in its host) and the driver's client
  predicts its own train for an instant cab, corrected by the server;
- the driver's client keeps running its train, and the server only checks
  it (speeds, positions, couplings) and owns everything shared.

This touches train logic, which is the user's craft. It waits until steps
0–3 are in and the game is calm. `server_runs_trains` gaps (§7) are closed
then.

### Step 5 — transport, only on measurements

TCP stays. UDP for positions exists as an experiment. A library such as
ENet or GameNetworkingSockets is considered only if journals and packet
dumps show losses or jitter that TCP cannot carry.

## 10. Checks for every step

- `server_test`, `net_test` and new cases for each rule (a couple from a
  stranger refused, an old structure version dropped, a reused id never
  seen).
- A two-client run on one PC (two viewers and a server, `--packet-dump`):
  coupling on the move both ways, a cut, a handover, a reconnect, a push.
- Before each release with network changes: a short rehearsal with testers
  on the community server.
