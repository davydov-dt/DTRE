# openRTS network protocol v2: a draft under discussion

Status: the plan (2026-12-13). Decided so far: leaving RTS's model, the
server computing the trains and their cabs' brains, the scale (below). The
plan of `net-authority.md` §9 (steps 0–5) stands until this one replaces
it. Step 1 is being built (2026-12-13): the message format, the opening and
the fallback, legacy envelopes, pings, never-reused train numbers, lasting
car numbers, structure versions and their digest, one writer per train
(`net.md`, "Protocol v2"). Bots over the real protocol and a slow
link (`openrts-bots`), placements keeping car numbers: built. Moved to
step 3 (the user, 2026-12-13, so that `step_world`, the DLLs and the
couplings are not reworked twice): the state's owners and the commands
between them ("State ownership" below), stamping per-car packages with the
structure's version (while clients change structures themselves the stamp
could not be exact) and cargo's writer (still open to all).

The idea: leave RTS's network model instead of patching on top of it, and
go from the top down: what the server needs, who writes each piece of
state, and how clients ask. The network game is openRTS to openRTS only
(2026-11-24), so the protocol can be openRTS's own. The locomotives' DLLs
stay: they are content, not the network model.

What "RTS's model" means here, to be dropped: train kinds as the source of
rules (PLAYER, STATIC, LOOSE), positions every 1.5 s (0x4603), cars
addressed by their index in the train, looks and sounds as one-off events,
the nick as the player's identity, couplings and cuts applied by clients and
replayed by every peer.

## Decided by the user

1. Leave RTS's model; build from the top down.
2. The server gets each train's position, acceleration and the like, and the
   **state** (not events) of its lights and sounds.
3. A coupling is asked of the server; clients do not couple on their own.
4. Where two players' trains meet, the server decides.
5. **The server computes every train** (2026-12-13): its body (dynamics,
   couplers, air, contacts, couplings and cuts) and its brain (the cab, its
   controls, electrics, the DLLs). The driver's client sends its hands; see
   "Who computes physics".
6. **The scale** (2026-12-13): aimed at 64 players and 15 000 cars, built to
   grow to 256+ players and 30 000+ cars without rewriting the core or the
   protocol; a session of 2–8 players costs little and runs on one
   participant's PC. One server core for both the listen server and the
   dedicated one. The threaded tick, physics islands, sleeping trains and
   interest management from the start; the number of active trains, the
   replication rates, the worker threads and the connection limits are
   settings, their practical limits measured by benchmarks, never fixed by
   the protocol.
7. **Refinements** (2026-12-13, accepted by the user):
   - lasting identities are 64-bit at once: for worlds that live long, for
     saves, and so that no number is ever reused; arrays inside keep 32-bit
     indices;
   - threads are designed from step 1, though turned on in step 4: each
     piece of state has one clear owner, no global mutable state, the
     dependencies between subsystems explicit;
   - the test bots speak the real protocol: they connect, send commands,
     take snapshots, live through lost packets and reconnects; no calling
     the server's functions directly;
   - the message format and the protocol version's negotiation come in
     step 1, so the first steps are not built on the legacy they replace.

## Proposed additions (to discuss)

1. **Lasting identities.** Every car has a 64-bit number for good (kept in
   the save) that does not change at couplings, cuts or handovers. A
   train's number is never reused. Every per-car package is addressed by
   the car's number, not its index in the train; on the wire the numbers go
   as varints, so a small number costs as little as a 32-bit one.
2. **One writer per field.**
   - The server: a train's structure (its cars and a version), its motion
     and visible state (lights, sounds, doors, pantographs), its owner,
     switches, signals, routes, time, weather, cargo and industry, TRAFFIC.
   - The driver's client: its hands on its train's controls, its own place
     and camera (decision 5; until then this draft gave the owner's client
     its train's motion).
   - Anything else from anyone else is refused by the server.
3. **Versions instead of events.** A train's structure has a version; every
   per-car package carries it and one for an older version is dropped.
   Lights, sounds and doors go as a numbered state: on a change and whole
   every few seconds. Looped sounds stop by themselves without a refresh
   (a lease); the horn is a state "held", not an event.
4. **The server keeps everything and serves joiners.** A new player, one
   coming back or one coming within range gets the whole state from the
   server, never by asking the owner. The server is the one place to read
   the truth from.
5. **One clock.** The server gives its time; clients estimate their offset
   by the ping. Motion carries a server time stamp: remote trains draw
   smoothly, and the server judges a contact with both trains at the same
   moment, not from copies of different ages.
6. **Two trains meeting.** The server computes both (decision 5), so it
   finds the contact itself, in the tick's serial phase, and decides:
   coupling, a bump or a push. (Until 2026-12-13 proposed: from both
   clients' motion with 1–2 s of history.)
7. **Nobody's cars** (standing cars cut off and pushed: nobody runs them
   honestly now): the server runs them as it runs every train (decided with
   5; the other way, the pusher owning them for a while, dropped).
8. **A handover** changes only whose hands work the train: its state stays
   on the server, nothing is copied between clients (now it is guesswork by
   car uids). Still a transaction: asked, confirmed by the new driver, the
   journal says why.
9. **Switches: a request with an answer**: "accepted" or "refused, why",
   with the switch's version. A client may show the throw at once but takes
   it back on a refusal. The round-robin re-send gives way to a digest: the
   client compares and asks only for what differs.
10. **Logging in and coming back.** A session token in place of "the same
    nick takes the user's trains over", later a password or a Discord login.
    A link lost for a few seconds comes back to the same session; the train
    stands or the server runs it meanwhile.
11. **Roles and rights**: player, helper, dispatcher, admin, observer. The
    server checks every request by role; the dispatcher's console is a
    client like any other with its own role.
12. **Checks on the server**: a client's hands on a train it does not
    drive, on a control its cab lacks, a request beyond its role. Refused
    with a journal line: not an anti-cheat, a guard against a client's bugs.
    (With motion on the server the old checks of positions and
    accelerations are not needed.)
13. **Transport**: a ping every 2 s and a time-out; bounded queues; two
    channels, a reliable one for requests and structure and a "latest only"
    one for motion; far trains' motion goes less often (interest
    management). Car and train numbers are 64-bit (item 1), no count is
    capped by a field's width.
14. **openRTS's own message format**: tagged fields, so a new field does not
    break an older reader (many decoders now drop a package with trailing
    bytes). One protocol revision in the hello; a mismatch is refused with a
    plain message.
15. **The server's decisions in sight**: every decision in the journal with
    its reason ("coupling 12+15: 12 takes 15 in, because …"); a replay from
    the packet dump (the dump exists); an in-game overlay with ping, losses
    and queues.
16. **Tests without people**: headless bot clients over the real protocol
    and sockets (refinement 7), through a link that drops, delays and
    reorders packets: they connect, drive, couple, take snapshots and
    reconnect, so a network release is checked before a game with testers;
    the same bots are the benchmarks of the scale.

## Who computes physics (decided 2026-12-13)

The aim: a world of its own (as Rust or Unturned), driving without a
dispatcher (an algorithm, maybe an LLM on top), freight, passengers and
shunting, with 3 000 to 15 000 cars on the map; later electrics down to
single wires, as Metrostroi does.

**Measured** (2026-12-13, `openrts-coupler-run`, one core of a Ryzen 9800X3D,
the tool's own locomotive, openRTS's couplers with their substeps and the
air brakes, the train step 0.05 s): 3.4 µs per car per step with 62 cars,
2.2 µs with 302 cars, the tool's own watching and files included. One core
keeps about 23 000 moving cars in real time. Most of a world's cars stand,
asleep, at no cost; a real server's extras (the route's track, contacts,
the network) are guessed at two to three times that.

**What follows.** The cars' dynamics is not what limits a world of 15 000
cars. With traffic and nobody's cars the server computes most of the
world's motion anyway; letting clients compute their own trains saves
little and keeps every fault of two authorities.

**Decided** (the user, 2026-12-13).
- The server computes every train's body: dynamics, couplers, air along the
  train, contacts, couplings and cuts.
- The "brain" (cab, controls, electrics, a DLL) runs on the server too, as
  Metrostroi's systems do (as far as known: on its server). The client moves
  handles and switches at once for the hand's feel, and smooths its own
  train's motion; lamps and needles follow the server's state, one round
  trip later.
- The modules are written to run on either side (their state serialisable,
  a fixed step), so the brain can move to the driver's client later if the
  cab's delay is felt.
- RTS's x86 locomotive DLLs run in the server's DLL hosts (Windows);
  native modules (C++, Luau) run anywhere.

**Threads, from the start.**
- From step 1 every piece of state has one owner: an island (its trains),
  the world (switches, signals, routes), a connection. No global mutable
  state; a change across owners goes as a command into a queue, applied in
  the serial phase. A test steps the islands in a shuffled order and wants
  the same result, so turning the threads on (step 4) changes nothing.
- A train (cars joined by couplers) is an island, stepped as one job; the
  islands run in parallel on a job system.
- Each tick in phases: inputs; islands in parallel, reading the world (switches,
  signals) as it was at the tick's start, writing their wishes to queues;
  then one serial phase for contacts, couplings, cuts, switches and
  signals; then the clients' updates encoded in parallel.
- A train's electrics and train wires live inside its island: no locks.
- One Luau VM per train (Luau's VMs are independent), so scripts run in
  parallel too, not in one game thread.
- Standing trains sleep; far trains may later step as one rigid body.
- Updates go to each player for the trains near him; far ones less often.

**Scale** (decision 6).
- Aimed at 64 players and 15 000 cars on the map, some 500 trains moving:
  by the measure two to four of the server's cores with room to spare.
- Built for 256+ players and 30 000+ cars without rewriting the core or the
  protocol: nothing in either assumes the smaller numbers.
- A session of 2–8 players costs little: one participant's PC runs it in
  his game, the same server core as the dedicated server's (one core, a
  library behind both).
- The active trains, the replication rates, the worker threads and the
  connection limits are settings. How far a server goes is measured by
  benchmarks (the headless bots of item 16), not set by the protocol.

**Open.** The dispatcher algorithm.

## State ownership (decided 2026-12-13)

Requirements for the server's simulation, from step 3 on; the threaded
tick of step 4 rests on them. Where they stand (2026-12-14): the trains'
junction writes (6) and the order of the trains' step (4) are done (step 3,
first part); the rest of the tick still changes trains, cars and the
infrastructure from wherever it stands.

1. **One owner per mutable object.** Every object that changes (a train,
   its cars, a switch, a signal, a route, a section's occupancy, a
   station's interlocking) has exactly one owner at a time: the train's
   island, the interlocking, the session. Only the owner writes it.
2. **Commands between owners.** One owner changes another's object only by
   a command to it (a coupling asked of the trains' islands, a switch
   asked of the interlocking, a train's occupancy told to the
   infrastructure), never by writing it directly.
3. **Commands in their phase.** Commands are collected during a phase of
   the tick and applied in a set phase of the simulation (for example:
   inputs, trains' physics, contacts and couplings, infrastructure,
   outputs), each in a fixed order, so a command's effect does not depend
   on when in the phase it was made.
4. **Independent islands in any order.** The result of a tick does not
   depend on the order in which independent islands (trains that do not
   touch each other) are stepped: the same inputs give the same state
   whatever the order or the number of threads.
5. **Couplings and cuts move cars, not their identities.** A coupling or a
   cut changes which train (island) owns the cars and nothing else: every
   car keeps its lasting number (`TrainCar::lasting`), its state and its
   history across it; the trains' structure versions grow.
6. **The infrastructure apart from the trains' tasks.** The global state of
   the infrastructure (switches, signals, routes, occupancy, the
   interlocking) is never written directly from the parallel tasks that
   step the trains; those tasks read a snapshot of it and send commands,
   which the infrastructure's own phase applies.

## How to get there (proposed)

Protocol v2 is made beside the old one; one game never mixes them. Each step
needs a new client and a server restart (the community server runs on the
user's PC).

1. (Built 2026-12-13, `net.md`, "Protocol v2".) The message format and the
   protocol version's negotiation (14); 64-bit identities, writers and
   structure versions (1–3), counts without protocol caps; the headless
   bots over the real protocol (16), the measure of every step after. The
   state's owners laid out for threads moved to step 3.
2. The server's whole state for joiners, and the clock (4–5); interest
   management from here on. *Done 2026-12-18 for the first two* (revision 3,
   `net.md`, "The world and the clock"):
   - the whole state for a joiner in one consistent cut - *done*: the
     server publishes every train's structure and sends the world as one
     `world` message: the snapshot's packages, every train's structure with
     its version, and the looks it keeps of every train (each car's whole
     view, pantographs and engine, sound, doors; from the owners' packages
     as they pass and from the trains it runs; kept by the cars since
     2026-12-25, below). An ask for a look is answered by the server while
     it keeps the train's looks whole, never by asking the owner; the owner
     is asked only for what the server lacks (an RTS owner's lights, a car
     whose view has not come yet);
   - one clock - *done*: the clients estimate the server's clock by the
     pongs (the best of the last 8, eased 0.5 ms a second, no jump; the
     first ping at once and four quick ones); every motion carries the
     server's time (its own trains' at their step, a player's put on its
     clock as it came), and the viewer draws every remote train on that one
     time line. The server computes every train it runs, so it judges
     contacts at one moment already (decision 5);
   - measured: on one computer the clock within 5 ms over the loopback, and
     the 16 bots of `openrts.server` through 30–50 ms each with the world as
     one message and the clock; Kuban with 6 trains of 10 cars, 32 bots
     through 40 ± 20 ms (`openrts-bots --delay 40 --jitter 20`): every bot
     the world as one message, 0.12 s from the ask (0.16 the worst), 79 KB
     (84 KB with the 144 looks of 6 trains the server runs), the clock known
     to within 54–62 ms (half the best round trip) and off by 8 ms at most;
     the game joining it draws a moving train 0.28–0.44 s behind from the
     start (on the loopback);
   - interest management - *put off* (the user, 2026-12-18): the world
     carries every train's looks; the relays stay within 3 km as before.

   **Put off from step 2** (the user's decisions of 2026-12-18):
   - *Interest management*: not now. When it comes, the trains' data is
     split in two: what dispatching needs of every train (place, speed,
     number, route, occupancy: small, to everyone, the consoles too) and
     the detailed replication of the trains near a player (looks, cars'
     motion, sounds), by distance.
   - *Looks across couplings and cuts* - *done 2026-12-25* (`net.md`, "The
     looks the server keeps"): the server keeps each car's looks by its
     lasting car id (step 3's `CarId`), so a coupling or a cut carries them
     over at once and nobody is asked; a car taken in turned has its pipe
     ends the other way round. Before, a train whose cars changed had its
     looks asked from its owner again, whole within 5 s. The game still
     asks for the look of a train it lays out anew (one round trip, the
     server's answer): the server does not push it unasked.
   - The defaults kept: 2 s between asks to an owner (and between the
     server's answers of one train to one player), four quick pings at the
     start, the drawn delay at most 1 s. The clock is kept the whole
     session: a ping every 2 s, every pong a sample (`openrts.net_v2`
     follows three hours of clocks drifting 100 µs a second).

   **Also in revision 3** (the user, 2026-12-18: not a revision of their
   own, since revision 3 is not released yet): the script mods' messages,
   types 25–35 (`net.md`, "The script mods' messages"; `mods-api.md`
   §1.11, §1.12): a mod's `net` events, reliable in the ordered stream and
   unreliable (the latest of a name wins); the server's mods' client parts,
   listed by hash and downloaded by the players piece by piece; forms, a
   document in RML with a data model the server opens at a player and the
   player's replies. A form is opened by a server mod or by the server
   itself, so the dispatcher's blanks (ДУ-46 and the others,
   `native-signalling-implementation.md`, "Forms") will need no message of
   their own. Measured (`openrts.mods`, "misbehaving mods"): a server mod
   opening 300 forms and setting their models every tick keeps 256 open,
   one model message a form a tick, no tick over 5 ms. Stage 4 of the mods
   (2026-12-18) added `world_objects` (35): each player's share of the
   server's mods' world objects after the tick, whole when new to him, then
   their changes; 512 KB a second a player. Stage 5 (2026-12-18) put the
   cars' mod components in the same message (a record names its car), no
   new message or revision.

   **Revision 4** (2026-12-20, after the event of 2026-12-19; `net.md`,
   "Keep-alive and drops"): no step of its own, the connection's
   steadiness. A train's sound values go as one message (`train_sound`,
   36) instead of a package a car, sent only to a peer of revision 4; the
   server turns it into packages for older players and older drivers'
   packages reach everyone as before. The welcome carries the server's
   silence limit (field 10; 45 s by default, 15 s before). Beside the
   revision and working with any peer: a v2 player's flood judged by his
   rate over seconds (token buckets), not by a burst after a stall; TCP
   stuck while UDP comes found by both sides; a connection let go is
   freed at once; the client's queue keeps the newest value of each key;
   the game logs in again by itself for a minute and gets its train back;
   RTS's login only after a server's explicit legacy refusal.

   **Revision 5** (2026-12-25): the server tells where the cars go to be
   loaded and unloaded (`car_destinations`, 40; `cargo.md`,
   "Destinations"), by the cars' WagonIds. And a consist a console
   or the game's map puts by its cars (`0x45F3`) carries each car's loads
   after its notes (the consist's FreightAnim blocks that name a cargo; the
   loads a placement kept), and the server loads the cars as from a consist
   of its own (`cargo.md`, "Loaded from the start"). Sent only to a server
   of revision 5: an older one takes nothing after the notes and would drop
   the place. And what the server said again and again unchanged goes out
   less (`net.md`, "What the server sends", from the event's dumps by
   kind): the switches' round in one message (`junctions`, 38) and another
   player's place without his name (`player_at`, 39) to a peer of revision
   5; the place of a standing train the server steps every 15 s, the whole
   looks of the trains it runs every 30 s, for every openRTS player. Who
   gets the trains' detail (interest management) stays put off, below.

   **Revision 6** (2026-12-27): the voice at a poor link (`net.md`, "Voice
   at a poor link"). A voice frame (`0x45DE`, carried as before, not a
   message of its own) has the talk's number and by UDP the two frames
   before it after its Opus bytes, and a dispatcher's console is offered
   UDP for its voice. Sent only to a peer of revision 6; an older one gets
   the frame as it was and an older console no offer. A server of revision
   5 or older gets and sends the older form too. The hello's word on
   whether the server's datagrams come back is the datagrams' own, after
   the token where an older peer does not read, and needs no revision.

   **Revision 7** (2026-12-28): the level crossings the server's interlocking
   closes and opens (`level_crossings`, 41; `world-objects.md`, "Level
   crossings"). A joiner is told of all of them, each with its number, its
   items of the track database and its state (0 open, 1 closing, 2 closed);
   then the numbers and states of those that changed, 6 bytes each. Told only
   by a server with the interlocking on and only to a peer of revision 7: an
   older one closes the crossings by its own rule, as before.

   **Revision 8** also has a wrong signal reported (2026-12-31;
   `server.md`, "A wrong signal reported"). The server says that it takes
   such reports as a player joins (`signal_answer`, 47, state `open`); a
   player sends the signal's item of the track database, his words and the
   aspect he expected (`signal_report`, 46) and hears whether it is written
   down (47: `taken` with the signal's name, `refused` with why). Told only
   by a server with the interlocking on its route and only to a peer of
   revision 8.

   And the codes in the rails (`rail_codes`, 80; `native-signalling-implementation.md`,
   "Codes in the rails"): of each train in a zone openRTS lights, the code
   under its front and its rear. An older peer gets none and reads the
   signals' aspects, as before.

   And players' figures (`player_body`, 81; `passengers.md`, "What is
   built"). `player_pos` is the camera's place: it does not say whether the
   player stands there or flies over the station by the free camera, so a
   figure could not be drawn by it. A player's openRTS says whether they
   have a figure, how it stands (standing or walking, seated) and where, on
   the ground or in a car; the server fills in who and hands it to the
   players within 2 km. An older peer is told none and shows names, as
   before; a player of an older openRTS has a name without a figure.

   And the station radio's channel (`radio_channels`, 82; `net.md`, "The
   station radio's channel"): a client says which of the radio's channels it
   hears; bit 5 of a voice frame's flags and a radio call's channel 1 are the
   station radio's, only between peers of revision 8. An older peer has the
   train radio's alone, as before.
3. All motion on the server: the driver's client sends its hands, moves
   them at once and draws its own train smoothly from the server's state;
   couplings, contacts, nobody's cars and handovers on the server (6–8). It
   grows from what works: the server runs trains already (the engineer of
   v0.71.0; the server program's default since 2026-12-14).

   Done when (the first three moved here from step 1):
   - every mutable object has one owner, and the server's tick changes
     another owner's objects only by commands applied in their phase
     ("State ownership", 1–3) - *done 2026-12-14 for what the tick has*:
     a train's step writes only its own cars (its DLLs too: their host is
     its); the junctions are written in their phase after the trains
     (below); the dispatcher's waiting points from traffic are passed
     after every train's orders, by the trains' ids, and the dispatcher
     and the signals step apart from the trains; the substations' loads are
     summed as integers; meetings and couplings change two trains only in
     the world's first phase, coupler breaks only in its fifth (after the
     physics, from the last train back), each by the server; players'
     packages are applied between ticks (the inputs), each checked for its
     writer. The islands on threads and mods' commands are step 4's;
   - a test steps the same world with its independent islands in shuffled
     orders and gets the same state, bit for bit ("State ownership", 4) -
     *done 2026-12-14*: `tests/world_order_test.cpp` steps a passing loop
     as given, backwards and shuffled and compares the junctions after
     every step and the trains' saved state at the end; it fails with the
     old order (a switch left free under a train following another 25 m
     behind);
   - the infrastructure is written only in its own phase, never from the
     trains' steps ("State ownership", 6) - *done 2026-12-14 for the
     junctions*: a train's step queues its occupations, releases, holds
     and run-throughs (`JunctionWrite`), `step_physics` applies them after
     the last train, releases before occupations, by the trains' ids
     (`apply_junction_writes`); the train counts its tail's ClearanceDist
     itself, and its own walks see its queued run-throughs; the track
     counts writes made while the trains step (`writes_while_trains_step`,
     the test's check: none). The line's substation loads are summed as
     integers and its burns given by train, whatever the order the trains
     were applied in. Still written from the train's step: nothing of the
     track; the signals and the dispatcher step apart from the trains' step.
     A junction keeps the trains on it (`JunctionState::occupants`): a
     train letting it go leaves it occupied, and its switch where it lies,
     while another is still on it (before: a train following another
     closer than ClearanceDist stood on a free switch that could be thrown
     under it; `tests/junction_occupancy_test.cpp` reproduces it). A
     stop-gap until the native signalling's `OccupancyBuilder`; trains no
     longer in the world are forgotten each step (`keep_occupants`);
   - couplings and cuts are made on the server and move cars between
     islands keeping their lasting numbers and state; the clients no
     longer change trains' structure ("State ownership", 5) - *done
     2026-12-14 for players' couplings and cuts* (revision 2, `net.md`,
     "Couplings and cuts by the server"): the client asks
     (`coupling_ask`, `cut_ask`), the server checks the crew, the
     structure versions and the distance, makes it and tells everyone,
     the asker too, or refuses with why (`structure_refused`). Since
     2026-12-14 the server's trains meet players' trains in its step (held
     at them, the pushes sent to their owners, `net.md`, the pusher; a
     coupling with one is still asked by the player's client), and the
     trains it steps itself are no longer moved a second time by the
     players' trains' extrapolation (they went twice as far as their
     speed). A broken coupler of a train the server steps is cut by the
     server (`net.md`, "Every motion on the server"); of a train its
     player's openRTS runs (`--client-runs-trains`, or chosen in the
     train's menu) still on that computer;
   - per-car packages carry the structure's version - *done 2026-12-14*
     (`net.md`, "Stamped per-car packages": the `legacy` envelope's
     stamp, the version the client's cars match, dropped on the server
     when the train's cars changed since); cargo has its writer - *done
     2026-12-14*: its crew, anyone for nobody's cars, a console (`net.md`,
     "One writer per train");
   - all motion on the server for every train, the driver's client sending
     its hands; the bots measure it over a slow link - *done 2026-12-14*:
     the server program runs the trains it gives openRTS players by
     default, its TRAFFIC, and nobody's cars (asleep till moved; a push or
     a train running in moves them); coupler breaks and derailments of the
     trains it steps are its own and told to everyone; the trains it runs
     keep their state for placements and go on from a kept one (`net.md`,
     "Every motion on the server"). The bots drive (`--drive`): 8 engineers
     through 40 ms ± 20 ms in `openrts.server`, and on Kuban 6 ЭД9М of 4 cars the
     server ran (their DLLs in its host) with 6 bot engineers through
     60 ms ± 30 ms (a round trip of 155–172 ms): all at their controls for
     50 s, about 10 hands a second each, some 25 cabs a second each back,
     their places, none lost; the server late once, 500 ms, as it took the
     six trains (their DLL hosts starting). The trains stood: the hands
     were on no control. Still on a
     player's computer: a train its player's openRTS runs by choice, an RTS
     player's, and every train when the server has no content. The
     driver's client moving its controls at once and drawing its own train
     smoothly from the server's state - *measured and done 2026-12-25*
     (`net.md`, "The engineer's hands on a slow link"): through 150 ms ±
     50 ms each way a lever began to move 0.46 s after the hand and
     quick steps were lost; now it moves in the frame of the hand and is
     the server's again once its cab shows it there. His train is drawn
     evenly 0.52–0.56 s behind the server on that link.
4. The threaded tick: islands on a job system, the phases, sleeping trains,
   one Luau VM per train; one server core for the listen and the dedicated
   server. Mods are one more source of commands: they read the tick's
   snapshot in a mods' slot at the start of the inputs phase; their
   commands are applied in their phases after the console's, the
   dispatchers' and the players' of the same tick (the first applied wins
   between sources, the latest within one), each checked for rights,
   staleness (the snapshot's versions) and conflicts (`mods-api.md`
   §2.4–2.5, decided 2026-12-14).
   Also part of step 4 (added 2026-12-19, accepted by the user; *proposed*
   in the details):
   - **Worker pool, not a thread per train.** The islands are jobs on a
     pool of worker threads (by default the cores less one, a setting); a
     train never has a system thread of its own.
   - **A train's VM through couplings and cuts.** The VM belongs to the
     island; a plugin's state belongs to its car (by `WagonId`). On a
     coupling the islands merge and the train that is kept takes the other's
     cars; on a cut the new train gets a new VM. A car's plugin crosses with
     its `OnSave()` / `OnLoad(data)` (as for a saved game and a hot reload),
     its timers with the time left. Coroutines do not cross: they end, and
     `OnLoad` says why (`"coupled"`, `"cut"`). Subscriptions are made again
     by `OnLoad`.
   - **An event for a changed train.** A plugin learns that cars came or
     went, that the leading car changed, or that train wires were joined or
     broken (`OnConsistChanged(change)`), in the step after the serial
     phase that changed it.
   - **A budget for all the scripts together.** Each plugin keeps its own
     limit, but with 500 trains the sum decides the tick: when the trains'
     scripts go over a total per tick (a setting), the far and sleeping
     trains' scripts step less often first, the players' trains last. The
     server's window lists the scripts by their time.
   - **Commands applied the same on any number of cores.** The islands
     write their wishes into their own queues; the serial phase applies
     them in a fixed order (by the island's lowest `WagonId`, then each
     island's own order), never in the order the jobs finished. Random
     numbers come per island from the server's seed, the tick and the
     `WagonId`. The shuffle test runs with 1, 2 and 8 workers and wants the
     same hashes.
   - **Parallel mods come after step 4** (*proposed*): a mod that declares
     itself parallel gets its own VM on the same pool, reads the tick's
     snapshot and sends commands, applied in the mods' load order; mods in
     different VMs talk by messages, not by calling each other's modules.
     A mod may also hand a pure function with a copy of its data to a
     worker VM and get the answer as an event (pathfinding, timetables,
     generation). Ordinary mods stay in the one VM of their side.

   **Built 2026-12-25, the first part** (off by default: one thread, as
   before, until the numbers are looked at; `server.md`, `--tick-threads`):
   - *the worker pool* (`simulation::JobPool`): a batch of jobs on N
     threads, the caller's among them. The server makes it at the first
     step that wants more than one thread (`ServerOptions::tick_threads`,
     `--tick-threads <n>|auto`, the console's `threads`; `auto`: the cores
     less one). One thread: no pool, the trains one after another;
   - *what runs on it*: each train's exchange with its DLL host (the
     tick's only wait: the exchange itself is unchanged, the server waits
     for the hosts together instead of one after another), then each
     train's physics (`step_physics`, a train a job). What the DLLs are told
     (the line, the route) is still worked out one train after another
     before the exchanges; their answers (sounds, the journal, a dead host
     started again) are taken one train after another after them;
   - *queues and their order*: a train's step puts its junction writes and
     its events in its own slot; after the last train they are applied by
     the trains' islands, the lowest `WagonId` of a train's cars
     (`TrainRun::island`, the server's from its cars' lasting numbers), a
     train's own in the order it made them, the coupler breaks' cuts
     likewise; never in the order the jobs ended. Where the owner gives no
     islands (the game) the order is the one before: the junction writes by
     the trains' ids, the events by run. On the server this changed one
     thing on one thread too: two trains' writes to one junction, or two
     coupler breaks, in the same 0.05 s step go by `WagonId` (before: by
     the train's id in the process and its place in the list);
   - *random numbers*: `simulation::island_random(seed, tick, wagon, draw)`.
     The trains' step drew one random thing, the seed of a car's body
     springs, from a counter of the process in the order the cars first
     swung in: now from the car's identity (`CarState::id`). Nothing in the
     tick draws by the tick yet, so the server has no seed of its own yet;
   - *the shared state looked through*: every static, cache and shared
     object the two parallel parts touch; the one violation was that seed.
     The diagnostic traces of the trains' step (`OPENRTS_*_TRACE`) keep
     clocks of the process: with one of them set the server keeps to one
     thread;
   - *the shuffle test* (`tests/world_threads_test.cpp`,
     `openrts.world_threads`): one scenario on the passing loop (a switch
     run through, a collision, a coupling, a cut by the owner, standing
     trains asleep and one woken) without a pool, then on pools of 1, 2 and
     8 threads, as given, backwards and shuffled anew each step, with and
     without islands: after each of 1400 steps the same hash of every train
     (its place, each car's motion, air and body), of the junctions and of
     the step's events as given back. It fails with the seed's counter put
     back (from the first step, in another order even without threads) and
     with the events and writes given in the order the jobs ended (at step
     700). `openrts.world_order` runs its worlds on 2 and 8 threads too,
     `openrts.server` its eight engineers on 4;
   - *measured* (2026-12-25, `openrts-server --no-window --server-runs-trains`,
     Kuban, a Ryzen 9800X3D showing 8 processors, other programs building
     beside it, so the numbers wander): 24 trains of 408 cars put by
     `generate` (1 to 63 cars), 16 of them (322 cars) run by the server with
     their DLL hosts and 16 bot engineers at their controls
     (`openrts-bots --drive`), standing; 8 TRAFFIC trains going. A step of
     0.05 s (the console's `ticks`, means over 10 s): on 1 thread 19–23 ms,
     of it the hosts' exchanges 16.5–22 ms, what the DLLs are told 0.2 ms,
     the world's step 0.5–0.7 ms; the longest 23–87 ms. On 8 threads
     5.7–11 ms over three runs (5.7–7.9 ms in the quietest), the exchanges
     5.2–7.4 ms, told 0.2 ms, the world 0.24–0.29 ms; the longest 7–40 ms
     (110 ms once). What is left is the slowest single host's answer. Late
     ticks (a step more than 150 ms after the last) came in both, as the
     hosts started and while the computer was busy: 0–2 in 10 s for most of
     both, 20 in one stretch on 1 thread. The engineers' hands and cabs came
     through alike (some 7 500 hands, 19 000–28 500 cabs in two minutes).
     On an empty test track (`openrts.server`, 8 trains of one car, no DLLs)
     the pool costs more than it saves: 0.03 ms a step on 1 thread, 0.055 ms
     on 4;
   - *not built*: the scripts' part (a train's Luau VM in its island, a
     car's plugin across couplings and cuts by `OnSave`/`OnLoad`,
     `OnConsistChanged`, the total budget, the server window's list): the
     server still runs no train plugin, and the mods' commands go as
     before. The traffic's orders, the DLLs' feed and the clients' updates
     stay on the tick's thread. Sleeping trains were there since step 3
     (`step_sleep`).
5. Switches, logins, roles, checks, transport, tooling (9–13, 15), in the
   order the games show they are needed.

## Open questions

- The dispatcher algorithm (an LLM maybe on top).
- How the cab's brain splits into modules that run on either side: train
  logic, the user's craft (`net-authority.md` §9 step 4, the player's train
  on the server, is now decision 5).
- The user's further questions (to come).
